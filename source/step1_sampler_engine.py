#!/usr/bin/env python3
"""KAWA fork, step 1: add a second sample engine, E_SAMPLER (notes only, a clone of E_SAMPLE for now).

Run it from KAWA's source/ folder:   python3 step1_sampler_engine.py
Every replacement has to match exactly once; if any does not, nothing is written.
Undo with:   git checkout -- firmware/src
"""
import sys
from pathlib import Path

SRC = Path("firmware/src")
if not (SRC / "kawa_data.c").is_file():
    sys.exit("Run this from KAWA's source/ folder (firmware/src/kawa_data.c not found).")

# --- the new row of the parameter table: SOURCE, TUNE, DRIVE, CRUSH, TONE; MODE, FIT and LENGTH hidden
PDESC_NEW_ROW = '''    {{PDN("SOURCE", "SOURCE", "FUENTE"), 0, (int8_t)(BRK_N + NUSR - 1u), K_SRC, 0}, PD_NONE,
     {PDN("ACCORD", "TUNE", "AFINA"), -12, 12, K_SIGN, 0}, PD_NONE, PD_NONE,
     {PDN("SATURE", "DRIVE", "SATURA"), 0, 15, K_NUM, 0},
     {PDN("ECRASE", "CRUSH", "TRITURA"), 0, 7, K_NUM, 0}, {PDN("TON", "TONE", "TONO"), 0, 15, K_NUM, 0},
     PD_ENV, PD_MIX, PD_FX, PD_LFO, PD_MOD},
'''

# --- four factory sounds for the new engine, added at the END of the list (saved projects keep their indexes)
PRESET_ANCHOR = ('{{"MON SAMPLE 4", "MY SAMPLE 4", "MI SAMPLE 4"}, E_SAMPLE, '
                 '{(int8_t)(BRK_N + 3u), 1, 0, 0, 11, 0, 0, 15}, {0, 15, 15, 3}},')
PRESET_NEW = PRESET_ANCHOR + "\n" + "\n".join(
    '    {{"ECHANT %d", "SAMPLER %d", "SAMPLER %d"}, E_SAMPLER, '
    '{(int8_t)(BRK_N + %du), 1, 0, 0, 11, 0, 0, 15}, {0, 15, 15, 3}},' % (k + 1, k + 1, k + 1, k)
    for k in range(4))

EDITS = {
    "kawa_data.c": [
        ("enum { E_PULSE, E_WAVE, E_NOISE, E_FM, E_KIT, E_SAMPLE, E_N };",
         "enum { E_PULSE, E_WAVE, E_NOISE, E_FM, E_KIT, E_SAMPLE, E_SAMPLER, E_N };\n"
         "#define IS_SMP(e) ((e) == E_SAMPLE || (e) == E_SAMPLER)   /* both sample engines (E_SAMPLER: notes only) */"),
        ("{ICO_PULSE, ICO_WAVE, ICO_NOISE, ICO_FM, ICO_KIT, ICO_SAMPLE};",
         "{ICO_PULSE, ICO_WAVE, ICO_NOISE, ICO_FM, ICO_KIT, ICO_SAMPLE, ICO_SAMPLE};"),
        ("PD_MOD},\n};\n/* the pages of the SOUND page",
         "PD_MOD},\n" + PDESC_NEW_ROW + "};\n/* the pages of the SOUND page"),
        (PRESET_ANCHOR, PRESET_NEW),
    ],
    "kawa_edit.c": [
        ("case E_KIT: case E_SAMPLE: return note_mode(t) == NM_NOTE ? 60u : 1u;",
         "case E_KIT: case E_SAMPLE: case E_SAMPLER: return note_mode(t) == NM_NOTE ? 60u : 1u;"),
        ("if (prj.snd[t].engine != E_SAMPLE || !e->norm ||",
         "if (!IS_SMP(prj.snd[t].engine) || !e->norm ||"),
    ],
    "kawa_snd.c": [
        ("if (e == E_SAMPLE && nm == NM_NOTE)", "if (IS_SMP(e) && nm == NM_NOTE)"),
        ("if (e == E_SAMPLE) {", "if (IS_SMP(e)) {"),
        ("if (e == E_SAMPLE) smp[t][smp_next[t] ^ 1u].crush = v->crush;",
         "if (IS_SMP(e)) smp[t][smp_next[t] ^ 1u].crush = v->crush;"),
        ("e == E_SAMPLE ? p[P_STON]", "IS_SMP(e) ? p[P_STON]"),
        ("if (p[P_SMODE] == 0) {", "if (note_mode(t) == NM_SLICE) {"),
    ],
    "kawa_ui.c": [
        ("ENG(t) == E_SAMPLE ? 7u", "IS_SMP(ENG(t)) ? 7u"),
        ("if (ENG(t) == E_SAMPLE) return SP_LIST_SMP[i % 7u];", "if (IS_SMP(ENG(t))) return SP_LIST_SMP[i % 7u];"),
        ("slices = p[P_SMODE] == 0;", "slices = note_mode(t) == NM_SLICE;"),
        ("if (sp == SP_SMP && prj.snd[t].p[P_SMODE] && se_cur > 1u)",
         "if (sp == SP_SMP && note_mode(t) != NM_SLICE && se_cur > 1u)"),
        ("prj.snd[t].p[P_SMODE] ? 60u", "note_mode(t) != NM_SLICE ? 60u"),
        ("prj.snd[t].p[P_SMODE] ? 1 : 16", "note_mode(t) != NM_SLICE ? 1 : 16"),
        ('{{"CAR", "OND", "BRU", "FM", "KIT", "SMP"},', '{{"CAR", "OND", "BRU", "FM", "KIT", "SMP", "ECH"},'),
        ('{"PUL", "WAV", "NOI", "FM", "KIT", "SMP"},', '{"PUL", "WAV", "NOI", "FM", "KIT", "SMP", "SPL"},'),
        ('{"PUL", "OND", "RUI", "FM", "KIT", "SMP"}};', '{"PUL", "OND", "RUI", "FM", "KIT", "SMP", "SPL"}};'),
        # seven engines need a tighter picker row (six at 39 px already reach x = 236 of 240); a first guess, check the screenshot
        ("int32_t x = 4 + (int32_t)i * 39;", "int32_t x = 4 + (int32_t)i * 34;"),
        ("g_rrect(x, 41, 37, 14, on ? col : C_BG2);", "g_rrect(x, 41, 32, 14, on ? col : C_BG2);"),
        ("g_icon(x + 3, 44, ENGINE_ICON[i], on ? C_INK : off ? C_RULE : col, 1);",
         "g_icon(x + 2, 44, ENGINE_ICON[i], on ? C_INK : off ? C_RULE : col, 1);"),
        ("g_text(x + 13, 41, E3[lang][i], on ? C_INK : off ? C_RULE : C_TXT, T_CROP | (on ? T_BOLD : 0));",
         "g_text(x + 11, 41, E3[lang][i], on ? C_INK : off ? C_RULE : C_TXT, T_CROP | (on ? T_BOLD : 0));"),
    ],
}

# First check every edit against the untouched files, then write them all.
new_text = {}
problems = []
for name, edits in EDITS.items():
    text = (SRC / name).read_text()
    for old, new in edits:
        n = text.count(old)
        if n != 1:
            problems.append(f"{name}: expected 1 match, found {n}: {old[:80]!r}")
        else:
            text = text.replace(old, new)
    new_text[name] = text
if problems:
    print("Nothing was written. These edits did not match:")
    print("\n".join("  " + p for p in problems))
    sys.exit(1)
for name, text in new_text.items():
    (SRC / name).write_text(text)
    print(f"edited {SRC / name}: {len(EDITS[name])} changes")

# Things to look at by hand.
print("\nFor review: what still mentions these, and how the preset count is defined")
for needle in ("P_SMODE", "E_SAMPLE", "[E_N]", "define NPRESET"):
    for f in sorted(SRC.glob("*.[ch]")):
        for i, line in enumerate(f.read_text().splitlines(), 1):
            if needle in line:
                print(f"  {f.name}:{i}: {line.strip()[:110]}")
print("\nNext: git diff --stat, then sh tests/run_host.sh and the other tests.")
