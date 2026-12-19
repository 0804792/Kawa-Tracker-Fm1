/* SPDX-License-Identifier: GPL-3.0-only */
/* For tests/songs_test.py: where the project's fields lie (the compiler's word), and a song file with a PD sound changed: songs_dump FILE */
#include <stddef.h>
#define main kawa_host_main
#include "../firmware/src/kawa.c"
#undef main
int main(int argc, char **argv)
{
    FILE *f;
    uint32_t len;
    prj_new();
    sound_preset(2, preset_first(E_PD) + 14);               /* CZ RING BELL on track 3 (index 2) */
    prj.snd[2].p[P_S0 + 1] = 11;                              /* a tweak: DCW 11 */
    prj.pdx[2][X_INT] = 5;                                    /* and line 2 a fourth up */
    prj.pdx[2][X_AMT] = 7;
    prj.snd[0].p[P_ATT + 1] = 3;                              /* track 1 (PULSE): a faster decay */
    sound_preset(4, preset_first(E_KIT) + 1);                 /* an untouched factory sound on track 5 */
    snprintf(prj.name, sizeof prj.name, "DUMP TEST");
    if (prj_save(1)) return 1;
    len = prj_body(PRJ_VERSION) + 4u;
    printf("snd_at %u snd_size %u pdx_at %u body %u ntrk %u pre %u\n", (unsigned)offsetof(project_t, snd), (unsigned)sizeof(sound_t),
           (unsigned)offsetof(project_t, pdx), (unsigned)(len - 4u), NTRK, (unsigned)(preset_first(E_PD) + 14));
    if (argc > 1 && (f = fopen(argv[1], "wb"))) { fwrite(host_flash[1], 1, len, f); fclose(f); }
    return 0;
}
