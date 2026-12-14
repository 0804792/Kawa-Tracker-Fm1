#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
"""Make KAWA's starter preset sounds: presets/*.wav and presets/presets.txt.

Every sound is synthesised here from nothing (no recording, no sample pack), so the starter set carries no licence:
CC0 / public domain. Run it once to (re)make the folder; then edit presets/ by hand, or replace the files with your own
(tools/gen_presets.py turns the folder into firmware/gen/kawa_presets.h).

  python3 tools/synth_presets.py            (needs numpy)

Melodic sounds are recorded on C4 (261.63 Hz): KAWA plays the sample as recorded on note C4 (middle C)."""
import wave
from pathlib import Path

import numpy as np

OUT = Path(__file__).resolve().parents[1] / "presets"
SR = 44100                                      # made at 44.1 kHz, taken down by gen_presets.py
C4 = 261.6256
rng = np.random.default_rng(1707)


def t(sec):
    return np.arange(int(SR * sec)) / SR


def env(x, a=0.002, d=0.1):                     # a click-free attack, then an exponential decay with time constant d
    n = len(x)
    e = np.exp(-np.arange(n) / SR / d)
    k = max(1, int(a * SR))
    e[:k] *= np.linspace(0, 1, k)
    return x * e


def lp(x, fc):                                  # one-pole low-pass (twice: 12 dB/oct)
    a = np.exp(-2 * np.pi * fc / SR)
    for _ in range(2):
        y = np.empty_like(x)
        s = 0.0
        for i, v in enumerate(x):
            s = (1 - a) * v + a * s
            y[i] = s
        x = y
    return x


def hp(x, fc):
    return x - lp(x, fc)


def noise(sec):
    return rng.uniform(-1, 1, int(SR * sec))


def sweep(f0, f1, sec, tau):                    # a sine falling from f0 to f1
    tt = t(sec)
    f = f1 + (f0 - f1) * np.exp(-tt / tau)
    return np.sin(2 * np.pi * np.cumsum(f) / SR)


def metal(freqs, sec, d):                       # hats, bells: square waves at inharmonic ratios, high-passed
    x = sum(np.sign(np.sin(2 * np.pi * f * t(sec))) for f in freqs)
    return env(x, 0.0005, d)


def kick1():
    return env(sweep(170, 48, 0.4, 0.035), 0.001, 0.12) + 0.3 * env(noise(0.4), 0.0005, 0.004)


def kick2():
    return np.tanh(2.2 * env(sweep(240, 60, 0.25, 0.02), 0.0005, 0.07)) + 0.2 * env(noise(0.25), 0.0003, 0.003)


def snare1():
    return 0.55 * env(sweep(210, 160, 0.3, 0.05), 0.0005, 0.06) + env(hp(noise(0.3), 1500), 0.0005, 0.07)


def snare2():
    return 0.4 * env(sweep(300, 190, 0.2, 0.03), 0.0003, 0.03) + env(hp(noise(0.2), 2500), 0.0003, 0.045)


def clap():
    n = hp(noise(0.3), 1200)
    x = np.zeros_like(n)
    for k, g in enumerate((1, 0.8, 0.9)):       # three hands, then the tail
        s = int(k * 0.011 * SR)
        x[s:] += g * env(n[: len(n) - s], 0.0003, 0.012)
    return x + 0.8 * env(n, 0.03, 0.08)


def hat_c():
    return hp(metal((420, 560, 810, 1190, 1560, 2210), 0.15, 0.02), 6000)


def hat_o():
    return hp(metal((420, 560, 810, 1190, 1560, 2210), 0.4, 0.11), 6000)


def tom_lo():
    return env(sweep(130, 80, 0.5, 0.08), 0.001, 0.15) + 0.2 * env(noise(0.5), 0.0005, 0.01)


def tom_hi():
    return env(sweep(220, 150, 0.4, 0.06), 0.001, 0.1) + 0.2 * env(noise(0.4), 0.0005, 0.01)


def rim():
    return env(np.sin(2 * np.pi * 1700 * t(0.06)) + np.sin(2 * np.pi * 480 * t(0.06)), 0.0002, 0.006)


def cowbell():
    x = np.sign(np.sin(2 * np.pi * 560 * t(0.4))) + np.sign(np.sin(2 * np.pi * 845 * t(0.4)))
    return lp(env(x, 0.0005, 0.07), 4500)


def shaker():
    return hp(env(noise(0.15), 0.02, 0.04), 4000)


def conga():
    return env(sweep(330, 250, 0.35, 0.03), 0.0008, 0.07) + 0.3 * env(hp(noise(0.35), 800), 0.0003, 0.006)


def bass_sub():                                 # a sine with a little second harmonic: a soft, round bass
    tt = t(1.0)
    x = np.sin(2 * np.pi * C4 * tt) + 0.25 * np.sin(2 * np.pi * 2 * C4 * tt) * np.exp(-tt / 0.1)
    return env(x, 0.004, 0.45)


def bass_saw():                                 # a saw closing its filter: a plucked synth bass
    tt = t(0.8)
    saw = 2 * ((C4 * tt) % 1.0) - 1
    out = np.zeros_like(saw)
    for i, fc in enumerate((4000, 1800, 900, 500)):    # (the filter closes in four steps)
        a, b = i * len(saw) // 4, (i + 1) * len(saw) // 4
        out[a:b] = lp(saw, fc)[a:b]
    return env(out, 0.002, 0.3)


def epiano():                                   # two sines at 1:1 and 14:1 for the bell of a tine, a slow decay
    tt = t(1.4)
    x = np.sin(2 * np.pi * C4 * tt + 1.2 * np.exp(-tt / 0.15) * np.sin(2 * np.pi * 14 * C4 * tt))
    return env(x, 0.003, 0.5)


def pluck():                                    # Karplus-Strong string
    n = int(SR * 0.9)
    period = SR / C4
    buf = list(rng.uniform(-1, 1, int(round(period))))
    out = np.empty(n)
    for i in range(n):
        v = buf[i % len(buf)]
        out[i] = v
        buf[i % len(buf)] = 0.4985 * (v + buf[(i + 1) % len(buf)])
    return out


def organ():
    tt = t(1.0)
    x = sum(g * np.sin(2 * np.pi * C4 * m * tt) for m, g in ((1, 1), (2, 0.6), (3, 0.35), (4, 0.2), (6, 0.1)))
    return env(x, 0.01, 0.6)


# name, file, rate (Hz), seconds kept (the rest is cut: the size is rate x seconds bytes), the sound
SOUNDS = [("KICK 1", "kick1", 11025, 0.25, kick1), ("KICK 2", "kick2", 11025, 0.15, kick2),
          ("SNARE 1", "snare1", 16000, 0.20, snare1), ("SNARE 2", "snare2", 16000, 0.15, snare2),
          ("CLAP", "clap", 16000, 0.20, clap), ("HAT C", "hat_c", 16000, 0.07, hat_c), ("HAT O", "hat_o", 16000, 0.20, hat_o),
          ("TOM LO", "tom_lo", 8000, 0.30, tom_lo), ("TOM HI", "tom_hi", 8000, 0.22, tom_hi), ("RIM", "rim", 16000, 0.04, rim),
          ("COWBELL", "cowbell", 11025, 0.20, cowbell), ("SHAKER", "shaker", 16000, 0.10, shaker),
          ("CONGA", "conga", 8000, 0.20, conga), ("BASS SUB", "bass_sub", 8000, 0.50, bass_sub),
          ("BASS SAW", "bass_saw", 8000, 0.40, bass_saw), ("EPIANO", "epiano", 11025, 0.60, epiano),
          ("PLUCK", "pluck", 11025, 0.50, pluck)]


def save(path, x):
    x = x / max(1e-9, np.max(np.abs(x))) * 0.9
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes((np.round(x * 32767)).astype("<i2").tobytes())


def main():
    OUT.mkdir(exist_ok=True)
    lines = ["# KAWA's factory presets: the sounds that are in the firmware, after your MY 1 .. MY 16.",
             "# tools/gen_presets.py turns this folder into firmware/gen/kawa_presets.h, and refuses to if a limit is passed.",
             "#",
             "# budget: the most bytes of sound all the presets may take together (8-bit mu-law, 1 byte a sample).",
             "#         The firmware image has room for about 60000 while the six breaks are in; 198000 more without them.",
             "# max:    the most presets (the firmware's source list is 6 breaks + 16 MY + this, at most 127).",
             "budget 49152",
             "max 32",
             "#",
             "# file           name (11 characters at most)   rate: Hz from 2000 to 48000, or original",
             "#                (the name goes on the screen; the order here is the order of the source list)"]
    for name, stem, rate, sec, fn in SOUNDS:
        save(OUT / (stem + ".wav"), fn()[: int(SR * sec)])
        lines.append(f"{stem + '.wav':<14} {name:<11} {rate}")
    (OUT / "presets.txt").write_text("\n".join(lines) + "\n")
    (OUT / "README.txt").write_text(
        "KAWA's factory presets (CC0 / public domain: made by tools/synth_presets.py, no recording in them).\n"
        "Replace or add WAV files and edit presets.txt, then: python3 tools/gen_presets.py\n"
        "Melodic sounds are on C4 (middle C): KAWA plays a sample as recorded on that note.\n")
    print(f"{len(SOUNDS)} sounds in {OUT}")


if __name__ == "__main__":
    main()
