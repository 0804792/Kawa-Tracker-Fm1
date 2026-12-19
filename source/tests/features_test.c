/* SPDX-License-Identifier: GPL-3.0-only */
/* KAWA 0.3's new features, played on this computer through the audio interrupt (tests/run_features_test.sh):
 * HOP and END, the second trick column, the groove, the tables, the sample edit, the MIDI clock in. Each
 * check says what it expected and what came. */
#define main kawa_host_main
#include "../firmware/src/kawa.c"
#undef main
#include <math.h>

#define BLK 256u
static int32_t out[2u * BLK];
static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL  " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static void block(void)
{
    uint32_t i;
    for (i = 0; i < 2u * BLK; i++) out[i] = 0;
    app_audio(out, BLK);
}


/* what a run of blocks sounded like: the left channel's peak, its power, and the power of its first difference (the high end) */
typedef struct { double pw, hf; int32_t pk; } meas_t;
static meas_t meas(uint32_t nb)
{
    meas_t m = {0, 0, 0};
    uint32_t b, i;
    int32_t prev = 0;
    for (b = 0; b < nb; b++) {
        block();
        for (i = 0; i < BLK; i++) {
            int32_t a = out[2u * i], d = a - prev;
            prev = a;
            m.pw += (double)a * a;
            m.hf += (double)d * d;
            if ((a < 0 ? -a : a) > m.pk) m.pk = a < 0 ? -a : a;
        }
    }
    return m;
}


/* a block run captured, and the power of one tone in it (Goertzel, a Hann window): for the tests that ask which pitches sound */
static double capbuf[256 * 96];
static uint32_t capblk(uint32_t nb)
{
    uint32_t b, i, n = 0;
    for (b = 0; b < nb && n + BLK <= sizeof capbuf / sizeof capbuf[0]; b++) {
        block();
        for (i = 0; i < BLK; i++) capbuf[n++] = out[2u * i];
    }
    return n;
}
static double tone(uint32_t n, double hz)
{
    double w = 2.0 * 3.14159265358979 * hz / 44100.0, c = 2.0 * cos(w), s1 = 0, s2 = 0;
    uint32_t i;
    for (i = 0; i < n; i++) {
        double h = 0.5 - 0.5 * cos(2.0 * 3.14159265358979 * (double)i / (double)n), s = capbuf[i] * h + c * s1 - s2;
        s2 = s1;
        s1 = s;
    }
    return (s1 * s1 + s2 * s2 - c * s1 * s2) / ((double)n * (double)n);
}
static double hz_of(double note) { return 440.0 * pow(2.0, (note - 69.0) / 12.0); }

static uint32_t rows_seen[64], nrows;
static void play_rows(uint32_t n)               /* plays until n rows have started, noting each */
{
    uint32_t last = sq_rowtick, guard = 0;
    nrows = 0;
    while (nrows < n && guard++ < 20000u) {
        block();
        if (sq_rowtick != last) {
            last = sq_rowtick;
            if (nrows < 64u) rows_seen[nrows++] = sq_row;
        }
    }
}

static void fresh(void)
{
    sq_req = 2;
    block();
    prj_new();
    prj.bpm = 160;                              /* (these timings are for 160; a new song starts at 120) */
    prj.mode = 0;
    sq_next = 0xFF;
    ev_push(EV_KILL, NTRK, 0, 0, 0, 0);
    block();
}

static void start(void)
{
    sq_start_pat = 0;
    sq_start_pos = 0;
    sq_req = 1;
}

int main(void)
{
    uint32_t i, k;
    char got[160];
    /* 1. HOP: row 4 (index 3) goes on to row 8 (index 7) */
    fresh();
    prj.pat[0].len = 16;
    prj.pat[0].c[3][2].fx2 = FX_HOP;
    prj.pat[0].c[3][2].fxv2 = 7;
    start();
    play_rows(1);                               /* (the start's row 0 is already on) */
    play_rows(14);
    got[0] = 0;
    for (i = 0; i < nrows; i++) fmt_u(got + str_len(got), rows_seen[i], 0), str_cat(got, " ");
    {
        static const uint8_t WANT[14] = {1, 2, 3, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0, 1};
        for (i = 0; i < 14u; i++) CHECK(rows_seen[i] == WANT[i], "1. HOP: rows %s(want 1 2 3 7 8 ... 15 0 1)", got);
    }
    printf("1. HOP to row 8 on row 4: %s\n", got);
    /* 2. END: the pattern ends after row 6; in the song, the next entry plays */
    fresh();
    prj.pat[0].len = 16;
    prj.pat[0].c[5][0].fx = FX_END;
    prj.pat[1].len = 16;
    prj.song[0].pat = 0; prj.song[0].rep = 1;
    prj.song[1].pat = 1; prj.song[1].rep = 1;
    prj.song_len = 2;
    prj.mode = 1;
    start();
    play_rows(1);
    play_rows(8);
    got[0] = 0;
    for (i = 0; i < nrows; i++) fmt_u(got + str_len(got), rows_seen[i], 0), str_cat(got, " ");
    CHECK(rows_seen[4] == 5u && rows_seen[5] == 0u && sq_pat == 1u, "2. END: rows %s, pattern %u (want ... 5 0, pattern 2)",
          got, sq_pat + 1u);
    printf("2. END on row 6: rows %s, then pattern %u\n", got, sq_pat + 1u);
    /* 3. two tricks in one cell: both play (VIB in the first column, PAN in the second) */
    fresh();
    prj.pat[0].c[0][0].note = 69;
    prj.pat[0].c[0][0].vol = 12;
    prj.pat[0].c[0][0].fx = FX_VIB;
    prj.pat[0].c[0][0].fxv = 9;
    prj.pat[0].c[0][0].fx2 = FX_PAN;
    prj.pat[0].c[0][0].fxv2 = (uint8_t)(int8_t)-7;
    start();
    block();
    CHECK(tk[0].vib == 9u && tk[0].npan == -7, "3. two tricks: vibrato %u pan %d (want 9, -7)", tk[0].vib, tk[0].npan);
    printf("3. VIB 9 + PAN -7 in one cell: vibrato %u, pan %d\n", tk[0].vib, tk[0].npan);
    /* 4. DELAY in one column, PITCH in the other: the late note keeps its pitch */
    fresh();
    prj.pat[0].c[0][0].note = 60;
    prj.pat[0].c[0][0].vol = 12;
    prj.pat[0].c[0][0].fx = FX_PITCH;
    prj.pat[0].c[0][0].fxv = 7;
    prj.pat[0].c[0][0].fx2 = FX_DELAY;
    prj.pat[0].c[0][0].fxv2 = 12;
    start();
    block();
    k = (uint32_t)tk[0].gate;                   /* (half a row at 160 BPM: 7.5 blocks; the row 15) */
    for (i = 0; i < 11u; i++) block();
    CHECK(!k && tk[0].gate && tk[0].pitch == 67 * 256, "4. DELAY + PITCH: gate %u then %u, pitch %d (want 0, 1, %d)", k,
          tk[0].gate, tk[0].pitch, 67 * 256);
    printf("4. DELAY 12 + PITCH +7: late, at %d/256 semitones\n", tk[0].pitch);
    /* 5. a table: +0 +12 +7, a row a step, looping; a HIT on a KIT track plays the drum again; the stop ends it */
    fresh();
    prj.tbl[0].on = 1;
    prj.tbl[0].speed = 6;
    prj.tbl[0].len = 3;
    prj.tbl[0].loop = 0;
    prj.tbl[0].s[1].tr = 12;
    prj.tbl[0].s[2].tr = 7;
    prj.tbl[0].s[2].vol = 5;
    ev_push(EV_ON, 0, 60, 12, 0, 0);
    {
        int32_t seen[8];
        uint32_t f = 0, n = 0, rowf = g_rowlen;
        while (n < 7u) {                        /* the table's pitch in the middle of each row */
            uint32_t j;
            for (j = 0; j < 16u; j++) out[j] = 0;
            app_audio(out, 16);
            f += 16u;
            if (f >= rowf / 2u + n * rowf) seen[n++] = tk[0].tb_tr;
        }
        got[0] = 0;
        for (i = 0; i < 7u; i++) fmt_s(got + str_len(got), seen[i]), str_cat(got, " ");
        CHECK(seen[0] == 0 && seen[1] == 12 && seen[2] == 7 && seen[3] == 0 && seen[4] == 12 && seen[5] == 7 &&
              tk[0].vol == 5u, "5. table: steps %s(want 0 12 7 0 12 7), volume %u (want 5: '--' keeps it)", got, tk[0].vol);
        printf("5. a table +0 +12 +7, looping, a row a step: %s\n", got);
    }
    fresh();
    sound_preset(4, preset_named(E_KIT, 0));
    prj.tbl[4].on = 1;
    prj.tbl[4].speed = 3;
    prj.tbl[4].len = 2;
    prj.tbl[4].loop = 0;
    prj.tbl[4].s[0].fx = TB_HIT;
    prj.tbl[4].s[1].fx = TB_HIT;
    prj.tbl[4].s[1].tr = 5;
    ev_push(EV_ON, 4, 1, 12, 0, 0);
    {
        uint32_t hits = 0, j, last = 0;
        for (j = 0; j < 60u; j++) {             /* ~350 ms: a hit every half row (3 ticks) */
            block();
            if (drum[4][drum_last[4]].t < last) hits++;
            last = drum[4][drum_last[4]].t;
        }
        CHECK(hits >= 5u && drum[4][drum_last[4]].tune == prj.snd[4].p[P_TUNE] + 5 * ((tk[4].tb_i & 1u)),
              "5. table HIT on a KIT: %u hits in 350 ms (want ~6)", hits);
        printf("5. a table of HITs on a KIT track: %u hits in 350 ms\n", hits);
        sq_req = 2;
        block();
        CHECK(!tk[4].tb_run, "5. the stop did not end the table");
        for (j = 0; j < 100u; j++) block();
        CHECK(!drum_any(4), "5. a drum still plays after the stop");
    }
    /* 6. the groove: 9 then 3 ticks; the rows last that long, the MIDI clock sends as many ticks */
    fresh();
    prj.grv.on = 1;
    prj.grv.len = 2;
    prj.grv.tick[0] = 9;
    prj.grv.tick[1] = 3;
    start();
    {
        uint32_t f = 0, last = sq_rowtick, n = 0, at[9], t0 = clk_ticks, j;
        while (n < 9u) {
            for (j = 0; j < 32u; j++) out[j] = 0;
            app_audio(out, 16);
            f += 16u;
            if (sq_rowtick != last) { last = sq_rowtick; at[n++] = f; }
        }
        {
            uint32_t a = at[1] - at[0], b = at[2] - at[1], want_a = g_rowlen * 3u / 2u, want_b = g_rowlen / 2u;
            uint32_t ticks = clk_ticks - t0;
            CHECK((a > want_a ? a - want_a : want_a - a) <= 16u && (b > want_b ? b - want_b : want_b - b) <= 16u,
                  "6. groove 9/3: rows of %u and %u frames (want %u, %u)", a, b, want_a, want_b);
            CHECK(ticks >= 48u && ticks <= 49u, "6. groove: %u clock ticks over 8 rows (want 48)", ticks);
            printf("6. groove 9 3: rows of %u and %u frames (a straight row: %u), %u MIDI ticks in 8 rows\n", a, b,
                   g_rowlen, ticks);
        }
    }
    /* 7. the sample edit: the middle half of a sound (the first preset), its slices across it; a slice by hand; reverse; NORMALISE */
    fresh();
    {
        const smpv_t *v;
        const uint8_t *pd;
        uint32_t len, pr, a, b;
        smp_source(NUSR, &pd, &len, &pr);
        prj.snd[5].p[P_SRC] = (int8_t)NUSR;
        prj.snd[5].p[P_SMODE] = 0;              /* slices */
        a = (uint32_t)(((uint64_t)16384u * len) >> 16);
        b = (uint32_t)(((uint64_t)49152u * len) >> 16);
        prj.sed[5].start = 16384;
        prj.sed[5].end = 49152;
        ev_push(EV_ON, 5, 1, 12, 0, 0);
        block();
        v = &smp[5][smp_next[5] ^ 1u];
        CHECK((v->lo >> SMP_Q) == a, "7. slice 1 starts at %u (want %u)", v->lo >> SMP_Q, a);
        ev_push(EV_ON, 5, 16, 12, 0, 0);
        block();
        v = &smp[5][smp_next[5] ^ 1u];
        CHECK((v->lo >> SMP_Q) == a + ((15u * (b - a)) >> 4), "7. slice 16 starts at %u (want %u)", v->lo >> SMP_Q,
              a + ((15u * (b - a)) >> 4));
        prj.sed[5].manual = 1;
        for (k = 0; k < 16u; k++) prj.sed[5].sl[k] = (uint16_t)(16384u + k * 2048u);
        prj.sed[5].sl[3] = 30000;
        prj.sed[5].rev = 1;
        prj.snd[5].p[P_LEN] = 11;               /* LENGTH: ALL */
        sed_fix(&prj.sed[5]);
        ev_push(EV_ON, 5, 4, 12, 0, 0);
        block();
        v = &smp[5][smp_next[5] ^ 1u];
        CHECK((v->lo >> SMP_Q) == (uint32_t)(((uint64_t)30000u * len) >> 16) && v->rev, "7. slice 4 by hand at %u, reverse %u",
              v->lo >> SMP_Q, v->rev);
        CHECK((v->hi >> SMP_Q) == (uint32_t)(((uint64_t)prj.sed[5].sl[4] * len) >> 16), "7. a slice played backwards ends at the next slice (%u), not at the end of the sound", v->hi >> SMP_Q);
        prj.sed[5].rev = 0;
        ev_push(EV_ON, 5, 4, 12, 0, 0);
        block();
        v = &smp[5][smp_next[5] ^ 1u];
        CHECK((v->hi >> SMP_Q) == (uint32_t)(((uint64_t)prj.sed[5].sl[4] * len) >> 16), "7. a slice played forwards ends at the next slice too (%u), not at the end of the sound", v->hi >> SMP_Q);
        printf("7. the edit: slice 1 at %u, slice 16 at %u, slice 4 by hand at %u, reversed\n", a, a + ((15u * (b - a)) >> 4),
               (uint32_t)(((uint64_t)30000u * len) >> 16));
    }
    {                                           /* FIT: the edit lasts the bar (or the beat, 2 or 4 bars) whatever the sound's length */
        static const uint32_t BEATS[5] = {0, 1, 4, 8, 16};
        const smpv_t *v;
        const uint8_t *pd;
        uint32_t len, pr, a, b, f;
        uint32_t longest = 0;                       /* (the longest factory sound, so the slow steps of FIT 4 are not a few frames) */
        for (uint32_t i = 0; i < PRE_N; i++)
            if (PRE_OFF[i + 1u] - PRE_OFF[i] > PRE_OFF[longest + 1u] - PRE_OFF[longest])
                longest = i;
        smp_source(NUSR + longest, &pd, &len, &pr);
        prj.snd[5].p[P_SRC] = (int8_t)(NUSR + longest);
        prj.snd[5].p[P_SMODE] = 0;
        prj.snd[5].p[P_LEN] = 11;
        prj.snd[5].p[P_STUNE] = 0;
        prj.sed[5].manual = 0;
        prj.sed[5].rev = 0;
        prj.sed[5].start = 16384;
        prj.sed[5].end = 49152;
        sed_fix(&prj.sed[5]);
        a = (uint32_t)(((uint64_t)16384u * len) >> 16);
        b = (uint32_t)(((uint64_t)49152u * len) >> 16);
        for (f = 1; f <= 4u; f++) {
            uint64_t played;
            prj.snd[5].p[P_FIT] = (int8_t)f;
            ev_push(EV_ON, 5, 1, 12, 0, 0);
            block();
            v = &smp[5][smp_next[5] ^ 1u];
            played = ((uint64_t)v->step * (uint64_t)g_rowlen * 4u * BEATS[f]) >> SMP_Q;   /* frames of the edit that the fit time plays */
            CHECK(played > (uint64_t)(b - a) * 995u / 1000u && played < (uint64_t)(b - a) * 1005u / 1000u,
                  "7. FIT %u: %u frames in the time, the edit is %u", f, (unsigned)played, b - a);
        }
        prj.snd[5].p[P_FIT] = 0;
        ev_push(EV_ON, 5, 1, 12, 0, 0);
        block();
        v = &smp[5][smp_next[5] ^ 1u];
        CHECK(v->step == (((pr << SMP_Q) / 44100u) * (semi_ratio(0) >> 4)) >> 12, "7. FIT off: the sound's own speed");
        printf("7. FIT: 1 beat, 1, 2 and 4 bars each last as long as they should (within 0.5%%)\n");
    }
    {                                           /* a long sound (140,000 frames: more than 16 bits of them): every slice starts where it should and plays on */
        static uint8_t big[140000];
        smpv_t *v;
        uint32_t n, a, w, s, played = 0, k;
        for (n = 0; n < sizeof big; n++) big[n] = (uint8_t)(n * 7u);
        usr_hdr[1].magic = USR_MAGIC; usr_hdr[1].len = sizeof big; usr_hdr[1].rate = 22050; usr_hdr[1].name[0] = 'B'; usr_hdr[1].name[1] = 0;
        usr_data[1] = big;
        prj.snd[5].p[P_SRC] = 1;
        prj.snd[5].p[P_SMODE] = 0;
        prj.snd[5].p[P_LEN] = 11;
        prj.snd[5].p[P_FIT] = 0;
        prj.snd[5].p[P_STUNE] = 0;
        prj.sed[5].manual = 0;
        prj.sed[5].rev = 0;
        prj.sed[5].start = 0;
        prj.sed[5].end = 65535;
        prj.sed[5].pad = 0;
        sed_fix(&prj.sed[5]);
        for (s = 0; s < 16u; s += 5u) {
            ev_push(EV_ON, 5, s + 1u, 12, 0, 0);
            block();
            v = &smp[5][smp_next[5] ^ 1u];
            a = (s * sizeof big) / 16u;
            CHECK((v->lo >> SMP_Q) + 1u >= a && (v->lo >> SMP_Q) <= a + 1u, "7. long sound: slice %u starts at %u (want %u)", s + 1u, v->lo >> SMP_Q, a);
            w = ((s + 1u) * sizeof big) / 16u - a;
            CHECK(((v->hi - v->lo) >> SMP_Q) + 2u >= w && ((v->hi - v->lo) >> SMP_Q) <= w + 2u, "7. long sound: slice %u is %u frames (want %u)", s + 1u, (v->hi - v->lo) >> SMP_Q, w);
            played = 0;
            for (k = 0; k < 400u && smp[5][smp_next[5] ^ 1u].on; k++) {   /* it plays on, to the end of its own slice */
                block();
                played += 1u;
            }
            CHECK(played * BLK >= w * 2u * 95u / 100u && played * BLK <= w * 2u * 105u / 100u + BLK, "7. long sound: slice %u played %u frames (want about %u)", s + 1u, played * BLK, w * 2u);
        }
        usr_data[1] = 0;
        usr_hdr[1].len = 0;
        printf("7. a sound of 140,000 frames: the slices start where they should\n");
    }
    {                                           /* LOOP (notes): forward goes round, alternating goes back and forth, a key up ends it; off plays once */
        static uint8_t lp[6000];
        const smpv_t *v;
        uint32_t m, b, flips, last, i, entered;
        for (i = 0; i < sizeof lp; i++) {                       /* a sine of 100 frames: rising zero crossings to snap to */
            int32_t x = sine((uint32_t)(i % 100u) * (0xFFFFFFFFu / 100u)) / 4, best = 0, bd = 1 << 30, q;
            for (q = 0; q < 256; q++) { int32_t dd = BRK_ULAW[q] - x; if (dd < 0) dd = -dd; if (dd < bd) { bd = dd; best = q; } }
            lp[i] = (uint8_t)best;
        }
        usr_hdr[1].magic = USR_MAGIC; usr_hdr[1].len = sizeof lp; usr_hdr[1].rate = 44100; usr_hdr[1].name[0] = 'L'; usr_hdr[1].name[1] = 0;
        usr_data[1] = lp;
        for (m = 0; m < 3u; m++) {
            fresh();
            prj.snd[5].engine = E_SAMPLE;
            prj.snd[5].p[P_SRC] = 1;
            prj.snd[5].p[P_SMODE] = 1;
            prj.snd[5].p[P_STUNE] = 0;
            prj.snd[5].p[P_ATT] = 0; prj.snd[5].p[P_SUS] = 15; prj.snd[5].p[P_REL] = 2;
            prj.snd[5].pad = (uint8_t)(m << 2);
            sed_reset(&prj.sed[5]);
            prj.sed[5].gain = 21845u;                           /* the loop starts a third of the way in (frame 2000) */
            sed_fix(&prj.sed[5]);
            ev_push(EV_ON, 5, 60, 12, 0, 0);
            block();
            v = &smp[5][smp_next[5] ^ 1u];
            b = 0; flips = 0; last = v->rev; entered = 0;
            for (i = 0; i < 80u; i++) {                         /* ~20000 frames: 3 passes of the 6000 */
                block();
                v = &smp[5][smp_next[5] ^ 1u];
                if (v->on && v->loop) {
                    if (v->pos >= v->ls) entered = 1u;
                    if (entered && (v->pos < v->ls || v->pos > v->hi)) b++;
                    if (v->rev != last) { flips++; last = v->rev; }
                }
            }
            v = &smp[5][smp_next[5] ^ 1u];
            if (m == 0u) {
                CHECK(!v->on, "7. LOOP off: the sound played once and ended");
            } else {
                CHECK(v->on && v->loop == m, "7. LOOP %u: still playing after three times its length", m);
                CHECK(b == 0, "7. LOOP %u: the position left the loop %u times", m, b);
                CHECK(m == 1u ? flips == 0 : flips >= 4u, "7. LOOP %u: %u turns", m, flips);
                CHECK(v->ls >= (1990u << SMP_Q) && v->ls <= (2110u << SMP_Q), "7. LOOP %u: it starts at frame %u (want about 2000, moved to a zero crossing)", m, v->ls >> SMP_Q);
                ev_push(EV_OFF, 5, 60, 0, 0, 0);
                for (i = 0; i < 400u; i++) block();
                v = &smp[5][smp_next[5] ^ 1u];
                CHECK(!v->on, "7. LOOP %u: the key up ended it (release)", m);
            }
        }
        usr_data[1] = 0;
        usr_hdr[1].len = 0;
        printf("7. LOOP: off plays once; forward and alternating hold the note until it is released\n");
    }
    {                                           /* PLAY: SMOOTH interpolates, HOLD does not, AMIGA is HOLD through a low-pass */
        static uint8_t sq[4096];
        smpv_t vs;
        int32_t o[3][CHUNK];
        uint32_t m, i, same[3] = {0, 0, 0};
        int32_t e2[3] = {0, 0, 0};
        for (i = 0; i < 4096u; i++) sq[i] = (uint8_t)((i & 1u) ? 0xFFu : 0x7Fu);   /* a hard square at its top rate */
        for (m = 0; m < 3u; m++) {
            memset(&vs, 0, sizeof vs);
            vs.on = 1; vs.d = sq; vs.lo = 0; vs.hi = 4000u << SMP_Q; vs.pos = 2u << SMP_Q;
            vs.step = 1u << (SMP_Q - 1u); vs.step0 = vs.step;                      /* half a frame a sample */
            vs.g = 32767; vs.gtgt = 32767; vs.gstep = 0; vs.rel = 2; vs.drive = 1; vs.play = (uint8_t)m;
            memset(o[m], 0, sizeof o[m]);
            smp_chunk(&vs, o[m]);
            for (i = 1; i < 16u; i++) {
                if (o[m][i] == o[m][i - 1u]) same[m]++;
                e2[m] += o[m][i] > o[m][i - 1u] ? o[m][i] - o[m][i - 1u] : o[m][i - 1u] - o[m][i];
            }
        }
        CHECK(same[1] >= 6u && same[0] <= 2u, "7. PLAY: HOLD repeats its values (%u same), SMOOTH does not (%u)", same[1], same[0]);
        CHECK(e2[2] < e2[1], "7. PLAY: AMIGA is smoother than HOLD (%d against %d)", e2[2], e2[1]);
        printf("7. PLAY: SMOOTH %u repeats, HOLD %u, AMIGA movement %d against HOLD's %d\n", same[0], same[1], e2[2], e2[1]);
    }
    {                                           /* a quiet sound of the user's: NORMALISE lifts it */
        static uint8_t q[8000];
        uint32_t j;
        for (j = 0; j < sizeof q; j++) {        /* a sine at about -18 dB, in the firmware's mu-law */
            int32_t x = sine(j * 0x02000000u) / 8, best = 0, bd = 1 << 30, m;
            for (m = 0; m < 256; m++) { int32_t dd = BRK_ULAW[m] - x; if (dd < 0) dd = -dd; if (dd < bd) { bd = dd; best = m; } }
            q[j] = (uint8_t)best;
        }
        usr_put(0, q, sizeof q, 22050, "QUIET");
        prj.snd[5].p[P_SRC] = 0;
        prj.snd[5].p[P_SMODE] = 1;
        sed_reset(&prj.sed[5]);
    }
    /* 8. the MIDI clock in: START, then 120 BPM; the rows follow the ticks, the tempo is measured; 150 BPM; STOP */
    fresh();
    set.clock = 2;
    clk_in = 1;
    clock_in_reset();
    {
        uint32_t f = 0, nt = 0, last = sq_rowtick, rows = 0, worst = 0, worst_any = 0, j, bpm_seen = 0;
        double tf = 44100.0 * 60.0 / 120.0 / 24.0, next = 0.0;
        clock_in(0xFA);
        while (nt < 24u * 16u) {                /* 16 beats at 120, then 150 */
            if (nt == 24u * 8u) tf = 44100.0 * 60.0 / 150.0 / 24.0;
            for (j = 0; j < 32u; j++) out[j] = 0;
            app_audio(out, 16);
            f += 16u;
            fm1_ms = (uint32_t)((uint64_t)f * 1000u / 44100u);
            if ((double)f >= next) {            /* a tick comes (as the USB would bring it: on a block's edge) */
                clock_in(0xF8);
                nt++;
                next += tf;
            }
            if (sq_rowtick != last) {           /* a row starts: how far from its tick (6 a row) */
                uint32_t want = 1u + rows * 6u, have = clk_in_ticks, d = have > want ? have - want : want - have;
                uint32_t beat = rows / 4u;
                last = sq_rowtick;
                if (d > worst_any) worst_any = d;
                if (((beat >= 2u && beat < 8u) || beat >= 10u) && d > worst) worst = d;   /* (the tempo known) */
                rows++;
            }
            if (nt == 24u * 8u - 1u) bpm_seen = bpm_now();
        }
        CHECK(rows >= 63u && rows <= 65u, "8. clock in: %u rows for 64 (16 beats)", rows);
        CHECK(worst <= 1u && worst_any <= 2u, "8. clock in: a row started %u (%u while the tempo changed) ticks away",
              worst, worst_any);
        CHECK(bpm_seen >= 119u && bpm_seen <= 121u && bpm_now() >= 149u && bpm_now() <= 151u,
              "8. clock in: tempo %u then %u (want 120, 150)", bpm_seen, bpm_now());
        printf("8. MIDI clock in at 120 then 150 BPM: %u rows in 16 beats, each within %u tick of its own (%u while the "
               "tempo changed); tempo %u, %u\n", rows, worst, worst_any, bpm_seen, bpm_now());
        clock_in(0xFC);
        block();
        CHECK(!sq_play, "8. STOP: still playing");
    }
    {                                           /* as on the FM-1: blocks of 256 frames, each tick 0..3 ms late (the USB,
                                                 * the main loop); where each row starts against its tick */
        uint32_t f = 0, nt = 0, last, rows = 0, j, seed = 12345u, pend = 0, pend_at = 0;
        int32_t err_min = 1 << 30, err_max = -(1 << 30), sum = 0, nerr = 0;
        double tf = 44100.0 * 60.0 / 133.0 / 24.0, next = 0.0;
        fresh();
        set.clock = 2;
        clk_in = 1;
        clock_in_reset();
        last = sq_rowtick;
        clock_in(0xFA);
        while (nt < 24u * 32u) {                /* 32 beats at 133 BPM */
            block();
            f += BLK;
            fm1_ms = (uint32_t)((uint64_t)f * 1000u / 44100u);
            if (sq_rowtick != last) {           /* the row started in this block: where in it */
                uint32_t into = (uint32_t)(((uint64_t)(sq_frac >> 16) * s_len) >> 16);
                int32_t start = (int32_t)(f - into), want = (int32_t)(rows * 6u * tf), e = start - want;
                last = sq_rowtick;
                if (rows >= 16u) {
                    if (e < err_min) err_min = e;
                    if (e > err_max) err_max = e;
                    sum += e;
                    nerr++;
                }
                rows++;
            }
            for (j = 0; j < 3u; j++) {          /* the ticks of this block, each seen 0..3 ms after its time */
                if (!pend && (double)f >= next) {
                    seed = seed * 1103515245u + 12345u;
                    pend = 1;
                    pend_at = (uint32_t)next + ((seed >> 16) % 133u);
                    next += tf;
                }
                if (pend && f >= pend_at) { clock_in(0xF8); nt++; pend = 0; }
            }
        }
        CHECK(nerr > 0 && err_max - err_min < 441 && sum / nerr < 441 && sum / nerr > -100,
              "8. clock in, blocks of 256, late ticks: rows %d..%d frames off (mean %d)", err_min, err_max, nerr ? sum / nerr : 0);
        printf("8. as on the FM-1 (blocks of 256, ticks 0..3 ms late): rows %.1f..%.1f ms after their tick (mean %.1f ms)\n",
               err_min / 44.1, err_max / 44.1, nerr ? sum / nerr / 44.1 : 0.0);
        clock_in(0xFC);
        block();
    }
    {                                           /* PLAY on the clock in, and no clock: it waits on the first row */
        uint32_t j, r0;
        clock_in_reset();
        sq_tick0 = clk_in_ticks;
        start();
        block();
        r0 = sq_rowtick;
        for (j = 0; j < 400u; j++) block();
        CHECK(sq_play && sq_rowtick == r0, "8. no clock: %u rows went by (want none)", sq_rowtick - r0);
        printf("8. PLAY on the clock in without a clock: it waits (%u rows in 2.3 s)\n", sq_rowtick - r0);
        sq_req = 2;
        block();
        clk_in = 0;
        set.clock = 0;
    }
    /* 9. the settings: those of 0.2 (four bytes) keep the language and the theme, and take the smooth font; a new
     * FM-1 starts in English with it; a font chosen comes back */
    {
        static const uint8_t OLD[4] = {LANG_FR, 1, 0, 0};
        memset(host_settings, 0, sizeof host_settings);
        settings_save(OLD, 4);
        memset(&set, 0, sizeof set);
        lang = LANG_EN;
        app_init();
        CHECK(lang == LANG_FR && theme == 1u && g_font == FN_DOUCE, "9. settings of 0.2: language %u theme %u font %u (want FR, 1, "
              "DOUCE)", lang, theme, g_font);
        memset(host_settings, 0, sizeof host_settings);
        memset(&set, 0, sizeof set);
        lang = LANG_EN;
        app_init();
        CHECK(lang == LANG_EN && theme == 0u && g_font == FN_DOUCE, "9. a new FM-1: language %u theme %u font %u", lang, theme,
              g_font);
        g_font_set(FN_8BIT);
        set_changed();
        settings_save(&set, sizeof set);
        g_font_set(FN_BASE);
        app_init();
        CHECK(g_font == FN_8BIT, "9. the font chosen did not come back (%u)", g_font);
        printf("9. settings: 0.2's keep FR and the theme, font DOUCE; new: EN, DOUCE; a choice is kept\n");
    }
    /* 10. a copy of a kit: each key's level, tune, pan and sends (the hits are played through the whole mixer) */
    {
        typedef struct { double l, r, tail; uint32_t h; } kres_t;
        kres_t base, cp, lv0, lv6, tu, pl, pr, ec, rv;
        kres_t *rs[9] = {&base, &cp, &lv0, &lv6, &tu, &pl, &pr, &ec, &rv};
        uint32_t c, b;
        for (c = 0; c < 9u; c++) {
            kres_t *r = rs[c];
            fresh();
            sound_preset(4, preset_named(E_KIT, 0));
            prj.snd[4].p[P_PAN] = 0;
            prj.snd[4].p[P_ECHO] = 0;
            prj.snd[4].p[P_VERB] = 0;
            if (c) {                            /* copy 0 of the kit, ACOUSTIC's, with key 3 (a snare) changed */
                prj.ckit[0].used = 1;
                prj.ckit[0].base = 0;
                prj.snd[4].p[P_KIT] = (int8_t)NKIT;
                if (c == 2u) prj.ckit[0].lvl[2] = -12;
                if (c == 3u) prj.ckit[0].lvl[2] = -6;
                if (c == 4u) prj.ckit[0].tune[2] = 12;
                if (c == 5u) prj.ckit[0].pan[2] = -7;
                if (c == 6u) prj.ckit[0].pan[2] = 7;
                if (c == 7u) prj.ckit[0].echo[2] = 15;
                if (c == 8u) prj.ckit[0].verb[2] = 15;
            }
            r->l = r->r = r->tail = 0;
            r->h = 2166136261u;
            ev_push(EV_ON, 4, 3, 15, 0, 0);    /* drum 3 (the snare) */
            for (b = 0; b < 200u; b++) {
                uint32_t i;
                block();
                for (i = 0; i < BLK; i++) {
                    double l = out[2u * i], rr = out[2u * i + 1u];
                    r->l += l * l;
                    r->r += rr * rr;
                    if (b >= 40u) r->tail += l * l + rr * rr;
                    r->h = (r->h ^ (uint32_t)out[2u * i]) * 16777619u;
                }
            }
        }
        CHECK(base.l > 1e9, "10. the snare is silent (%g)", base.l);
        CHECK(cp.l > base.l * 0.97 && cp.l < base.l * 1.03 && cp.r > base.r * 0.97 && cp.r < base.r * 1.03, "10. a copy with every key as it is does not sound as the factory kit (%g, %g)", cp.l, base.l);   /* (the noise runs on from the last hit: not bit for bit) */
        CHECK(lv0.l + lv0.r < (base.l + base.r) * 0.001, "10. level -12: not silent (%g of %g)", lv0.l + lv0.r, base.l + base.r);
        CHECK(lv6.l + lv6.r < (base.l + base.r) * 0.45 && lv6.l + lv6.r > (base.l + base.r) * 0.1, "10. level -6: not about a quarter of the power (%g of %g)", lv6.l + lv6.r, base.l + base.r);
        CHECK(tu.l < base.l * 0.9 || tu.l > base.l * 1.1, "10. tune +12: it sounds the same (%g, %g)", tu.l, base.l);
        CHECK(base.l > base.r * 0.9 && base.l < base.r * 1.1, "10. the track at the centre is not balanced (%g, %g)", base.l, base.r);
        CHECK(pl.l > pl.r * 4.0, "10. key pan -7: not on the left (%g, %g)", pl.l, pl.r);
        CHECK(pr.r > pr.l * 4.0, "10. key pan +7: not on the right (%g, %g)", pr.l, pr.r);
        CHECK(ec.tail > base.tail * 1.5, "10. key echo 15: the tail is not more than the kit's (%g, %g)", ec.tail, base.tail);
        CHECK(rv.tail > base.tail * 1.2, "10. key reverb 15: the tail is not more than the kit's (%g, %g)", rv.tail, base.tail);
        printf("10. a copy of a kit: a key's level, tune, pan, echo and reverb: %s\n", fails ? "NO" : "ok");
    }
    /* 11. a factory sample: its loop, ALIAS and edit start again with the sound, an edit shows the '*', a chop sound has its markers, a loop sound LOOP on */
    {
        uint32_t k, worm = 0, organ = 0;
        for (k = 0; k < NPRESET; k++) {
            if (!strcmp(PRESETS[k].name[0], "WORM")) worm = k;
            if (!strcmp(PRESETS[k].name[0], "ORGAN")) organ = k;
        }
        CHECK(worm && organ, "11. WORM and ORGAN are factory sounds");
        fresh();
        sound_preset(2, preset_first(E_SAMPLE));
        CHECK(sound_is_preset(2), "11. a factory sound just chosen has a star");
        prj.snd[2].pad = 4u;                    /* LOOP on, as a user sets it */
        CHECK(!sound_is_preset(2), "11. a loop set by hand: no '*'");
        prj.sed[2].gain = 9000; prj.sed[2].start = 100; prj.sed[2].rev = 1;
        sound_preset(2, preset_first(E_SAMPLE) + 1u);
        CHECK(sound_is_preset(2) && prj.snd[2].pad == 0 && prj.sed[2].gain == 0 && prj.sed[2].start == 0 && !prj.sed[2].rev, "11. another factory sound: the loop and the edit start again (pad %u, loop start %u)", prj.snd[2].pad, prj.sed[2].gain);
        sound_preset(2, organ);
        CHECK(sound_is_preset(2) && ((prj.snd[2].pad >> 2) & 3u) == 1u, "11. ORGAN: LOOP on (pad %u)", prj.snd[2].pad);
        prj.sed[2].end = 50000;
        CHECK(!sound_is_preset(2), "11. an edit of the end: '*'");
        sound_preset(2, worm);
        CHECK(sound_is_preset(2) && prj.sed[2].manual && sed_n(&prj.sed[2]) == 5 && prj.sed[2].sl[0] == 0 && prj.sed[2].sl[1] > 8000u && prj.snd[2].p[P_SMODE] == 0 && note_mode(2) == NM_SLICE,
              "11. WORM: a chop sound, %u slices, markers from 0", sed_n(&prj.sed[2]));
        sound_preset(2, preset_first(E_SAMPLE));
        CHECK(!prj.sed[2].manual && sed_n(&prj.sed[2]) == 16 && sound_is_preset(2) && prj.snd[2].p[P_SMODE] == 1, "11. back to a note sound with 16 even slices");
        printf("11. a factory sample: loop and edit start again, the star, WORM's markers: %s\n", fails ? "NO" : "ok");
    }
    /* 12. DIGIDRUM: the factory sounds played as a kit: each key sounds, sits where an acoustic kit does, the hats choke, a copy keeps the mix */
    {
        typedef struct { double l, r, tail; } dres_t;
        dres_t res[16], one, cp, dec;
        uint32_t c, b, key, dig = 0, k;
        double sl = 0, sr_ = 0;
        for (k = 0; k < NPRESET; k++)
            if (PRESETS[k].engine == E_DIGI) dig = k;
        CHECK(dig, "12. DIGIDRUM is a factory preset");
        for (c = 0; c < 19u; c++) {
            dres_t *r = c < 16u ? &res[c] : c == 16u ? &one : c == 17u ? &cp : &dec;
            fresh();
            sound_preset(4, dig);
            prj.snd[4].p[P_PAN] = 0;
            prj.snd[4].p[P_ECHO] = 0;
            prj.snd[4].p[P_VERB] = 0;
            key = c < 16u ? c : 0u;
            if (c == 17u) { prj.dkit[0].used = 1; prj.snd[4].p[P_KIT] = 1; }
            if (c == 18u) prj.snd[4].p[P_DECAY] = -6;
            if (c == 18u) key = 9;                  /* (the ride: a long sound) */
            r->l = r->r = r->tail = 0;
            ev_push(EV_ON, 4, key + 1u, 15, 0, 0);
            for (b = 0; b < 160u; b++) {
                uint32_t i;
                block();
                for (i = 0; i < BLK; i++) {
                    double l = out[2u * i], rr = out[2u * i + 1u];
                    r->l += l * l;
                    r->r += rr * rr;
                    if (b >= 60u) r->tail += l * l + rr * rr;
                }
            }
        }
        for (c = 0; c < 16u; c++)
            CHECK(res[c].l + res[c].r > 1e8, "12. key %u is silent (%g)", c + 1u, res[c].l + res[c].r);
        CHECK(res[4].l > res[4].r * 3.0, "12. the closed hat sits left (%g, %g)", res[4].l, res[4].r);
        CHECK(res[9].r > res[9].l * 3.0, "12. the ride sits right (%g, %g)", res[9].l, res[9].r);
        CHECK(res[0].l > res[0].r * 0.9 && res[0].l < res[0].r * 1.1, "12. the kick is in the middle (%g, %g)", res[0].l, res[0].r);
        sl = res[7].l / (res[7].r + 1.0); sr_ = res[6].l / (res[6].r + 1.0);
        CHECK(sl > 2.0 && sr_ < 0.5, "12. the high tom is left, the low tom right (%g, %g)", sl, sr_);
        CHECK(res[6].l + res[6].r != res[7].l + res[7].r && res[7].l + res[7].r != res[11].l + res[11].r, "12. the three toms are not the same sound");
        CHECK(cp.l > one.l * 0.97 && cp.l < one.l * 1.03 && cp.r > one.r * 0.97 && cp.r < one.r * 1.03, "12. a copy with every key as it is: not as the kit (%g, %g)", cp.l, one.l);
        CHECK(res[9].tail > 1e6 && dec.tail < res[9].tail * 0.3, "12. DECAY below 0 does not shorten the ride (%g, %g)", dec.tail, res[9].tail);
        /* the hats choke: closed over open stops the open */
        fresh();
        sound_preset(4, dig);
        ev_push(EV_ON, 4, 6, 15, 0, 0);
        for (b = 0; b < 20u; b++) block();
        ev_push(EV_ON, 4, 5, 15, 0, 0);
        for (b = 0; b < 30u; b++) block();
        {
            uint32_t j, open_on = 0;
            for (j = 0; j < NDV; j++)
                if (drum[4][j].on && drum[4][j].drum == 5u) open_on = 1;
            CHECK(!open_on, "12. the closed hat did not choke the open one");
        }
        printf("12. DIGIDRUM: every key sounds, the kit sits as an acoustic one, hats choke, a copy keeps the mix: %s\n", fails ? "NO" : "ok");
    }
    /* 13. the track's effect: a filter's cutoff in eighths (the fine knob), and the cell commands FXT, FXA, FXB, FXM */
    {
        double pw[8], lo, hi;
        uint32_t c, b, i, st0;
        CHECK(fxa_q3(7, FXT_LPF) == 56 && fxa_q3(0x47, FXT_LPF) == 60 && fxa_q3(0x47, FXT_DIST) == 56 && fxa_q3(15, FXT_LPF) == 120 && fxa_q3(0x7F, FXT_LPF) == 120,
              "13. A in eighths: 7 -> %d, fine 4 -> %d, a distortion ignores the fine part (%d), 15 -> %d, 127 -> %d", fxa_q3(7, FXT_LPF), fxa_q3(0x47, FXT_LPF), fxa_q3(0x47, FXT_DIST), fxa_q3(15, FXT_LPF), fxa_q3(0x7F, FXT_LPF));
        /* the cutoff opens a step at a time: a saw through a low-pass is louder the higher it is set (each eighth of the first step) */
        for (c = 0; c < 8u; c++) {
            static const int8_t A[8] = {0x00, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70};   /* 0 and 0..7 eighths */
            fresh();
            prj.snd[3].engine = E_WAVE; prj.snd[3].p[P_S0] = 1;   /* (a saw: the same harmonics every run) */
            prj.snd[3].p[P_ATT] = 0; prj.snd[3].p[P_SUS] = 15; prj.snd[3].p[P_VOL] = 15; prj.snd[3].p[P_VERB] = 0;
            prj.snd[3].p[P_FXT] = FXT_LPF; prj.snd[3].p[P_FXA] = A[c]; prj.snd[3].p[P_FXB] = 0; prj.snd[3].p[P_FXM] = 15;
            ev_push(EV_ON, 3, 48, 15, 0, 0);
            pw[c] = 0;
            for (b = 0; b < 60u; b++) {
                block();
                if (b >= 20u) for (i = 0; i < BLK; i++) pw[c] += (double)out[2u * i] * out[2u * i] + (double)out[2u * i + 1u] * out[2u * i + 1u];
            }
        }
        for (c = 1; c < 8u; c++)
            CHECK(pw[c] >= pw[c - 1u] * 0.999, "13. cutoff 0 and %u eighths is not louder than %u (%g, %g)", c, c - 1u, pw[c], pw[c - 1u]);
        CHECK(pw[7] > pw[0] * 1.02, "13. the eight fine steps make no difference (%g, %g)", pw[0], pw[7]);
        /* the cell commands: FXT low-pass + FXA low, from row 0; FXT 10 puts the sound's own back; a stop clears them */
        for (c = 0; c < 3u; c++) {
            fresh();
            prj.snd[3].engine = E_WAVE; prj.snd[3].p[P_S0] = 1;   /* (a saw: the same harmonics every run) */
            prj.snd[3].p[P_ATT] = 0; prj.snd[3].p[P_SUS] = 15; prj.snd[3].p[P_VOL] = 15; prj.snd[3].p[P_VERB] = 0;
            prj.snd[3].p[P_FXT] = FXT_OFF; prj.snd[3].p[P_FXA] = 15; prj.snd[3].p[P_FXB] = 0; prj.snd[3].p[P_FXM] = 15;
            prj.pat[0].len = 16;
            prj.pat[0].c[0][3].note = 48; prj.pat[0].c[0][3].vol = 15;
            if (c == 1u) { prj.pat[0].c[0][3].fx = FX_FXT; prj.pat[0].c[0][3].fxv = FXT_LPF; prj.pat[0].c[0][3].fx2 = FX_FXA; prj.pat[0].c[0][3].fxv2 = 0; }
            if (c == 2u) { prj.pat[0].c[0][3].fx = FX_FXT; prj.pat[0].c[0][3].fxv = FXT_LPF; prj.pat[0].c[0][3].fx2 = FX_FXA; prj.pat[0].c[0][3].fxv2 = 0;
                           prj.pat[0].c[2][3].fx = FX_FXM; prj.pat[0].c[2][3].fxv = 0; }   /* (row 3: the mix to 0, the filter is out of the sound) */
            start();
            pw[c] = 0;
            st0 = 0;
            for (b = 0; b < 150u; b++) {
                block();
                if (b == 30u) st0 = tk[3].fxo;
                if (b >= 100u) for (i = 0; i < BLK; i++) pw[c] += (double)out[2u * i] * out[2u * i] + (double)out[2u * i + 1u] * out[2u * i + 1u];
            }
            if (c == 1u) CHECK(st0 == 3u && tk[3].fxo_t == FXT_LPF && tk[3].fxo_a == 0, "13. FXT and FXA are set on the track (flags %u, type %u, A %u)", st0, tk[3].fxo_t, tk[3].fxo_a);
            sq_req = 2;
            block();
            CHECK(tk[3].fxo == 0, "13. a stop leaves the track's effect set (flags %u)", tk[3].fxo);
        }
        lo = pw[1]; hi = pw[0];
        CHECK(lo < hi * 0.5, "13. FXT low-pass + FXA 0: not darker than the plain sound (%g against %g)", lo, hi);
        CHECK(pw[2] > lo * 1.5, "13. FXM 0 later in the pattern: the filter is still in the sound (%g against %g)", pw[2], lo);
        fresh();
        prj.snd[3].p[P_FXT] = FXT_DIST;
        tk[3].fxo = 15; tk[3].fxo_t = FXT_LPF;
        prj.pat[0].c[0][3].fx = FX_FXT; prj.pat[0].c[0][3].fxv = 10;
        start();
        block();
        CHECK(tk[3].fxo == 0, "13. FXT 10 (the sound's own) leaves some of the cells' settings on the track (flags %u)", tk[3].fxo);
        sq_req = 2;
        block();
        /* the knob: a slow click an eighth, a quick spin a whole step; the other effects 0..15; the cells' text */
        fresh();
        prj.snd[3].p[P_FXT] = FXT_LPF; prj.snd[3].p[P_FXA] = 0;
        fm1_ms = 100000u; fxa_turn(3, 1);
        CHECK(prj.snd[3].p[P_FXA] == 0x10, "13. one slow click: A %d (want 0x10, an eighth)", prj.snd[3].p[P_FXA]);
        fm1_ms += 200u; fxa_turn(3, 1);
        fm1_ms += 200u; fxa_turn(3, -2);
        CHECK(prj.snd[3].p[P_FXA] == 0, "13. +1, +1, -2 slow clicks: A %d (want 0)", prj.snd[3].p[P_FXA]);
        fm1_ms += 10u; fxa_turn(3, 1);
        CHECK(prj.snd[3].p[P_FXA] == 1, "13. a quick spin: A %d (want a whole step, 1)", prj.snd[3].p[P_FXA]);
        for (i = 0; i < 40u; i++) { fm1_ms += 10u; fxa_turn(3, 1); }
        CHECK(prj.snd[3].p[P_FXA] == 15, "13. the knob stops at 15.0: A %d", prj.snd[3].p[P_FXA]);
        prj.snd[3].p[P_FXT] = FXT_DIST; prj.snd[3].p[P_FXA] = 0x45;
        fm1_ms += 200u; fxa_turn(3, 1);
        CHECK(prj.snd[3].p[P_FXA] == 6, "13. another effect: A %d (want 6: whole steps, no fine part)", prj.snd[3].p[P_FXA]);
        fx_text(3, FX_FXA, 60, got);
        CHECK(!strcmp(got, "7.5"), "13. the cell's A 60 reads '%s' (want 7.5)", got);
        fx_text(3, FX_FXA, 120, got);
        CHECK(!strcmp(got, "15.0"), "13. the cell's A 120 reads '%s' (want 15.0)", got);
        fx_text(3, FX_FXT, 10, got);
        CHECK(!strcmp(got, "SND"), "13. FXT 10 reads '%s' (want SND)", got);
        fx_text(3, FX_FXT, 0, got);
        CHECK(!strcmp(got, "OFF"), "13. FXT 0 reads '%s' (want OFF)", got);
        fx_text(3, FX_FXT, 1, got);
        CHECK(!strcmp(got, "LPF"), "13. FXT 1 reads '%s' (want LPF)", got);
        {
            cell_t cc;
            memset(&cc, 0, sizeof cc);
            cc.note = 60; cc.vol = 12; cc.fx = FX_FXA; cc.fxv = 60;
            fm1_ms += 200u; cell_turn(&cc, 0, 3, 3, 1, 0, 0, 0);
            CHECK(cc.fxv == 61, "13. a slow click on the cell's A: %u (want 61)", cc.fxv);
            fm1_ms += 10u; cell_turn(&cc, 0, 3, 3, 1, 0, 0, 0);
            CHECK(cc.fxv == 69, "13. a quick one: %u (want 69)", cc.fxv);
            cc.fxv = 119;
            fm1_ms += 10u; cell_turn(&cc, 0, 3, 3, 1, 0, 0, 0);
            CHECK(cc.fxv == 120, "13. the cell's A stops at 120: %u", cc.fxv);
        }
        printf("13. the cutoff in eighths and the FXT, FXA, FXB, FXM commands: %s\n", fails ? "NO" : "ok");
    }
    /* 14. POLY and CHD (PULSE, WAVE): each voice has its own envelope; an OFF releases all; the chord's notes are voices; a noise track has none */
    {
        uint32_t b, j, guard, set, a_end, b_alive, t3 = 3u;
        uint32_t poly;
        double mono_pw = 0, poly_pw = 0;
        /* a slow attack: the older note is further up its envelope than the newer one */
        for (poly = 1; poly <= 2u; poly++) {
            fresh();
            prj.snd[t3].engine = E_WAVE; prj.snd[t3].p[P_S0] = 1;
            prj.snd[t3].p[P_ATT] = 10; prj.snd[t3].p[P_DEC] = 0; prj.snd[t3].p[P_SUS] = 15; prj.snd[t3].p[P_REL] = 8;
            prj.snd[t3].p[P_VOL] = 15; prj.snd[t3].p[P_VERB] = 0; prj.snd[t3].p[P_FXT] = FXT_OFF;
            prj.snd[t3].pad = (uint8_t)((poly - 1u) << 4);
            ev_push(EV_ON, t3, 48, 15, 0, 0);
            for (b = 0; b < 40u; b++) block();
            ev_push(EV_ON, t3, 55, 15, 0, 0);
            block();
            if (poly == 1u)
                CHECK(!xv[t3][0].stage && !xv[t3][1].stage, "14. POLY 1: a second note leaves a voice behind (%u)", xv[t3][0].stage);
            else {
                CHECK(xv[t3][0].stage && xv[t3][0].pit == 48 * 256, "14. POLY 2: the first note does not go on (stage %u, pitch %d)", xv[t3][0].stage, xv[t3][0].pit);
                CHECK(xv[t3][0].env > tk[t3].env + 6000, "14. POLY 2: the older voice is not further up its own envelope (%d against %d)", xv[t3][0].env, tk[t3].env);
            }
            for (b = 0; b < 30u; b++) block();
            ev_push(EV_OFF, t3, 55, 0, 0, 0);
            block();
            if (poly == 2u)
                CHECK(xv[t3][0].stage == 4u && tk[t3].stage == 4u, "14. an OFF releases every voice (stages %u and %u)", xv[t3][0].stage, tk[t3].stage);
            for (b = 0, guard = 0; guard++ < 1500u && (tk[t3].stage || xv[t3][0].stage || xv[t3][0].amp); b++) block();
            CHECK(!tk[t3].stage && !xv[t3][0].stage, "14. POLY %u: the voices never end (%u, %u)", poly, tk[t3].stage, xv[t3][0].stage);
        }
        /* short decaying sounds: the first note ends by itself while the second still sounds */
        fresh();
        prj.snd[t3].engine = E_PULSE; prj.snd[t3].p[P_S0] = 2;
        prj.snd[t3].p[P_ATT] = 0; prj.snd[t3].p[P_DEC] = 8; prj.snd[t3].p[P_SUS] = 0; prj.snd[t3].p[P_REL] = 4;
        prj.snd[t3].p[P_VOL] = 15; prj.snd[t3].p[P_VERB] = 0; prj.snd[t3].p[P_FXT] = FXT_OFF;
        prj.snd[t3].pad = 3u << 4;              /* POLY 4 */
        ev_push(EV_ON, t3, 48, 15, 0, 0);
        for (b = 0; b < 20u; b++) block();
        ev_push(EV_ON, t3, 52, 15, 0, 0);
        block();
        CHECK(xv[t3][0].stage, "14. POLY 4: the first short note is not a voice of its own");
        a_end = 0; b_alive = 0;
        for (b = 0; b < 800u; b++) {
            block();
            if (!a_end && !xv[t3][0].stage) { a_end = b + 1u; b_alive = tk[t3].stage != 0; }
        }
        CHECK(a_end && b_alive, "14. the first short note ends (block %u) while the second still has its envelope (%u)", a_end, b_alive);
        /* CHD: a chord is three voices at their own pitches; POLY 1 plays it too */
        fresh();
        prj.snd[t3].engine = E_PULSE; prj.snd[t3].p[P_S0] = 2;
        prj.snd[t3].p[P_ATT] = 0; prj.snd[t3].p[P_SUS] = 15; prj.snd[t3].p[P_VOL] = 15; prj.snd[t3].p[P_REL] = 4;
        prj.snd[t3].pad = 0;
        ev_push(EV_ON, t3, 48, 15, FX_CHD, 0);  /* MAJ */
        block();
        set = 0;
        for (j = 0; j < 3u; j++)
            if (xv[t3][j].stage) set++;
        CHECK(set == 2u && xv[t3][0].pit == (48 + 4) * 256 && xv[t3][1].pit == (48 + 7) * 256, "14. CHD MAJ: %u voices, pitches %d and %d (want 2, 52 and 55 notes)", set, xv[t3][0].pit / 256, xv[t3][1].pit / 256);
        ev_push(EV_ON, t3, 48, 15, FX_CHD, 5);  /* 7: four notes */
        for (b = 0; b < 4u; b++) block();
        set = 0;
        for (j = 0; j < 3u; j++)
            if (xv[t3][j].stage) set++;
        CHECK(set == 3u, "14. CHD 7: %u voices besides the track's (want 3)", set);
        {
            int32_t pk = 0, pk1 = 0;
            for (b = 0, poly_pw = 0; b < 60u; b++) {
                uint32_t i;
                block();
                if (b >= 20u) for (i = 0; i < BLK; i++) {
                    int32_t a = out[2u * i] < 0 ? -out[2u * i] : out[2u * i];
                    poly_pw += (double)out[2u * i] * out[2u * i] + (double)out[2u * i + 1u] * out[2u * i + 1u];
                    if (a > pk) pk = a;
                }
            }
            fresh();                                /* the same note alone: its peak */
            prj.snd[t3].engine = E_PULSE; prj.snd[t3].p[P_S0] = 2;
            prj.snd[t3].p[P_ATT] = 0; prj.snd[t3].p[P_SUS] = 15; prj.snd[t3].p[P_VOL] = 15; prj.snd[t3].p[P_REL] = 4;
            ev_push(EV_ON, t3, 48, 15, 0, 0);
            for (b = 0; b < 60u; b++) {
                uint32_t i;
                block();
                if (b >= 20u) for (i = 0; i < BLK; i++) { int32_t a = out[2u * i] < 0 ? -out[2u * i] : out[2u * i]; if (a > pk1) pk1 = a; }
            }
            CHECK(pk < pk1 * 2 + pk1 / 2, "14. a four-note chord peaks at %d, a single note at %d (more than 2.5 times)", pk, pk1);
            ev_push(EV_ON, t3, 48, 15, FX_CHD, 5);
            for (b = 0; b < 4u; b++) block();
        }
        mono_pw = 0;
        CHECK(poly_pw > 1e9, "14. a chord is silent (%g)", poly_pw);
        ev_push(EV_OFF, t3, 48, 0, 0, 0);
        for (b = 0, guard = 0; guard++ < 1500u && (tk[t3].stage || xv[t3][0].stage || xv[t3][1].stage || xv[t3][2].stage); b++) block();
        CHECK(!xv[t3][0].stage && !xv[t3][1].stage && !xv[t3][2].stage, "14. the chord's voices never end");
        /* a chord does not hang: with POLY 1 the next note stops its notes; with POLY 2 the notes before stay (as notes held) */
        for (poly = 1; poly <= 2u; poly++) {
            uint32_t n_live = 0;
            fresh();
            prj.snd[t3].engine = E_PULSE; prj.snd[t3].p[P_S0] = 2;
            prj.snd[t3].p[P_ATT] = 0; prj.snd[t3].p[P_SUS] = 15; prj.snd[t3].p[P_VOL] = 15; prj.snd[t3].p[P_REL] = 8;
            prj.snd[t3].pad = (uint8_t)((poly - 1u) << 4);
            ev_push(EV_ON, t3, 48, 15, FX_CHD, 5);   /* a four-note chord */
            for (b = 0; b < 6u; b++) block();
            ev_push(EV_ON, t3, 60, 15, 0, 0);        /* the next note, no chord */
            for (b = 0; b < 3u; b++) block();
            for (j = 0; j < 3u; j++)
                if (xv[t3][j].stage || xv[t3][j].amp) n_live++;
            if (poly == 1u) CHECK(n_live == 0u, "14. POLY 1: the chord hangs after the next note (%u voices still sound)", n_live);
            else CHECK(n_live >= 2u, "14. POLY 2: the notes held before are gone (%u voices)", n_live);
            ev_push(EV_ON, t3, 64, 15, FX_CHD, 0);   /* a smaller chord after a bigger one */
            ev_push(EV_ON, t3, 67, 15, FX_CHD, 2);
            for (b = 0; b < 3u; b++) block();
            n_live = 0;
            for (j = 0; j < 3u; j++)
                if (xv[t3][j].stage) n_live++;
            if (poly == 1u) CHECK(n_live == 1u, "14. POLY 1: a chord of two notes after a chord of four leaves %u extra voices (want 1)", n_live);
        }
        /* NOISE has no voices; the page and the stored value */
        fresh();
        prj.snd[t3].engine = E_NOISE;
        prj.snd[t3].pad = 3u << 4;
        ev_push(EV_ON, t3, 48, 15, FX_CHD, 0);
        ev_push(EV_ON, t3, 50, 15, 0, 0);
        for (b = 0; b < 4u; b++) block();
        CHECK(!xv[t3][0].stage && !xv[t3][1].stage && !xv[t3][2].stage, "14. NOISE: a chord or a second note made voices");
        CHECK(sp_n(t3) == 6u && sp_n(0) == 7u && sp_at(0, 2) == SP_POLY, "14. the POLY page: PULSE 7 pages with POLY third (%u, %u), NOISE %u", sp_n(0), sp_at(0, 2), sp_n(t3));
        prj.snd[0].engine = E_PULSE; prj.snd[0].pad = 0;
        { uint32_t pn = SND_POLY(0); fresh(); prj.snd[0].engine = E_PULSE; page = PG_SOUND; cur_trk = 0; snd_page = 2; knob(0, 5); pn = SND_POLY(0);
          CHECK(pn == 4u, "14. the POLY knob: %u (want 4)", pn);
          knob(0, -9); CHECK(SND_POLY(0) == 1u, "14. the POLY knob down: %u (want 1)", SND_POLY(0)); }
        fx_text(0, FX_CHD, 1, got);
        CHECK(!strcmp(got, "MIN"), "14. CHD 1 reads '%s' (want MIN)", got);
        printf("14. POLY and CHD: voices with their own envelopes, a chord, OFF releases all: %s\n", fails ? "NO" : "ok");
    }
    /* 15. the MODE knob of a SAMPLE track: NOTES, SLICE ALL, then the length of a hit (1/4 .. 12 slices) */
    {
        static uint8_t big2[140000];
        smpv_t *v;
        uint32_t n, w, l;
        static const uint32_t Q[11] = {1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48};
        for (n = 0; n < sizeof big2; n++) big2[n] = (uint8_t)(n * 7u);
        usr_hdr[1].magic = USR_MAGIC; usr_hdr[1].len = sizeof big2; usr_hdr[1].rate = 22050; usr_hdr[1].name[0] = 'B'; usr_hdr[1].name[1] = 0;
        usr_data[1] = big2;
        fresh();
        prj.snd[5].engine = E_SAMPLE;
        prj.snd[5].p[P_SRC] = 1; prj.snd[5].p[P_SMODE] = 0; prj.snd[5].p[P_LEN] = 11; prj.snd[5].p[P_FIT] = 0; prj.snd[5].p[P_STUNE] = 0;
        sed_reset(&prj.sed[5]);
        sed_fix(&prj.sed[5]);
        CHECK(smode_pos(5) == 1, "15. SLICES with LENGTH ALL stands at position %d (want 1: SLICE ALL)", smode_pos(5));
        w = (uint32_t)sizeof big2 / 16u;
        for (l = 0; l <= 12u; l++) {
            uint32_t want, got;
            prj.snd[5].p[P_LEN] = (int8_t)l;
            ev_push(EV_ON, 5, 1, 12, 0, 0);       /* slice 1 */
            block();
            v = &smp[5][smp_next[5] ^ 1u];
            got = (v->hi - v->lo) >> SMP_Q;
            want = l == 12u ? (uint32_t)sizeof big2 - 2u - (v->lo >> SMP_Q) : l == 11u ? w : (uint32_t)(((uint64_t)Q[l] * sizeof big2) / 64u);   /* END: from the hit's start to the end of the sample */
            if (want > sizeof big2) want = (uint32_t)sizeof big2;
            CHECK(got + 4u >= want && got <= want + 4u, "15. LENGTH %u: a hit of %u frames (want %u)", l, got, want);
            ev_push(EV_ALLOFF, 0, 0, 0, 0, 0);
            block();
        }
        prj.snd[5].p[P_LEN] = 12;               /* END from a later slice: the hit starts there and runs to the end of the sample */
        ev_push(EV_ON, 5, 4, 12, 0, 0);
        block();
        v = &smp[5][smp_next[5] ^ 1u];
        CHECK((v->lo >> SMP_Q) > 0u && (v->hi >> SMP_Q) + 2u >= (uint32_t)sizeof big2, "15. END from a later slice: %u to %u of %u", v->lo >> SMP_Q, v->hi >> SMP_Q, (uint32_t)sizeof big2);
        ev_push(EV_ALLOFF, 0, 0, 0, 0, 0);
        block();
        /* the knob walks NOTES, ALL, 1/4 ... 12 and stops at both ends */
        prj.snd[5].p[P_SMODE] = 0; prj.snd[5].p[P_LEN] = 11;
        smode_turn(5, -1);
        CHECK(prj.snd[5].p[P_SMODE] == 1 && smode_pos(5) == 0, "15. one down from SLICE ALL is NOTES (mode %d)", prj.snd[5].p[P_SMODE]);
        smode_turn(5, -5);
        CHECK(smode_pos(5) == 0, "15. NOTES is the end of the knob");
        smode_turn(5, 1);
        CHECK(prj.snd[5].p[P_SMODE] == 0 && prj.snd[5].p[P_LEN] == 11 && smode_pos(5) == 1, "15. one up from NOTES: SLICE ALL (len %d)", prj.snd[5].p[P_LEN]);
        smode_turn(5, 1);
        CHECK(prj.snd[5].p[P_LEN] == 0 && smode_pos(5) == 2, "15. then 1/4 (len %d)", prj.snd[5].p[P_LEN]);
        smode_text(5, got);
        CHECK(strstr(got, "1/4") != NULL, "15. the card reads '%s'", got);
        smode_turn(5, 10);
        CHECK(prj.snd[5].p[P_LEN] == 10 && smode_pos(5) == 12, "15. 12 slices (len %d)", prj.snd[5].p[P_LEN]);
        smode_text(5, got);
        CHECK(strstr(got, "12") != NULL, "15. 12 reads '%s'", got);
        smode_turn(5, 30);
        CHECK(prj.snd[5].p[P_LEN] == 12 && smode_pos(5) == 13, "15. the top: END (len %d)", prj.snd[5].p[P_LEN]);
        smode_text(5, got);
        CHECK(strstr(got, "END") != NULL, "15. END reads '%s'", got);
        usr_data[1] = 0;
        usr_hdr[1].len = 0;
        printf("15. the MODE knob: NOTES, SLICE ALL, 1/4 to 12 slices, each hit's length: %s\n", fails ? "NO" : "ok");
    }
    /* 16. GATE: a note lets go by itself after its time (the POLY page's, or the cell's); each voice has its own time; a chop hit gets this length */
    {
        uint32_t t3 = 3u, b, nb_row, j, rel_ok;
        char gt[8];
        nb_row = g_rowlen / BLK;
        for (b = 0; b < 3u; b++) {
            fresh();
            prj.snd[t3].engine = E_PULSE; prj.snd[t3].p[P_S0] = 2;
            prj.snd[t3].p[P_ATT] = 0; prj.snd[t3].p[P_SUS] = 15; prj.snd[t3].p[P_VOL] = 15; prj.snd[t3].p[P_REL] = 8;
            prj.snd[t3].p[P_VERB] = 0; prj.snd[t3].p[P_FXT] = FXT_OFF;
            prj.snd[t3].pad = 6u;                /* GATE 2 rows (bits 0-3), POLY 1 */
            if (b == 0u) {                       /* the sound's gate */
                uint32_t k;
                ev_push(EV_ON, t3, 48, 15, 0, 0);
                for (k = 0; k < nb_row * 3u / 2u; k++) block();
                CHECK(tk[t3].stage && tk[t3].stage < 4u, "16. GATE 2 rows: the note let go early (stage %u at 1.5 rows)", tk[t3].stage);
                for (k = 0; k < nb_row; k++) block();
                CHECK(tk[t3].stage == 4u || tk[t3].stage == 0u, "16. GATE 2 rows: the note still holds at 2.5 rows (stage %u)", tk[t3].stage);
            } else if (b == 1u) {                /* the cell's: one row, over the sound's two */
                uint32_t k;
                ev_push(EV_ON, t3, 48, 15, FX_GATE, 4);
                for (k = 0; k < nb_row * 7u / 10u; k++) block();
                CHECK(tk[t3].stage && tk[t3].stage < 4u, "16. GATE 1 row in the cell: let go early (stage %u at 0.7 rows)", tk[t3].stage);
                for (k = 0; k < nb_row; k++) block();
                CHECK(tk[t3].stage == 4u || tk[t3].stage == 0u, "16. GATE 1 row in the cell: still holds at 1.7 rows (stage %u)", tk[t3].stage);
            } else {                             /* GATE 0 in the cell: no gate, the note holds */
                uint32_t k;
                ev_push(EV_ON, t3, 48, 15, FX_GATE, 0);
                for (k = 0; k < nb_row * 4u; k++) block();
                CHECK(tk[t3].stage && tk[t3].stage < 4u, "16. GATE 0 in the cell: the note let go (stage %u at 4 rows)", tk[t3].stage);
            }
        }
        /* POLY 2: each note ends two rows after its own start */
        fresh();
        prj.snd[t3].engine = E_PULSE; prj.snd[t3].p[P_S0] = 2;
        prj.snd[t3].p[P_ATT] = 0; prj.snd[t3].p[P_SUS] = 15; prj.snd[t3].p[P_VOL] = 15; prj.snd[t3].p[P_REL] = 8;
        prj.snd[t3].p[P_VERB] = 0; prj.snd[t3].p[P_FXT] = FXT_OFF;
        prj.snd[t3].pad = (uint8_t)(6u | (1u << 4));
        ev_push(EV_ON, t3, 48, 15, 0, 0);
        for (b = 0; b < nb_row * 3u / 2u; b++) block();
        ev_push(EV_ON, t3, 55, 15, 0, 0);
        for (b = 0; b < nb_row * 11u / 10u; b++) block();       /* 2.6 rows: the first note's time (2 rows) is over, the second's (3.5) not */
        CHECK(xv[t3][0].stage == 4u || xv[t3][0].stage == 0u, "16. POLY 2 GATE: the older note still holds at 2.6 rows (stage %u)", xv[t3][0].stage);
        CHECK(tk[t3].stage && tk[t3].stage < 4u, "16. POLY 2 GATE: the newer note let go with the older (stage %u)", tk[t3].stage);
        for (b = 0; b < nb_row * 2u; b++) block();
        CHECK(tk[t3].stage == 4u || tk[t3].stage == 0u, "16. POLY 2 GATE: the newer note still holds at 4.6 rows (stage %u)", tk[t3].stage);
        /* a chord: all of its notes, with the cell's gate */
        fresh();
        prj.snd[t3].engine = E_PULSE; prj.snd[t3].p[P_S0] = 2;
        prj.snd[t3].p[P_ATT] = 0; prj.snd[t3].p[P_SUS] = 15; prj.snd[t3].p[P_VOL] = 15; prj.snd[t3].p[P_REL] = 8;
        prj.snd[t3].p[P_VERB] = 0; prj.snd[t3].p[P_FXT] = FXT_OFF;
        prj.snd[t3].pad = 0;
        ev_push(EV_ON, t3, 48, 15, FX_CHD, 5);
        for (b = 0; b < nb_row / 2u; b++) block();
        for (j = 0, rel_ok = 0; j < 3u; j++) rel_ok += xv[t3][j].stage && xv[t3][j].stage < 4u;
        CHECK(rel_ok == 3u, "16. a chord with no gate: %u voices hold (want 3)", rel_ok);
        fresh();
        prj.snd[t3].engine = E_PULSE; prj.snd[t3].p[P_S0] = 2;
        prj.snd[t3].p[P_ATT] = 0; prj.snd[t3].p[P_SUS] = 15; prj.snd[t3].p[P_VOL] = 15; prj.snd[t3].p[P_REL] = 8;
        prj.snd[t3].p[P_VERB] = 0; prj.snd[t3].p[P_FXT] = FXT_OFF;
        prj.snd[t3].pad = 0;
        ev_push(EV_ON, t3, 48, 15, FX_CHD, 5);                   /* (CHD is the first effect: the gate is the track's default here, so use the sound's) */
        prj.snd[t3].pad = 4u;                                    /* GATE 1 row */
        ev_push(EV_ON, t3, 48, 15, FX_CHD, 5);
        for (b = 0; b < nb_row * 3u / 2u; b++) block();
        for (j = 0, rel_ok = 0; j < 3u; j++) rel_ok += xv[t3][j].stage == 0u || xv[t3][j].stage == 4u;
        CHECK(rel_ok == 3u && (tk[t3].stage == 4u || tk[t3].stage == 0u), "16. a chord with GATE 1 row: %u voices let go at 1.5 rows (want 3), main stage %u", rel_ok, tk[t3].stage);
        /* a chop hit: the cell's GATE sets its length (quarter of a row at 22 kHz, the sample's rate, about half as many source frames) */
        {
            static uint8_t big3[140000];
            smpv_t *v;
            uint32_t n, got, want;
            for (n = 0; n < sizeof big3; n++) big3[n] = (uint8_t)(n * 7u);
            usr_hdr[1].magic = USR_MAGIC; usr_hdr[1].len = sizeof big3; usr_hdr[1].rate = 22050; usr_hdr[1].name[0] = 'B'; usr_hdr[1].name[1] = 0;
            usr_data[1] = big3;
            fresh();
            prj.snd[5].engine = E_SAMPLE;
            prj.snd[5].p[P_SRC] = 1; prj.snd[5].p[P_SMODE] = 0; prj.snd[5].p[P_LEN] = 12; prj.snd[5].p[P_FIT] = 0; prj.snd[5].p[P_STUNE] = 0;
            sed_reset(&prj.sed[5]);
            sed_fix(&prj.sed[5]);
            ev_push(EV_ON, 5, 1, 12, 0, 0);          /* END: the whole of it */
            block();
            v = &smp[5][smp_next[5] ^ 1u];
            n = (v->hi - v->lo) >> SMP_Q;
            ev_push(EV_ALLOFF, 0, 0, 0, 0, 0);
            block();
            ev_push(EV_ON, 5, 1, 12, FX_GATE, 4);     /* one row */
            block();
            v = &smp[5][smp_next[5] ^ 1u];
            got = (v->hi - v->lo) >> SMP_Q;
            want = (uint32_t)(((uint64_t)g_rowlen * 22050u) / 44100u);
            CHECK(n > want * 3u && got + 8u >= want && got <= want + 8u, "16. a chop hit with GATE 1 row: %u source frames (want %u; without %u)", got, want, n);
            ev_push(EV_ALLOFF, 0, 0, 0, 0, 0);
            block();
            ev_push(EV_ON, 5, 1, 12, FX_GATE, 0);     /* 0: the MODE's length again */
            block();
            v = &smp[5][smp_next[5] ^ 1u];
            CHECK(((v->hi - v->lo) >> SMP_Q) == n, "16. GATE 0 in a chop: %u frames (want the MODE's %u)", (v->hi - v->lo) >> SMP_Q, n);
            usr_data[1] = 0;
            usr_hdr[1].len = 0;
        }
        /* the cell's text */
        fx_text(0, FX_GATE, 0, gt); CHECK(!strcmp(gt, "OFF"), "16. GATE 0 reads '%s'", gt);
        fx_text(0, FX_GATE, 4, gt); CHECK(!strcmp(gt, "1"), "16. GATE 4 reads '%s'", gt);
        fx_text(0, FX_GATE, 10, gt); CHECK(!strcmp(gt, "2.5"), "16. GATE 10 reads '%s'", gt);
        fx_text(0, FX_GATE, 1, gt); CHECK(!strcmp(gt, ".25"), "16. GATE 1 reads '%s'", gt);
        fx_text(0, FX_GATE, 3, gt); CHECK(!strcmp(gt, ".75"), "16. GATE 3 reads '%s'", gt);
        /* the POLY page: K2 is the gate; the first note held at once starts it at 2 rows; a project keeps it */
        fresh();
        prj.snd[0].engine = E_PULSE; prj.snd[0].pad = 0; page = PG_SOUND; cur_trk = 0; snd_page = 2;
        knob(0, 1);
        CHECK(SND_POLY(0) == 2u && SND_GATE(0) == 6u, "16. POLY 1 to 2: the gate starts at %u (want 6: 2 rows)", SND_GATE(0));
        knob(1, 1);
        CHECK(SND_GATE(0) == 7u && SND_POLY(0) == 2u, "16. the GATE knob up: %u (want 7), POLY %u", SND_GATE(0), SND_POLY(0));
        knob(1, -30);
        CHECK(SND_GATE(0) == 0u && SND_POLY(0) == 2u, "16. the GATE knob down: %u (want 0: OFF), POLY %u", SND_GATE(0), SND_POLY(0));
        knob(0, -3); knob(1, 4);
        CHECK(SND_GATE(0) == 4u && SND_POLY(0) == 1u, "16. a gate at POLY 1: %u, POLY %u", SND_GATE(0), SND_POLY(0));
        printf("16. GATE: a note lets go by itself, its own time per voice, a chop hit's length: %s\n", fails ? "NO" : "ok");
    }
    /* 17. PD: the CZ's phase distortion: eight waves, the DCW from the knob, the envelope and the LFO, the level (DCA) held or shaped, a second line */
    {
        uint32_t t3 = 3u, w, k, n;
        meas_t m0, m1, m2;
        double hfr0, hfr1, seen[8], seenp[8];
        #define PDSETUP() do { fresh(); prj.snd[t3].engine = E_PD; \
            prj.snd[t3].p[P_SHAPE] = 0; prj.snd[t3].p[P_DCW] = 8; prj.snd[t3].p[P_VIB] = 0; prj.snd[t3].p[P_EDCW] = 0; prj.snd[t3].p[P_EDCA] = 15; \
            prj.snd[t3].p[P_DETUNE] = 0; prj.snd[t3].p[P_WAVE2] = 0; prj.snd[t3].p[P_GLIDE] = 0; \
            prj.snd[t3].p[P_ATT] = 0; prj.snd[t3].p[P_DEC] = 0; prj.snd[t3].p[P_SUS] = 15; prj.snd[t3].p[P_REL] = 6; \
            prj.snd[t3].p[P_VOL] = 15; prj.snd[t3].p[P_VERB] = 0; prj.snd[t3].p[P_ECHO] = 0; prj.snd[t3].p[P_FXT] = FXT_OFF; prj.snd[t3].p[P_LFOD] = 0; prj.snd[t3].p[P_LFOA] = 0; \
            prj.snd[t3].p[P_MENVP] = 0; prj.snd[t3].pad = 0; pdx_defaults(t3); } while (0)
        /* the factory sounds */
        for (n = 0, k = 0; k < NPRESET; k++) n += PRESETS[k].engine == E_PD;
        CHECK(n >= 12u && PRESETS[preset_first(E_PD)].engine == E_PD, "17. %u PD sounds (want 12 or more)", n);
        PDSETUP();
        sound_preset(t3, preset_first(E_PD));
        CHECK(prj.snd[t3].engine == E_PD && prj.snd[t3].p[P_DCW] > 0, "17. a PD sound loads: engine %u DCW %d", prj.snd[t3].engine, prj.snd[t3].p[P_DCW]);
        CHECK(sp_n(t3) == 14u, "17. PD has %u pages (want 14)", sp_n(t3));
        /* each wave sounds, and each is another one */
        for (w = 0; w < 8u; w++) {
            PDSETUP();
            prj.snd[t3].p[P_SHAPE] = (int8_t)w; prj.snd[t3].p[P_DCW] = 9;
            ev_push(EV_ON, t3, 48, 15, 0, 0);
            meas(4);
            m0 = meas(12);
            seen[w] = m0.hf / (m0.pw + 1.0);
            seenp[w] = m0.pw;
            CHECK(m0.pk > 3000 && m0.pk < 32767, "17. PD wave %u: peak %d (want something that sounds, no clipping)", w, m0.pk);
        }
        for (w = 1; w < 8u; w++) {
            uint32_t j;
            for (j = 0; j < w; j++)
                CHECK(seen[w] < seen[j] * 0.97 || seen[w] > seen[j] * 1.03 || seenp[w] < seenp[j] * 0.97 || seenp[w] > seenp[j] * 1.03, "17. PD waves %u and %u are the same (%f, %f)", j, w, seen[j], seen[w]);
        }
        /* the DCW bends a sine into the wave: more of the high end as it opens */
        PDSETUP();
        prj.snd[t3].p[P_SHAPE] = 0; prj.snd[t3].p[P_DCW] = 0;
        ev_push(EV_ON, t3, 48, 15, 0, 0);
        meas(4); m0 = meas(12);
        PDSETUP();
        prj.snd[t3].p[P_SHAPE] = 0; prj.snd[t3].p[P_DCW] = 15;
        ev_push(EV_ON, t3, 48, 15, 0, 0);
        meas(4); m1 = meas(12);
        hfr0 = m0.hf / (m0.pw + 1.0); hfr1 = m1.hf / (m1.pw + 1.0);
        CHECK(hfr1 > hfr0 * 3.0, "17. DCW 15 is not much brighter than 0 (%f against %f)", hfr1, hfr0);
        /* ENV>DCW: it opens with the envelope; with a negative amount it closes with it */
        for (k = 0; k < 2u; k++) {
            PDSETUP();
            prj.snd[t3].p[P_SHAPE] = 0; prj.snd[t3].p[P_DCW] = k ? 15 : 1; prj.snd[t3].p[P_EDCW] = (int8_t)(k ? -14 : 14);
            prj.snd[t3].p[P_DEC] = 10; prj.snd[t3].p[P_SUS] = 2; prj.snd[t3].p[P_EDCA] = 0;   /* (the level holds, only the DCW follows the envelope) */
            pdx_env_from_main(t3);   /* (DCW 1's own envelope: the same one) */
            ev_push(EV_ON, t3, 48, 15, 0, 0);
            m0 = meas(3);
            for (n = 0; n < 150u; n++) block();
            m1 = meas(6);
            hfr0 = m0.hf / (m0.pw + 1.0); hfr1 = m1.hf / (m1.pw + 1.0);
            if (k == 0u) CHECK(hfr0 > hfr1 * 1.5, "17. ENV>DCW +14: the start is not brighter than the end (%f, %f)", hfr0, hfr1);
            else CHECK(hfr1 > hfr0 * 1.5, "17. ENV>DCW -14: the end is not brighter than the start (%f, %f)", hfr0, hfr1);
        }
        /* ENV>DCA: 15 follows the envelope; 0 holds the level while the note holds, and the release still ends it */
        for (k = 0; k < 2u; k++) {
            PDSETUP();
            prj.snd[t3].p[P_DEC] = 9; prj.snd[t3].p[P_SUS] = 6; prj.snd[t3].p[P_EDCA] = (int8_t)(k ? 15 : 0);
            ev_push(EV_ON, t3, 48, 15, 0, 0);
            for (n = 0; n < 220u; n++) block();
            m0 = meas(4);
            if (k == 0u) m2 = m0;               /* (the held one) */
            else CHECK(m2.pk > m0.pk * 3 / 2, "17. ENV>DCA 0 does not hold the level (%d against the envelope's %d)", m2.pk, m0.pk);
            ev_push(EV_OFF, t3, 48, 0, 0, 0);
            for (n = 0; n < 1500u && tk[t3].stage; n++) block();
            for (n = 0; n < 4u; n++) block();
            m1 = meas(2);
            CHECK(m1.pk < 40, "17. ENV>DCA %u: the note does not end after its release (peak %d)", k ? 15u : 0u, m1.pk);
        }
        /* the LFO to the DCW: the brightness moves */
        PDSETUP();
        prj.snd[t3].p[P_SHAPE] = 0; prj.snd[t3].p[P_DCW] = 7;
        prj.snd[t3].p[P_LFOD] = LFD_SHAPE; prj.snd[t3].p[P_LFOA] = 15; prj.snd[t3].p[P_LFOR] = 7; prj.snd[t3].p[P_LFOW] = 0;
        ev_push(EV_ON, t3, 48, 15, 0, 0);
        meas(4);
        {
            double lo = 1e9, hi = 0;
            for (n = 0; n < 60u; n++) {
                m0 = meas(2);
                hfr0 = m0.hf / (m0.pw + 1.0);
                if (hfr0 < lo) lo = hfr0;
                if (hfr0 > hi) hi = hfr0;
            }
            CHECK(hi > lo * 1.8, "17. the LFO on the DCW: the brightness stays between %f and %f", lo, hi);
        }
        /* the second line adds to the first, and keeps the level in range */
        PDSETUP();
        prj.snd[t3].p[P_SHAPE] = 0; prj.snd[t3].p[P_DCW] = 12;
        ev_push(EV_ON, t3, 48, 15, 0, 0);
        meas(4); m0 = meas(12);
        PDSETUP();
        prj.snd[t3].p[P_SHAPE] = 0; prj.snd[t3].p[P_DCW] = 12; prj.snd[t3].p[P_WAVE2] = 2; prj.snd[t3].p[P_DETUNE] = 6;
        ev_push(EV_ON, t3, 48, 15, 0, 0);
        meas(4); m1 = meas(12);
        CHECK(m1.pk < 32767 && (m1.hf / m1.pw > m0.hf / m0.pw * 1.1), "17. WAVE 2: the high end does not change (%f, %f) or clips (%d)", m0.hf / m0.pw, m1.hf / m1.pw, m1.pk);
        /* the cell's SHAPE and the texts */
        fx_text(t3, FX_SHAPE, 3, got); CHECK(!strncmp(got, "DBL", 3), "17. SHAPE 3 reads '%s' on PD", got);
        CHECK(!strcmp(ENGINE_NAMES[1][E_PD], "PD"), "17. the engine's name");
        #undef PDSETUP
        printf("17. PD: eight waves, the DCW, ENV>DCW, ENV>DCA, the LFO, a second line: %s\n", fails ? "NO" : "ok");
    }
    /* 18. PD, the other half of the CZ: line 2's interval and level, an ADSR for each of DCW 1, DCO 1, DCW 2, DCO 2 and DCA 2, ring and noise mod, POLY and CHD */
    {
        uint32_t t3 = 3u, n, k, b;
        double f0, a, c;
        meas_t m0, m1;
        #define PD2() do { fresh(); prj.snd[t3].engine = E_PD; \
            prj.snd[t3].p[P_SHAPE] = 0; prj.snd[t3].p[P_DCW] = 0; prj.snd[t3].p[P_VIB] = 0; prj.snd[t3].p[P_EDCW] = 0; prj.snd[t3].p[P_EDCA] = 15; \
            prj.snd[t3].p[P_DETUNE] = 0; prj.snd[t3].p[P_WAVE2] = 1; prj.snd[t3].p[P_GLIDE] = 0; prj.snd[t3].p[P_MENVP] = 0; prj.snd[t3].pad = 0; \
            prj.snd[t3].p[P_ATT] = 0; prj.snd[t3].p[P_DEC] = 0; prj.snd[t3].p[P_SUS] = 15; prj.snd[t3].p[P_REL] = 6; \
            prj.snd[t3].p[P_VOL] = 15; prj.snd[t3].p[P_VERB] = 0; prj.snd[t3].p[P_ECHO] = 0; prj.snd[t3].p[P_FXT] = FXT_OFF; prj.snd[t3].p[P_LFOD] = 0; prj.snd[t3].p[P_LFOA] = 0; \
            pdx_defaults(t3); } while (0)
        #define PDADSR(base, a_, d_, s_, r_) do { prj.pdx[t3][base] = (int8_t)(a_); prj.pdx[t3][(base) + 1] = (int8_t)(d_); prj.pdx[t3][(base) + 2] = (int8_t)(s_); prj.pdx[t3][(base) + 3] = (int8_t)(r_); } while (0)
        /* the pages: every knob of them has a name, a range and a place to live */
        for (k = SP_L2; k <= SP_AMT; k++)
            for (n = 0; n < 4u; n++)
                CHECK(PDESC[E_PD][SP_FIRST[k] + n].name[0] && PDESC[E_PD][SP_FIRST[k] + n].hi > PDESC[E_PD][SP_FIRST[k] + n].lo, "18. page %u knob %u has no descriptor", k, n);
        CHECK(NPARAM + NPDX == 56u && sizeof(project_t) <= SLOT_SIZE, "18. the song: %u bytes of %u", (unsigned)sizeof(project_t), (unsigned)SLOT_SIZE);
        /* INTERVAL: line 2 an octave up sounds at twice the pitch, an octave down at half; at 0 it is on the pitch of line 1 */
        f0 = hz_of(60);
        for (k = 0; k < 3u; k++) {
            PD2();
            prj.pdx[t3][X_INT] = (int8_t)(k == 0u ? 0 : k == 1u ? 12 : -12);
            ev_push(EV_ON, t3, 60, 15, 0, 0);
            meas(6);
            n = capblk(40);
            a = tone(n, f0);
            c = tone(n, k == 2u ? f0 / 2.0 : f0 * 2.0);
            if (k == 0u) CHECK(c < a * 0.02, "18. INTERVAL 0: something sounds an octave up (%g against %g)", c, a);
            else CHECK(c > a * 0.3, "18. INTERVAL %d: the second line is not there (%g against %g)", k == 1u ? 12 : -12, c, a);
        }
        /* LEVEL 2: 0 is silent, 15 full, in between in between */
        {
            double pw[3];
            static const int8_t LV[3] = {0, 7, 15};
            for (k = 0; k < 3u; k++) {
                PD2();
                prj.pdx[t3][X_INT] = 12; prj.pdx[t3][X_LV2] = LV[k];
                ev_push(EV_ON, t3, 60, 15, 0, 0);
                meas(6); n = capblk(40);
                pw[k] = tone(n, f0 * 2.0);
            }
            CHECK(pw[0] < pw[2] * 0.001 && pw[1] > pw[0] * 10.0 && pw[1] < pw[2] * 0.7, "18. LEVEL 2: %g, %g, %g", pw[0], pw[1], pw[2]);
        }
        /* DCA 2: its own envelope for line 2's level (ENV>DCA2 15), against line 2 following the level (0) */
        for (k = 0; k < 2u; k++) {
            double early, late;
            PD2();
            prj.pdx[t3][X_INT] = 12; prj.pdx[t3][X_EDCA2] = (int8_t)(k ? 15 : 0);
            PDADSR(X_DCA2, 0, 8, 0, 4);
            ev_push(EV_ON, t3, 60, 15, 0, 0);
            meas(2); n = capblk(20);
            early = tone(n, f0 * 2.0) / (tone(n, f0) + 1e-9);
            for (b = 0; b < 260u; b++) block();
            n = capblk(20);
            late = tone(n, f0 * 2.0) / (tone(n, f0) + 1e-9);
            if (k) CHECK(early > 0.3 && late < early * 0.1, "18. DCA 2: line 2 does not fade by itself (%g early, %g late)", early, late);
            else CHECK(late > 0.3, "18. ENV>DCA2 0: line 2 fades (%g late)", late);
        }
        /* DCO 1: its envelope bends line 1's pitch (ENV>PIT +12: it starts an octave up and comes down) */
        {
            double ea, la, eb, lb;
            PD2();
            prj.snd[t3].p[P_WAVE2] = 0; prj.snd[t3].p[P_MENVP] = 12;
            PDADSR(X_DCO1, 0, 7, 0, 4);
            ev_push(EV_ON, t3, 60, 15, 0, 0);
            meas(1); n = capblk(16);
            ea = tone(n, f0 * 2.0); eb = tone(n, f0);
            for (b = 0; b < 300u; b++) block();
            n = capblk(20);
            la = tone(n, f0 * 2.0); lb = tone(n, f0);
            CHECK(ea > eb * 1.5 && lb > la * 5.0, "18. DCO 1: the pitch does not come down (early %g|%g, late %g|%g)", ea, eb, la, lb);
        }
        /* DCO 2: the same for line 2: held (sustain 15) it stays an octave up; with a decay it ends in unison with line 1 */
        {
            double ea, eb, la, lb;
            PD2();
            prj.pdx[t3][X_EDCO2] = 12; PDADSR(X_DCO2, 0, 7, 15, 4);
            ev_push(EV_ON, t3, 60, 15, 0, 0);
            meas(1); n = capblk(16);
            ea = tone(n, f0 * 2.0); eb = tone(n, f0);
            PD2();
            prj.pdx[t3][X_EDCO2] = 12; PDADSR(X_DCO2, 0, 7, 0, 4);
            ev_push(EV_ON, t3, 60, 15, 0, 0);
            for (b = 0; b < 300u; b++) block();
            n = capblk(20);
            la = tone(n, f0 * 2.0); lb = tone(n, f0);
            CHECK(ea > eb * 0.15 && la < ea * 0.05 && lb > la * 100.0, "18. DCO 2: line 2 does not come down (held %g|%g, late %g|%g)", ea, eb, la, lb);
        }
        /* DCW 1 and DCW 2: each tone has its own envelope, not the track's (the level holds, the tone falls) */
        for (k = 0; k < 2u; k++) {
            double e1, l1;
            PD2();
            prj.snd[t3].p[P_DCW] = 1; prj.snd[t3].p[P_EDCA] = 0;
            if (k == 0u) { prj.snd[t3].p[P_EDCW] = 14; prj.snd[t3].p[P_WAVE2] = 0; PDADSR(X_DCW1, 0, 10, 2, 6); }
            else { prj.pdx[t3][X_EDCW2] = 14; PDADSR(X_DCW2, 0, 10, 2, 6); }
            ev_push(EV_ON, t3, 48, 15, 0, 0);
            m0 = meas(3);
            for (b = 0; b < 160u; b++) block();
            m1 = meas(6);
            e1 = m0.hf / (m0.pw + 1.0); l1 = m1.hf / (m1.pw + 1.0);
            CHECK(e1 > l1 * 1.3, "18. DCW %u's own envelope: the tone does not fall (%g, %g)", k + 1u, e1, l1);
        }
        /* RING: line 1 x line 2 leaves the sum and difference tones; the originals go */
        {
            double f1 = hz_of(60), f2 = hz_of(67), o1, o2, r1, r2, rs;
            PD2();
            prj.pdx[t3][X_INT] = 7;
            ev_push(EV_ON, t3, 60, 15, 0, 0);
            meas(6); n = capblk(40);
            o1 = tone(n, f1); o2 = tone(n, f1 + f2);
            PD2();
            prj.pdx[t3][X_INT] = 7; prj.pdx[t3][X_MODE] = 1; prj.pdx[t3][X_AMT] = 15;
            ev_push(EV_ON, t3, 60, 15, 0, 0);
            meas(6); n = capblk(40);
            r1 = tone(n, f1); r2 = tone(n, f1 + f2); rs = tone(n, f2 - f1);
            CHECK(r1 < o1 * 0.05 && r2 > o2 * 20.0 && rs > o1 * 0.05, "18. RING: the originals %g -> %g, the sum %g -> %g, the difference %g", o1, r1, o2, r2, rs);
        }
        /* NOISE: AMOUNT 0 does nothing, 15 makes it noisy */
        {
            double pw0, pw1;
            PD2();
            prj.snd[t3].p[P_WAVE2] = 0;
            ev_push(EV_ON, t3, 48, 15, 0, 0);
            meas(4); m0 = meas(10);
            PD2();
            prj.snd[t3].p[P_WAVE2] = 0; prj.pdx[t3][X_MODE] = 2; prj.pdx[t3][X_AMT] = 0;
            ev_push(EV_ON, t3, 48, 15, 0, 0);
            meas(4); m1 = meas(10);
            pw0 = m0.pw; pw1 = m1.pw;
            CHECK(pw1 > pw0 * 0.98 && pw1 < pw0 * 1.02, "18. NOISE 0 changes the sound (%g, %g)", pw0, pw1);
            PD2();
            prj.snd[t3].p[P_WAVE2] = 0; prj.pdx[t3][X_MODE] = 2; prj.pdx[t3][X_AMT] = 15;
            ev_push(EV_ON, t3, 48, 15, 0, 0);
            meas(4); m1 = meas(10);
            CHECK(m0.hf / m0.pw < 0.02 && m1.hf / m1.pw > m0.hf / m0.pw * 20.0 && m1.pk < 32767, "18. NOISE 15: not noisy (%g against %g), peak %d", m1.hf / m1.pw, m0.hf / m0.pw, m1.pk);
        }
        /* POLY and CHD on a PD track: each note its own voice with its own five envelopes; an OFF lets them all go and they end */
        {
            double p48, p52, p55, pq;
            PD2();
            prj.snd[t3].p[P_WAVE2] = 0; prj.snd[t3].pad = (uint8_t)(3u << 4 | 0u);   /* POLY 4 */
            prj.snd[t3].p[P_ATT] = 0; prj.snd[t3].p[P_DEC] = 0; prj.snd[t3].p[P_SUS] = 15;
            pdx_env_from_main(t3);
            ev_push(EV_ON, t3, 48, 15, 0, 0);
            for (b = 0; b < 20u; b++) block();
            ev_push(EV_ON, t3, 52, 15, 0, 0);
            for (b = 0; b < 20u; b++) block();
            ev_push(EV_ON, t3, 55, 15, 0, 0);
            for (b = 0; b < 10u; b++) block();
            CHECK(xv_count(t3) == 2u, "18. POLY 3 notes on PD: %u extra voices (want 2)", xv_count(t3));
            n = capblk(40);
            p48 = tone(n, hz_of(48)); p52 = tone(n, hz_of(52)); p55 = tone(n, hz_of(55)); pq = tone(n, hz_of(50));
            CHECK(p48 > pq * 20.0 && p52 > pq * 20.0 && p55 > pq * 20.0, "18. POLY on PD: the three notes do not all sound (%g %g %g, between: %g)", p48, p52, p55, pq);
            ev_push(EV_OFF, t3, 55, 0, 0, 0);
            for (b = 0; b < 1500u && (tk[t3].stage || xv_count(t3) || tk[t3].amp); b++) block();
            CHECK(!tk[t3].stage && !xv_count(t3), "18. PD voices never end (%u, %u)", tk[t3].stage, xv_count(t3));
            PD2();                              /* CHD: a chord from one cell, line 2 on, interval 12 */
            prj.snd[t3].p[P_WAVE2] = 1; prj.pdx[t3][X_INT] = 12;
            ev_push(EV_ON, t3, 48, 15, FX_CHD, 0);
            meas(8); n = capblk(40);
            p48 = tone(n, hz_of(48)); p52 = tone(n, hz_of(52)); p55 = tone(n, hz_of(55)); pq = tone(n, hz_of(50));
            CHECK(xv_count(t3) == 2u && p48 > pq * 20.0 && p52 > pq * 20.0 && p55 > pq * 20.0, "18. CHD on PD: %u extra voices, tones %g %g %g (between: %g)", xv_count(t3), p48, p52, p55, pq);
            CHECK(xv[t3][0].pe.e[PE_DCA2].lv > 0 || xv[t3][0].pe.e[PE_DCA2].st, "18. a chord's voice has no DCA 2 envelope of its own");
        }
        /* the factory PD sounds: each plays, in three octaves, inside the range; and each is its own sound until it is touched */
        for (k = preset_first(E_PD); k < NPRESET && PRESETS[k].engine == E_PD; k++) {
            static const int N3[3] = {36, 48, 72};
            uint32_t o;
            fresh();
            sound_preset(t3, k);
            CHECK(sound_is_preset(t3), "18. PD sound %u is not itself after loading it", k);
            for (o = 0; o < 3u; o++) {
                int32_t pk = 0;
                fresh();
                sound_preset(t3, k);
                prj.snd[t3].p[P_FXT] = FXT_OFF; prj.snd[t3].p[P_VOL] = 15; prj.snd[t3].p[P_VERB] = 0; prj.snd[t3].p[P_ECHO] = 0;
                ev_push(EV_ON, t3, (uint32_t)N3[o], 15, 0, 0);
                for (b = 0; b < 60u; b++) { m0 = meas(1); if (m0.pk > pk) pk = m0.pk; }
                CHECK(pk > 400 && pk < 32767, "18. PD sound %u (%s) at note %d: peak %d", k, PRESETS[k].name[1], N3[o], pk);
            }
            fresh();
            sound_preset(t3, k);
            prj.pdx[t3][X_INT] = (int8_t)(prj.pdx[t3][X_INT] + 1);
            CHECK(!sound_is_preset(t3), "18. PD sound %u: a changed interval still reads as the factory sound", k);
        }
        #undef PD2
        #undef PDADSR
        printf("18. PD: line 2 (interval, level), five envelopes, ring and noise mod, POLY and CHD, the factory sounds: %s\n", fails ? "NO" : "ok");
    }
    /* the SLICE engine's first sound chops (the markers and the slice keys), the SAMPLER's plays the notes */
    prj_new();
    sound_preset(2, preset_first(E_SAMPLE));
    prj.snd[2].p[P_SMODE] = 0;                  /* (the first sound is a notes sound; MODE chooses chop) */
    CHECK(prj.snd[2].engine == E_SAMPLE && note_mode(2) == NM_SLICE, "SLICE: its first sound is not in slice mode (mode %d)", prj.snd[2].p[P_SMODE]);
    sound_preset(2, preset_first(E_SAMPLE));
    prj.snd[2].p[P_SMODE] = 1;
    CHECK(note_mode(2) == NM_NOTE, "SAMPLER: its first sound is not in note mode");
    if (fails) { printf("features_test: %d failures\n", fails); return 1; }
    printf("features_test: passed\n");
    return 0;
}
