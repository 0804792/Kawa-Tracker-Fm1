/* SPDX-License-Identifier: GPL-3.0-only */
/* KAWA's project format on this computer (tests/run_format_test.sh): projects saved by KAWA 0.2 (format 4,
 * tests/fixtures/, written by the 0.2 firmware's own prj_save) load into format 5 as they were, a damaged one
 * is refused, and a format-5 project with every new field comes back from its slot byte for byte. */
#define main kawa_host_main
#include "../firmware/src/kawa.c"
#undef main

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL  " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static int slot_from(uint32_t k, const char *path)
{
    FILE *f = fopen(path, "rb");
    size_t n;
    if (!f) { printf("FAIL  cannot open %s\n", path); fails++; return -1; }
    memset(host_flash[k], 0xFF, SLOT_SIZE);
    n = fread(host_flash[k], 1, SLOT_SIZE, f);
    fclose(f);
    return (int)n;
}

static void v5_defaults_check(const char *what)
{
    uint32_t t, i;
    for (t = 0; t < NTRK; t++) {
        CHECK(!prj.tbl[t].on && prj.tbl[t].speed == 6u && prj.tbl[t].len == 4u, "%s: track %u's table not off", what, t + 1u);
        CHECK(prj.sed[t].start == 0u && prj.sed[t].end == 65535u && prj.sed[t].gain == 0u && !prj.sed[t].manual &&
              !prj.sed[t].rev && !prj.sed[t].norm, "%s: track %u's sample edit not whole", what, t + 1u);
        for (i = 0; i < 16u; i++)
            CHECK(prj.sed[t].sl[i] == i * 4096u, "%s: track %u's slice %u not even", what, t + 1u, i + 1u);
    }
    CHECK(!prj.grv.on, "%s: the groove is on", what);
}

int main(void)
{
    static project_t want;
    uint32_t p, r, t, k;
    int n;
    /* 1. the demo, saved by 0.2 */
    n = slot_from(1, "tests/fixtures/demo-v4.kawa");
    CHECK(n == 26248, "demo-v4: %d bytes, not 26248", n);
    CHECK(slot_valid(1, 0) == 4, "demo-v4: not seen as format 4");
    prj_demo();
    want = prj;
    want.bpm = 160;                             /* (the demo saved by 0.2 ran at 160; the demo now opens at 120) */
    prj_new();
    CHECK(prj_load(1) == 0, "demo-v4: refused");
    CHECK(prj.version == PRJ_VERSION, "demo-v4: still format %u", prj.version);
    CHECK(!memcmp(prj.name, want.name, 16), "demo-v4: the name");
    CHECK(prj.bpm == want.bpm && prj.song_len == want.song_len &&
          !memcmp(prj.song, want.song, want.song_len * sizeof prj.song[0]), "demo-v4: the song");
    {   /* the old demo's track 6 played a break, which is gone: that track is left out of the comparison */
        uint32_t pp, rr;
        prj.snd[5] = want.snd[5];
        for (pp = 0; pp < NPAT; pp++)
            for (rr = 0; rr < NROW; rr++)
                prj.pat[pp].c[rr][5] = want.pat[pp].c[rr][5];
    }
    CHECK(!memcmp(prj.snd, want.snd, sizeof prj.snd) && !memcmp(prj.fmp, want.fmp, sizeof prj.fmp), "demo-v4: the sounds");
    CHECK(!memcmp(prj.pat, want.pat, sizeof prj.pat), "demo-v4: the patterns are not the demo's");
    v5_defaults_check("demo-v4");
    printf("1. the demo saved by KAWA 0.2 loads as it was: %s\n", fails ? "NO" : "ok");
    /* 2. every trick and value of 0.2, on every track */
    n = slot_from(2, "tests/fixtures/tricks-v4.kawa");
    CHECK(prj_load(2) == 0, "tricks-v4: refused");
    for (r = 0, k = 0; r < NROW; r++)
        for (t = 0; t < NTRK; t++, k++) {
            const cell_t *c = &prj.pat[r % NPAT].c[r][t];
            uint32_t fx = k % 16u, note = k % 3u ? 40u + k % 60u : (k % 2u ? NOTE_OFF : 0u);
            int32_t fxv = clampi((int32_t)(k % 31u) - 15, FXD[fx].lo, FXD[fx].hi);
            CHECK(c->note == note && c->vol == 1u + k % 15u && c->fx == fx && (int8_t)c->fxv == fxv && !c->fx2 && !c->fxv2,
                  "tricks-v4: pattern %u row %u track %u: %u %u %u %d %u, want %u %u %u %d", r % NPAT + 1u, r + 1u, t + 1u,
                  c->note, c->vol, c->fx, (int8_t)c->fxv, c->fx2, note, 1u + k % 15u, fx, fxv);
        }
    for (p = 0; p < NPAT; p++)
        CHECK(prj.pat[p].len == 1u + p % 32u && prj.pat[p].live[p % NROW] == 1u + p, "tricks-v4: pattern %u's length, LIVE",
              p + 1u);
    v5_defaults_check("tricks-v4");
    printf("2. every 0.2 trick and value, every track, the LIVE lanes and lengths: %s\n", fails ? "NO" : "ok");
    /* 3. a damaged 0.2 project is refused (the CRC) */
    host_flash[2][700] ^= 0x10u;
    CHECK(slot_valid(2, 0) == 0 && prj_load(2) != 0, "tricks-v4 damaged: loaded");
    printf("3. a damaged 0.2 project is refused: %s\n", fails ? "NO" : "ok");
    /* 4. format 5 round trip: the second column, the tables, the sample edits, the groove */
    prj_demo();
    prj.pat[3].c[5][2].fx2 = FX_HOP;
    prj.pat[3].c[5][2].fxv2 = 7;
    prj.pat[4].c[31][5].fx2 = FX_END;
    prj.pat[0].c[0][0].fx2 = FX_VIB;
    prj.pat[0].c[0][0].fxv2 = 9;
    for (t = 0; t < NTRK; t++) {
        prj.tbl[t].on = 1;
        prj.tbl[t].speed = (uint8_t)(1u + t * 3u);
        prj.tbl[t].len = (uint8_t)(3u + t);
        prj.tbl[t].loop = (uint8_t)(t % 3u);
        for (k = 0; k < NTSTEP; k++) {
            prj.tbl[t].s[k].tr = (int8_t)((int32_t)(k * 3u % 25u) - 12);
            prj.tbl[t].s[k].vol = (uint8_t)(k % 16u);
            prj.tbl[t].s[k].fx = (uint8_t)(k % TB_N);
            prj.tbl[t].s[k].fxv = (int8_t)clampi((int32_t)k - 7, TBD[k % TB_N].lo, TBD[k % TB_N].hi);
        }
    }
    prj.sed[5].start = 4000;
    prj.sed[5].end = 60000;
    prj.sed[5].manual = 1;
    for (k = 0; k < 16u; k++) prj.sed[5].sl[k] = (uint16_t)(4000u + k * 3500u);
    prj.sed[5].rev = 1;
    prj.sed[5].gain = 700;                      /* (where a loop starts) */
    prj.snd[5].pad = 1u | (2u << 2);            /* ALIAS on, LOOP alternating */
    prj.grv.on = 1;
    prj.grv.len = 3;
    prj.grv.tick[0] = 8; prj.grv.tick[1] = 4; prj.grv.tick[2] = 6;
    prj_sanitize();
    CHECK(prj_save(3) == 0, "the save failed");
    want = prj;                                 /* (as saved: its slot, its CRC) */
    CHECK(slot_valid(3, 0) == (int)PRJ_VERSION, "format %u: not seen as it is", PRJ_VERSION);
    prj_new();
    CHECK(prj_load(3) == 0, "refused");
    for (k = 0; k < sizeof prj && ((uint8_t *)&prj)[k] == ((uint8_t *)&want)[k]; k++)
        ;
    CHECK(k == sizeof prj, "did not come back as it was (byte %u of %u)", k, (unsigned)sizeof prj);
    printf("4. format %u (two columns, tables, sample edits, groove) comes back byte for byte: %s\n", PRJ_VERSION, fails ? "NO" : "ok");
    /* 5. a project of format 5 (before the breaks went): its sources are moved down by six; a break plays the first preset */
    {
        uint8_t *fl = host_flash[2];
        uint32_t body = prj_body(5u), off, c = 0xFFFFFFFFu, h6 = 5u;
        prj_new();
        prj.snd[5].engine = E_SAMPLE;  prj.snd[5].p[P_SRC] = 3; prj.snd[5].p[P_SMODE] = 0;   /* a break (ABYSSE), in slice mode */
        prj.snd[5].p[P_LEN] = 11;  prj.snd[2].engine = E_SAMPLE; prj.snd[2].p[P_SMODE] = 0; prj.snd[2].p[P_LEN] = 5;   /* (0.10: LENGTH ALL played to the end of the sample) */
        prj.snd[4].p[P_LEN] = 11;
        prj.snd[4].engine = E_SAMPLER_V6; prj.snd[4].p[P_SRC] = 6 + 2;       /* MY 3 */
        prj.snd[3].engine = E_SAMPLER_V6; prj.snd[3].p[P_SRC] = 6 + 16 + 1;  /* the preset after the first */
        prj.snd[0].engine = E_PULSE;   prj.snd[0].p[P_SRC] = 3;           /* (another engine's knob: left alone) */
        CHECK(prj_save(2) == 0, "5: the save failed");
        memcpy(fl + 4, &h6, 4);                 /* the header says 5 ... */
        for (off = 0; off < body; off += 256u) {
            uint32_t n = body - off < 256u ? body - off : 256u;
            c = crc_step(c, fl + off, n);       /* ... and the CRC says so too */
        }
        c = ~c;
        memcpy(fl + body, &c, 4);
        CHECK(slot_valid(2, 0) == 5, "5: not seen as format 5 (%d)", slot_valid(2, 0));
        prj_new();
        CHECK(prj_load(2) == 0, "5: refused");
        CHECK(prj.version == PRJ_VERSION, "5: now format %u", prj.version);
        CHECK(prj.snd[5].p[P_SRC] == (int8_t)NUSR, "5: a break plays the first preset (%d)", prj.snd[5].p[P_SRC]);
        CHECK(prj.snd[4].p[P_SRC] == 2, "5: MY 3 is source 2 (%d)", prj.snd[4].p[P_SRC]);
        CHECK(prj.snd[3].p[P_SRC] == (int8_t)(NUSR + 1u), "5: a preset moved down by six (%d)", prj.snd[3].p[P_SRC]);
        CHECK(prj.snd[0].p[P_SRC] == 3, "5: a pulse track's knob is left alone (%d)", prj.snd[0].p[P_SRC]);
        CHECK(prj.snd[4].engine == E_SAMPLE && prj.snd[4].p[P_SMODE] == 1, "5: the old SAMPLER is the SAMPLE engine in NOTES mode (%d,%d)", prj.snd[4].engine, prj.snd[4].p[P_SMODE]);
        CHECK(prj.snd[5].engine == E_SAMPLE && prj.snd[5].p[P_SMODE] == 0, "5: a SLICE track stays in CHOP mode (%d)", prj.snd[5].p[P_SMODE]);
        CHECK(prj.snd[5].p[P_LEN] == 12, "5: a chop's LENGTH ALL of 0.10 is END now (%d)", prj.snd[5].p[P_LEN]);
        CHECK(prj.snd[2].p[P_LEN] == 5 && prj.snd[4].p[P_LEN] == 11, "5: other LENGTHs are left alone (%d, %d)", prj.snd[2].p[P_LEN], prj.snd[4].p[P_LEN]);
        printf("5. a format-5 project: breaks and entries renumbered: %s\n", fails ? "NO" : "ok");
    }
    /* 6. a project of format 7: FIT was a switch only the breaks used; it starts at OFF, PLAY at SMOOTH */
    {
        uint8_t *fl = host_flash[2];
        uint32_t body = prj_body(7u), off, c = 0xFFFFFFFFu, h7 = 7u;
        prj_new();
        prj.snd[5].engine = E_SAMPLE;
        prj.snd[5].p[P_FIT] = 1;
        prj.snd[5].pad = 1;
        CHECK(prj_save(2) == 0, "6: the save failed");
        memcpy(fl + 4, &h7, 4);
        for (off = 0; off < body; off += 256u) {
            uint32_t n = body - off < 256u ? body - off : 256u;
            c = crc_step(c, fl + off, n);
        }
        c = ~c;
        memcpy(fl + body, &c, 4);
        prj_new();
        CHECK(prj_load(2) == 0, "6: refused");
        CHECK(prj.snd[5].p[P_FIT] == 0 && prj.snd[5].pad == 0, "6: FIT %d, PLAY %u after format 7", prj.snd[5].p[P_FIT], prj.snd[5].pad);
        prj.snd[5].p[P_FIT] = 3;
        prj.snd[5].pad = 2;
        CHECK(prj_save(2) == 0 && (prj_new(), prj_load(2) == 0), "6: the round trip failed");
        CHECK(prj.snd[5].p[P_FIT] == 3 && prj.snd[5].pad == 2, "6: FIT and PLAY did not come back (%d, %u)", prj.snd[5].p[P_FIT], prj.snd[5].pad);
        printf("6. a format-7 project: FIT off, PLAY smooth; the new values are kept: %s\n", fails ? "NO" : "ok");
    }
    /* 7. a project of format 8: NORMALISE is gone; the gain field is where a loop starts now (at the start) */
    {
        uint8_t *fl = host_flash[2];
        uint32_t body = prj_body(8u), off, c = 0xFFFFFFFFu, h8 = 8u;
        prj_new();
        prj.sed[5].norm = 1;
        prj.sed[5].gain = 2000;
        CHECK(prj_save(2) == 0, "7: the save failed");
        memcpy(fl + 4, &h8, 4);
        for (off = 0; off < body; off += 256u) {
            uint32_t n = body - off < 256u ? body - off : 256u;
            c = crc_step(c, fl + off, n);
        }
        c = ~c;
        memcpy(fl + body, &c, 4);
        prj_new();
        CHECK(prj_load(2) == 0, "7: refused");
        CHECK(!prj.sed[5].norm && prj.sed[5].gain == prj.sed[5].start, "7: norm %u gain %u after format 8", prj.sed[5].norm, prj.sed[5].gain);
        printf("7. a format-8 project: NORMALISE off, the loop starts at the start: %s\n", fails ? "NO" : "ok");
    }
    /* 8. a project of format 9: it has no kits of its own (kit copies came with format 10); a copy made now comes back as it was */
    {
        uint8_t *fl = host_flash[2];
        uint32_t body = prj_body(9u), off, c = 0xFFFFFFFFu, h9 = 9u;
        prj_new();
        prj.ckit[1].used = 1;                   /* (junk where a format-9 slot has its CRC and what follows: it must not be read as kits) */
        prj.ckit[1].base = 3;
        CHECK(prj_save(2) == 0, "8: the save failed");
        memcpy(fl + 4, &h9, 4);
        for (off = 0; off < body; off += 256u) {
            uint32_t n = body - off < 256u ? body - off : 256u;
            c = crc_step(c, fl + off, n);
        }
        c = ~c;
        memcpy(fl + body, &c, 4);
        CHECK(slot_valid(2, 0) == 9, "8: not seen as format 9 (%d)", slot_valid(2, 0));
        prj_new();
        CHECK(prj_load(2) == 0, "8: refused");
        CHECK(prj.version == PRJ_VERSION && !prj.ckit[1].used && !prj.ckit[0].used, "8: a format-9 project has no kits of its own (%u)", prj.ckit[1].used);
        prj.ckit[2].used = 1; prj.ckit[2].base = 6; prj.ckit[2].tune[3] = -5; prj.ckit[2].lvl[3] = -4; prj.ckit[2].pan[3] = 6;
        prj.ckit[2].echo[3] = 9; prj.ckit[2].verb[3] = 15;
        prj.snd[4].p[P_KIT] = (int8_t)(NKIT + 2u);
        CHECK(prj_save(2) == 0 && (prj_new(), prj_load(2) == 0), "8: the round trip failed");
        CHECK(prj.ckit[2].used && prj.ckit[2].base == 6 && prj.ckit[2].tune[3] == -5 && prj.ckit[2].lvl[3] == -4 && prj.ckit[2].pan[3] == 6 &&
              prj.ckit[2].echo[3] == 9 && prj.ckit[2].verb[3] == 15 && prj.snd[4].p[P_KIT] == (int8_t)(NKIT + 2u), "8: the copy did not come back");
        prj.ckit[3].base = 200; prj.ckit[3].used = 7; prj.ckit[3].tune[0] = 100; prj.ckit[3].pan[1] = -100; prj.ckit[3].echo[2] = 99; prj.ckit[3].lvl[5] = 50;
        prj_sanitize();
        CHECK(prj.ckit[3].base < NKIT && prj.ckit[3].used == 1 && prj.ckit[3].tune[0] == 24 && prj.ckit[3].pan[1] == -7 && prj.ckit[3].echo[2] == 15 &&
              prj.ckit[3].lvl[5] == 3, "8: out of range, not made safe");
        printf("8. a format-9 project has no kits of its own; a copy comes back as it was: %s\n", fails ? "NO" : "ok");
    }
    /* 9. a project of format 10 (DRUMSYN's copies, none of DIGIDRUM's): the copies are kept, DIGIDRUM has none; a DIGIDRUM copy comes back */
    {
        uint8_t *fl = host_flash[2];
        uint32_t body = prj_body(10u), off, c = 0xFFFFFFFFu, h10 = 10u;
        prj_new();
        prj.ckit[3].used = 1; prj.ckit[3].base = 5; prj.ckit[3].tune[2] = 7;
        prj.dkit[1].used = 1; prj.dkit[1].tune[2] = 9;       /* (junk where a format-10 slot has its CRC) */
        CHECK(prj_save(2) == 0, "9: the save failed");
        memcpy(fl + 4, &h10, 4);
        for (off = 0; off < body; off += 256u) {
            uint32_t n = body - off < 256u ? body - off : 256u;
            c = crc_step(c, fl + off, n);
        }
        c = ~c;
        memcpy(fl + body, &c, 4);
        CHECK(slot_valid(2, 0) == 10, "9: not seen as format 10 (%d)", slot_valid(2, 0));
        prj_new();
        CHECK(prj_load(2) == 0, "9: refused");
        CHECK(prj.version == PRJ_VERSION && prj.ckit[3].used && prj.ckit[3].base == 5 && prj.ckit[3].tune[2] == 7, "9: a DRUMSYN copy was lost");
        CHECK(!prj.dkit[1].used && !prj.dkit[1].tune[2], "9: a format-10 project has no DIGIDRUM copies (%u)", prj.dkit[1].used);
        prj.dkit[4].used = 1; prj.dkit[4].tune[6] = -9; prj.dkit[4].lvl[6] = -3; prj.dkit[4].pan[6] = -5; prj.dkit[4].echo[6] = 4; prj.dkit[4].verb[6] = 11;
        prj.snd[4].engine = E_DIGI; prj.snd[4].p[P_KIT] = 5;
        CHECK(prj_save(2) == 0 && (prj_new(), prj_load(2) == 0), "9: the round trip failed");
        CHECK(prj.dkit[4].used && prj.dkit[4].tune[6] == -9 && prj.dkit[4].lvl[6] == -3 && prj.dkit[4].pan[6] == -5 && prj.dkit[4].echo[6] == 4 && prj.dkit[4].verb[6] == 11 &&
              prj.snd[4].engine == E_DIGI && prj.snd[4].p[P_KIT] == 5, "9: the DIGIDRUM copy did not come back");
        printf("9. a format-10 project has no DIGIDRUM copies; a DIGIDRUM copy comes back: %s\n", fails ? "NO" : "ok");
    }
    /* 10. a project of format 11 (before PD's second line and envelopes): they start at the defaults, the five envelopes the track's ADSR; the new values come back */
    {
        uint8_t *fl = host_flash[2];
        uint32_t body = prj_body(11u), off, c = 0xFFFFFFFFu, h11 = 11u;
        prj_new();
        prj.snd[2].engine = E_PD; prj.snd[2].p[P_ATT] = 3; prj.snd[2].p[P_DEC] = 7; prj.snd[2].p[P_SUS] = 5; prj.snd[2].p[P_REL] = 9;
        prj.pdx[2][X_INT] = 12; prj.pdx[2][X_MODE] = 1;      /* (junk where a format-11 slot has its CRC) */
        CHECK(prj_save(2) == 0, "10: the save failed");
        memcpy(fl + 4, &h11, 4);
        for (off = 0; off < body; off += 256u) {
            uint32_t n = body - off < 256u ? body - off : 256u;
            c = crc_step(c, fl + off, n);
        }
        c = ~c;
        memcpy(fl + body, &c, 4);
        CHECK(slot_valid(2, 0) == 11, "10: not seen as format 11 (%d)", slot_valid(2, 0));
        prj_new();
        CHECK(prj_load(2) == 0, "10: refused");
        CHECK(prj.version == PRJ_VERSION && prj.pdx[2][X_INT] == 0 && prj.pdx[2][X_MODE] == 0 && prj.pdx[2][X_LV2] == 15, "10: line 2 does not start at its defaults");
        CHECK(prj.pdx[2][X_DCW1] == 3 && prj.pdx[2][X_DCW1 + 1] == 7 && prj.pdx[2][X_DCW1 + 2] == 5 && prj.pdx[2][X_DCA2 + 3] == 9, "10: the envelopes are not the track's ADSR");
        prj.pdx[2][X_INT] = -7; prj.pdx[2][X_MODE] = 2; prj.pdx[2][X_AMT] = 11; prj.pdx[2][X_EDCW2] = -4;
        CHECK(prj_save(2) == 0 && (prj_new(), prj_load(2) == 0), "10: the round trip failed");
        CHECK(prj.pdx[2][X_INT] == -7 && prj.pdx[2][X_MODE] == 2 && prj.pdx[2][X_AMT] == 11 && prj.pdx[2][X_EDCW2] == -4, "10: PD's new values did not come back");
        printf("10. a format-11 project: PD's new values at their defaults; a format-12 PD comes back: %s\n", fails ? "NO" : "ok");
    }
    printf("sizes: cell %u B, pattern %u B, project %u B of a %u B slot\n", (unsigned)sizeof(cell_t),
           (unsigned)sizeof(pat_t), (unsigned)sizeof(project_t), SLOT_SIZE);
    if (fails) { printf("format_test: %d failures\n", fails); return 1; }
    printf("format_test: passed\n");
    return 0;
}
