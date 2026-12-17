// Active noise cancellation: ESP32-S3-N16R8, two INMP441 mics (I2S), PAM8403 amp (PWM on GPIO17).
//
//   Mics (shared I2S):  BCLK=GPIO5, WS=GPIO6, SD=GPIO7
//                       Mic 1 (reference): L/R to GND -> left slot
//                       Mic 2 (error):     L/R to 3V3 -> right slot
//   Speaker drive:      GPIO17 -> 1k -> (100 nF to GND) -> PAM8403 IN L
//
// Core 1: audio loop (I2S in, FxLMS, PWM out).
// Core 0: Wi-Fi web UI and capture download.
//
// Serial commands (115200 baud): c = calibrate, a = toggle ANC, r = reset weights, w = show IP.

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include "driver/i2s_std.h"
#include "esp_timer.h"
#include "config.h"
#include "fxlms.h"
#include "web.h"

constexpr gpio_num_t PIN_BCLK = GPIO_NUM_5;
constexpr gpio_num_t PIN_WS = GPIO_NUM_6;
constexpr gpio_num_t PIN_SD = GPIO_NUM_7;
constexpr int PIN_PWM = 17;

constexpr uint32_t SAMPLE_RATE = 16000; // sample rate (not "FS": that name is taken by the ESP32 file-system class)
constexpr int BLOCK = 1;                // stereo frames per I2S read. Must be 1: the PWM duty is
                                        // written once per read, so with 8 only every 8th output
                                        // sample ever reached the speaker (the rest were overwritten).
constexpr int PWM_BITS = 10;
constexpr uint32_t PWM_FREQ = 39000;    // 10-bit PWM; 78125 Hz was rejected by the S3 LEDC clock
constexpr uint32_t CAL_SAMPLES = 8 * SAMPLE_RATE;   // 8 s: fast start, then slow fine learning (see muS schedule)
constexpr float CAL_LEVEL = 0.3f;       // calibration noise amplitude (before low-pass shaping)
constexpr float OUT_LIMIT = 0.5f;       // clamp for the amp (0.5 W speaker: keep it gentle)
constexpr int CAP_N = SAMPLE_RATE;      // 1 s capture
constexpr float LEVEL_TC = 0.1f;        // level averaging time, seconds
constexpr float TRIP_RATIO = 16.0f;     // safety: error power 12 dB above the ANC-off level...
constexpr float TRIP_FLOOR = 1e-2f;     // ...and above -20 dBFS
constexpr uint32_t TRIP_SAMPLES = SAMPLE_RATE / 2;  // for 0.5 s -> ANC off

// ---- Audio state (audio task only) ----
enum Mode { IDLE, CALIBRATE, ANC_ON, TUNE };
Mode mode = IDLE;
uint32_t calCount = 0;
FxLMS fx;
i2s_chan_handle_t rx;
float alpha = 0.0f;

struct DcBlock {
  float x1 = 0, y1 = 0;
  float process(float x) {
    float y = x - x1 + 0.995f * y1;
    x1 = x;
    y1 = y;
    return y;
  }
};
DcBlock dcRef, dcErr;

// 2nd-order band-pass (RBJ cookbook, 0 dB peak). Used to keep ANC inside the band
// the speaker can actually play (about 80-700 Hz), so the loop cannot run away at
// frequencies where the path models are poor.
struct Biquad {
  float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
  void bandpass(float fc, float q, float fs) {
    float w = 2 * PI * fc / fs, al = sinf(w) / (2 * q), a0 = 1 + al;
    b0 = al / a0; b1 = 0; b2 = -al / a0; a1 = -2 * cosf(w) / a0; a2 = (1 - al) / a0;
  }
  void lowpass(float fc, float q, float fs) {
    float w = 2 * PI * fc / fs, al = sinf(w) / (2 * q), cw = cosf(w), a0 = 1 + al;
    b0 = (1 - cw) / 2 / a0; b1 = (1 - cw) / a0; b2 = b0; a1 = -2 * cw / a0; a2 = (1 - al) / a0;
  }
  void highpass(float fc, float q, float fs) {
    float w = 2 * PI * fc / fs, al = sinf(w) / (2 * q), cw = cosf(w), a0 = 1 + al;
    b0 = (1 + cw) / 2 / a0; b1 = -(1 + cw) / a0; b2 = b0; a1 = -2 * cw / a0; a2 = (1 - al) / a0;
  }
  void notch(float fc, float q, float fs) {
    float w = 2 * PI * fc / fs, al = sinf(w) / (2 * q), cw = cosf(w), a0 = 1 + al;
    b0 = 1 / a0; b1 = -2 * cw / a0; b2 = b0; a1 = -2 * cw / a0; a2 = (1 - al) / a0;
  }
  float process(float x) {
    float y = b0 * x + z1;
    z1 = b1 * x - a1 * y + z2;
    z2 = b2 * x - a2 * y;
    return y;
  }
  void clear() { z1 = z2 = 0; }
};
// Broadband reference filter: high-pass 150 Hz, 4th-order low-pass 420 Hz and a notch at the
// tube resonance (about 495 Hz, gain about 10 there). Broadband ANC ran away at exactly that
// resonance, so the controller is kept out of it.
struct BandChain {
  Biquad hp, lp1, lp2, nt;
  float lo = 150, hi = 420, notchHz = 495;
  void setup(float fs) {
    hp.highpass(lo, 0.707f, fs);
    lp1.lowpass(hi, 0.541f, fs);   // Butterworth 4th order = Q 0.541 + Q 1.307
    lp2.lowpass(hi, 1.307f, fs);
    nt.notch(notchHz, 2.0f, fs);
  }
  float process(float x) { return nt.process(lp2.process(lp1.process(hp.process(x)))); }
  void clear() { hp.clear(); lp1.clear(); lp2.clear(); nt.clear(); }
};
BandChain bandRef;
volatile float reqNotch = -1, reqHi = -1;
float calLp = 0.0f;   // low-pass state for the calibration noise

float pRef = 0, pErr = 0, pErrOff = 0;  // smoothed power levels

int16_t* capBuf[3] = {nullptr, nullptr, nullptr};  // ref, err, out
bool capActive = false;
int capIdx = 0;

// ---- Requests from the web/serial side (picked up by audio task) ----
volatile int reqMode = -1;              // 0 = off, 2 = ANC on
volatile bool reqCal = false;
volatile float calScale = 1.0f;          // calibration noise level factor (/api/cal?lvl=0.5)
volatile bool reqReset = false;
volatile float reqMu = -1.0f;
volatile int reqTone = -1;              // 1 = tone mode, 0 = broadband mode
volatile float reqHz = -1.0f;           // tone frequency request

// ---- Tone mode: narrowband FxLMS with a synthesized reference ----
// The reference is a sine/cosine made inside the ESP32 at the tone frequency, so the
// reference mic (and its acoustic feedback from the speaker) is not in the loop.
// Only 2 weights: y = A cos(th) + B sin(th). The filtered reference uses the learned
// speaker->error path at that frequency (magnitude sMag, phase sPhi).
bool toneMode = true;
float toneHz = 200.0f;
float toneA = 0, toneB = 0, th = 0, dTh = 0;
float sMag = 0, sCos = 1, sSin = 0;
float phiOffDeg = 0;                    // manual phase trim for the path model (diagnostics)
volatile float reqPhi = -999.0f;
bool needFlush = false;                 // drop queued mic samples so the loop latency is minimal
volatile float toneHzOut = 200.0f;
volatile int toneOut = 1;

// ---- Auto phase tune: measure the speaker->error path at exactly toneHz ----
// Plays a quiet sine at toneHz for about 1 s and correlates the error mic with cos/sin.
// This gives the real gain and phase at that frequency (the broadband model can be
// wrong by up to 180 deg near tube resonances, e.g. 500 Hz in our tube).
float tuneLevel = 0.04f;                 // probe level; lowered automatically if the error mic clips
int tuneRetry = 0;
float tunePeak = 0;
volatile float tuneMag = 0;              // measured path gain at toneHz
constexpr uint32_t TUNE_BG = SAMPLE_RATE * 3 / 10;     // 0.3 s silence: background check
constexpr uint32_t TUNE_RAMP = SAMPLE_RATE / 5;        // 0.2 s fade in + settle
constexpr uint32_t TUNE_MEAS = SAMPLE_RATE * 6 / 10;   // 0.6 s measurement
volatile bool reqTune = false;
uint32_t tuneCount = 0;
double tbC = 0, tbS = 0, tmC = 0, tmS = 0, tmP = 0;
bool tuneValid = false;
float tuneHz = 0, tuneRe = 0, tuneIm = 0;
volatile int tuneResult = 0;        // 0 none, 1 ok, -1 too noisy, -2 speaker too weak
volatile float tuneDiffDeg = 0;     // measured phase minus model phase
volatile float tuneSnrDb = 0;

// ---- 2nd harmonic canceller (2 x toneHz) ----
// The small speaker distorts when it pushes hard, adding 2 x toneHz (e.g. 600 Hz for 300 Hz).
// A second pair of weights cancels that at the error mic. Its path is measured by the tune too.
bool harm2 = true;
volatile int reqHarm = -1;
float h2A = 0, h2B = 0;
float s2Mag = 0, s2Cos = 1, s2Sin = 0;
double tb2C = 0, tb2S = 0, tm2C = 0, tm2S = 0;
bool tune2Valid = false;
float tune2Re = 0, tune2Im = 0;
volatile float tune2DiffDeg = 0, tune2SnrDb = 0, tune2Mag = 0;

void toneSetup() {
  dTh = 2 * PI * toneHz / SAMPLE_RATE;
  float re = 0, im = 0;
  for (int k = 0; k < S; k++) { re += fx.sHat[k] * cosf(dTh * k); im -= fx.sHat[k] * sinf(dTh * k); }
  if (tuneValid && fabsf(tuneHz - toneHz) < 0.5f) { re = tuneRe; im = tuneIm; }
  sMag = sqrtf(re * re + im * im);
  float ph = atan2f(im, re) + phiOffDeg * PI / 180.0f;
  sCos = cosf(ph);
  sSin = sinf(ph);
  toneA = toneB = 0;
  // 2nd harmonic: only with a measured path (the broadband model is not trusted there).
  s2Mag = 0; s2Cos = 1; s2Sin = 0;
  if (tune2Valid && fabsf(tuneHz - toneHz) < 0.5f) {
    s2Mag = sqrtf(tune2Re * tune2Re + tune2Im * tune2Im);
    float p2 = atan2f(tune2Im, tune2Re);
    s2Cos = cosf(p2); s2Sin = sinf(p2);
  }
  h2A = h2B = 0;
}
volatile bool reqCapture = false;
volatile bool captureDone = false;

// ---- Live status (written by audio task, read by web task) ----
volatile float refDb = -120, errDb = -120, redDb = 0, muOut = 0.02f;
volatile int modeOut = 0;
volatile uint32_t i2sOvf = 0;           // mic samples lost because the loop fell behind
volatile float cpuAvgUs = 0, cpuMaxUs = 0;  // processing time per sample (budget: 62.5 us)
volatile bool tripped = false;          // safety stop happened (shown on the web page)
uint32_t tripCount = 0;

WebServer server(80);

static bool IRAM_ATTR onRxOvf(i2s_chan_handle_t, i2s_event_data_t*, void*) {
  i2sOvf = i2sOvf + 1;
  return false;
}

void setupI2S() {
  i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  // Small DMA buffers keep the loop delay low (~0.5 ms). With 256 frames the driver
  // delivered data every 16 ms, longer than the 4 ms secondary path model (S = 64).
  cc.dma_desc_num = 3;   // small queue: if the loop is ever late, latency can only grow by 2 samples
  cc.dma_frame_num = BLOCK;   // one frame per DMA buffer: the loop runs once per sample, in step with the mics
  ESP_ERROR_CHECK(i2s_new_channel(&cc, NULL, &rx));

  i2s_std_config_t sc = {
    .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
    .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
    .gpio_cfg = {
      .mclk = I2S_GPIO_UNUSED,
      .bclk = PIN_BCLK,
      .ws = PIN_WS,
      .dout = I2S_GPIO_UNUSED,
      .din = PIN_SD,
      .invert_flags = {.mclk_inv = false, .bclk_inv = false, .ws_inv = false},
    },
  };
  ESP_ERROR_CHECK(i2s_channel_init_std_mode(rx, &sc));
  i2s_event_callbacks_t cbs = {};
  cbs.on_recv_q_ovf = onRxOvf;
  i2s_channel_register_event_callback(rx, &cbs, NULL);
  ESP_ERROR_CHECK(i2s_channel_enable(rx));
}

// Write a value in [-1, 1] to the PWM duty. Returns the clamped value.
float writeSpeaker(float v) {
  if (v > OUT_LIMIT) v = OUT_LIMIT;
  if (v < -OUT_LIMIT) v = -OUT_LIMIT;
  ledcWrite(PIN_PWM, (uint32_t)(512.0f + v * 511.0f));
  return v;
}

int16_t clamp16(float v) {
  long r = lroundf(v * 32767.0f);
  if (r > 32767) r = 32767;
  if (r < -32767) r = -32767;
  return (int16_t)r;
}

// Read requests from the other task. Runs once per block on the audio task.
void applyRequests() {
  if (reqMode >= 0) {
    mode = (reqMode == 2) ? ANC_ON : IDLE;
    if (mode == ANC_ON) { tripped = false; tripCount = 0; toneSetup(); needFlush = true; }
    reqMode = -1;
  }
  if (reqCal) {
    reqCal = false;
    fx.reset();
    fx.clearSecondary();
    tuneValid = false; tune2Valid = false; tuneResult = 0;
    bandRef.clear();
    calLp = 0.0f;
    calCount = 0;
    needFlush = true;
    mode = CALIBRATE;
    Serial.printf("calibrating paths (8 s, level x%.2f)...\n", calScale);
  }
  if (reqReset) {
    reqReset = false;
    fx.reset();
    bandRef.clear();
  }
  if (reqHz > 0) {
    float h = reqHz; if (h < 50) h = 50; if (h > 1000) h = 1000;
    toneHz = h; reqHz = -1.0f; toneSetup();
  }
  if (reqPhi > -900.0f) { phiOffDeg = reqPhi; reqPhi = -999.0f; toneSetup(); }
  if (reqTone >= 0) { toneMode = reqTone == 1; reqTone = -1; toneSetup(); fx.reset(); }
  if (reqTune) {
    reqTune = false;
    tuneCount = 0; tbC = tbS = tmC = tmS = tmP = 0; tunePeak = 0;
    tb2C = tb2S = tm2C = tm2S = 0;
    tuneLevel = 0.04f; tuneRetry = 0;
    toneA = toneB = 0;
    needFlush = true;
    mode = TUNE;
    Serial.printf("tuning at %.0f Hz (1 s, keep quiet)...\n", toneHz);
  }
  if (reqNotch > 0 || reqHi > 0) {
    if (reqNotch > 0) bandRef.notchHz = reqNotch;
    if (reqHi > 0) bandRef.hi = reqHi;
    reqNotch = reqHi = -1;
    bandRef.setup(SAMPLE_RATE); bandRef.clear(); fx.reset();
  }
  if (reqHarm >= 0) { harm2 = reqHarm == 1; reqHarm = -1; h2A = h2B = 0; }
  if (reqMu > 0) {
    float m = reqMu;
    if (m < 0.0005f) m = 0.0005f;
    if (m > 0.2f) m = 0.2f;
    fx.mu = m;
    reqMu = -1.0f;
  }
  if (reqCapture && !capActive && capBuf[0]) {
    capActive = true;
    capIdx = 0;
    reqCapture = false;
  }
  if (reqCapture && !capBuf[0]) {  // no PSRAM, so cancel the request
    reqCapture = false;
    captureDone = true;
  }
}

void audioTask(void*) {
  int32_t buf[BLOCK * 2];
  for (;;) {
    applyRequests();

    size_t got = 0;
    if (needFlush) {   // start calibration / ANC with the shortest possible input latency
      needFlush = false;
      while (i2s_channel_read(rx, buf, sizeof(buf), &got, 0) == ESP_OK && got > 0) {}
    }
    if (i2s_channel_read(rx, buf, sizeof(buf), &got, portMAX_DELAY) != ESP_OK) continue;
    size_t frames = got / 8;  // 2 slots x 32 bits per frame
    int64_t tStart = esp_timer_get_time();

    for (size_t i = 0; i < frames; i++) {
      // INMP441 gives 24-bit data in the top bits of each 32-bit slot.
      float ref = dcRef.process((buf[2 * i] >> 8) / 8388608.0f);
      float err = dcErr.process((buf[2 * i + 1] >> 8) / 8388608.0f);

      pRef = alpha * pRef + (1 - alpha) * ref * ref;
      pErr = alpha * pErr + (1 - alpha) * err * err;

      float out = 0.0f;
      switch (mode) {
        case IDLE:
          pErrOff = alpha * pErrOff + (1 - alpha) * err * err;
          break;

        case CALIBRATE: {
          // Low-pass shaped noise (one pole at about 1 kHz): puts the energy where the
          // speaker is weak and where ANC works (100-700 Hz).
          // Step size schedule: fast at first, then small steps so sHat settles accurately
          // (a large NLMS step leaves the estimate noisy, which broadband FxLMS cannot tolerate).
          fx.muS = calCount < 2 * SAMPLE_RATE ? 0.5f : (calCount < 4 * SAMPLE_RATE ? 0.1f : 0.02f);
          float wn = ((int32_t)esp_random() / 2147483648.0f) * CAL_LEVEL * calScale;
          calLp = 0.675f * calLp + 0.325f * wn;
          float u = calLp * 2.2f;
          out = u;
          fx.identifyStep(u, err, ref);
          if (++calCount >= CAL_SAMPLES) {
            mode = IDLE;
            Serial.println("calibration done");
          }
          break;
        }

        case TUNE: {
          // Stages: [silence: background at f and 2f] [ramp f] [measure f] [ramp 2f] [measure 2f]
          float c = cosf(th), sn = sinf(th);
          float c2 = c * c - sn * sn, sn2 = 2 * sn * c;
          const uint32_t A0 = TUNE_BG, A1 = A0 + TUNE_RAMP, A2 = A1 + TUNE_MEAS, A3 = A2 + TUNE_RAMP, A4 = A3 + TUNE_MEAS;
          uint32_t n = tuneCount;
          if (n < A0) {
            tbC += err * c; tbS += err * sn; tb2C += err * c2; tb2S += err * sn2;
          } else if (n < A1) {
            out = tuneLevel * (float)(n - A0) / TUNE_RAMP * c;
          } else if (n < A2) {
            out = tuneLevel * c;
            tmC += err * c; tmS += err * sn; tmP += err * err;
            if (fabsf(err) > tunePeak) tunePeak = fabsf(err);
          } else if (n < A3) {
            out = tuneLevel * (float)(n - A2) / TUNE_RAMP * c2;
          } else {
            out = tuneLevel * c2;
            tm2C += err * c2; tm2S += err * sn2;
            if (fabsf(err) > tunePeak) tunePeak = fabsf(err);
          }
          if (++tuneCount >= A4 && tunePeak > 0.5f && tuneRetry < 3) {
            // Error mic near clipping (tube resonance): retry 4x quieter.
            tuneLevel *= 0.25f; tuneRetry++;
            tuneCount = A0; tmC = tmS = tmP = 0; tm2C = tm2S = 0; tunePeak = 0;
            Serial.printf("tune: error mic clipping, retry at level %.4f\n", tuneLevel);
          } else if (tuneCount >= A4) {
            mode = IDLE;
            float bgN = (float)TUNE_BG;
            // fundamental
            float ic = tmC / TUNE_MEAS, qs = tmS / TUNE_MEAS;
            float re = 2 * ic / tuneLevel, im = -2 * qs / tuneLevel;
            float sig = sqrtf(ic * ic + qs * qs);
            float bc = tbC / bgN, bs = tbS / bgN;
            float bg = sqrtf(bc * bc + bs * bs);
            tuneSnrDb = 20 * log10f((sig + 1e-9f) / (bg + 1e-9f));
            float mre = 0, mim = 0;
            for (int k = 0; k < S; k++) { mre += fx.sHat[k] * cosf(dTh * k); mim -= fx.sHat[k] * sinf(dTh * k); }
            float d = (atan2f(im, re) - atan2f(mim, mre)) * 180.0f / PI;
            while (d > 180) d -= 360; while (d < -180) d += 360;
            tuneDiffDeg = d;
            tuneMag = sqrtf(re * re + im * im);
            // 2nd harmonic
            float ic2 = tm2C / TUNE_MEAS, qs2 = tm2S / TUNE_MEAS;
            float re2 = 2 * ic2 / tuneLevel, im2 = -2 * qs2 / tuneLevel;
            float sig2 = sqrtf(ic2 * ic2 + qs2 * qs2);
            float b2c = tb2C / bgN, b2s = tb2S / bgN;
            float bg2 = sqrtf(b2c * b2c + b2s * b2s);
            tune2SnrDb = 20 * log10f((sig2 + 1e-9f) / (bg2 + 1e-9f));
            tune2Mag = sqrtf(re2 * re2 + im2 * im2);
            float m2re = 0, m2im = 0;
            for (int k = 0; k < S; k++) { m2re += fx.sHat[k] * cosf(2 * dTh * k); m2im -= fx.sHat[k] * sinf(2 * dTh * k); }
            float d2 = (atan2f(im2, re2) - atan2f(m2im, m2re)) * 180.0f / PI;
            while (d2 > 180) d2 -= 360; while (d2 < -180) d2 += 360;
            tune2DiffDeg = d2;
            if (tunePeak > 0.5f) { tuneResult = -3; Serial.println("tune failed: error mic clipping (turn the amp knob down)"); }
            else if (sig < 1e-4f) { tuneResult = -2; Serial.println("tune failed: speaker too weak (amp off / knob down?)"); }
            else if (tuneSnrDb < 10) { tuneResult = -1; Serial.println("tune failed: too noisy at this frequency (stop the phone tone)"); }
            else {
              tuneValid = true; tuneHz = toneHz; tuneRe = re; tuneIm = im;
              tune2Valid = (sig2 >= 1e-4f && tune2SnrDb >= 10);
              tune2Re = re2; tune2Im = im2;
              phiOffDeg = 0; tuneResult = 1;
              toneSetup();
              Serial.printf("tune ok: %.0f Hz, phase fix %.0f deg, SNR %.0f dB | 2x: %s, gain %.2f, fix %.0f deg, SNR %.0f dB\n",
                            toneHz, d, tuneSnrDb, tune2Valid ? "ok" : "skipped", tune2Mag, d2, tune2SnrDb);
            }
          }
          break;
        }

        case ANC_ON: {
          if (toneMode) {
            float c = cosf(th), sn = sinf(th);
            out = toneA * c + toneB * sn;
            if (harm2 && s2Mag > 1e-4f) out += h2A * (c * c - sn * sn) + h2B * (2 * sn * c);
          }
          else out = fx.predict(bandRef.process(fx.cleanRef(ref)));
          // Safety stop: if the error mic gets much louder than with ANC off, give up.
          float lim = pErrOff * TRIP_RATIO;
          if (lim < TRIP_FLOOR) lim = TRIP_FLOOR;
          if (pErr > lim) {
            if (++tripCount > TRIP_SAMPLES) {
              mode = IDLE;
              fx.reset();
              toneA = toneB = 0; h2A = h2B = 0;
              tripped = true;
              out = 0.0f;
            }
          } else if (tripCount) {
            tripCount--;
          }
          break;
        }
      }

      out = writeSpeaker(out);
      fx.pushOut(out);

      if (capActive) {
        capBuf[0][capIdx] = clamp16(ref);
        capBuf[1][capIdx] = clamp16(err);
        capBuf[2][capIdx] = clamp16(out);
        if (++capIdx >= CAP_N) {
          capActive = false;
          captureDone = true;
        }
      }

      if (mode == ANC_ON) {
        if (toneMode) {
          if (sMag > 1e-4f) {
            // Filtered reference = the reference after the speaker->error path at toneHz.
            float c = cosf(th), sn = sinf(th);
            float cp = c * sCos - sn * sSin, sp = sn * sCos + c * sSin;
            float g = (fx.mu * 0.1f) / (0.5f * sMag * sMag + 1e-9f) * err * sMag;
            toneA = toneA * 0.999999f - g * cp;
            toneB = toneB * 0.999999f - g * sp;
            float amp = sqrtf(toneA * toneA + toneB * toneB);
            if (amp > OUT_LIMIT) { toneA *= OUT_LIMIT / amp; toneB *= OUT_LIMIT / amp; }
          }
          if (harm2 && s2Mag > 1e-4f) {
            // Same update at 2 x toneHz with the measured path there.
            float c = cosf(th), sn = sinf(th);
            float c2 = c * c - sn * sn, sn2 = 2 * sn * c;
            float cp2 = c2 * s2Cos - sn2 * s2Sin, sp2 = sn2 * s2Cos + c2 * s2Sin;
            float g2 = (fx.mu * 0.1f) / (0.5f * s2Mag * s2Mag + 1e-9f) * err * s2Mag;
            h2A = h2A * 0.999999f - g2 * cp2;
            h2B = h2B * 0.999999f - g2 * sp2;
            float a2 = sqrtf(h2A * h2A + h2B * h2B);
            const float H2_LIMIT = 0.25f * OUT_LIMIT;
            if (a2 > H2_LIMIT) { h2A *= H2_LIMIT / a2; h2B *= H2_LIMIT / a2; }
          }
        } else {
          fx.adapt(err);
        }
      }
      th += dTh; if (th > 2 * PI) th -= 2 * PI;
      if (mode == IDLE && tripped && tripCount) { tripCount = 0; Serial.println("SAFETY STOP: ANC switched off (error got much louder)"); }
    }

    // Timing of this sample's processing.
    {
      static float tSum = 0, tMax = 0; static uint32_t tN = 0;
      float dt = (float)(esp_timer_get_time() - tStart);
      tSum += dt; if (dt > tMax) tMax = dt;
      if (++tN >= SAMPLE_RATE / 2) { cpuAvgUs = tSum / tN; cpuMaxUs = tMax; tSum = 0; tMax = 0; tN = 0; }
    }

    // Update the status values every 32 samples (2 ms).
    static uint32_t statN = 0;
    if (++statN < 32) continue;
    statN = 0;
    refDb = 10 * log10f(pRef + 1e-12f);
    errDb = 10 * log10f(pErr + 1e-12f);
    if (mode == ANC_ON && pErrOff > 1e-9f) {
      redDb = 10 * log10f(pErrOff / (pErr + 1e-12f));
    } else {
      redDb = 0;
    }
    modeOut = (int)mode;
    toneOut = toneMode ? 1 : 0;
    toneHzOut = toneHz;
    muOut = fx.mu;
  }
}

// ---- Web task (core 0) ----

void sendStatus() {
  const char* names[] = {"idle", "calibrating", "anc", "tuning"};
  char buf[520];
  snprintf(buf, sizeof(buf),
           "{\"refDb\":%.1f,\"errDb\":%.1f,\"redDb\":%.1f,\"mode\":\"%s\",\"mu\":%.4f,\"trip\":%d,\"cpuAvg\":%.1f,\"cpuMax\":%.1f,\"ovf\":%lu,\"tone\":%d,\"hz\":%.1f,\"phi\":%.0f,\"tuned\":%d,\"tres\":%d,\"tdiff\":%.0f,\"tsnr\":%.0f,\"tmag\":%.3f,\"tlvl\":%.4f,\"h2\":%d,\"t2ok\":%d,\"t2diff\":%.0f,\"t2snr\":%.0f,\"t2mag\":%.3f}",
           (double)refDb, (double)errDb, (double)redDb, names[modeOut], (double)muOut, tripped ? 1 : 0,
           (double)cpuAvgUs, (double)cpuMaxUs, (unsigned long)i2sOvf, toneOut, (double)toneHzOut, (double)phiOffDeg,
           (tuneValid && fabsf(tuneHz - toneHzOut) < 0.5f) ? 1 : 0, (int)tuneResult, (double)tuneDiffDeg, (double)tuneSnrDb, (double)tuneMag, (double)tuneLevel,
           harm2 ? 1 : 0, tune2Valid ? 1 : 0, (double)tune2DiffDeg, (double)tune2SnrDb, (double)tune2Mag);
  server.send(200, "application/json", buf);
}

void handleCapture() {
  if (!capBuf[0]) {
    server.send(500, "text/plain", "no PSRAM buffers (check Tools > PSRAM)");
    return;
  }
  captureDone = false;
  reqCapture = true;
  uint32_t t0 = millis();
  while (!captureDone && millis() - t0 < 4000) delay(10);
  if (!captureDone) {
    server.send(503, "text/plain", "capture timed out");
    return;
  }

  server.sendHeader("Content-Disposition", "attachment; filename=capture.csv");
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/csv", "");

  static char blk[4096];  // static: keeps 4 KB off the web task stack
  int n = snprintf(blk, sizeof(blk), "t_ms,ref,err,out\n");
  for (int i = 0; i < CAP_N; i++) {
    if ((int)sizeof(blk) - n < 64) {
      server.sendContent(blk, n);
      n = 0;
    }
    n += snprintf(blk + n, sizeof(blk) - n, "%.3f,%d,%d,%d\n",
                  i * 1000.0 / SAMPLE_RATE, capBuf[0][i], capBuf[1][i], capBuf[2][i]);
  }
  if (n) server.sendContent(blk, n);
}

// Learned path models (diagnostics): impulse responses of speaker->error (s) and speaker->reference (f).
void handlePaths() {
  String out;
  out.reserve(S * 2 * 12 + 64);
  out += "{\"taps\":";
  out += S;
  out += ",\"s\":[";
  for (int i = 0; i < S; i++) { if (i) out += ','; out += String(fx.sHat[i], 5); }
  out += "],\"f\":[";
  for (int i = 0; i < S; i++) { if (i) out += ','; out += String(fx.fHat[i], 5); }
  out += "]}";
  server.send(200, "application/json", out);
}

void setupRoutes() {
  server.on("/", []() { server.send_P(200, "text/html", PAGE_HTML); });
  server.on("/api/status", sendStatus);
  server.on("/api/set", []() {
    if (server.hasArg("anc")) reqMode = server.arg("anc").toInt() ? 2 : 0;
    if (server.hasArg("mu")) reqMu = server.arg("mu").toFloat();
    if (server.hasArg("hz")) reqHz = server.arg("hz").toFloat();
    if (server.hasArg("phi")) reqPhi = server.arg("phi").toFloat();
    if (server.hasArg("notch")) reqNotch = server.arg("notch").toFloat();
    if (server.hasArg("hi")) reqHi = server.arg("hi").toFloat();
    if (server.hasArg("harm")) reqHarm = server.arg("harm").toInt() ? 1 : 0;
    if (server.hasArg("tone")) reqTone = server.arg("tone").toInt() ? 1 : 0;
    server.send(200, "text/plain", "ok");
  });
  server.on("/api/cal", []() {
    float l = server.hasArg("lvl") ? server.arg("lvl").toFloat() : 1.0f;
    if (l < 0.05f) l = 0.05f; if (l > 1.5f) l = 1.5f;
    calScale = l;
    reqCal = true;
    server.send(200, "text/plain", "calibrating (8 s)");
  });
  server.on("/api/tune", []() {
    if (server.hasArg("hz")) reqHz = server.arg("hz").toFloat();
    reqTune = true;
    server.send(200, "text/plain", "tuning (1 s, keep quiet)");
  });
  server.on("/api/reset", []() {
    reqReset = true;
    server.send(200, "text/plain", "weights reset");
  });
  server.on("/api/capture", handleCapture);
  server.on("/api/paths", handlePaths);
}

void webTask(void*) {
  setupRoutes();
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) vTaskDelay(pdMS_TO_TICKS(250));
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("Web UI: http://%s\n", WiFi.localIP().toString().c_str());
  } else {
    Serial.println("WiFi not connected. Serial control still works.");
  }
  server.begin();
  for (;;) {
    server.handleClient();
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

void handleSerial() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == 'c') reqCal = true;
    else if (c == 'a') reqMode = (modeOut == (int)ANC_ON) ? 0 : 2;
    else if (c == 'r') reqReset = true;
    else if (c == 'w') Serial.println(WiFi.localIP());
  }
}

void setup() {
  Serial.begin(115200);
  alpha = expf(-1.0f / (LEVEL_TC * SAMPLE_RATE));
  bandRef.setup(SAMPLE_RATE);

  for (auto& b : capBuf) b = (int16_t*)ps_malloc(CAP_N * sizeof(int16_t));
  if (!capBuf[0] || !capBuf[1] || !capBuf[2]) {
    Serial.println("PSRAM allocation failed: set Tools > PSRAM > OPI PSRAM");
  }

  setupI2S();
  ledcAttach(PIN_PWM, PWM_FREQ, PWM_BITS);
  writeSpeaker(0.0f);

  xTaskCreatePinnedToCore(audioTask, "audio", 8192, NULL, 5, NULL, 1);
  xTaskCreatePinnedToCore(webTask, "web", 12288, NULL, 1, NULL, 0);

  Serial.println("ANC ready. c=calibrate a=toggle r=reset w=ip");
}

void loop() {
  handleSerial();
  delay(10);
}
