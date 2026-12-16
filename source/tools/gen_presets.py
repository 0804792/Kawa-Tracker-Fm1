#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Generate KAWA's factory presets: firmware/gen/kawa_presets.h, from presets/presets.txt and the WAV files beside it.

  python3 tools/gen_presets.py            (needs numpy; the header is committed, so the build does not)
  python3 tools/gen_presets.py --wav DIR  (also writes each preset as it will sound, to listen)
  python3 tools/synth_presets.py          (makes the starter folder)

presets/presets.txt:
  budget N        the most bytes of sound the presets may take together (1 byte a sample, 8-bit mu-law)
  max N           the most presets
  file.wav  NAME  rate        one line a preset, in the order of the source list; rate = Hz (2000 to 48000) or original

Each file is converted as the web importer and kawa_samples.py convert (mono, resampled, the silence before it cut, normalised,
a short fade out, 8-bit mu-law), so a preset sounds as the same file sent to a MY entry. Over a limit, nothing is written."""
import argparse
import sys
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT.parent / "install"))
import numpy as np                              # noqa: E402
import kawa_samples as ks                       # noqa: E402  (the importer's own conversion)

OUT = ROOT / "firmware" / "gen" / "kawa_presets.h"
PRESETS = ROOT / "presets"
SRC_LIMIT = 127                                 # a source is an int8: 16 MY entries + presets
FIRST = 16


def mulaw_table():                              # as the importer and the firmware decode (tools/gen_breaks.py had it)
    mu = 255.0
    c = np.arange(256) / 127.5 - 1
    x = np.sign(c) * (np.power(1 + mu, np.abs(c)) - 1) / mu
    return np.clip(np.round(x * 32767), -32767, 32767).astype(int)


def prepare(path, rate, loop=False):
    """as ks.prepare (mono, resampled, the silence before it cut, normalised, a short fade, 8-bit mu-law), but the low-pass before
    going down is a proper one (windowed sinc), and a loop sound keeps its start and its end as they are"""
    a, sr = ks.load(path)
    if rate == 0:
        rate = min(ks.RATE_MAX, max(ks.RATE_MIN, int(round(sr))))
    if sr != rate:
        if sr > rate:
            half = int(8 * sr / rate)
            n = np.arange(-half, half + 1)
            h = np.sinc(0.9 * rate / sr * n) * np.kaiser(2 * half + 1, 8.0)
            a = np.convolve(a, h / h.sum(), mode="same")
        t = np.arange(0, int(len(a) * rate / sr)) * sr / rate
        a = np.interp(t, np.arange(len(a)), a)
    if not loop:
        nz = np.nonzero(np.abs(a) > 0.003)[0]
        if len(nz):
            a = a[nz[0]:]
    a = a[:ks.CAP]
    if len(a) < 64:
        raise SystemExit(f"{path}: too short")
    peak = np.max(np.abs(a))
    if peak > 0:
        a = a * (0.95 / peak)
    n = len(a)
    if not loop:
        fade = min(64, n // 4)
        a[n - fade:] *= np.linspace(1, 0, fade)
    return ks.mulaw(a).tobytes(), rate


def read_manifest(path):
    budget, mx, items = 131072, 64, []
    for n, line in enumerate(path.read_text().splitlines(), 1):
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        w = line.split()
        if w[0] == "budget" and len(w) == 2:
            budget = int(w[1])
        elif w[0] == "max" and len(w) == 2:
            mx = int(w[1])
        elif len(w) >= 3 and w[0].lower().endswith(".wav"):
            loop = w[-1].lower() == "loop"              # "loop" after the rate: a sound made to loop (no silence cut, no fade at the end)
            if loop:
                w = w[:-1]
            name = " ".join(w[1:-1]).upper()
            if len(name) > 11 or not name.isascii() or '"' in name or "\\" in name:
                raise SystemExit(f"{path.name}:{n}: the name {name!r} must be 11 ASCII characters at most")
            rate = 0 if w[-1] == "original" else int(w[-1])
            if rate and not ks.RATE_MIN <= rate <= ks.RATE_MAX:
                raise SystemExit(f"{path.name}:{n}: the rate must be from {ks.RATE_MIN} to {ks.RATE_MAX} Hz, or original")
            items.append((w[0], name, rate, loop))
        else:
            raise SystemExit(f"{path.name}:{n}: cannot read this line: {line}")
    return budget, mx, items


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--wav", type=Path)
    ap.add_argument("--dir", type=Path, default=PRESETS)
    ap.add_argument("--out", type=Path, default=OUT)
    a = ap.parse_args()
    budget, mx, items = read_manifest(a.dir / "presets.txt")
    if len(items) > mx:
        raise SystemExit(f"{len(items)} presets, and the limit (max) is {mx}")
    if FIRST + len(items) > SRC_LIMIT:
        raise SystemExit(f"{len(items)} presets: the source list holds {SRC_LIMIT - FIRST} at most")
    names = set()
    sounds = []
    for f, name, rate, loop in items:
        if name in names:
            raise SystemExit(f"two presets are called {name}")
        names.add(name)
        data, r = prepare(a.dir / f, rate, loop)
        sounds.append((name, r, data))
    total = sum(len(d) for _, _, d in sounds)
    print(f"{'name':<12}{'rate':>7}{'bytes':>8}{'seconds':>9}")
    for name, r, d in sounds:
        print(f"{name:<12}{r:>7}{len(d):>8}{len(d) / r:>9.2f}")
    print(f"{len(sounds)} presets (max {mx}), {total} bytes of {budget} ({100 * total / budget:.0f} %)")
    if total > budget:
        raise SystemExit(f"over the budget by {total - budget} bytes: shorten, lower the rate of, or drop a sound (or raise budget)")
    if a.wav:
        a.wav.mkdir(parents=True, exist_ok=True)
        tab = ks.mulaw_decode_table() if hasattr(ks, "mulaw_decode_table") else None
        import numpy as np
        c = np.arange(256) / 127.5 - 1
        tab = np.sign(c) * (np.power(256.0, np.abs(c)) - 1) / 255.0
        for name, r, d in sounds:
            with wave.open(str(a.wav / (name.replace(" ", "_") + ".wav")), "wb") as w:
                w.setnchannels(1); w.setsampwidth(2); w.setframerate(r)
                w.writeframes(np.round(tab[np.frombuffer(d, np.uint8)] * 32767).astype("<i2").tobytes())
    n = len(sounds)
    off = [0]
    for _, _, d in sounds:
        off.append(off[-1] + len(d))
    L = ["/* generated by tools/gen_presets.py from presets/presets.txt: KAWA's factory presets, GPL-3.0-only for the code; the starter",
         "   sounds (tools/synth_presets.py) are CC0 */", "#pragma once", "#include <stdint.h>",
         f"#define PRE_N {n}u", f"#define PRE_BYTES {max(1, total)}u", f"#define PRE_BUDGET {budget}u"]
    L.append("static const int16_t BRK_ULAW[256] = {" + ", ".join(map(str, mulaw_table())) + "};   /* what the firmware plays: mu-law to 16 bits */")
    L.append("#define PRE_SOUND_ROWS \\")                                    # one SAMPLER sound a preset, for PRESETS in kawa_data.c
    for i, (name, _, _) in enumerate(sounds):
        L.append('    {{"%s", "%s", "%s"}, E_SAMPLE, {(int8_t)(NUSR + %du), 1, 0, 0, 11, 0, 0, 15}, {0, 15, 15, 3}}, \\' % (name, name, name, i))
    L.append("")
    L.append("static const char *const PRE_NAME[%d] = {%s};" % (max(1, n), ", ".join('"%s"' % s[0] for s in sounds) if n else '""'))
    L.append("static const uint16_t PRE_RATE[%d] = {%s};" % (max(1, n), ", ".join(str(s[1]) for s in sounds) if n else "0"))
    L.append("static const uint32_t PRE_OFF[%d] = {%s};" % (n + 1, ", ".join(map(str, off))))
    body = b"".join(d for _, _, d in sounds) or b"\0"
    rows = [", ".join(map(str, body[i:i + 32])) for i in range(0, len(body), 32)]
    L.append("static const uint8_t PRE_DATA[PRE_BYTES] = {\n" + ",\n".join(rows) + "};")
    a.out.write_text("\n".join(L) + "\n")
    print("wrote", a.out)


if __name__ == "__main__":
    main()
