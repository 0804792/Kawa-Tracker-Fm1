#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Take sounds out of song backups (install/kawa_songs.py backup) and make them factory presets: a back-end tool for the firmware's author.

  python3 tools/presets_from_songs.py song.kawasong                        list the tracks: engine, the preset each started from, changed or not
  python3 tools/presets_from_songs.py song.kawasong --track 3              print track 3's sound as a PRESETS row (and PD_XP row for a PD sound)
  python3 tools/presets_from_songs.py song.kawasong --track 3 --replace    ... into the factory sound it came from (the song remembers which), in firmware/src/kawa_data.c
  python3 tools/presets_from_songs.py song.kawasong --track 3 --add "MY NAME"   ... as a new factory sound at the end of the table
  add --dry to show what would change without writing; --all with --replace takes every changed track of the song.

A preset holds SOUND 1-2 (eight knobs) and the envelope (ADSR) of the PULSE, WAVE, NOISE, KIT, DIGIDRUM and PD engines, and PD's own parameters
(line 2, its five envelopes: PD_XP). The mix, the effect, the LFO, POLY, GATE and the pan stay the track's, as when a factory sound is loaded.
FM sounds (their patches are in tools/gen_fm_patches.py) and samples (tools/gen_presets.py, presets/presets.txt) are not made here.
New sounds go on the end of the table because songs keep the preset's number; a PD sound can only be added while the PD rows are last.
Run the tests afterwards (tests/run_presets_test.sh, run_features_test.sh)."""
import argparse
import re
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "firmware" / "src" / "kawa_data.c"
GEN = ROOT / "firmware" / "gen" / "kawa_presets.h"

# the project's layout (tests/songs_test.py checks these against the compiler's)
NTRK, NPARAM, NPDX = 6, 28, 28
SND_AT, SND_SIZE = 160, 2 + NPARAM + 2          # sound_t: engine, preset, p[28], sat, pad
ENGINES = ["PULSE", "WAVE", "NOISE", "FM", "KIT", "SAMPLE", "DIGI", "PD"]
P_ATT, P_MENVP = 8, 26
OK_ENGINES = {"PULSE", "WAVE", "NOISE", "KIT", "DIGI", "PD"}

ROW = re.compile(r'^(\s*)\{\{"([^"]*)", "([^"]*)", "([^"]*)"\}, E_(\w+), \{([-\d, ]+)\}, \{([-\d, ]+)\}\},\s*$')


def load_song(path):
    d = Path(path).read_bytes()
    if struct.unpack("<I", d[:4])[0] != 0x4157414B:
        raise SystemExit(f"{path}: not a KAWA song")
    if zlib.crc32(d[:-4]) & 0xFFFFFFFF != struct.unpack("<I", d[-4:])[0]:
        raise SystemExit(f"{path}: the song's CRC is wrong")
    ver = struct.unpack("<I", d[4:8])[0]
    if ver < 12:
        raise SystemExit(f"{path}: format {ver}: load it on the FM-1 (step 34 or later) and save it again first")
    if ver > 12:
        raise SystemExit(f"{path}: format {ver} is newer than this tool")
    trk = []
    for t in range(NTRK):
        s = d[SND_AT + t * SND_SIZE:SND_AT + (t + 1) * SND_SIZE]
        pdx = d[len(d) - 4 - NTRK * NPDX + t * NPDX:len(d) - 4 - NTRK * NPDX + (t + 1) * NPDX]
        sg = lambda b: b - 256 if b > 127 else b
        trk.append({"engine": ENGINES[s[0]] if s[0] < len(ENGINES) else "?", "preset": s[1], "p": [sg(b) for b in s[2:2 + NPARAM]],
                    "pdx": [sg(b) for b in pdx]})
    return d[8:24].split(b"\0")[0].decode("ascii", "replace"), trk


def table(text):
    """the PRESETS rows of kawa_data.c in order (the generated sample rows, PRE_SOUND_ROWS, counted from kawa_presets.h): [(line index or None, match)]"""
    lines = text.split("\n")
    a = next(i for i, l in enumerate(lines) if l.startswith("static const preset_t PRESETS[] = {"))
    rows = []
    for i in range(a + 1, len(lines)):
        if lines[i].startswith("};"):
            return lines, rows, i
        if "PRE_SOUND_ROWS" in lines[i]:
            n = sum(1 for g in GEN.read_text().split("\n") if re.match(r"\s*\{\{\"[^\"]*\", \"[^\"]*\", \"[^\"]*\"\}, E_", g))
            rows += [(None, None)] * n
            continue
        m = ROW.match(lines[i])
        if m:
            rows.append((i, m))
    raise SystemExit("PRESETS not closed")


def xp_rows(text):
    """PD_XP's rows as lists of 29 numbers (the 28 of the song's pdx, then ENV>PIT)"""
    a = text.index("static const int8_t PD_XP[NPDP][NPDX + 1u] = {")
    out = []
    for l in text[a:text.index("};", a)].split("\n"):
        m = re.match(r"\s*XR\((.*)\),", l)
        if m:
            out.append([int(x) for x in re.findall(r"-?\d+", re.sub(r"/\*.*", "", m.group(1)).replace("E4", ""))])
    return out


def row_text(indent, names, eng, s, env):
    q = ", ".join(f'"{n}"' for n in names)
    return f"{indent}{{{{{q}}}, E_{eng}, {{{', '.join(map(str, s))}}}, {{{', '.join(map(str, env))}}}}},"


def xr_text(x, ep):
    g = lambda b: f"E4({b[0]}, {b[1]}, {b[2]}, {b[3]})"
    f = x[:4] + [g(x[4 + 4 * k:8 + 4 * k]) for k in range(5)] + x[24:28] + [ep]
    return "XR(" + ", ".join(map(str, f)) + ")"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("song")
    ap.add_argument("--track", type=int, action="append", help="1 to 6 (as the screen numbers them)")
    ap.add_argument("--all", action="store_true", help="every changed track")
    ap.add_argument("--replace", action="store_true")
    ap.add_argument("--add", metavar="NAME")
    ap.add_argument("--dry", action="store_true")
    a = ap.parse_args()
    name, trk = load_song(a.song)
    text = DATA.read_text()
    lines, rows, end = table(text)
    pd_rows = [i for i, (li, m) in enumerate(rows) if m and m.group(5) == "PD"]

    def factory(k):
        return rows[k][1] if k < len(rows) and rows[k][1] else None

    def values(t):
        s, p = t["p"][:8], t["p"][P_ATT:P_ATT + 4]
        return s, p

    def changed(t):
        m = factory(t["preset"])
        if not m or m.group(5) != t["engine"]:
            return None
        s, e = values(t)
        same = [int(x) for x in m.group(6).split(",")] == s and [int(x) for x in m.group(7).split(",")] == e
        if same and t["engine"] == "PD":        # (PD's own parameters: PD_XP's row)
            xp = xp_rows(text)
            k = t["preset"] - pd_rows[0]
            if 0 <= k < len(xp):
                same = xp[k] == t["pdx"] + [t["p"][P_MENVP]]
        return not same

    if not a.track and not a.all:
        print(f"{name}:")
        for i, t in enumerate(trk):
            m = factory(t["preset"])
            from_ = m.group(3) if m else "a sample or another"
            st = "" if t["engine"] in OK_ENGINES else "  (not a preset's kind)"
            ch = changed(t)
            print(f"  track {i + 1}: {t['engine']:6} from preset {t['preset']:3} {from_}" + ("  *changed*" if ch else "") + st)
        return
    picks = [i - 1 for i in a.track] if a.track else [i for i, t in enumerate(trk) if changed(t)]
    out_lines = list(lines)
    new_rows, new_xr = [], []
    pd_xp = {}
    for i in picks:
        t = trk[i]
        if t["engine"] not in OK_ENGINES:
            print(f"track {i + 1}: {t['engine']}: not made here (see --help)")
            continue
        s, e = values(t)
        pdx = t["pdx"]
        ep = t["p"][P_MENVP]
        if a.replace:
            m = factory(t["preset"])
            if not m or m.group(5) != t["engine"]:
                print(f"track {i + 1}: it did not start from a factory {t['engine']} sound: use --add")
                continue
            new = row_text(m.group(1), [m.group(2), m.group(3), m.group(4)], t["engine"], s, e)
            out_lines[rows[t["preset"]][0]] = new
            print(f"track {i + 1}: replaces preset {t['preset']} {m.group(3)}:\n{new}")
            if t["engine"] == "PD":
                pd_xp[t["preset"] - pd_rows[0]] = (pdx, ep)
        else:
            nm = (a.add or name).upper()[:14]
            new = row_text("    ", [nm, nm, nm], t["engine"], s, e)
            print(f"track {i + 1}:\n{new}")
            if t["engine"] == "PD":
                print(f"    {xr_text(pdx, ep)},   /* {nm} */")
            new_rows.append((t["engine"], new, pdx, ep))
            if a.add and not a.dry:
                pass
    if a.dry or not (a.replace or a.add):
        return
    if pd_xp:
        txt = "\n".join(out_lines)
        a0 = txt.index("static const int8_t PD_XP[NPDP][NPDX + 1u] = {")
        b0 = txt.index("};", a0)
        xl = txt[a0:b0].split("\n")
        for k, (pdx, ep) in pd_xp.items():
            old = xl[1 + k]
            tail = re.search(r"(,\s*/\*.*\*/\s*)$", old)
            xl[1 + k] = "    " + xr_text(pdx, ep) + (tail.group(1) if tail else ",")
        out_lines = (txt[:a0] + "\n".join(xl) + txt[b0:]).split("\n")
        lines2, rows2, end = table("\n".join(out_lines))
        end = end
    if new_rows:
        txt = "\n".join(out_lines)
        _, rows2, end = table(txt)
        out_lines = txt.split("\n")
        ins = []
        for eng, new, pdx, ep in new_rows:
            if eng == "PD":
                last = rows2[-1][1]
                if not last or last.group(5) != "PD":
                    raise SystemExit("a PD sound can only be added while the PD rows are the last of the table")
                ins.append(("PD", new, pdx, ep))
            else:
                ins.append((eng, new, None, None))
        for eng, new, pdx, ep in ins:
            _, rows2, end = table("\n".join(out_lines))
            out_lines.insert(end, new)
            if eng == "PD":
                txt = "\n".join(out_lines)
                a0 = txt.index("static const int8_t PD_XP[NPDP][NPDX + 1u] = {")
                b0 = txt.index("};", a0)
                txt = txt[:b0] + "    " + xr_text(pdx, ep) + ",\n" + txt[b0:]
                m = re.search(r"#define NPDP (\d+)u", txt)
                txt = txt.replace(m.group(0), f"#define NPDP {int(m.group(1)) + 1}u")
                out_lines = txt.split("\n")
    DATA.write_text("\n".join(out_lines))
    print(f"{DATA} written: run the tests")


if __name__ == "__main__":
    main()
