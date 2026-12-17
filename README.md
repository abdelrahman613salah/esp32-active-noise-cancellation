# Active Noise Cancellation in a Duct with an ESP32-S3

A feedforward active noise cancellation (ANC) system that cuts a steady tone travelling through a 1 m PVC tube by **18–25 dB overall and about 40 dB at the tone itself**, running a real-time **filtered-x LMS (FxLMS)** adaptive filter on a low-cost ESP32-S3.

![Error-mic spectrum at 300 Hz: ANC off, ANC on, ANC on with the second-harmonic canceller](docs/images/spectrum_300Hz.png)

## Highlights

- **Real-time adaptive DSP on a microcontroller:** FxLMS at 16 kHz (one sample every 62.5 µs). The audio loop runs sample by sample on one core; Wi-Fi and the web console run on the other.
- **Automatic phase tuning:** a 2-second measurement of the true speaker-to-error-mic phase at the target frequency. It fixed a 180° model error at the tube's 500 Hz resonance, where the calibrated model made the system diverge.
- **Second-harmonic canceller:** removes the speaker's own distortion at twice the tone frequency (600 Hz: −31 dB → −63 dB).
- **Safety stop:** switches ANC off if the error mic gets 12 dB louder than with ANC off.
- **Web console:** calibrate, control and monitor live from a phone or laptop, plus a JSON API for scripted tests.
- **Measured, not assumed:** every problem was found and fixed by measurement (12 documented issues), and the limits of the system are explained with physics.

## Results (tone mode, levels at the error mic)

| Tone | Path phase from | ANC off (dBFS) | ANC on (dBFS) | Reduction |
|---|---|---|---|---|
| 200 Hz | Calibrated model | −28.5 | about −48 | about 20 dB |
| 300 Hz | Calibrated model | −21.5 | −46 to −49 | 20–26 dB |
| 300 Hz | Auto tune + 2× canceller, loud | −17.5 | −42 (first 5 s) | 21–24 dB |
| 400 Hz | Calibrated model | −26.2 | −45 to −48 | about 20 dB |
| 500 Hz | Calibrated model | about −13 | louder | diverged (model about 180° wrong) |
| 500 Hz | **Auto tune** | about −17 | about −42 | **about 25 dB** |

At 300 Hz the tone itself dropped by about 41 dB (−14 → −55 dB). The overall figure is limited by the 0.5 W speaker's distortion, not by the cancellation.

**Broadband mode** is stable (after notching the 495 Hz tube resonance) and reduces a tone by about 10 dB, but it cannot cancel random noise: the noise reaches the speaker in 1.3 ms while the system needs about 2.8 ms to respond, so the anti-noise always arrives too late. The full causality analysis is in the report.

## How it works

```
noise source ──► [ref mic] ────────── [speaker] ──── [error mic] ──► open end
   (0 cm)          15 cm                 60 cm          78 cm          100 cm
                     │                     ▲               │
                     └──► ESP32-S3: FxLMS ─┘◄──────────────┘
```

- A **reference mic** upstream hears the noise first. The controller turns it into anti-noise for the **speaker** in the middle of the tube.
- An **error mic** downstream measures what is left, and the controller adapts to make it as small as possible.
- FxLMS filters the reference through a model of the **secondary path** (DAC, amplifier, speaker, air, error mic), learned in an 8-second calibration with shaped noise.
- In **tone mode** the ESP32 generates the reference itself (cos and sin at the target frequency) and adapts only two weights, so it is fast, stable and free of acoustic feedback.

![Tube layout and microphone mounting](docs/images/tube_layout_and_mic_mounting.png)

## Hardware

| Part | Model | Role |
|---|---|---|
| Microcontroller | ESP32-S3-N16R8 (16 MB flash, 8 MB PSRAM) | Audio loop, FxLMS, Wi-Fi web console |
| Reference mic | INMP441 (I2S, 24-bit), L/R → GND | Hears the noise upstream |
| Error mic | INMP441 (I2S, 24-bit), L/R → 3V3 | Measures what is left |
| Amplifier | PAM8403 module | Drives the speaker |
| Speaker | 8 Ω, 0.5 W | Plays the anti-noise |
| Tube | 3-inch (75 mm) PVC, 1 m long | Duct for the noise |

### Wiring

| Signal | ESP32-S3 pin | Goes to |
|---|---|---|
| I2S bit clock (BCLK) | GPIO5 | SCK of both mics |
| I2S word select (WS) | GPIO6 | WS of both mics |
| I2S data (SD) | GPIO7 | SD of both mics (shared line, left/right slots) |
| Speaker signal | GPIO17 (10-bit PWM, 39 kHz) | 1 kΩ / 100 nF low-pass → PAM8403 IN L |
| Power | 5V, GND | PAM8403 power |
| Mic power | 3V3, GND | VDD/GND of both mics |

![Breadboard wiring](docs/images/breadboard_wiring.png)

## Repository structure

```
firmware/anc/
  anc.ino             I2S input, PWM output, audio loop, modes, calibration, auto tune, safety stop, web API
  fxlms.h             FxLMS filter (256 taps) and path identification (128 taps = 8 ms)
  web.h               web console page
  config.example.h    Wi-Fi settings template (copy to config.h)
tools/
  anc_tools.py        laptop tools: capture recordings and analyse ANC off vs on
docs/
  ANC_Report.pdf      full project report: theory, results, problems and fixes, discussion
  images/             spectrum plots, tube layout, wiring
```

## Build and run

1. Install the Arduino IDE and the **esp32 board package by Espressif** (version 3.x).
2. Copy `firmware/anc/config.example.h` to `firmware/anc/config.h` and enter your Wi-Fi name and password.
3. Board settings: **ESP32S3 Dev Module**, Flash size **16 MB**, PSRAM **OPI PSRAM**.
4. Open `firmware/anc/anc.ino` and upload. The Serial Monitor (115200 baud) prints the web console address.

### Demo

1. Open the web console. With the tube quiet, press **Calibrate** (8 s).
2. Choose **Tone** mode, enter a frequency (300 Hz recommended), press **Set Hz + Tune** with the noise source silent, and keep **2×** on.
3. Play the tone at the noise end of the tube, then switch ANC on and off while listening at the open end.

## Future work

- A bigger speaker (3 W or more) to cut distortion on loud tones
- A longer reference distance (about 1.05 m) or lower-latency audio hardware, so broadband mode becomes causal
- Multi-tone mode and frequency tracking for engine-like noise
- **On-device noise classification** (embedded ML) to switch modes and settings automatically

## Author

**Abdelrahman Ahmed**, Computer Engineering, Arab Academy for Science, Technology & Maritime Transport (AAST), Egypt
