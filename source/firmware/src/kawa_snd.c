/* SPDX-License-Identifier: GPL-3.0-only */
/* KAWA: the voices. Runs in the audio interrupt: integers only, no division per frame.
 *
 * Each of the eight tracks plays one engine (its sound picks it):
 *   PULSE   pulse waves 12 / 25 / 50 / 75 % or PWM, band-limited (polyBLEP), a detuned second oscillator
 *   WAVE    a 32-step 4-bit wave table (Game Boy style), stepped as the real thing
 *   NOISE   a 15-bit LFSR (NES style), LONG or METAL (93 steps), clocked by the note
 *   FM      six operators, 32 algorithms: msfa (Dexed's core) as Felucca ported it (fm6_core.c), two voices
 *   KIT     16 synthesised drums, two voices
 *   SAMPLE  a break (16 slices on the white keys) or a sample of the user's, sliced or played on the notes
 * Then, for every track: the ADSR envelope (ENV page), the track's effect (a filter, drive, crush,
 * decimate, ring, tremolo or wah, with its mix), the LFO (pitch, volume, the effect's A, pan or shape).
 * Control (envelopes, pitch, LFO) runs once per chunk of 16 frames; FM renders 32 frames at a time. */
#include "fm6_core.c"

static const uint32_t INC_C9[12] = {            /* MIDI 120..131 (C9..B9): f * 2^32 / 44100; lower octaves shift right */
    815363807u, 863847862u, 915214929u, 969636441u, 1027294024u, 1088380105u,
    1153098554u, 1221665363u, 1294309365u, 1371273005u, 1452813141u, 1539201906u};
static const uint32_t SEMI_Q16[25] = {          /* 2^(k/12), k = 0..24, Q16 */
    65536u, 69433u, 73562u, 77936u, 82570u, 87480u, 92682u, 98193u, 104032u, 110218u, 116772u, 123715u,
    131072u, 138866u, 147123u, 155872u, 165140u, 174959u, 185364u, 196386u, 208064u, 220436u, 233544u, 247431u, 262144u};
static const uint32_t SEMI_INV_Q16[25] = {      /* 2^(-k/12), Q16 */
    65536u, 61858u, 58386u, 55109u, 52016u, 49097u, 46341u, 43740u, 41285u, 38968u, 36781u, 34716u,
    32768u, 30929u, 29193u, 27554u, 26008u, 24548u, 23170u, 21870u, 20643u, 19484u, 18390u, 17358u, 16384u};
static uint32_t semi_ratio(int32_t k)           /* 2^(k/12), Q16, k = -36..+36 */
{
    k = clampi(k, -36, 36);
    if (k >= 0)
        return k > 24 ? SEMI_Q16[k - 12] << 1 : SEMI_Q16[k];
    k = -k;
    return k > 24 ? SEMI_INV_Q16[k - 12] >> 1 : SEMI_INV_Q16[k];
}

static uint32_t pitch_inc(int32_t p)            /* p: semitones Q8 (MIDI note * 256) -> phase step per frame */
{
    uint32_t semi, base;
    p = clampi(p, 0, 131 * 256 + 255);
    semi = (uint32_t)p >> 8;
    base = INC_C9[semi % 12u] >> (10u - semi / 12u);
    return (uint32_t)(((uint64_t)base * FINE[((uint32_t)p & 255u) >> 2]) >> 30);
}

static int32_t sine(uint32_t ph)                /* a full cycle over 2^32 -> -32767..32767 (refined parabola, ~0.1 %) */
{
    int32_t x = (int32_t)ph >> 16, ax = x < 0 ? -x : x, y, ay;
    y = (x * (32768 - ax)) >> 13;
    ay = y < 0 ? -y : y;
    y += ((((y * ay) >> 15) - y) * 7373) >> 15;
    return y > 32767 ? 32767 : y < -32767 ? -32767 : y;
}

static int32_t blep(uint32_t t, uint32_t dt)    /* polyBLEP for a rising edge of height 2, Q15; t: phase since it */
{
    uint32_t tq = t >> 16, dq = dt >> 16;
    int32_t x;
    if (!dq)
        return 0;
    if (tq < dq) {
        x = (int32_t)((tq << 15) / dq);
        return 2 * x - ((x * x) >> 15) - 32768;
    }
    if (tq > 65535u - dq) {
        x = -(int32_t)(((65536u - tq) << 15) / dq);
        return ((x * x) >> 15) + 2 * x + 32768;
    }
    return 0;
}

static int32_t sat(int32_t x)                   /* a soft knee from 16384, flat at 32767 */
{
    int32_t a = x < 0 ? -x : x;
    if (a > 16384) {
        a = 16384 + ((a - 16384) >> 1);
        if (a > 32767)
            a = 32767;
        x = x < 0 ? -a : a;
    }
    return x;
}

static int32_t crush_mask(int32_t c) { return c > 0 ? ~((1 << (2 * c)) - 1) : -1; }

/* what the live layer tells the voices (kawa_fx.c sets it once per block) */
static int32_t lv_transpose;                    /* semitones: OCTAVE +1 / -1 */
static uint8_t lv_uni;                          /* 1 unison, 2 unison an octave down */
static uint8_t lv_mute;                         /* tracks silenced, bit per track */
static uint8_t lv_mask = 0xFF;                  /* the tracks the live layer's pitch effects reach (the target's) */
static uint32_t lfo_inc[11];                    /* the LFO's rates per chunk, from the tempo (kawa_seq.c) */

/* ---- the effect of a track or of the master */
/* ---- PD: phase distortion, as the CZ's. A wave is the phase bent by a few straight segments, then a cosine of it. DCW (0..255) bends it
 * from a plain sine (0) to the wave's own limit (255). The last three are resonant: a sine of a faster phase under a window. */
typedef struct {
    uint32_t x[3], y[4], sl[4];                 /* the segments' starts (the first starts at 0), their phase there, their slope (Q16) */
    uint32_t k;                                 /* a resonant wave: the sine's speed over the note's, Q8 */
    uint8_t res;                                /* 0: a bent phase, 1..3: a resonant wave with the window SAW, TRIANGLE, TRAPEZOID */
} pdw_t;
static void pd_build(pdw_t *w, uint32_t wave, uint32_t dcw)
{
    uint32_t b, s0, s1, a1, dq, i;
    if (dcw > 255u) dcw = 255u;
    b = (255u - dcw) * 8421505u;                /* half the way to the limit (0.5 = a sine), Q32 */
    if (b > 0x80000000u) b = 0x80000000u;
    if (b < 0x04000000u) b = 0x04000000u;
    s0 = 0x80000000u / (b >> 16);               /* 0.5 / b, Q16 */
    s1 = 0x80000000u / ((0u - b) >> 16);        /* 0.5 / (1 - b) */
    for (i = 0; i < 4u; i++) {
        w->y[i] = 0;
        w->sl[i] = 0;
        if (i < 3u) w->x[i] = 0xFFFFFFFFu;
    }
    w->res = 0;
    w->k = 256u;
    switch (wave & 7u) {
    case 0:                                     /* SAW: the first half of the cosine is squeezed in front of the cycle */
        w->x[0] = b; w->sl[0] = s0; w->y[1] = 0x80000000u; w->sl[1] = s1;
        break;
    case 1: case 2:                             /* SQUARE, PULSE: it waits, goes over to the other side quickly, waits again */
        a1 = wave == 1u ? 0x80000000u - b : (0x80000000u - b) >> 1;
        w->x[0] = a1; w->x[1] = a1 + b; w->x[2] = 0u - b;
        w->sl[1] = s0; w->y[2] = 0x80000000u; w->y[3] = 0x80000000u; w->sl[3] = s0;
        break;
    case 3:                                     /* DOUBLE SINE: a sine and more in the first half, less in the second */
        dq = 65536u - (b >> 15);
        w->x[0] = 0x80000000u; w->sl[0] = 65536u + dq;
        w->y[1] = (uint32_t)(((uint64_t)0x80000000u * w->sl[0]) >> 16); w->sl[1] = 65536u - dq;
        break;
    case 4:                                     /* SAW-PULSE: a saw in the first half, then it waits */
        w->x[0] = b >> 1; w->x[1] = 0x80000000u;
        w->sl[0] = s0; w->y[1] = 0x40000000u; w->sl[1] = s1; w->y[2] = 0x80000000u;
        break;
    default:                                    /* RESONANCE I, II, III: the sine runs up to 16 times faster */
        w->res = (uint8_t)(wave - 4u);
        w->k = 256u + dcw * 15u;
        break;
    }
}
static int32_t pd_eval(const pdw_t *w, uint32_t ph)
{
    if (w->res) {
        uint32_t tri = ph < 0x80000000u ? ph >> 16 : (0u - ph) >> 16;   /* 0..32768 */
        int32_t win = w->res == 1u ? (int32_t)((0xFFFFFFFFu - ph) >> 17) : w->res == 2u ? (int32_t)tri : (int32_t)(tri > 16384u ? 32767u : tri * 2u);
        return (int32_t)(((int64_t)sine((uint32_t)(((uint64_t)ph * w->k) >> 8) + 0x40000000u) * win) >> 15);
    } else {
        uint32_t seg = (uint32_t)(ph >= w->x[0]) + (uint32_t)(ph >= w->x[1]) + (uint32_t)(ph >= w->x[2]);
        uint32_t y = w->y[seg] + (uint32_t)(((uint64_t)(ph - (seg ? w->x[seg - 1u] : 0u)) * w->sl[seg]) >> 16);
        return sine(y + 0x40000000u);
    }
}

typedef struct {
    int32_t lp, bp, hold, tone;
    uint32_t n, ph;
} fxs_t;
/* A in eighths (0..120 = 0..15 x 8). A filter's cutoff keeps its fine steps in bits 4..6 of the stored byte (a project
 * from before has 0..15 there: the same sound); every other effect uses the coarse step alone. */
#define FXT_FILTER(t) ((t) == FXT_LPF || (t) == FXT_HPF || (t) == FXT_BPF)
static int32_t fxa_q3(int32_t raw, int32_t type)
{
    int32_t c = raw & 15;
    if (FXT_FILTER(type) && c < 15)
        return c * 8 + ((raw >> 4) & 7);
    return c * 8;
}
static void fx_insert(fxs_t *s, int32_t type, int32_t a8, int32_t b, int32_t mix, int32_t *x, uint32_t n)
{
    uint32_t i, rinc = 0;
    int32_t wet, f = 0, q = 0, m = clampi(mix, 0, 15) * 2185, bq, a;
    if (type <= FXT_OFF || type >= FXT_N || !m)
        return;
    a8 = clampi(a8, 0, 120);
    a = a8 >> 3;
    b = clampi(b, 0, 15);
    bq = b * 2185;                              /* b / 15, Q15 (no division per frame) */
    if (type == FXT_RING)
        rinc = pitch_inc((40 + a * 5) * 256);
    if (FXT_FILTER(type)) {
        int32_t i8 = 240 + a8 * 6, i0 = i8 >> 3;   /* the table's index in eighths: 30 + a * 6, between two entries */
        f = SVF_F[i0] + (((SVF_F[i0 + 1] - SVF_F[i0]) * (i8 & 7)) >> 3);
        q = 30000 - b * 1800;
    } else if (type == FXT_WAH) {
        s->ph += lfo_inc[clampi(4 + a / 4, 0, 10)];
        f = SVF_F[clampi(64 + ((sine(s->ph) * (b + 4) * 2) >> 15), 30, 110)];
        q = 9000;
    }
    for (i = 0; i < n; i++) {
        int32_t d = x[i], y;
        switch (type) {
        case FXT_LPF: case FXT_HPF: case FXT_BPF: case FXT_WAH: {
            int32_t hp;
            s->lp += (int32_t)(((int64_t)f * s->bp) >> 15);   /* (64-bit products: a loud KIT or SAMPLE track */
            s->lp = clampi(s->lp, -400000, 400000);            /* would wrap in 32 and lock the filter) */
            hp = d - s->lp - (int32_t)(((int64_t)q * s->bp) >> 15);
            s->bp += (int32_t)(((int64_t)f * hp) >> 15);
            s->bp = clampi(s->bp, -400000, 400000);
            y = type == FXT_LPF ? s->lp : type == FXT_HPF ? hp : s->bp;
            break;
        }
        case FXT_DIST:
            y = sat(d * (1 + a * 2));
            s->tone += ((y - s->tone) * TON_A[b]) >> 15;
            y = (s->tone * 3) >> 2;
            break;
        case FXT_CRUSH:
            y = d & ~((1 << clampi(a, 0, 14)) - 1);
            break;
        case FXT_DECIM:
            if (++s->n > (uint32_t)a) { s->n = 0; s->hold = d; }
            y = s->hold;
            break;
        case FXT_RING:
            s->ph += rinc;
            y = (int32_t)(((int64_t)d * sine(s->ph)) >> 15);
            break;
        case FXT_TREM:
            if ((i & 15u) == 0u) s->ph += lfo_inc[clampi(4 + a / 4, 0, 10)] ;
            y = (int32_t)(((int64_t)d * (32767 - ((((32767 - sine(s->ph)) >> 1) * bq) >> 15))) >> 15);
            break;
        default:
            y = d;
            break;
        }
        wet = y;
        x[i] = d + (int32_t)(((int64_t)(wet - d) * m) >> 15);
    }
}

/* ---- PD's envelopes: besides the ADSR of the track (the DCA of line 1), one for each of DCW 1, DCO 1, DCW 2, DCO 2 and DCA 2 (prj.pdx: X_DCW1 ...),
 * all started with the note, all let go with it */
typedef struct { int32_t lv; uint8_t st; } ad_t;   /* a level (Q16) and its stage (0 off, 1 attack, 2 decay, 3 sustain, 4 release) */
typedef struct { ad_t e[5]; } pde_t;
enum { PE_DCW1, PE_DCO1, PE_DCW2, PE_DCO2, PE_DCA2 };
static void ad_run(ad_t *a, const int8_t *q, uint32_t rel)   /* once a chunk; q: attack, decay, sustain, release */
{
    int32_t tgt;
    if (rel && a->st && a->st < 4u) a->st = 4;
    switch (a->st) {
    case 1:
        a->lv += ENV_RATE[q[0] & 15];
        if (a->lv >= 65535) { a->lv = 65535; a->st = 2; }
        break;
    case 2:
        tgt = q[2] * 4369;
        a->lv -= ENV_RATE[q[1] & 15] >> 1;
        if (a->lv <= tgt) { a->lv = tgt; a->st = tgt ? 3 : 0; }
        break;
    case 4:
        a->lv -= ENV_RATE[q[3] & 15] >> 1;
        if (a->lv <= 0) { a->lv = 0; a->st = 0; }
        break;
    default:
        break;
    }
}
static void pde_start(pde_t *pe, const int8_t *x)   /* a new note: the five envelopes start */
{
    uint32_t k;
    for (k = 0; k < 5u; k++) {
        const int8_t *q = x + X_DCW1 + k * 4u;
        pe->e[k].lv = q[0] ? 0 : 65535;
        pe->e[k].st = q[0] ? 1u : 2u;
    }
}
static void pde_run(pde_t *pe, const int8_t *x, uint32_t rel)
{
    uint32_t k;
    for (k = 0; k < 5u; k++)
        ad_run(&pe->e[k], x + X_DCW1 + k * 4u, rel);
}

/* ---- every track's common state: the envelope, pitch, tricks, LFO, effect */
typedef struct {
    uint8_t gate, stage, note, vol, shape, crush, vib, arp_n, arp_i;
    int8_t arp_off[4];
    int32_t env;                                /* the ADSR, Q16 */
    int32_t amp;                                /* the gain now, Q15 (ramps over a chunk) */
    int32_t pitch, ptgt, glide, sweep, bend;    /* Q8 semitones */
    uint32_t vph, arp_cnt, arp_len;
    uint32_t ph, ph2, pwm, lfsr;                /* PULSE, WAVE, NOISE */
    int32_t lp, dc;
    uint32_t lfo_ph, lfo_rnd;
    int32_t lfo;                                /* the LFO now, -32767..32767 x depth / 15 */
    int32_t volq;                               /* the note's volume, Q16 (VSL slides it) */
    int8_t vslide, npan;                        /* VSL: volume a row; PAN: this note's pan */
    uint8_t tb_run, tb_i, tb_note;              /* the table: running, its step, the note it started from */
    uint8_t fxo, fxo_t, fxo_b, fxo_m, fxo_a;    /* the cells' EFFECT commands: set (bit 0 type, 1 A, 2 B, 3 MIX), then the values (A in eighths) */
    int8_t tb_tr, tb_vsl;                       /* its step's semitones, its volume slide */
    uint32_t tb_cnt;                            /* frames into its step */
    uint32_t gt;                                /* GATE: frames until the note lets go (0: none) */
    int32_t dcal;                               /* PD: the level (the DCA) of the envelope, Q16 */
    pde_t pe;                                   /* PD: the other five envelopes */
    uint32_t rn;                                /* PD: the noise mod's random */
    fxs_t fx;
} trk_t;
static uint32_t vsl_k = 272u;                   /* a VSL unit per chunk: 65536 x CHUNK / the row's frames (seq_tempo) */
static trk_t tk[NTRK];

/* ---- POLY (PULSE, WAVE): the notes sounding at once. The track's own voice (tk) is the newest note. The notes before it
 * (POLY above 1) and a chord's other notes (CHD) are up to three more voices, each with its own envelope (the sound's ADSR) and
 * its own pitch, shape and volume. They share the track's LFO, effect, pan and sends. */
typedef struct {
    uint8_t stage, gate, vol, shape, crush;     /* the envelope's stage as the track's (0 off, 1 attack, 2 decay, 3 sustain, 4 release) */
    int32_t env, amp, pit, lp, dc;              /* the envelope (Q16), the gain now (Q15), the pitch (Q8 semitones), the tone and DC filters */
    uint32_t ph, age;                           /* the oscillator's phase; when it started (to steal the oldest) */
    uint32_t gt;                                /* GATE: frames until this voice lets go (0: none) */
    pde_t pe;                                   /* PD: its envelopes, line 2's phase, the noise mod's random, the DCA */
    uint32_t ph2, rn;
    int32_t dcal;
} xv_t;
#define NXV 3u
static xv_t xv[NTRK][NXV];
static uint32_t xv_age;
static const int32_t PSC[4] = {32767, 23170, 18919, 16384};   /* 1, 1/sqrt 2, 1/sqrt 3, 1/2: the level of each of n voices */

static void xv_env(xv_t *x, const int8_t *p)    /* the voice's ADSR, once a chunk (as the track's) */
{
    int32_t tgt;
    switch (x->stage) {
    case 1:
        x->env += ENV_RATE[p[P_ATT] & 15];
        if (x->env >= 65535) { x->env = 65535; x->stage = 2; }
        break;
    case 2:
        tgt = p[P_SUS] * 4369;
        x->env -= ENV_RATE[p[P_DEC] & 15] >> 1;
        if (x->env <= tgt) { x->env = tgt; x->stage = tgt ? 3 : 0; }
        break;
    case 4:
        x->env -= ENV_RATE[p[P_REL] & 15] >> 1;
        if (x->env <= 0) { x->env = 0; x->stage = 0; }
        break;
    default:
        break;
    }
}
static xv_t *xv_alloc(uint32_t t, uint32_t lim)  /* a voice among the first lim: a free one, else the quietest one releasing, else the oldest */
{
    xv_t *best = 0;
    uint32_t k;
    for (k = 0; k < lim; k++)
        if (!xv[t][k].stage && !xv[t][k].amp) return &xv[t][k];
    for (k = 0; k < lim; k++) {
        xv_t *x = &xv[t][k];
        if ((x->stage == 4u || !x->stage) && (!best || x->env < best->env)) best = x;
    }
    if (!best)
        for (k = 0; k < lim; k++)
            if (!best || xv[t][k].age < best->age) best = &xv[t][k];
    return best;
}
static void xv_release(uint32_t t)               /* an OFF (or a stop): every voice of the track lets go */
{
    uint32_t k;
    for (k = 0; k < NXV; k++) {
        xv_t *x = &xv[t][k];
        x->gate = 0;
        x->gt = 0;
        if (x->stage && x->stage < 4u) x->stage = 4;
    }
}
static void xv_clear(uint32_t t)                 /* the engine changed: the voices go now */
{
    memset(xv[t], 0, sizeof xv[t]);
}
static uint32_t xv_count(uint32_t t)             /* the voices sounding besides the track's own */
{
    uint32_t k, n = 0;
    for (k = 0; k < NXV; k++)
        if (xv[t][k].stage) n++;
    return n;
}

/* ---- PD: a voice's chunk (its lines' waves, steps and mix) and its samples; the track's voice and the extras share them */
typedef struct {
    pdw_t w1, w2;
    uint32_t inc, inc2, on2, mode, amt;
    int32_t g2;                                 /* line 2's gain, Q15 */
} pdc_t;
static void pd_ctx(pdc_t *c, const int8_t *p, const int8_t *x, const pde_t *pe, uint32_t shape, int32_t pit, int32_t lfo_dcw)
{
    int32_t dcw1 = clampi(p[P_DCW] * 17 + (int32_t)(((int64_t)pe->e[PE_DCW1].lv * p[P_EDCW] * 17) >> 16) + lfo_dcw, 0, 255);
    int32_t pit1 = pit + (int32_t)(((int64_t)pe->e[PE_DCO1].lv * p[P_MENVP]) >> 8);   /* DCO 1: its envelope bends the pitch (ENV>PIT) */
    c->on2 = (uint32_t)clampi(p[P_WAVE2], 0, 8);
    c->mode = (uint32_t)clampi(x[X_MODE], 0, 2);
    c->amt = (uint32_t)clampi(x[X_AMT], 0, 15);
    pd_build(&c->w1, shape & 7u, (uint32_t)dcw1);
    c->inc = pitch_inc(pit1);
    if (c->on2) {                               /* line 2: its wave, its DCW (line 1's, an offset, its own envelope), its pitch (an interval, its own envelope, a fine detune) and level */
        int32_t dcw2 = clampi(dcw1 + x[X_OFS2] * 17 + (int32_t)(((int64_t)pe->e[PE_DCW2].lv * x[X_EDCW2] * 17) >> 16), 0, 255);
        int32_t lv2 = clampi(x[X_LV2] * 2185, 0, 32767), k = clampi(x[X_EDCA2], 0, 15) * 4369;
        pd_build(&c->w2, c->on2 - 1u, (uint32_t)dcw2);
        c->inc2 = x[X_INT] || x[X_EDCO2]
                      ? pitch_inc(pit1 + x[X_INT] * 256 + (int32_t)(((int64_t)pe->e[PE_DCO2].lv * x[X_EDCO2]) >> 8))
                      : c->inc;
        c->inc2 += (uint32_t)(((uint64_t)c->inc2 * (uint32_t)p[P_DETUNE]) >> 9);
        c->g2 = (int32_t)(((int64_t)lv2 * (65535 - k + (int32_t)(((int64_t)pe->e[PE_DCA2].lv * k) >> 16))) >> 16);   /* (DCA 2 at 0: line 2 follows the level) */
    }
}
static inline int32_t pd_sample(const pdc_t *c, uint32_t *ph, uint32_t *ph2, uint32_t *rn)
{
    uint32_t p1 = *ph;
    int32_t s;
    if (c->mode == 2u) {                        /* NOISE MOD: noise on line 1's phase, up to half a cycle */
        uint32_t r = *rn;
        r ^= r << 13; r ^= r >> 17; r ^= r << 5;
        *rn = r;
        p1 += (uint32_t)(((int32_t)r >> 4) * (int32_t)c->amt);
    }
    s = pd_eval(&c->w1, p1);
    *ph += c->inc;
    if (c->on2) {
        int32_t s2 = (int32_t)(((int64_t)pd_eval(&c->w2, *ph2) * c->g2) >> 15);
        int32_t sum = (int32_t)(((int64_t)(s + s2) * 23170) >> 15);
        if (c->mode == 1u) {                    /* RING MOD: line 1 x line 2, as much as AMOUNT says */
            int32_t r = (int32_t)(((int64_t)s * s2) >> 15);
            sum = (int32_t)(((int64_t)sum * (int32_t)(15u - c->amt) + (int64_t)r * (int32_t)c->amt) * 4369 >> 16);
        }
        s = sum;
        *ph2 += c->inc2;
    }
    return s;
}

/* ---- FM: one track (fm_trk), two voices (the new note and the last one's release). The patch is the
 * project's (prj.fmp: its operators, edited in EDIT) through the track's knobs; the main loop builds it */
static fm6_note_t fmn[2];
static uint8_t fm_cur, fm_pos, fm_seen;
static int32_t fm_vpit[2];                     /* a voice's pitch once it releases (Q8 semitones) */
static int32_t fm_buf[CTL];
static uint8_t fm_patch[156];
static volatile uint8_t fm_gen;
static uint8_t fm_alg, fm_fb;
static fm6_lfo_t fm_lfo;
static int32_t fm_dt[6];

static void fm_build(uint32_t t)                /* main loop: the FM track's patch from its operators and knobs */
{
    const int8_t *p = prj.snd[t].p;
    uint8_t d[156];
    uint32_t k, car, alg;
    for (k = 0; k < 156u; k++)
        d[k] = prj.fmp[k];
    alg = p[P_FMALG] ? (uint32_t)(p[P_FMALG] - 1) : d[FP_ALG] & 31u;
    d[FP_ALG] = (uint8_t)(alg & 31u);
    car = fm6_carriers(alg & 31u);
    for (k = 0; k < 6u; k++) {
        uint8_t *op = d + k * FP_OP;
        uint32_t r;
        if ((car >> k) & 1u)
            continue;                           /* the modulators: ratio and envelope speed */
        op[FP_FC] = (uint8_t)clampi(op[FP_FC] + p[P_FMRAT], 0, 31);
        for (r = 0; r < 4u; r++)
            op[FP_R1 + r] = (uint8_t)clampi(op[FP_R1 + r] - p[P_FMMEG] * 6, 1, 99);
    }
    if (p[P_FMVIB]) {
        d[FP_LPMD] = (uint8_t)clampi(p[P_FMVIB] * 6, 0, 99);
        d[FP_LPMS] = 4;
        if (d[FP_LFS] < 30u) d[FP_LFS] = 34;
    }
    fm_alg = (uint8_t)(alg & 31u);
    fm_fb = (uint8_t)clampi((d[FP_FB] & 7) + p[P_FMFB], 0, 7);
    for (k = 0; k < 6u; k++)                    /* DETUNE: the carriers apart, up to ~25 cents */
        fm_dt[k] = ((car >> k) & 1u) ? (int32_t)((k & 1u) ? 1 : -1) * p[P_FMDET] * 23000 : 0;
    for (k = 0; k < 156u; k++)                  /* (byte by byte: the interrupt sees at worst one block half new) */
        fm_patch[k] = d[k];
    fm_trk = (uint8_t)t;
    fm_gen++;
}

#include "kawa_drums.c"

/* ---- SAMPLE: a break or a user sample, two voices so that a new note fades the last one out */
typedef struct {
    uint8_t on, rev, crush, play, loop;         /* play: 0 off, 1 on (no interpolation), 2 AMIGA; loop: 0 none, 1 forward, 2 alternating */
    const uint8_t *d;
    uint32_t pos, step, step0, lo, hi, ls;      /* Q14, in the sample's frames (up to 262,143 of them); step0: without the table's pitch; ls: where a loop starts (hi is where it ends) */
    int32_t g, gtgt, gstep, fade_at, rel, drive, lp;
} smpv_t;
static const uint8_t FIT_BEATS[5] = {0, 1, 4, 8, 16};   /* FIT: off, 1 beat, 1 bar, 2 bars, 4 bars */
#define SMP_Q 14u                               /* the bits after the point of a position and a step */
static smpv_t smp[NTRK][2];
static uint8_t smp_next[NTRK];

static int smp_source(uint32_t src, const uint8_t **d, uint32_t *len, uint32_t *rate)
{
    if (src >= NUSR) {                          /* a preset: in the firmware, any length and rate */
        src -= NUSR;
        if (src >= PRE_N) return 0;
        *d = PRE_DATA + PRE_OFF[src];
        *len = PRE_OFF[src + 1u] - PRE_OFF[src];
        *rate = PRE_RATE[src];
        return *len > 64u;
    }
    if (src < NUSR && usr_data[src] && usr_hdr[src].len > 64u) {
        *d = usr_data[src];
        *len = usr_hdr[src].len;
        *rate = usr_hdr[src].rate;
        return 1;
    }
    return 0;
}

static uint32_t sed_at(uint32_t x, uint32_t len) { return (uint32_t)(((uint64_t)x * len) >> 16); }   /* 65536ths */

static void smp_retune(smpv_t *v, int32_t tr)   /* the table's semitones over the note (no division) */
{
    v->step = tr ? (uint32_t)(((uint64_t)v->step0 * semi_ratio(tr)) >> 16) : v->step0;
}

/* the rising zero crossing nearest to a frame (within 400 frames either way): a loop that joins there does not click */
/* ---- DIGIDRUM: the drum voices (drum_t, 4 a track) playing factory sounds: dig_on starts a key's sound, dig_chunk renders it */
static uint8_t digi_src[NDRUM], digi_ready;
static void digi_init(void)                     /* each key's factory sound, found by its name (255: not in the set) */
{
    uint32_t k, i;
    for (k = 0; k < NDRUM; k++) {
        digi_src[k] = 255;
        for (i = 0; i < PRE_N; i++) {
            const char *a = DIGI_KEY[k].name, *b = PRE_NAME[i];
            while (*a && *a == *b) a++, b++;
            if (!*a && !*b) { digi_src[k] = (uint8_t)i; break; }
        }
    }
    digi_ready = 1;
}
static void dig_on(uint32_t t, uint32_t d, int32_t tune, int32_t crush)
{
    drum_t *v, *o;
    const int8_t *p = prj.snd[t].p;
    uint32_t kp = (uint32_t)clampi(p[P_KIT], 0, (int32_t)NCK), j, len, rate;
    const kitx_t *kx = kit_x(E_DIGI, kp);
    const digikey_t *k = &DIGI_KEY[d & 15u];
    const uint8_t *dd;
    int32_t g = clampi(p[P_DRIVE], 0, 30), semis;
    if (!digi_ready) digi_init();
    if (digi_src[d & 15u] == 255 || !smp_source(NUSR + digi_src[d & 15u], &dd, &len, &rate))
        return;
    for (j = 0; j < NDV; j++) {                 /* the same key again, or a hat over a hat, chokes */
        o = &drum[t][j];
        if (o->on && o->smp && (o->drum == (d & 15u) || ((k->flags & DR_HAT) && (DIGI_KEY[o->drum].flags & DR_HAT))))
            o->choke = 40000;
    }
    {
        uint32_t pick = NDV, best = 0;
        for (j = 0; j < NDV; j++) {
            uint32_t x = (drum_next[t] + j) % NDV;
            if (!drum[t][x].on) { pick = x; break; }
            if (!drum[t][x].choke && (pick == NDV || drum[t][x].t > best)) { pick = x; best = drum[t][x].t; }
        }
        v = &drum[t][pick == NDV ? drum_next[t] : pick];
    }
    drum_last[t] = (uint8_t)(v - drum[t]);
    drum_next[t] = (uint8_t)((drum_last[t] + 1u) % NDV);
    semis = clampi(p[P_TUNE] + tune + k->tune + (kx ? kx->tune[d & 15u] : 0), -36, 36);
    v->smp = 1;
    v->drum = (uint8_t)(d & 15u);
    v->kit = 255;
    v->dd = dd;
    v->dpos = 0;
    v->dend = (len - 2u) << SMP_Q;
    v->dstep = (((rate << SMP_Q) / 44100u) * (semi_ratio(semis) >> 4)) >> 12;
    if (!v->dstep) v->dstep = 1u;
    v->dec = p[P_DECAY];
    v->ae = 65535;
    v->drive = 256 + 48 * g + 8 * g * g;        /* Q8, as the drums' */
    v->xp = (int8_t)clampi(k->pan, -7, 7);
    v->xe = v->xv = 0;
    if (kx) {
        if (kx->lvl[d & 15u])
            v->drive = (int32_t)((uint32_t)v->drive * (uint32_t)(clampi(kx->lvl[d & 15u], -12, 3) + 12) * 5461u >> 16);
        v->xp = (int8_t)clampi(k->pan + kx->pan[d & 15u], -7, 7);
        v->xe = (uint8_t)clampi(kx->echo[d & 15u], 0, 15);
        v->xv = (uint8_t)clampi(kx->verb[d & 15u], 0, 15);
    }
    v->crush = (uint8_t)clampi(crush >= 0 ? crush : p[P_KCRUSH], 0, 7);
    v->choke = 0;
    v->tail = 0;
    v->hits = 0;
    v->t = 0;
    v->on = 1;
}
static void dig_chunk(drum_t *v, int32_t *out)
{
    uint32_t i;
    int32_t e0 = v->ae, e1, ka, m = crush_mask(v->crush);
    if (!v->on)
        return;
    ka = v->choke ? (int32_t)v->choke : v->dec < 0 ? DECAY_K[clampi(54 + v->dec * 4, 8, 63)] : 65535;   /* DECAY under 0: shorter */
    e1 = v->ae = (int32_t)((uint32_t)e0 * (uint32_t)ka >> 16);
    for (i = 0; i < CHUNK; i++) {
        uint32_t k = v->dpos >> SMP_Q, f = v->dpos & 0x3FFFu;
        int32_t x0, x1, s, g;
        if (v->dpos >= v->dend) { v->on = 0; break; }
        x0 = BRK_ULAW[v->dd[k]];
        x1 = BRK_ULAW[v->dd[k + 1u]];
        s = x0 + (((x1 - x0) * (int32_t)f) >> 14);
        s = dsat((s * v->drive) >> 8) & m;
        g = e0 + (((e1 - e0) * (int32_t)i) >> 4);
        out[i] += (s * (g >> 1)) >> 15;
        v->dpos += v->dstep;
    }
    v->t += CHUNK;
    if (e1 < 40)
        v->on = 0;
}
static void dv_chunk(drum_t *v, int32_t *out) { if (v->smp) dig_chunk(v, out); else drum_chunk(v, out); }

static uint32_t smp_zero(const uint8_t *d, uint32_t len, uint32_t at)
{
    uint32_t j;
    for (j = 0; j < 400u; j++) {
        uint32_t a = at + j;
        if (a + 2u < len && BRK_ULAW[d[a]] <= 0 && BRK_ULAW[d[a + 1u]] > 0)
            return a + 1u;
        if (j && at >= j && at - j + 2u < len && BRK_ULAW[d[at - j]] <= 0 && BRK_ULAW[d[at - j + 1u]] > 0)
            return at - j + 1u;
    }
    return at;
}

static uint32_t smp_gate;                      /* GATE on a slice hit: output frames it lasts (0: the MODE length), read by the next smp_on */
static int32_t smp_extra;                       /* semitones added to the next smp_on (a black key on a slice track) */
static void smp_on(uint32_t t, uint32_t note, const tricks_t *k)
{
    const int8_t *p = prj.snd[t].p;
    const sedit_t *se = &prj.sed[t];
    smpv_t *v = &smp[t][smp_next[t]], *o = &smp[t][smp_next[t] ^ 1u];
    const uint8_t *d;
    uint32_t gate, len, rate, s0, s1, a, b, ratio, fit = 0, q = DUR_Q[clampi(p[P_LEN], 0, 12)], rev;
    int32_t sv, semis = p[P_STUNE] + ((lv_mask >> t & 1u) ? lv_transpose : 0) + (trick(k, FX_PITCH, &sv) ? sv : 0) + smp_extra;
    smp_extra = 0;
    gate = smp_gate;
    smp_gate = 0;
    if (!smp_source((uint32_t)clampi(p[P_SRC], 0, SRC_N - 1), &d, &len, &rate))
        return;
    if (o->on)
        o->gtgt = 0, o->gstep = -(32767 / 96);  /* ~2 ms */
    smp_next[t] ^= 1u;
    a = sed_at(se->start, len);                 /* the edit: where the sound starts and ends (65535: its end) */
    b = se->end >= 65535u ? len : sed_at(se->end, len);
    if (a + 64u > b)
        a = b > 64u ? b - 64u : 0u;
    rev = (trick(k, FX_REV, &sv) ? 1u : 0u) ^ (se->rev ? 1u : 0u);       /* REV: the other way */
    if (note_mode(t) == NM_SLICE) {                      /* slices: 16 across it, or where the edit put them */
        uint32_t sn = sed_n(se), sl = note % sn, w, e;
        if (se->manual) {
            s0 = sed_at(se->sl[sl], len);
            w = sl + 1u < sn ? sed_at(se->sl[sl + 1u], len) : b;
            w = w > s0 ? (w - s0) * sn : 0u;    /* (as 16 of them: the LENGTH below is in 64ths) */
        } else {
            w = b - a;
            s0 = a + (sl * w) / sn;
        }
        if (s0 < a) s0 = a;
        e = se->manual ? (sl + 1u < sn ? sed_at(se->sl[sl + 1u], len) : b) : a + ((sl + 1u) * (b - a)) / sn;   /* the slice's own end */
        if (e > b || e < s0) e = b;
        s1 = p[P_LEN] >= 12 ? b : q ? s0 + (q * w) / (4u * sn) : e;   /* LENGTH: quarters of a slice; ALL: the slice itself; END: on to the end of the sample edit */
        if (p[P_FIT] > 0 && p[P_FIT] < 5)       /* FIT: the edit (START to END) lasts 1 beat, 1, 2 or 4 bars: the speed follows the tempo */
            fit = g_rowlen * 4u * FIT_BEATS[p[P_FIT]];
    } else {                                    /* notes: from the start, C4 = as recorded */
        s0 = a;
        s1 = b;
        semis += (int32_t)note - 60;
    }
    if (s1 > b)
        s1 = b;
    if (s1 > len - 2u)                          /* (the interpolation reads one frame on) */
        s1 = len - 2u;
    if (s0 > s1)
        s0 = s1;
    if (trick(k, FX_OFS, &sv) && s1 > s0)       /* OFS: further in */
        s0 += (uint32_t)clampi(sv, 0, 15) * ((s1 - s0) >> 4);
    v->loop = 0;
    if (note_mode(t) != NM_SLICE && SND_LOOP(t) && s1 > s0 + 128u) {   /* a loop (the notes): its start to the end, both moved to a rising zero crossing */
        uint32_t ls = sed_at(se->gain, len), le = smp_zero(d, len, s1);
        if (ls < s0) ls = s0;
        ls = smp_zero(d, len, ls);
        if (le > s1) le = s1;
        if (ls < s0) ls = s0;
        if (le > ls + 64u) {
            v->loop = (uint8_t)SND_LOOP(t);
            v->ls = ls << SMP_Q;
            s1 = le;
        }
    }
    v->d = d;
    v->lo = s0 << SMP_Q;
    v->hi = s1 << SMP_Q;
    v->rev = (uint8_t)rev;
    v->pos = v->rev ? v->hi : v->lo;
    ratio = semi_ratio(semis);
    if (fit) {                                  /* (32-bit: the edit is under 1M frames) */
        uint32_t fs = b - a < 131072u ? ((b - a) << SMP_Q) / fit : (((b - a) << 12) / fit) << 2;   /* (32-bit: no division bigger than that in the interrupt) */
        v->step = (fs * (ratio >> 4)) >> 12;
        if (!v->step) v->step = 1u;
    } else
        v->step = (((rate << SMP_Q) / 44100u) * (ratio >> 4)) >> 12;   /* the sample's rate, times the pitch */
    if (gate) {                                 /* GATE in a chop: this long (tempo-synced) in place of the MODE's length; the end fades as any hit's */
        uint32_t lim = (uint32_t)((uint64_t)gate * v->step);   /* (output frames x the step: the source frames, in the position's fixed point) */
        if (v->hi - v->lo > lim) {
            if (v->rev) v->lo = v->hi - lim;
            else v->hi = v->lo + lim;
            v->pos = v->rev ? v->hi : v->lo;
        }
    }
    v->step0 = v->step;
    smp_retune(v, tk[t].tb_tr);
    v->g = 0;
    v->gtgt = 32767;
    v->gstep = 32767 / 40;
    v->rel = 2;
    v->fade_at = 0;
    v->drive = 1 + p[P_SDRIVE];
    v->crush = (uint8_t)(trick(k, FX_CRUSH, &sv) ? sv : p[P_SCRUSH]);
    v->play = (uint8_t)(SND_PLAY(t) > 2u ? 0u : SND_PLAY(t));
    v->lp = 0;
    v->on = 1;
}

static void smp_chunk(smpv_t *v, int32_t *out)
{
    const uint8_t *d = v->d;
    uint32_t i, remain;
    int32_t m = crush_mask(v->crush);
    if (!v->on)
        return;
    remain = v->rev ? (v->pos - v->lo) : (v->hi - v->pos);
    if (!v->loop && !v->fade_at && remain < (uint32_t)(v->rel * 260 + 32) * v->step) {   /* the end fades (a loop has none: the envelope ends it) */
        v->fade_at = 1;
        v->gtgt = 0;
        v->gstep = -(32767 / (v->rel * 260 + 32) + 1);
    }
    for (i = 0; i < CHUNK; i++) {
        uint32_t k = v->pos >> SMP_Q, f = v->pos & 0x3FFFu;
        int32_t x0 = BRK_ULAW[d[k]], x1 = BRK_ULAW[d[k + 1u]], s;
        if (v->play) {                          /* HOLD: no interpolation (the aliasing is the point); AMIGA: and the fixed low-pass, ~4.9 kHz */
            s = x0;
            if (v->play == 2u) {
                v->lp += ((s - v->lp) * 16466) >> 15;
                s = v->lp;
            }
        } else
            s = x0 + (((x1 - x0) * (int32_t)f) >> 14);
        s = sat(s * v->drive) & m;
        v->g += v->gstep;
        if ((v->gstep > 0 && v->g > v->gtgt) || (v->gstep < 0 && v->g < v->gtgt))
            v->g = v->gtgt;
        out[i] += (s * v->g) >> 15;
        if (v->loop) {                          /* between its start and its end: round again, or back and forth */
            uint32_t np, over, ll = v->hi - v->ls;
            if (v->rev) {
                np = v->pos > v->step ? v->pos - v->step : 0u;
                if (np <= v->ls) {
                    over = v->ls - np < ll ? v->ls - np : ll - 1u;
                    if (v->loop == 2u) { np = v->ls + over; v->rev = 0; }
                    else np = v->hi - over;
                }
            } else {
                np = v->pos + v->step;
                if (np >= v->hi) {
                    over = np - v->hi < ll ? np - v->hi : ll - 1u;
                    if (v->loop == 2u) { np = v->hi - over; v->rev = 1; }
                    else np = v->ls + over;
                }
            }
            v->pos = np;
        } else if (v->rev) {
            if (v->pos <= v->lo + v->step) { v->on = 0; break; }
            v->pos -= v->step;
        } else {
            v->pos += v->step;
            if (v->pos >= v->hi) { v->on = 0; break; }
        }
    }
    if (v->g <= 0 && v->gtgt == 0)
        v->on = 0;
}

/* ---- a note on track t (k: the cell's two tricks) */
static const tricks_t NO_TRICKS = {FX_NONE, FX_NONE, 0, 0};
static uint8_t tb_inner;                        /* a table's HIT plays the note: the table goes on */
static void tb_apply(uint32_t t, int hit);
static void voice_on(uint32_t t, uint32_t note, uint32_t vol, const tricks_t *k, uint32_t arp_len)
{
    trk_t *v = &tk[t];
    const int8_t *p = prj.snd[t].p;
    const table_t *tb = &prj.tbl[t];
    uint32_t e = prj.snd[t].engine, nm = note_mode(t), i, table = 0, gf = 0, gcell = 0;
    int32_t sv, pt = (int32_t)note << 8, old_pit = v->pitch;   /* (old_pit: an FM release's note) */
    if (note == NOTE_OFF) {
        v->gt = 0;
        v->gate = 0;
        if (v->stage && v->stage < 4u) v->stage = 4;
        xv_release(t);
        if (e == E_FM && t == fm_trk) {
            fm6_note_t *n = &fmn[fm_cur];
            if (n->live && n->down) fm6_note_key(n, fm_patch, 0);
        }
        return;
    }
    {                                           /* GATE: the cell's, else the sound's own (PULSE, WAVE: the POLY page) */
        uint32_t gq = trick(k, FX_GATE, &sv) ? (uint32_t)clampi(sv, 0, 64) : (POLY_OK(e) && nm == NM_NOTE ? GATE_Q[SND_GATE(t)] : 0u);
        gf = (gq * g_rowlen) >> 2;
        if (gq && gf < CHUNK * 2u) gf = CHUNK * 2u;
        gcell = gq && trick(k, FX_GATE, &sv);
    }
    if (POLY_OK(e) && nm == NM_NOTE && !tb_inner) {   /* POLY: the voice that sounds goes on by itself, with its own envelope */
        int32_t gv0;
        uint32_t poly = SND_POLY(t);
        int glide0 = (trick(k, FX_GLIDE, &gv0) || p[P_GLIDE]) && v->stage && v->stage < 4u;
        if (poly <= 1u && !glide0) {            /* one voice: the new note takes over, a chord's other notes stop (their gain ramps down in a chunk) */
            uint32_t q;
            for (q = 0; q < NXV; q++)
                xv[t][q].stage = 0, xv[t][q].env = 0, xv[t][q].gate = 0, xv[t][q].gt = 0;
        }
        if (poly > 1u && !glide0 && v->stage) {
            xv_t *x = xv_alloc(t, poly - 1u);
            x->stage = v->stage; x->gate = v->gate; x->vol = (uint8_t)(v->volq >> 16); x->shape = v->shape; x->crush = v->crush;
            x->env = v->env; x->amp = v->amp; x->pit = v->pitch + v->sweep; x->lp = v->lp; x->dc = v->dc; x->ph = v->ph;
            x->age = ++xv_age;
            x->gt = v->gt;                      /* (its gate runs on) */
            x->pe = v->pe; x->ph2 = v->ph2; x->rn = v->rn; x->dcal = v->dcal;   /* (PD: its envelopes and line 2 too) */
            v->env = 0;                         /* (the new note starts its own envelope) */
        }
    }
    if (!tb_inner) {                            /* a new note: its table from the first step */
        v->tb_run = 0;
        v->tb_tr = 0;
        v->tb_vsl = 0;
        tb_now[t] = NTSTEP;
        if (tb->on) {
            table = 1;
            v->tb_run = 1;
            v->tb_i = 0;
            v->tb_cnt = 0;
            v->tb_note = (uint8_t)note;
            v->tb_tr = (int8_t)clampi(tb->s[0].tr, -48, 48);
            if (tb->s[0].vol) vol = tb->s[0].vol & 15u;
        }
    }
    trig_ms[t] = fm1_ms;
    v->vol = (uint8_t)vol;
    v->volq = (int32_t)vol << 16;
    v->vslide = (int8_t)(trick(k, FX_VSL, &sv) ? sv : 0);
    v->npan = (int8_t)(trick(k, FX_PAN, &sv) ? sv : 0);
    if (p[P_MLFRT]) {                           /* LFO KEY: the LFO starts again with each note */
        v->lfo_ph = 0;
        v->lfo_rnd = xr(&rnd_isr);
    }
    v->bend = 0;
    v->arp_n = 0;
    v->shape = (uint8_t)p[P_SHAPE];
    v->crush = (uint8_t)(e == E_PD ? 0 : p[P_CRUSH]);   /* (PD: that knob is ENV>DCA) */
    v->vib = (uint8_t)(e == E_FM ? 0 : p[P_VIB]);
    if (nm == NM_NOTE) {
        int32_t gv;
        int fg = trick(k, FX_GLIDE, &gv);
        int glide = (fg || (IS_OSC(e) && p[P_GLIDE])) && v->stage && v->stage < 4u;
        if (glide) {
            v->ptgt = pt;
            v->glide = fg ? 1 + gv * gv / 6 : 1 + p[P_GLIDE] * p[P_GLIDE] / 6;
        } else {
            v->pitch = v->ptgt = pt;
            v->glide = 0;
            v->sweep = e <= E_NOISE ? p[P_SWEEP] * 512 : 0;
            if (v->env < 6000 && (e <= E_WAVE || e == E_PD))
                v->ph = v->ph2 = 0;             /* the same start every time (chip punch), when it cannot click */
        }
        if (trick(k, FX_ARP, &sv) && sv >= 0 && sv < 14) {
            v->arp_n = (uint8_t)CHORDS[sv].n;
            for (i = 0; i < 4u; i++)
                v->arp_off[i] = CHORDS[sv].off[i];
            v->arp_i = 0;
            v->arp_cnt = 0;
            v->arp_len = arp_len ? arp_len * 3u / (uint32_t)clampi(e <= E_NOISE ? p[P_ARPV] : 3, 1, 8) : 700u;
        }
        if (trick(k, FX_VIB, &sv)) v->vib = (uint8_t)sv;
        if (trick(k, FX_BEND, &sv)) v->bend = sv;
        if (trick(k, FX_SHAPE, &sv)) v->shape = (uint8_t)sv;
        if (trick(k, FX_CRUSH, &sv)) v->crush = (uint8_t)sv;
        if (trick(k, FX_PITCH, &sv)) v->pitch = v->ptgt = pt + sv * 256;
        if (POLY_OK(e) && !tb_inner && !glide && trick(k, FX_CHD, &sv) && sv >= 0 && sv < 14) {   /* CHD: the chord's other notes, each its own voice */
            for (i = 1; i < (uint32_t)CHORDS[sv].n && i <= NXV; i++) {
                xv_t *x = xv_alloc(t, NXV);
                x->pit = v->pitch + CHORDS[sv].off[i] * 256;
                x->vol = (uint8_t)vol; x->shape = v->shape; x->crush = v->crush;
                x->gate = 1; x->env = 0; x->stage = 1; x->ph = 0; x->lp = x->dc = 0; x->gt = gf;
                if (p[P_ATT] == 0) { x->env = 65535; x->stage = 2; }
                x->age = ++xv_age;
                x->ph2 = 0; x->rn = 0x9E3779B9u + i * 0x7F4A7C15u; x->dcal = 0;
                if (e == E_PD) pde_start(&x->pe, prj.pdx[t]);
            }
        }
        if (!v->lfsr) v->lfsr = 1;
        if (e == E_FM && t == fm_trk && !(v->glide && v->stage)) {   /* a new FM voice; the last one releases */
            fm6_note_t *old = &fmn[fm_cur], *n;
            const uint8_t *fp = fm_patch;
            if (old->live && old->down) fm6_note_key(old, fp, 0);
            fm_vpit[fm_cur] = old_pit;          /* the note it was playing (before this one) */
            fm_cur ^= 1u;
            n = &fmn[fm_cur];
            fm6_note_init(n, fp, (int32_t)note + fp[FP_TRNSP] - 24, (int32_t)(vol * 8u + 7u), 1);
            fm6_lfo_key(&fm_lfo);
        }
    } else if (e == E_DIGI)
        dig_on(t, cell_idx(note) & 15u, (trick(k, FX_PITCH, &sv) ? sv : 0) + v->tb_tr + (cell_idx(note) >= 16u ? 12 : 0), trick(k, FX_CRUSH, &sv) ? sv : -1);
    else if (e == E_KIT)
        drum_on(t, cell_idx(note) & 15u, (trick(k, FX_PITCH, &sv) ? sv : 0) + v->tb_tr + (cell_idx(note) >= 16u ? 12 : 0), trick(k, FX_CRUSH, &sv) ? sv : -1);   /* (17..32: the same drum, tuned up) */
    else {
        if (nm == NM_SLICE && cell_idx(note) >= 16u) smp_extra = 12;
        smp_gate = nm == NM_SLICE && gcell ? gf : 0u;
        smp_on(t, nm == NM_SLICE ? cell_idx(note) & 15u : note, k);
    }
    if (IS_SMP(e) && nm == NM_NOTE)
        smp_on(t, note, k);
    v->note = (uint8_t)note;
    if (!(v->glide && v->stage) || v->stage == 4u) {
        v->stage = 1;
        if (p[P_ATT] == 0) v->env = 65535, v->stage = 2;
        if (e == E_PD) pde_start(&v->pe, prj.pdx[t]);
    }
    v->gate = 1;
    if (!tb_inner)
        v->gt = nm == NM_NOTE ? gf : 0u;        /* GATE: the main voice lets go after its time */
    if (table)
        tb_apply(t, 0);                         /* the first step's trick (its pitch and volume are in) */
}

static void voice_let_go(uint32_t t)             /* the track's own voice releases (the extras do not) */
{
    trk_t *v = &tk[t];
    v->gt = 0;
    v->gate = 0;
    if (v->stage && v->stage < 4u)
        v->stage = 4;
    if (prj.snd[t].engine == E_FM && t == fm_trk) {
        fm6_note_t *n = &fmn[fm_cur];
        if (n->live && n->down) fm6_note_key(n, fm_patch, 0);
    }
}
static void voice_off(uint32_t t)
{
    voice_let_go(t);
    xv_release(t);
}
static void gate_tick(uint32_t t)                /* GATE, once a chunk: each voice counts its own time and releases by itself (its envelope's release) */
{
    uint32_t k;
    if (tk[t].gt) {
        if (tk[t].gt <= CHUNK) voice_let_go(t);
        else tk[t].gt -= CHUNK;
    }
    for (k = 0; k < NXV; k++) {
        xv_t *x = &xv[t][k];
        if (!x->gt) continue;
        if (x->gt <= CHUNK) {
            x->gt = 0;
            x->gate = 0;
            if (x->stage && x->stage < 4u) x->stage = 4;
        } else
            x->gt -= CHUNK;
    }
}

static void voice_cut(uint32_t t)                /* CUT: the note stops now, whatever plays it */
{
    voice_off(t);
    for (uint32_t j = 0; j < NDV; j++)
        drum_choke(&drum[t][j]);
    smp[t][0].gtgt = smp[t][1].gtgt = 0;
    smp[t][0].gstep = smp[t][1].gstep = -(32767 / 120);
}

static void tb_stop(uint32_t t)
{
    tk[t].tb_run = 0;
    tk[t].tb_vsl = 0;
    tb_now[t] = NTSTEP;
}

static void voices_silence(void)                 /* (the stop: the tables stop too, no HIT starts a note again) */
{
    uint32_t t;
    for (t = 0; t < NTRK; t++) {
        voice_off(t);
        tb_stop(t);
    }
}

static void voice_kill(uint32_t t)               /* the engine changed (t NTRK: all tracks): the old voices go now, */
{                                                /* nothing would play them out (the gain fades in a chunk) */
    uint32_t a = t < NTRK ? t : 0u, b = t < NTRK ? t + 1u : NTRK;
    for (t = a; t < b; t++) {
        tk[t].gate = 0;
        tk[t].stage = 0;
        tk[t].env = 0;
        xv_clear(t);
        tk[t].tb_tr = 0;
        tb_stop(t);
        for (uint32_t j = 0; j < NDV; j++)
            drum[t][j].on = 0;
        smp[t][0].on = smp[t][1].on = 0;
        if (t == fm_trk)
            fmn[0].live = fmn[1].live = 0;
    }
}

/* ---- the table of a track (TABLE): from each note, a step every SPEED ticks; each step its pitch over the
 * note, its volume, its trick. HIT plays the note again (only while it is held: an OFF, a stop end it) */
static void tb_apply(uint32_t t, int hit)
{
    trk_t *v = &tk[t];
    const tstep_t *s = &prj.tbl[t].s[v->tb_i % NTSTEP];
    uint32_t e = prj.snd[t].engine;
    int32_t fv = s->fxv;
    v->tb_tr = (int8_t)clampi(s->tr, -48, 48);
    tb_now[t] = v->tb_i;
    if (s->vol) {
        v->vol = (uint8_t)(s->vol & 15u);
        v->volq = (int32_t)v->vol << 16;
    }
    if (IS_SMP(e)) {                        /* (the other engines take the pitch in track_chunk) */
        smpv_t *sv = &smp[t][smp_next[t] ^ 1u];
        if (sv->on) smp_retune(sv, v->tb_tr);
    }
    switch (s->fx) {
    case TB_HIT:
        if (hit && v->gate) {
            tb_inner = 1;
            voice_on(t, v->tb_note, v->vol, &NO_TRICKS, 0);
            tb_inner = 0;
        }
        break;
    case TB_CUT: voice_cut(t); break;
    case TB_VIB: v->vib = (uint8_t)clampi(fv, 0, 15); break;
    case TB_BEND: v->bend = clampi(fv, -15, 15); break;
    case TB_SHAPE: v->shape = (uint8_t)clampi(fv, 0, 7); break;
    case TB_CRUSH:
        v->crush = (uint8_t)clampi(fv, 0, 7);
        if (IS_SMP(e)) smp[t][smp_next[t] ^ 1u].crush = v->crush;
        if (IS_KIT(e)) drum[t][drum_last[t]].crush = v->crush;
        break;
    case TB_VSL: v->tb_vsl = (int8_t)clampi(fv, -15, 15); break;
    case TB_PAN: v->npan = (int8_t)clampi(fv, -7, 7); break;
    }
}

static void tb_chunk(uint32_t t)                /* once a chunk, before the track renders */
{
    trk_t *v = &tk[t];
    const table_t *tb = &prj.tbl[t];
    const tstep_t *s;
    uint32_t len, n, next;
    if (!v->tb_run)
        return;
    if (!tb->on) {                              /* turned off while it ran */
        tb_stop(t);
        v->tb_tr = 0;
        return;
    }
    n = g_ticklen * (uint32_t)clampi(tb->speed, 1, 24);
    v->tb_cnt += CHUNK;
    if (v->tb_cnt < n)
        return;
    v->tb_cnt -= n;                             /* (a step lasts at least a tick: 367 frames, never two a chunk) */
    if (v->tb_cnt >= n)
        v->tb_cnt = 0;
    len = (uint32_t)clampi(tb->len, 1, NTSTEP);
    s = &tb->s[v->tb_i % NTSTEP];
    if (s->fx == TB_HOP && (uint32_t)s->fxv < len)
        next = (uint32_t)s->fxv;
    else if (v->tb_i + 1u < len)
        next = v->tb_i + 1u;
    else if (tb->loop < len)
        next = tb->loop;
    else {
        v->tb_run = 0;                          /* the end, no loop: the last step stays */
        return;
    }
    v->tb_i = (uint8_t)next;
    tb_apply(t, 1);
}

/* ---- the LFO of a track, once a chunk: -32767..32767 x depth / 15 */
static void lfo_chunk(trk_t *v, const int8_t *p)
{
    int32_t w;
    uint32_t o = v->lfo_ph;
    if (!p[P_LFOD] || !p[P_LFOA]) {
        v->lfo = 0;
        return;
    }
    v->lfo_ph += lfo_inc[clampi(p[P_LFOR], 0, 10)];
    switch (p[P_LFOW]) {
    case 1: w = (int32_t)(v->lfo_ph >> 16); w = (w < 32768 ? w : 65535 - w) * 2 - 32767; break;
    case 2: w = v->lfo_ph < 0x80000000u ? 32767 : -32767; break;
    case 3: w = (int32_t)(v->lfo_ph >> 16) - 32768; break;
    case 4:
        if (v->lfo_ph < o) v->lfo_rnd = xr(&rnd_isr);
        w = (int32_t)(v->lfo_rnd >> 17) - 16384;
        w *= 2;
        break;
    default: w = sine(v->lfo_ph); break;
    }
    v->lfo = (w * p[P_LFOA]) / 15;
}

/* ---- one track, one chunk: the engine, the envelope, the effect -> out (mono) */
/* a KIT track's keys that have a pan or sends of their own (a copied kit): each one's output, at the track's level, for the
 * mixer (kawa_seq.c), which adds the difference from the track's own pan and sends; the track's insert and SAT do not see it */
static int32_t kit_vb[NDV][CHUNK];
static struct { int8_t pan; uint8_t e, v; } kit_vx[NDV];
static uint32_t kit_nx;
static void xv_chunk(uint32_t t, int32_t *out, int32_t ton, int32_t lfv, int32_t trim, uint32_t pwm_duty)
{                                               /* the track's other voices, each with its own envelope, added to out */
    const int8_t *p = prj.snd[t].p;
    uint32_t e = prj.snd[t].engine, k, i;
    static const uint32_t DUTY[4] = {0x20000000u, 0x40000000u, 0x80000000u, 0xC0000000u};
    for (k = 0; k < NXV; k++) {
        xv_t *x = &xv[t][k];
        int32_t gain, tgt, amp, da, m, lp, inc;
        uint32_t ph, duty;
        if (!x->stage && !x->amp)
            continue;
        xv_env(x, p);
        if (e == E_PD) {                        /* PD: the DCA (as the track's voice does) and the other envelopes */
            pde_run(&x->pe, prj.pdx[t], x->stage == 4u);
            if (x->stage == 4u) {
                x->dcal -= ENV_RATE[p[P_REL] & 15] >> 1;
                if (x->dcal < 0) x->dcal = 0;
            } else if (x->stage)
                x->dcal = 65535 - (int32_t)(((int64_t)(65535 - x->env) * (p[P_EDCA] & 15) * 4369) >> 16);
            else
                x->dcal = 0;
            gain = (int32_t)(((uint32_t)x->dcal * (uint32_t)x->dcal) >> 17);
        } else
            gain = (int32_t)(((uint32_t)x->env * (uint32_t)x->env) >> 17);
        tgt = (int32_t)(((int64_t)gain * ((int32_t)x->vol * 18)) >> 8);
        tgt = (int32_t)(((int64_t)tgt * ((p[P_VOL] & 15) * 5461)) >> 16);
        tgt = (int32_t)(((int64_t)tgt * lfv) >> 15);
        tgt = (int32_t)(((int64_t)tgt * trim) >> 15);
        if (lv_mute >> t & 1u)
            tgt = 0;
        inc = (int32_t)pitch_inc(x->pit + ((lv_mask >> t & 1u) ? lv_transpose * 256 : 0));
        m = crush_mask(x->crush);
        duty = e == E_PULSE ? (x->shape < 4u ? DUTY[x->shape] : pwm_duty) : 0u;
        ph = x->ph;
        lp = x->lp;
        amp = x->amp;
        da = (tgt - amp) / (int32_t)CHUNK;
        if (e == E_PD) {                        /* PD: both lines, as the track's voice (the first note is not the only one that rings) */
            pdc_t pdc;
            uint32_t ph2 = x->ph2, rn = x->rn ? x->rn : 0x9E3779B9u;
            pd_ctx(&pdc, p, prj.pdx[t], &x->pe, (uint32_t)x->shape, x->pit + ((lv_mask >> t & 1u) ? lv_transpose * 256 : 0), (int32_t)pwm_duty);
            for (i = 0; i < CHUNK; i++) {
                int32_t s = pd_sample(&pdc, &ph, &ph2, &rn);
                lp += (int32_t)(((int64_t)(s - lp) * ton) >> 15);
                x->dc += (lp * 256 - x->dc) >> 11;
                out[i] += (int32_t)(((int64_t)((lp - (x->dc >> 8)) >> 1) * amp) >> 15);
                amp += da;
            }
            x->ph2 = ph2;
            x->rn = rn;
            x->ph = ph;
            x->lp = lp;
            x->amp = tgt;
            continue;
        }
        for (i = 0; i < CHUNK; i++) {
            int32_t s;
            if (e == E_PULSE)
                s = (ph < duty ? 32767 : -32767) + blep(ph, (uint32_t)inc) - blep(ph - duty, (uint32_t)inc);
            else
                s = (WAVES[x->shape & 7u][ph >> 27] * 2 - 15) * 2184;
            ph += (uint32_t)inc;
            s &= m;
            lp += (int32_t)(((int64_t)(s - lp) * ton) >> 15);
            x->dc += (lp * 256 - x->dc) >> 11;
            out[i] += (int32_t)(((int64_t)((lp - (x->dc >> 8)) >> 1) * amp) >> 15);
            amp += da;
        }
        x->ph = ph;
        x->lp = lp;
        x->amp = tgt;
    }
}

static void track_chunk(uint32_t t, int32_t *out)
{
    trk_t *v = &tk[t];
    const int8_t *p = prj.snd[t].p;
    uint32_t e = prj.snd[t].engine, i, dest = (uint32_t)p[P_LFOD];
    int32_t raw[CHUNK], pit, gain, tgt, da, amp, amp0, fxt = p[P_FXT], fxa, fxb = p[P_FXB], fxm = p[P_FXM];
    kit_nx = 0;
    gate_tick(t);
    int32_t ton = TON_A[clampi(IS_KIT(e) ? p[P_KTON] : IS_SMP(e) ? p[P_STON] : e == E_PD ? 15 : p[P_TON], 0, 15)];   /* (PD: that knob is ENV>DCW) */
    if (v->fxo & 1u) fxt = v->fxo_t;            /* a cell's EFFECT commands: this track's effect, until the song stops */
    fxa = (v->fxo & 2u) ? v->fxo_a : fxa_q3(p[P_FXA], fxt);
    if (v->fxo & 4u) fxb = v->fxo_b;
    if (v->fxo & 8u) fxm = v->fxo_m;
    int active = v->stage != 0 || v->amp != 0;
    lfo_chunk(v, p);
    switch (v->stage) {                         /* ADSR, once a chunk */
    case 1:
        v->env += ENV_RATE[p[P_ATT] & 15];
        if (v->env >= 65535) { v->env = 65535; v->stage = 2; }
        break;
    case 2:
        tgt = p[P_SUS] * 4369;
        v->env -= ENV_RATE[p[P_DEC] & 15] >> 1;
        if (v->env <= tgt) { v->env = tgt; v->stage = tgt ? 3 : 0; }
        break;
    case 4:
        v->env -= ENV_RATE[p[P_REL] & 15] >> 1;
        if (v->env <= 0) { v->env = 0; v->stage = 0; }
        break;
    }
    if (e == E_PD) pde_run(&v->pe, prj.pdx[t], v->stage == 4u);   /* (PD: DCW 1, DCO 1, DCW 2, DCO 2, DCA 2) */
    if (e == E_PD) {                            /* the DCA: the envelope shapes the level this far (15: all of it; 0: the level holds while the note does) */
        if (v->stage == 4u) {
            v->dcal -= ENV_RATE[p[P_REL] & 15] >> 1;
            if (v->dcal < 0) v->dcal = 0;
        } else if (v->stage)
            v->dcal = 65535 - (int32_t)(((int64_t)(65535 - v->env) * (p[P_EDCA] & 15) * 4369) >> 16);
        else
            v->dcal = 0;
    }
    env_now[t] = (uint16_t)v->env;
    env_stage[t] = v->stage;
    for (i = 0; i < CHUNK; i++)
        raw[i] = 0;
    /* pitch: glide, bend, sweep, vibrato, arpeggio, the live octave, the LFO */
    if (v->glide) {
        if (v->pitch < v->ptgt) { v->pitch += v->glide; if (v->pitch > v->ptgt) v->pitch = v->ptgt; }
        else if (v->pitch > v->ptgt) { v->pitch -= v->glide; if (v->pitch < v->ptgt) v->pitch = v->ptgt; }
    }
    v->pitch += v->bend;
    v->pitch = clampi(v->pitch, -48 * 256, 160 * 256);   /* (a long BEND, a table's, stays in range) */
    v->sweep = (int32_t)(((int64_t)v->sweep * 64880) >> 16);   /* tau ~35 ms */
    pit = v->pitch + v->sweep + ((lv_mask >> t & 1u) ? lv_transpose * 256 : 0) + v->tb_tr * 256;
    if (v->vib) {
        v->vph += 9350000u;                     /* ~6 Hz */
        pit += (sine(v->vph) * v->vib * 14) >> 15;
    }
    if (v->arp_n) {
        v->arp_cnt += CHUNK;
        if (v->arp_cnt >= v->arp_len) {
            v->arp_cnt -= v->arp_len;
            if (++v->arp_i >= v->arp_n) v->arp_i = 0;
        }
        pit += v->arp_off[v->arp_i] * 256;
    }
    if (dest == LFD_PITCH)
        pit += (v->lfo * p[P_LFOA] * 4) >> 15;
    if (dest == LFD_FILT)
        fxa = clampi(fxa + ((v->lfo * 64) >> 15), 0, 120);
    if (p[P_MENVA] || p[P_MVELA])               /* MODULATION: the envelope and the velocity open the effect */
        fxa = clampi(fxa + ((v->env * p[P_MENVA]) >> 13) + ((v->vol * p[P_MVELA]) >> 1), 0, 120);
    if (p[P_MENVP] && e != E_PD)                /* ... and bend the pitch (PD: DCO 1's own envelope does) */
        pit += (v->env * p[P_MENVP]) >> 8;
    if (v->vslide || v->tb_vsl) {               /* VSL: the volume slides over the row (a table's: on) */
        v->volq = clampi(v->volq + (v->vslide + v->tb_vsl) * (int32_t)vsl_k, 0, 15 << 16);
        v->vol = (uint8_t)(v->volq >> 16);
    }
    if (IS_OSC(e) && active) {
        uint32_t inc, inc2 = 0, duty = 0x80000000u, ph = v->ph, ph2 = v->ph2;
        int32_t m = crush_mask(v->crush), lp = v->lp, det = p[P_DETUNE];
        int uni = (lv_mask >> t & 1u) ? lv_uni : 0;
        pdc_t pdc;
        uint32_t rn = v->rn ? v->rn : 0x9E3779B9u;
        if (e == E_NOISE)
            pit += 48 * 256;                    /* the noise clock runs four octaves over the note */
        inc = pitch_inc(pit);
        if (e != E_NOISE && e != E_PD && (uni || det))
            inc2 = uni == 2 ? inc >> 1 : inc + (inc >> 7) + (uint32_t)(((uint64_t)inc * (uint32_t)det) >> 11);
        if (e == E_PD)                          /* both lines: their DCW, pitch and level (the envelopes, the LFO) */
            pd_ctx(&pdc, p, prj.pdx[t], &v->pe, (uint32_t)v->shape, pit, dest == LFD_SHAPE ? (v->lfo * 128) >> 15 : 0);
        if (e == E_PULSE) {
            static const uint32_t DUTY[4] = {0x20000000u, 0x40000000u, 0x80000000u, 0xC0000000u};
            if (v->shape < 4u && dest != LFD_SHAPE)
                duty = DUTY[v->shape];
            else {
                v->pwm += 1400000u;             /* ~1 Hz */
                duty = 0x80000000u + (uint32_t)((dest == LFD_SHAPE ? v->lfo : sine(v->pwm)) * 40000);
            }
        }
        for (i = 0; i < CHUNK; i++) {
            int32_t s;
            if (e == E_PULSE) {
                s = (ph < duty ? 32767 : -32767) + blep(ph, inc) - blep(ph - duty, inc);
                ph += inc;
                if (inc2) {
                    s += (ph2 < duty ? 32767 : -32767) + blep(ph2, inc2) - blep(ph2 - duty, inc2);
                    s = (int32_t)(((int64_t)s * 23170) >> 15);
                    ph2 += inc2;
                }
            } else if (e == E_PD) {
                s = pd_sample(&pdc, &ph, &ph2, &rn);
            } else if (e == E_WAVE) {
                const uint8_t *w = WAVES[v->shape & 7u];
                s = (w[ph >> 27] * 2 - 15) * 2184;
                ph += inc;
                if (inc2) {
                    s = ((s + (w[ph2 >> 27] * 2 - 15) * 2184) * 23170) >> 15;
                    ph2 += inc2;
                }
            } else {
                uint32_t o = ph;
                ph += inc;
                if (ph < o) {                   /* one LFSR step per wrap of the noise clock */
                    uint32_t l = v->lfsr, b = (l ^ (l >> (v->shape ? 6u : 1u))) & 1u;
                    v->lfsr = (l >> 1) | (b << 14);
                }
                s = (v->lfsr & 1u) ? 26000 : -26000;
            }
            s &= m;
            lp += (int32_t)(((int64_t)(s - lp) * ton) >> 15);
            v->dc += (lp * 256 - v->dc) >> 11;  /* ~3 Hz high-pass, as the chips' output capacitors */
            raw[i] = (lp - (v->dc >> 8)) >> 1;
        }
        v->ph = ph;
        v->ph2 = ph2;
        v->rn = rn;
        v->lp = lp;
    } else if (e == E_FM) {
        const uint8_t *fp = fm_patch;
        if (t != fm_trk) {                      /* (a second FM track cannot happen: the editor refuses it) */
            active = 0;
        } else {
            if (fm_seen != fm_gen) {            /* a new patch: its LFO */
                fm_seen = fm_gen;
                fm6_lfo_reset(&fm_lfo, fp);
            }
            if (fm_pos == 0u) {                 /* a new block of 32 */
                int32_t lv, ld, lf, k;
                uint32_t j;
                int32_t bri = (p[P_FMBRI] + (dest == LFD_SHAPE ? (v->lfo * 10) >> 15 : 0)) * 48;
                for (j = 0; j < (uint32_t)CTL; j++)
                    fm_buf[j] = 0;
                lv = fm6_lfo_sample(&fm_lfo);
                ld = fm6_lfo_delay(&fm_lfo);
                for (k = 0; k < 2; k++) {
                    fm6_note_t *n = &fmn[k];
                    int32_t bus[CTL], vp = k == (int32_t)fm_cur ? pit : pit - v->pitch + fm_vpit[k];
                    lf = fm6_note_logfreq((vp >> 4) + (fp[FP_TRNSP] - 24) * 16, 0);   /* (the release: its own note) */
                    if (cpu_shed && k != fm_cur)
                        n->live = 0;            /* (the governor: no release voice) */
                    if (!n->live)
                        continue;
                    if (fm6_note_compute(n, fp, bus, lv, ld, lf, fm_alg, fm_fb, fm_dt, bri << 16)) {
                        for (j = 0; j < (uint32_t)CTL; j++) {
                            int32_t x = bus[j] - n->dc;
                            n->dc += x >> 10;   /* FM puts sidebands at 0 Hz */
                            fm_buf[j] += x >> 10;
                        }
                    }
                    if (!n->down && fm6_note_done(n, fp, fm_alg))
                        n->live = 0;
                }
            }
            for (i = 0; i < CHUNK; i++)
                raw[i] = fm_buf[fm_pos + i];
            fm_pos = (uint8_t)(fm_pos ^ CHUNK);
            if (!fmn[0].live && !fmn[1].live && !v->stage)
                active = 0;
        }
    } else if (IS_KIT(e)) {
        if (cpu_shed >= 3u) drum[t][drum_next[t]].on = 0;   /* (the governor: the older voice goes) */
        for (i = 0; i < NDV; i++) {
            drum_t *dv = &drum[t][i];
            if (dv->on && (dv->xp || dv->xe || dv->xv)) {   /* a key with its own pan or sends: its own buffer, for the mixer */
                int32_t *vb = kit_vb[kit_nx];
                uint32_t j;
                for (j = 0; j < CHUNK; j++)
                    vb[j] = 0;
                dv_chunk(dv, vb);
                for (j = 0; j < CHUNK; j++)
                    raw[j] += vb[j];
                kit_vx[kit_nx].pan = dv->xp;
                kit_vx[kit_nx].e = dv->xe;
                kit_vx[kit_nx].v = dv->xv;
                kit_nx++;
            } else
                dv_chunk(dv, raw);
        }
        if (ton < 32767)
            for (i = 0; i < CHUNK; i++) { v->lp += (int32_t)(((int64_t)(raw[i] - v->lp) * ton) >> 15); raw[i] = v->lp; }
        active = 1;
    } else {
        if (cpu_shed >= 3u) smp[t][smp_next[t]].on = 0;
        if (!v->stage) {                        /* a loop has no end of its own: the envelope's is the end */
            if (smp[t][0].loop) smp[t][0].on = 0;
            if (smp[t][1].loop) smp[t][1].on = 0;
        }
        smp_chunk(&smp[t][0], raw);
        smp_chunk(&smp[t][1], raw);
        if (ton < 32767)
            for (i = 0; i < CHUNK; i++) { v->lp += (int32_t)(((int64_t)(raw[i] - v->lp) * ton) >> 15); raw[i] = v->lp; }
        active = 1;
    }
    if (!active && !v->amp)
        return;
    /* the envelope and the note's volume, ramped over the chunk */
    gain = e == E_PD ? (int32_t)(((uint32_t)v->dcal * (uint32_t)v->dcal) >> 17) : (int32_t)(((uint32_t)v->env * (uint32_t)v->env) >> 17);
    tgt = (int32_t)(((int64_t)gain * ((v->volq * 18) >> 16)) >> 8);   /* vol 15 -> ~1.05 x gain */
    tgt = (int32_t)(((int64_t)tgt * ((p[P_VOL] & 15) * 5461)) >> 16);   /* MIX VOLUME: 12 = x 1 (no division) */
    if (dest == LFD_VOL)
        tgt = (int32_t)(((int64_t)tgt * (32767 - ((32767 - v->lfo) >> 1) * 1)) >> 15);
    if (POLY_OK(e))                             /* (the voices share the level: each a little under when more sound) */
        tgt = (int32_t)(((int64_t)tgt * PSC[xv_count(t)]) >> 15);
    if (lv_mute >> t & 1u)
        tgt = 0;
    amp = amp0 = v->amp;
    da = (tgt - amp) / (int32_t)CHUNK;
    for (i = 0; i < CHUNK; i++) {
        out[i] = (int32_t)(((int64_t)raw[i] * amp) >> 15);
        amp += da;
    }
    v->amp = tgt;
    if (kit_nx) {                               /* the keys with their own pan or sends: their buffers go the way of the track's, at its level */
        uint32_t j;
        for (j = 0; j < kit_nx; j++) {
            int32_t a = amp0;
            for (i = 0; i < CHUNK; i++) {
                kit_vb[j][i] = (int32_t)(((int64_t)kit_vb[j][i] * a) >> 15);
                a += da;
            }
        }
    }
    if (POLY_OK(e) && cpu_shed < 2u) {          /* POLY: the other voices (the load governor leaves them out when the load is high) */
        int32_t lfv = dest == LFD_VOL ? 32767 - ((32767 - v->lfo) >> 1) : 32767;
        uint32_t pwm_duty = e == E_PD ? (uint32_t)(dest == LFD_SHAPE ? (v->lfo * 128) >> 15 : 0) : 0x80000000u + (uint32_t)(sine(v->pwm) * 40000);   /* (PD: the LFO's DCW) */
        xv_chunk(t, out, ton, lfv, PSC[xv_count(t)], pwm_duty);
    }
    if (cpu_shed < 2u)                          /* (the load governor: kawa_seq.c) */
        fx_insert(&v->fx, fxt, fxa, fxb, fxm, out, CHUNK);
}
