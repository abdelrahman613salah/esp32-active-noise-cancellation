#pragma once
// Feedforward filtered-x LMS (FxLMS) active noise control.
//
//   reference mic x(n) --> adaptive FIR w --> y(n) --> speaker
//   error mic     e(n) = d(n) + S(y)(n)      (d = noise, S = speaker->error mic path)
//   update:  w <- (1 - leak) * w - mu * e(n) * x'(n),   x'(n) = sHat * x(n)
//
// sHat is an estimate of S, found by identifyStep() while the speaker plays
// white noise (calibration).
//
// Feedback cancellation: in a duct the speaker's sound also travels back to the
// reference mic. fHat (speaker -> reference mic path) is learned during the same
// calibration and its contribution is subtracted from the reference signal:
//   x(n) = ref(n) - fHat * y(n-1...)        (cleanRef)

#include <string.h>

constexpr int L = 256;         // controller taps   (256 / 16 kHz = 16 ms)
constexpr int RING = 256;      // ring size, must equal L (power tracking relies on it)
constexpr int MASK = RING - 1;
constexpr int S = 128;         // path model taps (128 / 16 kHz = 8 ms; 4 ms was too short for the tube)
static_assert(L == RING, "power tracking needs L == RING");

class FxLMS {
public:
  float mu = 0.01f;            // controller step size (normalised)
  float leak = 1e-5f;          // weight leakage, keeps weights from drifting
  float muS = 0.5f;            // secondary path identification step size
  float sHat[S] = {0};         // secondary path estimate (speaker -> error mic)
  float fHat[S] = {0};         // feedback path estimate (speaker -> reference mic)

  // Clear adaptive weights and histories. Keeps the secondary path estimate.
  void reset() {
    memset(w, 0, sizeof(w));
    memset(xr, 0, sizeof(xr));
    memset(xf, 0, sizeof(xf));
    memset(yHist, 0, sizeof(yHist));
    pow = 0;
    idx = 0;
    yidx = 0;
  }

  // Clear the secondary path estimate too (used before calibrating).
  void clearSecondary() {
    memset(sHat, 0, sizeof(sHat));
    memset(fHat, 0, sizeof(fHat));
    memset(uHist, 0, sizeof(uHist));
    uidx = 0;
  }

  // Remove the speaker's own sound from the reference mic signal.
  // Uses outputs up to y(n-1); tap 0 is ~0 because the mic is read before the
  // speaker is written in each sample.
  float cleanRef(float ref) {
    float fb = 0.0f;
    for (int s = 1; s < S; s++) fb += fHat[s] * yHist[(yidx - s + 1) & MASK];
    return ref - fb;
  }

  // Record the value actually sent to the speaker (after clamping).
  void pushOut(float y) {
    yidx = (yidx + 1) & MASK;
    yHist[yidx] = y;
  }

  // Once per sample, with the (cleaned) reference value. Returns speaker output y(n).
  float predict(float ref) {
    idx = (idx + 1) & MASK;
    xr[idx] = ref;

    float y = 0.0f;
    for (int i = 0; i < L; i++) y += w[i] * xr[(idx - i) & MASK];

    float fx = 0.0f;
    for (int s = 0; s < S; s++) fx += sHat[s] * xr[(idx - s) & MASK];

    float old = xf[idx];
    pow += fx * fx - old * old;
    if (pow < 0.0f) pow = 0.0f;
    xf[idx] = fx;
    return y;
  }

  // Once per sample, after predict() for the same sample, with the error mic value.
  void adapt(float err) {
    float g = mu * err / (pow + 1e-3f);
    float keep = 1.0f - leak;
    for (int i = 0; i < L; i++) w[i] = w[i] * keep - g * xf[(idx - i) & MASK];
  }

  // Path identification (NLMS). u = value played, e = error mic, r = reference mic.
  // Learns sHat (speaker -> error) and fHat (speaker -> reference) together.
  void identifyStep(float u, float e, float r) {
    uidx = (uidx + 1) & MASK;
    uHist[uidx] = u;

    float est = 0.0f, estF = 0.0f, pw = 1e-6f;
    for (int s = 0; s < S; s++) {
      float us = uHist[(uidx - s) & MASK];
      est += sHat[s] * us;
      estF += fHat[s] * us;
      pw += us * us;
    }
    float g = muS * (e - est) / pw;
    float gF = muS * (r - estF) / pw;
    for (int s = 0; s < S; s++) {
      float us = uHist[(uidx - s) & MASK];
      sHat[s] += g * us;
      fHat[s] += gF * us;
    }
  }

private:
  float w[L];
  float xr[RING];
  float xf[RING];
  float uHist[RING];
  float yHist[RING];
  float pow = 0.0f;
  int idx = 0;
  int uidx = 0;
  int yidx = 0;
};
