/* SPDX-License-Identifier: GPL-3.0-only */
/* KAWA: the user's samples over USB-MIDI, from the emulator's page (Web MIDI) or install/kawa_samples.py.
 * Felucca's way (its editor's SMP_* commands, hardware-checked): one request, one reply; the slot's header is
 * erased first and written last, after the CRC of what reached the flash is checked, so a cut upload leaves
 * an empty entry, never a broken one. The audio interrupt reads the sounds where they are (memory-mapped flash).
 * Entries (up to NUSR) take as many whole 4 KiB sectors as they need, anywhere in the sample area: an entry
 * is a header in the first 256 bytes of its first sector (the sector count and the entry's number are in the
 * header, rsv[0] and rsv[1]) and its sound after it. There is no directory: the start-up scan reads the headers.
 * A header with rsv[0] = 0 is a slot of KAWA 0.10 (9 sectors, its number from where it lies).
 *
 * Frames: F0 7D 4B 57 cmd pack7(args) F7 ("KW", 7D: the non-commercial id; pack7: the updater's bit stream,
 * ota.c: 7 bits at a time, the low ones first). Every reply: the same cmd, pack7(rc, ...). Commands:
 *   1 INFO                           -> rc, "KAWA", version (4 chars), entries, slot capacity (3 B LE), sectors
 *                                       in the area, sectors free, protocol (3)
 *   2 BEGIN entry [sectors]          -> rc, entry        (stopped only: the sound holds while the flash is written;
 *                                       sectors: 1 to the area's size, 9 when left out)
 *   3 WRITE entry off(3 B LE) data   -> rc, entry, off   (off from 0, a multiple of 256, in order; data <= 256 B)
 *   4 END entry header(36 B)         -> rc, entry        (usr_hdr_t: magic, len, rate, name, crc, rsv; the firmware fills in
 *                                       rsv: where it lies. Protocol 3: bits 8 and 9 of rsv[1] are the computer's: the
 *                                       mode the sound was sent for, 1 chop, 2 notes)
 *   5 ERASE entry                    -> rc, entry
 *   6 LIST [first]                   -> rc, first, count (<= 4), then per entry: used, rate (2 B), len (3 B),
 *                                       name (12 B), sectors, first sector
 * The songs (KAWA 0.10 + step 36: the four project slots, 0 the autosave, 1 to 3 the user's):
 *   7 SONG_LIST                      -> rc, 4, slot size (3 B LE), per slot: format (0: empty or damaged), name (16 B), length (3 B LE:
 *                                       the bytes of the song, its CRC included)
 *   8 SONG_READ slot off(3 B LE) n   -> rc, slot, off(3 B), n <= 80 bytes of the slot as they lie in the flash (read only; the song
 *                                       goes on playing: read it again if the CRC of the file is not right, an autosave may have run)
 *   9 SONG_BEGIN slot len(3 B LE)    -> rc, slot         (slots 1 to 3, stopped only: the slot is erased; the first 8 bytes wait in RAM)
 *  10 SONG_WRITE slot off(3 B LE) data -> rc, slot, off(3 B)  (in order, no gap, data <= 128 B)
 *  11 SONG_END slot                  -> rc, slot        (the first 8 bytes go in last, then the song's CRC is checked: a bad one is erased)
 * The samples, read back (step 37, for backups: a sample entry is its 36-byte header, then from USR_DATA its sound):
 *  12 SMP_READ entry off(3 B LE) n   -> rc, entry, off(3 B), n <= 80 bytes of the entry as they lie in the flash: the header at 0,
 *                                       the sound (len bytes) from 256. An empty entry answers code 5. Read only, playing or not.
 * Codes: 0 ok, 1 bad arguments, 2 busy (playing), 3 flash, 4 CRC, 5 no session / out of order, 6 no room. */
enum { KW_INFO = 1, KW_BEGIN, KW_WRITE, KW_END, KW_ERASE, KW_LIST, KW_SONG_LIST, KW_SONG_READ, KW_SONG_BEGIN, KW_SONG_WRITE, KW_SONG_END, KW_SMP_READ };
enum { KW_OK, KW_EARGS, KW_EBUSY, KW_EFLASH, KW_ECRC, KW_ESTATE, KW_EFULL };
#define USR_SEC 0x1000u                         /* the flash's erase unit */
#define USR_NS ((STORE_HI - USR_AT) / USR_SEC)  /* sectors in the sample area (37) */
#define USR_LEGACY_NS (USR_SIZE / USR_SEC)      /* 9: a slot of KAWA 0.10, and what BEGIN takes when no size is given */
typedef char usr_on_sectors[(USR_AT & 0xFFFu) == 0u && ((STORE_HI - USR_AT) & 0xFFFu) == 0u && (USR_SIZE & 0xFFFu) == 0u ? 1 : -1];
typedef char usr_ns_fits_a_byte[USR_NS < 250u && NUSR < 250u ? 1 : -1];
static uint8_t usr_sec[NUSR];                   /* an entry's first sector in the area ... */
static uint8_t usr_ns[NUSR];                    /* ... and how many it takes (0: no entry) */
static uint32_t usr_addr(uint32_t k) { return USR_AT + (uint32_t)usr_sec[k] * USR_SEC; }
static uint32_t usr_capn(uint32_t ns) { return ns * USR_SEC - USR_DATA; }   /* bytes of sound in ns sectors */

static uint32_t kw_pack7(const uint8_t *in, uint32_t n, uint8_t *out)   /* (as ota.c's) */
{
    uint32_t acc = 0, nb = 0, o = 0;
    while (n--) {
        acc |= (uint32_t)*in++ << nb;
        nb += 8u;
        while (nb >= 7u) { out[o++] = (uint8_t)(acc & 0x7Fu); acc >>= 7; nb -= 7u; }
    }
    if (nb)
        out[o++] = (uint8_t)(acc & 0x7Fu);
    return o;
}
static uint32_t kw_unpack7(const uint8_t *in, uint32_t n, uint8_t *out, uint32_t max)
{
    uint32_t acc = 0, nb = 0, o = 0;
    while (n--) {
        acc |= (uint32_t)(*in++ & 0x7Fu) << nb;
        nb += 7u;
        if (nb >= 8u) {
            if (o < max) out[o] = (uint8_t)acc;
            o++;
            acc >>= 8;
            nb -= 8u;
        }
    }
    return o;
}

/* ---- the flash, or a stand-in for it on the computer (tests/host.c "sysex": tests/samples_test.py) */
#if defined(DINGHY_HOST) || defined(KAWA_WASM)
static uint8_t kw_flash[STORE_HI - USR_AT];
static int kw_erase(uint32_t off) { uint32_t i; for (i = 0; i < 0x1000u; i++) kw_flash[off - USR_AT + i] = 0xFF; return 0; }
static int kw_prog(uint32_t off, const uint8_t *p, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++) kw_flash[off - USR_AT + i] &= p[i];   /* NOR: programming only clears bits */
    return 0;
}
static int kw_read(uint32_t off, void *p, uint32_t n) { memcpy(p, kw_flash + off - USR_AT, n); return 0; }
static const uint8_t *kw_xip(uint32_t off) { return kw_flash + off - USR_AT; }
static void kw_hold_wait(void) {}
#if defined(DINGHY_HOST)
static void kw_send(const uint8_t *p, uint32_t n)   /* the reply, for the test script */
{
    uint32_t i;
    printf("%6u ms  sysex <", fm1_ms);
    for (i = 0; i < n; i++) printf(" %02X", p[i]);
    printf("\n");
}
#else
static void kw_send(const uint8_t *p, uint32_t n) { (void)p; (void)n; }
#endif
#else
static void kw_send(const uint8_t *p, uint32_t n) { ota_wire_send(p, n); }
static int kw_erase(uint32_t off) { uint32_t took; fm1_wdt_feed(); return fl_erase4k(off, &took); }
static int kw_prog(uint32_t off, const uint8_t *p, uint32_t n) { return fl_write(off, p, n); }
static int kw_read(uint32_t off, void *p, uint32_t n) { return st_read(off, p, n); }
static const uint8_t *kw_xip(uint32_t off) { return (const uint8_t *)FM1_XIP(off); }
static void kw_hold_wait(void)                  /* two blocks: the interrupt is silent, the DMA plays zeros */
{
    uint32_t b = audio_blocks, t0 = fm1_ms;
    while (audio_blocks - b < 3u && fm1_ms - t0 < 60u)
        fm1_wdt_feed();
}
#endif

static uint32_t kw_crc(const uint8_t *p, uint32_t n) { return ~crc_step(0xFFFFFFFFu, p, n); }

static int usr_check(uint32_t at, uint32_t ns, const usr_hdr_t *h)   /* a header and the sound after it agree */
{
    if (h->magic != USR_MAGIC || h->len < 64u || h->len > usr_capn(ns) || h->rate < USR_RATE_MIN || h->rate > USR_RATE_MAX)
        return 0;
    return kw_crc(kw_xip(at + USR_DATA), h->len) == h->crc;
}

/* the smallest run of free sectors that holds ns (the entry k's own sectors count as free; the lowest one when several are as small): the big
 * runs stay whole for the big sounds; 0xFF: none */
static uint32_t usr_alloc(uint32_t k, uint32_t ns)
{
    uint8_t used[USR_NS];
    uint32_t e, i, run = 0, best = 0xFFu, best_run = 0xFFFFu;
    for (i = 0; i < USR_NS; i++) used[i] = 0;
    for (e = 0; e < NUSR; e++)
        if (e != k)
            for (i = 0; i < usr_ns[e]; i++) used[usr_sec[e] + i] = 1;
    for (i = 0; i <= USR_NS; i++) {
        if (i < USR_NS && !used[i]) { run++; continue; }
        if (run >= ns && run < best_run) { best_run = run; best = i - run; }
        run = 0;
    }
    return best;
}

static void usr_boot(void)                      /* at start: the entries (their headers; no directory) */
{
    uint32_t k, s = 0;
#if !defined(DINGHY_HOST) && !defined(KAWA_WASM)
    if (!flash_ok)
        return;
    fl_plain_window_init();                     /* the data area reads as it was written (Felucca's persist_boot) */
#endif
    for (k = 0; k < NUSR; k++) {
        usr_data[k] = 0;
        usr_ns[k] = 0;
    }
    while (s < USR_NS) {
        usr_hdr_t h;
        uint32_t at = USR_AT + s * USR_SEC, ns = USR_LEGACY_NS, id = s / USR_LEGACY_NS, ok = 0;
        if (!kw_read(at, &h, sizeof h) && h.magic == USR_MAGIC) {
            if (h.rsv[0]) {
                ns = h.rsv[0];
                id = (h.rsv[1] & 0xFFu) - 1u;
                ok = (h.rsv[1] & 0xFFu) >= 1u && (h.rsv[1] & 0xFFu) <= NUSR;
            } else
                ok = s % USR_LEGACY_NS == 0u && id < NUSR;
            ok = ok && ns <= USR_NS - s && !usr_ns[id] && usr_check(at, ns, &h);
        }
        if (!ok) {
            s++;
            continue;
        }
        h.name[11] = 0;
        usr_hdr[id] = h;
        usr_sec[id] = (uint8_t)s;
        usr_ns[id] = (uint8_t)ns;
        usr_data[id] = kw_xip(at + USR_DATA);
        s += ns;
    }
}

/* ---- the session: one slot at a time; the sound holds from BEGIN to END (10 s without a frame: given up) */
static uint8_t kw_slot = 0xFF;
static uint8_t kw_sec, kw_ns;                   /* the session's run of sectors: where it starts, how many */
static uint32_t kw_next, kw_ms;
static uint8_t kw_dec[300], kw_wire[8 + 120];
static uint8_t kw_last_rc;

static void kw_reply(uint32_t cmd, const uint8_t *b, uint32_t n)   /* n <= 100 */
{
    uint32_t w = 5;
    kw_wire[0] = 0xF0;
    kw_wire[1] = 0x7D;
    kw_wire[2] = 0x4B;
    kw_wire[3] = 0x57;
    kw_wire[4] = (uint8_t)cmd;
    w += kw_pack7(b, n, kw_wire + 5);
    kw_wire[w++] = 0xF7;
    kw_send(kw_wire, w);
}

static void kw_end_session(void)
{
    kw_slot = 0xFF;
    audio_hold = 0;
}

static int kw_take_slot(uint32_t k)             /* stop what reads it, hold the sound */
{
    if (k >= NUSR)
        return KW_EARGS;
    if (sq_play)
        return KW_EBUSY;
    usr_data[k] = 0;
    smp_kill = 1;
    kw_hold_wait();
    audio_hold = 1;
    kw_hold_wait();
    return KW_OK;
}

/* ---- the songs: reading a slot, and writing one (slots 1 to 3) in a session of its own */
static uint8_t sg_slot = 0xFF;                  /* the slot being written (0xFF: none) */
static uint32_t sg_len, sg_next;
static uint8_t sg_head[8], sg_last_rc;

static void sg_end_session(void)
{
    sg_slot = 0xFF;
    audio_hold = 0;
}
static int sg_erase(uint32_t k)                 /* every sector of the slot */
{
#if defined(DINGHY_HOST) || defined(KAWA_WASM)
    memset(host_flash[k], 0xFF, SLOT_SIZE);
    store_gen++;
    return 0;
#else
    uint32_t s, took;
    if (!flash_ok)
        return -1;
    for (s = 0; s < SLOT_SIZE; s += 0x1000u) {
        int rc = fl_erase4k(slot_at(k) + s, &took);
        fm1_wdt_feed();
        if (rc) return rc;
    }
    return 0;
#endif
}
static int sg_prog(uint32_t k, uint32_t off, const uint8_t *p, uint32_t n)
{
#if defined(DINGHY_HOST) || defined(KAWA_WASM)
    uint32_t i;
    for (i = 0; i < n; i++) host_flash[k][off + i] &= p[i];
    store_gen++;
    return 0;
#else
    return flash_ok ? fl_write(slot_at(k) + off, p, n) : -1;
#endif
}

static void kw_handle(uint32_t cmd, const uint8_t *a, uint32_t n)
{
    uint8_t r[100];
    uint32_t k = n ? a[0] : 0xFFu, i;
    r[0] = KW_OK;
    r[1] = (uint8_t)k;
    kw_ms = fm1_ms;
    switch (cmd) {
    case KW_INFO: {
        static const char V[] = APP_VER "    ";
        r[1] = 'K'; r[2] = 'A'; r[3] = 'W'; r[4] = 'A';
        for (i = 0; i < 4u; i++) r[5 + i] = (uint8_t)V[i];
        r[9] = NUSR;
        r[10] = (uint8_t)USR_CAP; r[11] = (uint8_t)(USR_CAP >> 8); r[12] = (uint8_t)(USR_CAP >> 16);
        r[13] = USR_NS;
        r[14] = (uint8_t)USR_NS;
        for (i = 0; i < NUSR; i++) r[14] = (uint8_t)(r[14] - usr_ns[i]);
        r[15] = 3;                              /* the protocol: 3 (entries of any size; the mode a sound was sent for) */
        r[16] = 3;                              /* (what is there beyond protocol 3: bit 0 the song commands (step 36), bit 1 SMP_READ (step 37)) */
        kw_reply(cmd, r, 17);
        return;
    }
    case KW_BEGIN: {
        uint32_t ns = n == 2u ? a[1] : USR_LEGACY_NS, at;
        if ((n != 1u && n != 2u) || ns < 1u || ns > USR_NS) { r[0] = KW_EARGS; break; }
        if (kw_slot != 0xFFu && kw_slot != k) kw_end_session();
        if ((r[0] = (uint8_t)kw_take_slot(k)) != KW_OK) break;
        if (usr_ns[k]) {                        /* an upload replaces the entry: its header goes first (empty, not two) */
            if (kw_erase(usr_addr(k))) { r[0] = KW_EFLASH; kw_end_session(); break; }
            usr_ns[k] = 0;
        }
        at = usr_alloc(k, ns);
        if (at == 0xFFu) { r[0] = KW_EFULL; kw_end_session(); break; }
        if (kw_erase(USR_AT + at * USR_SEC)) { r[0] = KW_EFLASH; kw_end_session(); break; }   /* the new header's sector: empty */
        kw_slot = (uint8_t)k;
        kw_sec = (uint8_t)at;
        kw_ns = (uint8_t)ns;
        kw_next = 0;
        break;
    }
    case KW_WRITE: {
        uint32_t off = n >= 4u ? (uint32_t)a[1] | (uint32_t)a[2] << 8 | (uint32_t)a[3] << 16 : 0xFFFFFFFFu, len = n - 4u;
        r[2] = n >= 4u ? a[1] : 0; r[3] = n >= 4u ? a[2] : 0; r[4] = n >= 4u ? a[3] : 0;
        if (n < 5u || len > 256u || (off & 0xFFu) || off + len > (kw_slot != 0xFFu ? usr_capn(kw_ns) : USR_CAP)) { r[0] = KW_EARGS; kw_reply(cmd, r, 5); return; }
        if (k != kw_slot) { r[0] = KW_ESTATE; kw_reply(cmd, r, 5); return; }
        if (off + 256u == kw_next) {            /* the same frame again (its reply was lost): already there */
            r[0] = kw_last_rc;
            kw_reply(cmd, r, 5);
            return;
        }
        if (off != kw_next) { r[0] = KW_ESTATE; kw_reply(cmd, r, 5); return; }
        {
            uint32_t base = USR_AT + (uint32_t)kw_sec * USR_SEC, at = base + USR_DATA + off;
            if (((at & 0xFFFu) == 0u || off == 0u) && (at & ~0xFFFu) != base && kw_erase(at & ~0xFFFu))
                r[0] = KW_EFLASH;               /* a new sector: erased first (the header's was in BEGIN) */
            else if (kw_prog(at, a + 4, len))
                r[0] = KW_EFLASH;
        }
        if (r[0] == KW_OK) kw_next = off + 256u;
        kw_last_rc = r[0];
        kw_reply(cmd, r, 5);
        return;
    }
    case KW_END: {
        usr_hdr_t h, back;
        uint32_t base;
        if (n != 1u + sizeof h) { r[0] = KW_EARGS; break; }
        if (k != kw_slot) { r[0] = KW_ESTATE; break; }
        memcpy(&h, a + 1, sizeof h);
        h.name[11] = 0;
        h.rsv[0] = kw_ns;                       /* where it lies is the firmware's to say */
        h.rsv[1] = (k + 1u) | ((h.rsv[1] >> 8 & 3u) <= 2u ? (h.rsv[1] >> 8 & 3u) << 8 : 0u);   /* (the mode flag is the computer's) */
        base = USR_AT + (uint32_t)kw_sec * USR_SEC;
        if (h.len > kw_next || !usr_check(base, kw_ns, &h)) { r[0] = KW_ECRC; kw_end_session(); break; }
        if (kw_prog(base, (const uint8_t *)&h, sizeof h) || kw_read(base, &back, sizeof back) ||
            memcmp(&h, &back, sizeof h)) {
            r[0] = KW_EFLASH;
            kw_end_session();
            break;
        }
        usr_hdr[k] = h;
        usr_sec[k] = kw_sec;
        usr_ns[k] = kw_ns;
        usr_data[k] = kw_xip(base + USR_DATA);
        kw_end_session();
        wv_src = 0xFF;                          /* (the SOUND page draws it again) */
        toast(TR("SAMPLE RECU !", "SAMPLE IN !", "SAMPLE RECIBIDO !"));
        break;
    }
    case KW_ERASE:
        if (n != 1u) { r[0] = KW_EARGS; break; }
        if ((r[0] = (uint8_t)kw_take_slot(k)) != KW_OK) break;
        if (usr_ns[k]) {                        /* its header goes: the sectors are free (the sound is left, unreferenced) */
            if (kw_erase(usr_addr(k))) r[0] = KW_EFLASH;
            else usr_ns[k] = 0;
        }
        kw_end_session();
        break;
    case KW_LIST: {
        uint32_t first = n ? a[0] : 0u, cnt = first < NUSR ? NUSR - first : 0u;
        if (n > 1u || first >= NUSR) { r[0] = KW_EARGS; break; }
        cnt = cnt > 4u ? 4u : cnt;
        r[1] = (uint8_t)first;
        r[2] = (uint8_t)cnt;
        for (i = 0; i < cnt; i++) {
            uint8_t *q = r + 3 + i * 20u;
            uint32_t e = first + i, used = usr_data[e] != 0, j;
            const usr_hdr_t *h = &usr_hdr[e];
            q[0] = (uint8_t)used;
            q[1] = (uint8_t)(used ? h->rate : 0); q[2] = (uint8_t)(used ? h->rate >> 8 : 0);
            q[3] = (uint8_t)(used ? h->len : 0); q[4] = (uint8_t)(used ? h->len >> 8 : 0); q[5] = (uint8_t)(used ? h->len >> 16 : 0);
            for (j = 0; j < 12u; j++) q[6 + j] = (uint8_t)(used ? h->name[j] : 0);
            q[18] = usr_ns[e];
            q[19] = usr_sec[e];
        }
        kw_reply(cmd, r, 3 + cnt * 20u);
        return;
    }
    case KW_SONG_LIST: {
        uint32_t q;
        r[1] = (uint8_t)NSLOT;
        r[2] = (uint8_t)SLOT_SIZE; r[3] = (uint8_t)(SLOT_SIZE >> 8); r[4] = (uint8_t)(SLOT_SIZE >> 16);
        for (q = 0; q < NSLOT; q++) {
            uint8_t *o = r + 5 + q * 20u;
            char nm[16];
            int ver;
            uint32_t len;
            memset(nm, 0, sizeof nm);
            ver = slot_valid(q, nm);
            len = ver ? prj_body((uint32_t)ver) + 4u : 0u;
            o[0] = (uint8_t)ver;
            for (i = 0; i < 16u; i++) o[1 + i] = (uint8_t)(ver ? nm[i] : 0);
            o[17] = (uint8_t)len; o[18] = (uint8_t)(len >> 8); o[19] = (uint8_t)(len >> 16);
        }
        kw_reply(cmd, r, 5 + NSLOT * 20u);
        return;
    }
    case KW_SONG_READ: {
        uint32_t off = n >= 4u ? (uint32_t)a[1] | (uint32_t)a[2] << 8 | (uint32_t)a[3] << 16 : 0u, len = n >= 5u ? a[4] : 0u;
        if (n != 5u || k >= NSLOT || len < 1u || len > 80u || off + len > SLOT_SIZE) { r[0] = KW_EARGS; r[2] = r[3] = r[4] = 0; kw_reply(cmd, r, 5); return; }
        r[2] = a[1]; r[3] = a[2]; r[4] = a[3];
        if (store_read(k, off, r + 5, len)) { r[0] = KW_EFLASH; kw_reply(cmd, r, 5); return; }
        kw_reply(cmd, r, 5 + len);
        return;
    }
    case KW_SMP_READ: {
        uint32_t off = n >= 4u ? (uint32_t)a[1] | (uint32_t)a[2] << 8 | (uint32_t)a[3] << 16 : 0u, len = n >= 5u ? a[4] : 0u;
        r[2] = n >= 4u ? a[1] : 0; r[3] = n >= 4u ? a[2] : 0; r[4] = n >= 4u ? a[3] : 0;
        if (n != 5u || k >= NUSR || len < 1u || len > 80u) { r[0] = KW_EARGS; kw_reply(cmd, r, 5); return; }
        if (!usr_ns[k] || off + len > (uint32_t)usr_ns[k] * USR_SEC) { r[0] = KW_ESTATE; kw_reply(cmd, r, 5); return; }
        if (kw_read(usr_addr(k) + off, r + 5, len)) { r[0] = KW_EFLASH; kw_reply(cmd, r, 5); return; }
        kw_reply(cmd, r, 5 + len);
        return;
    }
    case KW_SONG_BEGIN: {
        uint32_t len = n == 4u ? (uint32_t)a[1] | (uint32_t)a[2] << 8 | (uint32_t)a[3] << 16 : 0u;
        if (n != 4u || k < 1u || k >= NSLOT || len < 64u || len > SLOT_SIZE) { r[0] = KW_EARGS; break; }
        if (sq_play) { r[0] = KW_EBUSY; break; }
        if (kw_slot != 0xFFu) kw_end_session();
        smp_kill = 1;                           /* (as a sample's slot: nothing reads the flash while it is erased) */
        kw_hold_wait();
        audio_hold = 1;
        kw_hold_wait();
        if (sg_erase(k)) { r[0] = KW_EFLASH; sg_end_session(); break; }
        sg_slot = (uint8_t)k;
        sg_len = len;
        sg_next = 0;
        names_ok[k] = 0;
        break;
    }
    case KW_SONG_WRITE: {
        uint32_t off = n >= 4u ? (uint32_t)a[1] | (uint32_t)a[2] << 8 | (uint32_t)a[3] << 16 : 0xFFFFFFFFu, len = n >= 4u ? n - 4u : 0u;
        r[2] = n >= 4u ? a[1] : 0; r[3] = n >= 4u ? a[2] : 0; r[4] = n >= 4u ? a[3] : 0;
        kw_ms = fm1_ms;
        if (n < 5u || len > 128u || sg_slot == 0xFFu || off + len > sg_len) { r[0] = (uint8_t)(sg_slot == 0xFFu ? KW_ESTATE : KW_EARGS); kw_reply(cmd, r, 5); return; }
        if (k != sg_slot) { r[0] = KW_ESTATE; kw_reply(cmd, r, 5); return; }
        if (off + len == sg_next && off < sg_next) {   /* the same frame again (its reply was lost) */
            r[0] = sg_last_rc;
            kw_reply(cmd, r, 5);
            return;
        }
        if (off != sg_next) { r[0] = KW_ESTATE; kw_reply(cmd, r, 5); return; }
        for (i = 0; i < len; i++)               /* (the first 8 bytes are the magic and the format: they go in last, as store_write does) */
            if (off + i < 8u) sg_head[off + i] = a[4u + i];
        if (off + len > 8u) {
            uint32_t from = off < 8u ? 8u - off : 0u;
            if (sg_prog(k, off + from, a + 4u + from, len - from)) r[0] = KW_EFLASH;
        }
        if (r[0] == KW_OK) sg_next = off + len;
        sg_last_rc = r[0];
        kw_reply(cmd, r, 5);
        return;
    }
    case KW_SONG_END: {
        if (n != 1u) { r[0] = KW_EARGS; break; }
        if (sg_slot == 0xFFu || k != sg_slot) { r[0] = KW_ESTATE; break; }
        if (sg_next != sg_len || sg_len < 8u) { r[0] = KW_ECRC; sg_erase(k); sg_end_session(); break; }
        if (sg_prog(k, 0, sg_head, 8u)) { r[0] = KW_EFLASH; sg_erase(k); sg_end_session(); break; }
        if (!slot_valid(k, 0)) { r[0] = KW_ECRC; sg_erase(k); sg_end_session(); break; }   /* (not a song, or a damaged one: the slot is empty) */
        sg_end_session();
        slots_scan();
        toast(TR("MORCEAU RECU !", "SONG IN !", "CANCION RECIBIDA !"));
        break;
    }
    default:
        r[0] = KW_EARGS;
        break;
    }
    kw_reply(cmd, r, 2);
}

/* a frame from the computer (the bytes between F0 and F7): ours (1), or the updater's (0: ota_service takes it) */
static int app_sysex(const uint8_t *p, uint32_t n)
{
    uint32_t d;
    if (n < 4u || p[0] != 0x7Du || p[1] != 0x4Bu || p[2] != 0x57u)
        return 0;
    d = kw_unpack7(p + 4, n - 4u, kw_dec, sizeof kw_dec);
    if (d <= sizeof kw_dec)
        kw_handle(p[3], kw_dec, d);
    return 1;
}

static void kw_poll(void)                       /* main loop: a session left hanging gives the sound back */
{
    if (kw_slot != 0xFFu && fm1_ms - kw_ms > 10000u)
        kw_end_session();
    if (sg_slot != 0xFFu && fm1_ms - kw_ms > 10000u)
        sg_end_session();                       /* (a cut upload: the slot stays without its first 8 bytes, so empty) */
}
