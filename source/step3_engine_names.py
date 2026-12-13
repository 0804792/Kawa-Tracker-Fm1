#!/usr/bin/env python3
"""KAWA fork, step 3: the engine names. ENGINE_NAMES had a name for six engines and room for seven (the notes engine
from step 1 had none: an empty name in the track header). The slice engine is now called SLICE.

Run it from KAWA's source/ folder:   python3 step3_engine_names.py
Every replacement has to match exactly once; if any does not, nothing is written.
Undo with:   git checkout -- firmware/src
"""
import sys
from pathlib import Path

SRC = Path("firmware/src")
if not (SRC / "kawa_data.c").is_file():
    sys.exit("Run this from KAWA's source/ folder (firmware/src/kawa_data.c not found).")

EDITS = {
    "kawa_data.c": [
        ('{"CARRE", "ONDE", "BRUIT", "FM", "KIT", "SAMPLE"},', '{"CARRE", "ONDE", "BRUIT", "FM", "KIT", "COUPE", "SAMPLE"},'),
        ('{"PULSE", "WAVE", "NOISE", "FM", "KIT", "SAMPLE"},', '{"PULSE", "WAVE", "NOISE", "FM", "KIT", "SLICE", "SAMPLE"},'),
        ('{"PULSO", "ONDA", "RUIDO", "FM", "KIT", "SAMPLE"}};', '{"PULSO", "ONDA", "RUIDO", "FM", "KIT", "CORTE", "SAMPLE"}};'),
    ],
}

new_text = {}
bad = 0
for name, edits in EDITS.items():
    text = (SRC / name).read_text()
    for old, new in edits:
        n = text.count(old)
        if n != 1:
            bad += 1
            print("FAILED (%d matches) in %s: %s" % (n, name, old))
        else:
            text = text.replace(old, new)
    new_text[name] = text
if bad:
    sys.exit("%d replacement(s) did not match exactly once. Nothing was written." % bad)
for name, text in new_text.items():
    (SRC / name).write_text(text)
    print("edited", name)
print("Step 3 done. Now:  bash build.sh   (and the tests)")
