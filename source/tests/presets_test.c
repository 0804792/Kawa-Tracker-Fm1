/* SPDX-License-Identifier: GPL-3.0-only */
/* KAWA's factory presets on this computer (firmware/gen/kawa_presets.h, from tools/gen_presets.py): the source list
 * (breaks, MY entries, then the presets), what smp_source gives for each, the names on the screen, and that a note
 * on each preset sounds and ends. Exits non-zero on a failure.   tests/run_presets_test.sh */
#define main kawa_host_main
#include "../firmware/src/kawa.c"
#undef main
#include <stdio.h>

static int bad;
static void chk(int ok, const char *what, uint32_t i)
{
    if (!ok) { printf("FAIL  %s (%u)\n", what, i); bad = 1; }
}

int main(void)
{
    uint32_t i, j, k;
    const uint8_t *d;
    uint32_t len, rate;
    char s[48];
    tricks_t none;
    memset(&none, 0, sizeof none);
    printf("presets: %u, %u bytes of %u\n", (unsigned)PRE_N, (unsigned)PRE_BYTES, (unsigned)PRE_BUDGET);
    chk(PRE_BYTES <= PRE_BUDGET, "inside the budget", 0);
    chk(SRC_N == BRK_N + NUSR + PRE_N && SRC_N <= 127u, "the source list fits an int8", SRC_N);
    chk(PRE_OFF[PRE_N] <= PRE_BYTES, "the pool holds them all", 0);
    for (i = 0; i < SRC_N; i++) {               /* every source in the list */
        int ok = smp_source(i, &d, &len, &rate);
        if (i < BRK_N) chk(ok && len == BRK_LEN && rate == BRK_SR, "a break", i);
        else if (i < BRK_N + NUSR) chk(!ok, "no user entry in the host test's flash", i);
        else {
            uint32_t p = i - BRK_N - NUSR;
            chk(ok, "a preset resolves", i);
            chk(len == PRE_OFF[p + 1] - PRE_OFF[p] && len > 64u, "its length", i);
            chk(rate >= 2000u && rate <= 48000u && rate == PRE_RATE[p], "its rate", i);
            chk(d == PRE_DATA + PRE_OFF[p], "its data", i);
        }
    }
    chk(!smp_source(SRC_N, &d, &len, &rate), "past the list: nothing", SRC_N);
    for (i = 0; i < PRE_N; i++) {               /* the name on the SOURCE line */
        src_text((int32_t)(BRK_N + NUSR + i), s);
        chk(strcmp(s, PRE_NAME[i]) == 0 && s[0], "the name on the screen", i);
    }
    for (i = 0; i < PRE_N; i++) {               /* a note: it sounds, and it ends */
        int32_t peak = 0;
        uint32_t frames = 0, on;
        memset(&prj.snd[0], 0, sizeof prj.snd[0]);
        memset(smp, 0, sizeof smp);
        memset(&prj.sed[0], 0, sizeof prj.sed[0]);
        prj.snd[0].engine = E_SAMPLER;
        prj.snd[0].p[P_SRC] = (int8_t)(BRK_N + NUSR + i);
        sed_reset(&prj.sed[0]);
        smp_on(0, 60, &none);
        for (j = 0; j < 44100u * 3u / CHUNK; j++) {
            int32_t o[CHUNK];
            for (k = 0; k < CHUNK; k++) o[k] = 0;
            smp_chunk(&smp[0][0], o);
            smp_chunk(&smp[0][1], o);
            for (k = 0; k < CHUNK; k++) { int32_t a = o[k] < 0 ? -o[k] : o[k]; if (a > peak) peak = a; }
            frames += CHUNK;
            on = smp[0][0].on || smp[0][1].on;
            if (!on) break;
        }
        chk(peak > 3000, "a note on it is heard", i);
        chk(!(smp[0][0].on || smp[0][1].on), "and it ends", i);
        if (bad && i + 1 == PRE_N) break;
    }
    printf(bad ? "presets_test: FAILED\n" : "presets_test: passed\n");
    return bad;
}
