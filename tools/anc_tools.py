#!/usr/bin/env python3
"""ANC project tools.

Commands:
  status   --host http://<board-ip>                      print live status once
  log      --host http://<board-ip> --out run.csv --seconds 60
                                                         record levels over time
  capture  --host http://<board-ip> --out off.csv        download a 1 s capture
  analyze  --off off.csv --on on.csv [--plot out.png]    compare ANC off vs on

Typical test:
  1. ANC off:  python anc_tools.py capture --host http://192.168.x.x --out off.csv
  2. ANC on:   (turn ANC on in the web UI)
               python anc_tools.py capture --host http://192.168.x.x --out on.csv
  3. python anc_tools.py analyze --off off.csv --on on.csv --plot result.png
"""
import argparse
import csv
import json
import time
import urllib.request

FS = 16000  # must match FS in anc.ino


def get(url, timeout=10):
    with urllib.request.urlopen(url, timeout=timeout) as r:
        return r.read()


def cmd_status(a):
    print(get(f"{a.host}/api/status").decode())


def cmd_log(a):
    end = time.time() + a.seconds
    t0 = time.time()
    with open(a.out, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["time_s", "refDb", "errDb", "redDb", "mode"])
        while time.time() < end:
            s = json.loads(get(f"{a.host}/api/status"))
            t = round(time.time() - t0, 2)
            w.writerow([t, s["refDb"], s["errDb"], s["redDb"], s["mode"]])
            f.flush()
            print(f"{t:7.2f} s  ref {s['refDb']:6.1f}  err {s['errDb']:6.1f}  "
                  f"red {s['redDb']:5.1f} dB  {s['mode']}")
            time.sleep(a.period)
    print(f"saved {a.out}")


def cmd_capture(a):
    data = get(f"{a.host}/api/capture", timeout=20)
    with open(a.out, "wb") as f:
        f.write(data)
    print(f"saved {a.out} ({len(data)} bytes)")


def load_capture(path):
    import numpy as np
    d = np.loadtxt(path, delimiter=",", skiprows=1)
    scale = 32767.0
    return d[:, 1] / scale, d[:, 2] / scale, d[:, 3] / scale


def cmd_analyze(a):
    import numpy as np
    from scipy.signal import welch
    import matplotlib.pyplot as plt

    _, e_off, _ = load_capture(a.off)
    _, e_on, _ = load_capture(a.on)

    rms_off = np.sqrt(np.mean(e_off ** 2))
    rms_on = np.sqrt(np.mean(e_on ** 2))
    print(f"Error RMS  off {rms_off:.5f}   on {rms_on:.5f}")
    print(f"Broadband reduction (time domain): {20 * np.log10(rms_off / rms_on):.1f} dB")

    f, p_off = welch(e_off, FS, nperseg=1024)
    _, p_on = welch(e_on, FS, nperseg=1024)
    red = 10 * np.log10((p_off + 1e-20) / (p_on + 1e-20))

    band = (f >= a.lo) & (f <= a.hi)
    band_red = 10 * np.log10(p_off[band].sum() / p_on[band].sum())
    print(f"Reduction in {a.lo:.0f}-{a.hi:.0f} Hz band: {band_red:.1f} dB")

    fig, (ax1, ax2) = plt.subplots(2, 1, figsize=(8, 7), sharex=True)
    ax1.semilogy(f, p_off, label="ANC off")
    ax1.semilogy(f, p_on, label="ANC on")
    ax1.set_ylabel("Error PSD")
    ax1.legend()
    ax1.grid(True, which="both", alpha=0.3)
    ax2.plot(f, red)
    ax2.axhline(0, color="k", lw=0.8)
    ax2.axvspan(a.lo, a.hi, color="orange", alpha=0.15)
    ax2.set_ylabel("Reduction (dB)")
    ax2.set_xlabel("Frequency (Hz)")
    ax2.set_xlim(0, FS / 2)
    ax2.grid(True, alpha=0.3)
    fig.tight_layout()
    if a.plot:
        fig.savefig(a.plot, dpi=150)
        print(f"saved {a.plot}")
    else:
        plt.show()


def main():
    p = argparse.ArgumentParser(description="ANC project tools")
    sub = p.add_subparsers(dest="cmd", required=True)

    s = sub.add_parser("status")
    s.add_argument("--host", required=True)
    s.set_defaults(fn=cmd_status)

    s = sub.add_parser("log")
    s.add_argument("--host", required=True)
    s.add_argument("--out", default="run.csv")
    s.add_argument("--seconds", type=float, default=60)
    s.add_argument("--period", type=float, default=0.5)
    s.set_defaults(fn=cmd_log)

    s = sub.add_parser("capture")
    s.add_argument("--host", required=True)
    s.add_argument("--out", required=True)
    s.set_defaults(fn=cmd_capture)

    s = sub.add_parser("analyze")
    s.add_argument("--off", required=True)
    s.add_argument("--on", required=True)
    s.add_argument("--plot", default="")
    s.add_argument("--lo", type=float, default=100)
    s.add_argument("--hi", type=float, default=500)
    s.set_defaults(fn=cmd_analyze)

    a = p.parse_args()
    a.fn(a)


if __name__ == "__main__":
    main()
