#!/usr/bin/env python3
"""KAWA fork, step 2: the slice engine (E_SAMPLE, label SLI) gets a CHOP page and an adjustable slice count.

What it does (see the project log, "Knob assignments"):
  - slice count 1..16 in the spare byte of the sample edit (sedit_t.pad, 0 = 16, so old projects are unchanged)
  - a new page SP_CHOP (K1 MOVE, K2 FINE, K3 SLICES, K4 LENGTH) after SOUND 2; SAMPLE EDIT is not on the slice engine any more
  - SLI SOUND: SOURCE, TUNE, REVERSE, FIT.   SLI SOUND 2: NORM, DRIVE, CRUSH, TONE
  - ARP evens the slices while CHOP is open
  - engine labels: slice engine SLI, notes engine SMP (the SPL of step 1); picker spacing 34 -> 33

Run it from KAWA's source/ folder:   python3 step2_chop_page.py
Every replacement has to match exactly once; if any does not, nothing is written.
Undo with:   git checkout -- firmware/src
"""
import sys
from pathlib import Path

SRC = Path("firmware/src")
if not (SRC / "kawa_data.c").is_file():
    sys.exit("Run this from KAWA's source/ folder (firmware/src/kawa_data.c not found).")

# ---------------------------------------------------------------- new C code (kawa_ui.c, before draw_sound)
UI_NEW_FUNCS = r'''/* CHOP (the slice engine): where the chop starts (MOVE, FINE), how many slices, how long a hit lasts */
static void chop_cards(uint32_t t)
{
    const sedit_t *se = &prj.sed[t];
    const int8_t *p = prj.snd[t].p;
    const pdesc_t *ld = &PDESC[ENG(t)][P_LEN];
    char n[12], pos[12], cnt[12], len[24];
    const char *nm[4], *val[4];
    int32_t num[4], den[4];
    uint32_t i, v = se_cur == 0u ? se->start : se_cur == 1u ? se->end : se->sl[se_cur - 1u];
    sed_mark_text(t, n, pos);
    cnt[0] = 0;
    fmt_u(cnt, sed_n(se), 0);
    len[0] = 0;
    param_text(ld, p[P_LEN], len, 0);
    len[8] = 0;
    nm[0] = TR("DEPLACE", "MOVE", "MOVER");
    nm[1] = TR("PRECIS", "FINE", "FINO");
    nm[2] = TR("COUPES", "SLICES", "CORTES");
    nm[3] = TR("DUREE", "LENGTH", "LARGO");
    val[0] = n;
    val[1] = pos;
    val[2] = cnt;
    val[3] = len;
    num[0] = num[1] = (int32_t)(v >> 8);
    den[0] = den[1] = 255;
    num[2] = (int32_t)sed_n(se) - 1;
    den[2] = 15;
    num[3] = p[P_LEN] - ld->lo;
    den[3] = ld->hi - ld->lo;
    for (i = 0; i < 4u; i++) {
        if (g_vis(144, 80)) {
            g_rect((int32_t)i * 60, 144, 60, 80, C_BG);
            card(i, 1 + (int32_t)i * 60, 146, 76, nm[i], val[i], num[i], den[i]);
        }
        hint(i, nm[i], "", val[i]);
    }
}
/* the slice engine's SOUND and SOUND 2: most knobs are the usual parameters, two are the sample edit's
 * SOUND: SOURCE, TUNE, REVERSE, FIT (MODE is not shown).   SOUND 2: NORM, DRIVE, CRUSH, TONE (LENGTH is on CHOP) */
static void sli_cards(uint32_t t, uint32_t sp)
{
    const sedit_t *se = &prj.sed[t];
    const int8_t *p = prj.snd[t].p;
    uint32_t i, e = ENG(t), first = SP_FIRST[sp];
    char s[24];
    for (i = 0; i < 4u; i++) {
        const char *nm = "";
        int32_t num = 0, den = 1, x = 1 + (int32_t)i * 60;
        s[0] = 0;
        if (sp == SP_SON2 && i == 0u) {
            nm = "NORM";
            if (se->norm) {
                char *q = fmt_u(str_cat(s, "X"), se->gain / 256u, 0);
                *q++ = '.';
                fmt_u(q, (se->gain % 256u) * 10u / 256u, 0);
            } else
                str_cat(s, TR("NON", "OFF", "NO"));
            num = se->norm;
        } else if (sp == SP_SON1 && i == 2u) {
            nm = TR("ENVERS", "REVERSE", "REVES");
            if (se->rev) str_cat(s, TR("OUI", "ON", "SI"));
            else str_cat(s, TR("NON", "OFF", "NO"));
            num = se->rev;
        } else {
            uint32_t k = first + (sp == SP_SON1 && i == 1u ? 2u : sp == SP_SON1 && i == 3u ? 3u : i);
            const pdesc_t *d = &PDESC[e][k];
            if (d->name[0]) {
                nm = param_name(t, k);
                param_text(d, p[k], s, k == P_DEC || k == P_REL);
                s[8] = 0;
                num = p[k] - d->lo;
                den = d->hi - d->lo;
            }
        }
        if (g_vis(144, 80)) {
            g_rect(x - 1, 144, 60, 80, C_BG);
            card(i, x, 146, 76, nm, s, num, den);
        }
        if (nm[0]) hint(i, nm, "", s);
        else hint_none(i);
    }
}
'''

HELP_CHOP = r'''
static const help_t HELP_CHOP[LANG_N] = {
    {{"PAGE SUIVANTE", "PISTE", "DEBUT FIN TRANCHE"}, {"K1: DEPLACE  K2: PRECIS", "K3 COUPES  K4 DUREE", "ARP: TRANCHES EGALES"}},
    {{"NEXT PAGE", "TRACK", "START END SLICE"}, {"K1: MOVE  K2: FINE", "K3 SLICES  K4 LENGTH", "ARP: EVEN SLICES"}},
    {{"PAG. SIGUIENTE", "PISTA", "INICIO FIN CORTE"}, {"K1: MOVER  K2: FINO", "K3 CORTES  K4 LARGO", "ARP: CORTES IGUALES"}}};'''

KEY_NEW = r'''if (sp == SP_SMP) { undo_push_snd(t, 1); smp_edit_turn(t, i, d); break; }
        if (sp == SP_CHOP) {                    /* CHOP: K1 K2 move the marker, K3 the number of slices, K4 LENGTH */
            sedit_t *cs = &prj.sed[t];
            if (i < 2u) {
                undo_push_snd(t, 1);
                smp_edit_turn(t, i, d);
            } else if (i == 2u) {
                int32_t n = clampi((int32_t)sed_n(cs) + d, 1, 16);
                undo_push_snd(t, 1);
                cs->pad = (uint8_t)(n == 16 ? 0 : n);
                smp_even(cs);                   /* (a new count: the slices even again) */
                if (se_cur > (uint32_t)n) se_cur = (uint8_t)n;
                sed_fix(cs);
                sed_normalise(t);
                touched();
            } else
                param_turn(t, P_LEN, d);
            break;
        }
        if (ENG(t) == E_SAMPLE && (sp == SP_SON1 || sp == SP_SON2)) {   /* the slice engine: NORM and REVERSE are the sample edit's */
            sedit_t *cs = &prj.sed[t];
            if (sp == SP_SON2 && i == 0u) {
                undo_push_snd(t, 1);
                cs->norm = (uint8_t)(d > 0);
                sed_normalise(t);
                touched();
            } else if (sp == SP_SON1 && i == 2u) {
                undo_push_snd(t, 1);
                cs->rev = (uint8_t)(d > 0);
                sed_normalise(t);
                touched();
            } else
                param_turn(t, SP_FIRST[sp] + (sp == SP_SON1 && i == 1u ? 2u : sp == SP_SON1 && i == 3u ? 3u : i), d);
            break;
        }'''

CARDS_OLD = "        smp_cards(t);\n        return;\n    }\n"
CARDS_NEW = CARDS_OLD + r'''    if (sp == SP_CHOP) {
        chop_cards(t);
        return;
    }
    if (e == E_SAMPLE && (sp == SP_SON1 || sp == SP_SON2)) {
        sli_cards(t, sp);
        return;
    }
'''

EDITS = {
    "kawa_core.c": [
        ("} sedit_t;",
         "} sedit_t;\n"
         "/* how many slices the sample edit has: 1..16 (the spare byte; 0 is 16, as in every project saved before) */\n"
         "static uint32_t sed_n(const sedit_t *e) { return e->pad >= 1u && e->pad < 16u ? e->pad : 16u; }"),
    ],
    "kawa_data.c": [
        ("enum { SP_SON1, SP_SON2, SP_OP, SP_OPENV, SP_SMP, SP_FX, SP_LFO, SP_MOD, SP_TABLE, SP_N };",
         "enum { SP_SON1, SP_SON2, SP_OP, SP_OPENV, SP_SMP, SP_FX, SP_LFO, SP_MOD, SP_TABLE, SP_CHOP, SP_N };"),
        ("static const uint8_t SP_FIRST[SP_N] = {P_S0, P_S4, 0, 0, 0, P_FXT, P_LFOD, P_MENVA, 0};",
         "static const uint8_t SP_FIRST[SP_N] = {P_S0, P_S4, 0, 0, 0, P_FXT, P_LFOD, P_MENVA, 0, 0};"),
        ('"EFFET", "LFO", "MODULATION", "TABLE"},', '"EFFET", "LFO", "MODULATION", "TABLE", "DECOUPE"},'),
        ('"EFFECT", "LFO", "MODULATION", "TABLE"},', '"EFFECT", "LFO", "MODULATION", "TABLE", "CHOP"},'),
        ('"EFECTO", "LFO", "MODULACION", "TABLA"}};', '"EFECTO", "LFO", "MODULACION", "TABLA", "CORTE"}};'),
        ("static const uint8_t SP_LIST_SMP[7] = {SP_SON1, SP_SON2, SP_SMP, SP_FX, SP_LFO, SP_MOD, SP_TABLE};",
         "static const uint8_t SP_LIST_SMP[7] = {SP_SON1, SP_SON2, SP_SMP, SP_FX, SP_LFO, SP_MOD, SP_TABLE};\n"
         "static const uint8_t SP_LIST_SLI[7] = {SP_SON1, SP_SON2, SP_CHOP, SP_FX, SP_LFO, SP_MOD, SP_TABLE};"),
    ],
    "kawa_edit.c": [
        ("e->rev = e->rev ? 1u : 0u;", "e->rev = e->rev ? 1u : 0u;\n    if (e->pad > 16u) e->pad = 0u;           /* (the slice count) */"),
    ],
    "kawa_snd.c": [
        ("uint32_t sl = note & 15u, w;", "uint32_t sn = sed_n(se), sl = note % sn, w;"),
        ("w = sl < 15u ? sed_at(se->sl[sl + 1u], len) : b;", "w = sl + 1u < sn ? sed_at(se->sl[sl + 1u], len) : b;"),
        ("w = w > s0 ? (w - s0) << 4 : 0u;", "w = w > s0 ? (w - s0) * sn : 0u;"),
        ("s0 = a + ((sl * w) >> 4);", "s0 = a + (sl * w) / sn;"),
        ("s1 = q ? s0 + ((q * w) >> 6) : b;", "s1 = q ? s0 + (q * w) / (4u * sn) : b;"),
    ],
    "kawa_ui.c": [
        # slice count in the drawing and in EVEN
        ("sx[i] = se->manual ? (int32_t)((uint32_t)se->sl[i] * 224u >> 16) : (int32_t)(a + ((b - a) * i >> 4));",
         "sx[i] = se->manual ? (int32_t)((uint32_t)se->sl[i] * 224u >> 16) : (int32_t)(i < sed_n(se) ? a + (b - a) * i / sed_n(se) : b);"),
        ("se->sl[k] = (uint16_t)(se->start + (((uint32_t)(se->end - se->start) * k) >> 4));",
         "se->sl[k] = (uint16_t)(k < sed_n(se) ? se->start + ((uint32_t)(se->end - se->start) * k) / sed_n(se) : se->end);"),
        ("int sel = edit && se_cur >= 2u && i == se_cur - 1u;",
         "int sel;\n            if (i >= sed_n(se)) break;\n            sel = edit && se_cur >= 2u && i == se_cur - 1u;"),
        ("if (src < BRK_N && !se->manual && se->start == 0u && se->end >= 65535u) {",
         "if (src < BRK_N && sed_n(se) == 16u && !se->manual && se->start == 0u && se->end >= 65535u) {"),
        ("uint32_t lo = se->sl[se_cur - 2u], hi = se_cur < 16u ? se->sl[se_cur] : se->end;",
         "uint32_t lo = se->sl[se_cur - 2u], hi = se_cur < sed_n(se) ? se->sl[se_cur] : se->end;"),
        ("se_cur == 1u ? 16u : 1u;", "se_cur == 1u ? sed_n(se) : 1u;"),
        ("else if (sp == SP_SMP) se_cur = (uint8_t)clampi(se_cur + d, 0, note_mode(t) != NM_SLICE ? 1 : 16);",
         "else if (sp == SP_SMP || sp == SP_CHOP) se_cur = (uint8_t)clampi(se_cur + d, 0, note_mode(t) != NM_SLICE ? 1 : (int32_t)sed_n(&prj.sed[t]));"),
        # the page list of the slice engine
        ("if (IS_SMP(ENG(t))) return SP_LIST_SMP[i % 7u];",
         "if (ENG(t) == E_SAMPLE) return SP_LIST_SLI[i % 7u];\n    if (IS_SMP(ENG(t))) return SP_LIST_SMP[i % 7u];"),
        # drawing
        ("if (sp == SP_SMP && note_mode(t) != NM_SLICE && se_cur > 1u)",
         "if ((sp == SP_SMP || sp == SP_CHOP) && note_mode(t) != NM_SLICE && se_cur > 1u)"),
        ("draw_smp(t, col, sp == SP_SMP);", "draw_smp(t, col, sp == SP_SMP || sp == SP_CHOP);"),
        (CARDS_OLD, CARDS_NEW),
        ("static void draw_sound(void)\n{\n", UI_NEW_FUNCS + "static void draw_sound(void)\n{\n"),
        # help
        ("help_pg == PG_SOUND && hsp == SP_SMP ? &HELP_SMP[lang]",
         "help_pg == PG_SOUND && hsp == SP_CHOP ? &HELP_CHOP[lang]\n                      : help_pg == PG_SOUND && hsp == SP_SMP ? &HELP_SMP[lang]"),
        ('{{"PAG. SIGUIENTE", "PISTA", "INICIO FIN CORTE"}, {"K1: MOVER  K2: FINO", "K3 NORMALIZA  K4 AL REVES", "ARP: CORTES IGUALES"}}};',
         '{{"PAG. SIGUIENTE", "PISTA", "INICIO FIN CORTE"}, {"K1: MOVER  K2: FINO", "K3 NORMALIZA  K4 AL REVES", "ARP: CORTES IGUALES"}}};'
         + HELP_CHOP),
        # knobs
        ("if (sp == SP_SMP) { undo_push_snd(t, 1); smp_edit_turn(t, i, d); break; }", KEY_NEW),
        ("} else if (page == PG_SOUND && sp_at(trk(), snd_page) == SP_SMP) {",
         "} else if (page == PG_SOUND && (sp_at(trk(), snd_page) == SP_SMP || sp_at(trk(), snd_page) == SP_CHOP)) {"),
        # engine labels (SLI = slices, SMP = notes) and the picker spacing
        ('{{"CAR", "OND", "BRU", "FM", "KIT", "SMP", "ECH"},', '{{"CAR", "OND", "BRU", "FM", "KIT", "SLI", "ECH"},'),
        ('{"PUL", "WAV", "NOI", "FM", "KIT", "SMP", "SPL"},', '{"PUL", "WAV", "NOI", "FM", "KIT", "SLI", "SMP"},'),
        ('{"PUL", "OND", "RUI", "FM", "KIT", "SMP", "SPL"}};', '{"PUL", "OND", "RUI", "FM", "KIT", "SLI", "SMP"}};'),
        ("int32_t x = 4 + (int32_t)i * 34;", "int32_t x = 4 + (int32_t)i * 33;"),
    ],
}

# ---------------------------------------------------------------- apply: check everything first, then write
new_text = {}
bad = 0
for name, edits in EDITS.items():
    text = (SRC / name).read_text()
    for old, new in edits:
        n = text.count(old)
        if n != 1:
            bad += 1
            print("FAILED (%d matches) in %s: %s" % (n, name, old.strip().splitlines()[0][:90]))
        else:
            text = text.replace(old, new)
    new_text[name] = text
if bad:
    sys.exit("%d replacement(s) did not match exactly once. Nothing was written." % bad)
for name, text in new_text.items():
    (SRC / name).write_text(text)
    print("edited", name)
print("Step 2 done. Now:  bash build.sh   (and the three tests)")
