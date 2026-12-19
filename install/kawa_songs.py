#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Back up and restore KAWA's songs and your samples over USB (the FM-1 running KAWA: songs from step 36, samples from step 37).

  python3 install/kawa_songs.py list                      the songs and the MY sample slots on the FM-1
  python3 install/kawa_songs.py backup [folder]           everything into a folder (default: kawa-backup-DATE): a .kawasong for each
                                                          song, a .kawasample for each sample, and all of it in one backup.kawabackup
  python3 install/kawa_songs.py backup --songs-only       (without the samples: for a KAWA of step 36)
  python3 install/kawa_songs.py restore 2 song.kawasong   a song into slot 1, 2 or 3 (not the autosave)
  python3 install/kawa_songs.py restore 5 break.kawasample   a sample into MY 5 (1 to 16)
  python3 install/kawa_songs.py restore backup.kawabackup    everything in the file: its samples first, then its songs, so the songs
                                                          play as they did; add --clear to empty every MY slot first, so the samples go in side by side
  python3 install/kawa_songs.py check FILE                is the file whole (no FM-1 needed)

The slots are the ones on the PROJECT page: AUTO (the autosave, what the FM-1 starts with), 1, 2 and 3.
A backup is the slot as it lies in the FM-1's flash (about 34 KB each), so it is also a copy of the
format your firmware writes: restore it into a firmware of the same or a later step. The files are
checked (the song's own CRC) when they are read and again before they are sent.
Backing up is read only and can be done while KAWA plays; if a file does not pass its check (an
autosave ran at that moment) the slot is read again. Restoring needs KAWA stopped, replaces the slot
at once (back it up first) and writes the song's first bytes last, so a cut upload leaves the slot empty.
A sample file is the entry as it lies in the flash: its 36-byte header (rate, name, the mode it was sent for) and its sound.
A .kawabackup holds the songs and samples together (KWBK, version, count; per entry: kind 1 song / 2 sample, slot, size, bytes; a CRC at the end).
Needs rtmidi2 (pip install rtmidi2), or mido with python-rtmidi.

The protocol (firmware/src/kawa_sysex.c, commands 7 to 11): F0 7D 4B 57 cmd pack7(args) F7."""
import argparse
import datetime
import queue
import re
import struct
import sys
import time
import zlib
from pathlib import Path

CMD = {"INFO": 1, "BEGIN": 2, "WRITE": 3, "END": 4, "ERASE": 5, "LIST": 6, "SMP_READ": 12, "SONG_LIST": 7, "SONG_READ": 8, "SONG_BEGIN": 9, "SONG_WRITE": 10, "SONG_END": 11}
RC = {0: "ok", 1: "bad arguments", 2: "busy: stop KAWA first", 3: "flash error", 4: "not a whole song (CRC)",
      5: "out of order / no session", 6: "no room"}
PRJ_MAGIC = 0x4157414B                          # "KAWA"
FORMATS = range(4, 13)
SLOT_SIZE = 0x9000
SLOT_LABEL = ["AUTO", "1", "2", "3"]
SMP_MAGIC = 0x504D534B                          # "KSMP" (usr_hdr_t.magic)
NSMP, USR_DATA, USR_SEC, HDR = 16, 0x100, 0x1000, 36
BAK_MAGIC = b"KWBK"


def pack7(b):                                   # 7 bits at a time, the low ones first (ota.c, kawa_sysex.c)
    out, acc, nb = [], 0, 0
    for x in b:
        acc |= x << nb
        nb += 8
        while nb >= 7:
            out.append(acc & 0x7F)
            acc >>= 7
            nb -= 7
    if nb:
        out.append(acc & 0x7F)
    return bytes(out)


def unpack7(b):
    out, acc, nb = [], 0, 0
    for x in b:
        acc |= (x & 0x7F) << nb
        nb += 7
        if nb >= 8:
            out.append(acc & 0xFF)
            acc >>= 8
            nb -= 8
    return bytes(out)


def frame(cmd, payload=b""):
    return bytes([0xF0, 0x7D, 0x4B, 0x57, CMD[cmd]]) + pack7(payload) + b"\xF7"


def parse_reply(msg):
    if len(msg) < 6 or list(msg[:4]) != [0xF0, 0x7D, 0x4B, 0x57] or msg[-1] != 0xF7:
        return None
    return msg[4], unpack7(msg[5:-1])


def le3(n):
    return bytes([n & 255, n >> 8 & 255, n >> 16 & 255])


def song_ok(d):
    """-> (format, name) if d is a whole song file (the magic, a known format, the CRC at its end), else raises ValueError"""
    if len(d) < 64 or len(d) > SLOT_SIZE:
        raise ValueError("not the size of a song")
    magic, ver = struct.unpack("<II", d[:8])
    if magic != PRJ_MAGIC or ver not in FORMATS:
        raise ValueError("not a KAWA song (or one of a newer format than this tool knows)")
    if zlib.crc32(d[:-4]) & 0xFFFFFFFF != struct.unpack("<I", d[-4:])[0]:
        raise ValueError("the song's CRC is wrong: the file is damaged or cut")
    return ver, d[8:24].split(b"\0")[0].decode("ascii", "replace")


class Device:
    """the FM-1's MIDI ports: mido with python-rtmidi (Python 3.8 .. 3.12), else rtmidi2 (3.10 .. 3.14)"""

    def __init__(self):
        pick = lambda names: next((n for n in names if "FM-1" in n or "Felucca" in n or "KAWA" in n), None)
        self.q = queue.Queue()
        try:
            import mido
            import rtmidi  # noqa: F401  (python-rtmidi)
            outs, ins = mido.get_output_names(), mido.get_input_names()
            o, i = pick(outs), pick(ins)
            if not o or not i:
                raise SystemExit("no FM-1 found among the MIDI ports: " + ", ".join(outs))
            out = mido.open_output(o)
            mido.open_input(i, callback=lambda m: m.type == "sysex" and self.q.put(bytes([0xF0, *m.data, 0xF7])))
            self.send = lambda msg: out.send(mido.Message("sysex", data=list(msg[1:-1])))
            return
        except ImportError:
            pass
        try:
            import rtmidi2
        except ImportError:
            raise SystemExit("needs rtmidi2 (pip install rtmidi2), or mido with python-rtmidi")
        outs, ins = rtmidi2.get_out_ports(), rtmidi2.get_in_ports()
        o, i = pick(outs), pick(ins)
        if not o or not i:
            raise SystemExit("no FM-1 found among the MIDI ports: " + ", ".join(outs))
        self.inp = rtmidi2.MidiIn("kawa_songs")
        self.inp.ignore_types(midi_sysex=False, midi_time=True, midi_sense=True)
        self.inp.open_port(ins.index(i))
        self.inp.callback = lambda m, _t: m and m[0] == 0xF0 and self.q.put(bytes(m))
        self.out = rtmidi2.MidiOut("kawa_songs")
        self.out.open_port(outs.index(o))
        self.send = lambda msg: self.out.send_raw(*msg)

    def ask(self, cmd, payload=b"", timeout=2.0, tries=3):
        msg = frame(cmd, payload)
        for _ in range(tries):
            self.send(msg)
            t0 = time.time()
            while time.time() - t0 < timeout:
                try:
                    r = parse_reply(self.q.get(timeout=0.05))
                except queue.Empty:
                    continue
                if r and r[0] == CMD[cmd]:
                    return r[1]
        raise SystemExit(f"{cmd}: no answer (does the FM-1 run KAWA with step 36 or later?)")


def connect(need=1):
    dev = Device()
    info = dev.ask("INFO")
    if info[:5] != b"\0KAWA":
        raise SystemExit("the FM-1 does not run KAWA")
    if len(info) < 17 or not info[16] & 1:
        raise SystemExit("this KAWA does not have the song commands: install step 36 or later first")
    dev.samples_readable = bool(info[16] & 2)
    return dev


def song_list(dev):
    b = dev.ask("SONG_LIST")
    if b[0]:
        raise SystemExit("SONG_LIST: " + RC.get(b[0], str(b[0])))
    out = []
    for k in range(b[1]):
        q = b[5 + 20 * k:25 + 20 * k]
        out.append((q[0], q[1:17].split(b"\0")[0].decode("ascii", "replace"), q[17] | q[18] << 8 | q[19] << 16))
    return out


def smp_list(dev):
    """the MY slots: [(used, rate, len, name)]"""
    out = []
    while len(out) < NSMP:
        b = dev.ask("LIST", bytes([len(out)]))
        if b[0] or b[2] == 0:
            raise SystemExit("LIST: " + RC.get(b[0], str(b[0])))
        for i in range(b[2]):
            q = b[3 + 20 * i:23 + 20 * i]
            out.append((q[0], q[1] | q[2] << 8, q[3] | q[4] << 8 | q[5] << 16, q[6:18].split(b"\0")[0].decode("ascii", "replace")))
    return out[:NSMP]


def read_bytes(dev, cmd, k, at, length, shown=True):
    d = bytearray()
    while len(d) < length:
        n = min(80, length - len(d))
        b = dev.ask(cmd, bytes([k]) + le3(at + len(d)) + bytes([n]))
        if b[0] or len(b) != 5 + n:
            raise SystemExit(f"{cmd}: {RC.get(b[0], b[0])}")
        d += b[5:]
        if shown:
            print(f"\r  {len(d)}/{length}", end="", flush=True)
    if shown:
        print("\r" + " " * 24 + "\r", end="")
    return bytes(d)


def read_slot(dev, k, length):
    return read_bytes(dev, "SONG_READ", k, 0, length)


def smp_ok(d):
    """-> (rate, name) if d is a whole sample file (header + sound, CRC), else ValueError"""
    if len(d) < HDR + 64:
        raise ValueError("not the size of a sample")
    magic, ln, rate, name, crc = struct.unpack("<III12sI", d[:28])
    if magic != SMP_MAGIC or ln < 64 or len(d) != HDR + ln + (USR_DATA - HDR):
        raise ValueError("not a KAWA sample file")
    if zlib.crc32(d[USR_DATA:USR_DATA + ln]) & 0xFFFFFFFF != crc:
        raise ValueError("the sample's CRC is wrong: the file is damaged or cut")
    return rate, name.split(b"\0")[0].decode("ascii", "replace")


def read_sample(dev, k, ln):
    """the entry as a file: its 36-byte header, zeros up to the sound (as the flash has FF there: kept as read), the sound"""
    h = read_bytes(dev, "SMP_READ", k, 0, HDR, False)
    s = read_bytes(dev, "SMP_READ", k, USR_DATA, ln)
    return h + b"\xff" * (USR_DATA - HDR) + s


def safe_name(s):
    return re.sub(r"[^A-Za-z0-9._-]+", "_", s).strip("_") or "SONG"


def bundle(entries):
    """entries [(kind, slot, bytes)] -> the .kawabackup bytes"""
    out = bytearray(BAK_MAGIC + struct.pack("<II", 1, len(entries)))
    for kind, slot, d in entries:
        out += struct.pack("<BBHI", kind, slot, 0, len(d)) + d
    return bytes(out + struct.pack("<I", zlib.crc32(bytes(out)) & 0xFFFFFFFF))


def unbundle(b):
    if b[:4] != BAK_MAGIC or len(b) < 16:
        raise ValueError("not a KAWA backup file")
    if zlib.crc32(b[:-4]) & 0xFFFFFFFF != struct.unpack("<I", b[-4:])[0]:
        raise ValueError("the backup's CRC is wrong: the file is damaged or cut")
    ver, n = struct.unpack("<II", b[4:12])
    if ver != 1:
        raise ValueError("a backup of another version")
    out, at = [], 12
    for _ in range(n):
        kind, slot, _p, ln = struct.unpack("<BBHI", b[at:at + 8])
        d = b[at + 8:at + 8 + ln]
        if len(d) != ln or kind not in (1, 2):
            raise ValueError("the backup is cut")
        out.append((kind, slot, d))
        at += 8 + ln
    return out


def do_list(dev):
    print("songs:")
    for k, (ver, name, n) in enumerate(song_list(dev)):
        print(f"{SLOT_LABEL[k]:>6}: " + (f"{name}  (format {ver}, {n} B)" if ver else "empty"))
    if dev.samples_readable:
        print("samples:")
        for k, (used, rate, ln, name) in enumerate(smp_list(dev)):
            print(f"{'MY ' + str(k + 1):>6}: " + (f"{name}  ({rate} Hz, {ln} B)" if used else "empty"))


def do_backup(dev, folder, songs_only=False):
    folder = Path(folder or "kawa-backup-" + datetime.date.today().isoformat())
    folder.mkdir(parents=True, exist_ok=True)
    entries = []
    for k, (ver, name, n) in enumerate(song_list(dev)):
        if not ver:
            print(f"{SLOT_LABEL[k]:>6}: empty")
            continue
        for attempt in range(3):                # (an autosave in the middle of it: again)
            d = read_slot(dev, k, n)
            try:
                song_ok(d)
                break
            except ValueError as e:
                print(f"  {e}; reading it again")
        else:
            print(f"{SLOT_LABEL[k]:>6}: {name}: could not be read whole, not saved")
            continue
        path = folder / f"slot-{SLOT_LABEL[k].lower()}-{safe_name(name)}.kawasong"
        path.write_bytes(d)
        entries.append((1, k, d))
        print(f"{SLOT_LABEL[k]:>6}: {name} -> {path}")
    if not songs_only:
        if not dev.samples_readable:
            print("the samples are not read: this KAWA is older than step 37 (use --songs-only to say you know)")
        else:
            for k, (used, rate, ln, name) in enumerate(smp_list(dev)):
                if not used:
                    continue
                d = read_sample(dev, k, ln)
                try:
                    smp_ok(d)
                except ValueError as e:
                    print(f"{'MY ' + str(k + 1):>6}: {name}: {e}; not saved")
                    continue
                path = folder / f"my-{k + 1:02d}-{safe_name(name)}.kawasample"
                path.write_bytes(d)
                entries.append((2, k, d))
                print(f"{'MY ' + str(k + 1):>6}: {name} -> {path}")
    (folder / "backup.kawabackup").write_bytes(bundle(entries))
    print(f"{len(entries)} item(s) in {folder} (and all of them in backup.kawabackup)")


def put_song(dev, k, d, name):
    b = dev.ask("SONG_BEGIN", bytes([k]) + le3(len(d)), timeout=8)
    if b[0]:
        raise SystemExit("SONG_BEGIN: " + RC.get(b[0], str(b[0])))
    for off in range(0, len(d), 128):
        b = dev.ask("SONG_WRITE", bytes([k]) + le3(off) + d[off:off + 128], timeout=2)
        if b[0]:
            raise SystemExit(f"SONG_WRITE at {off}: {RC.get(b[0], b[0])}; the slot is left empty")
        print(f"\r  {min(off + 128, len(d))}/{len(d)}", end="", flush=True)
    b = dev.ask("SONG_END", bytes([k]), timeout=8)
    if b[0]:
        raise SystemExit(f"\nSONG_END: {RC.get(b[0], b[0])}; the slot is empty")
    back = read_slot(dev, k, len(d))
    print(f"\nslot {SLOT_LABEL[k]}: {name}, " + ("read back and the same." if back == d else "READ BACK DIFFERENT: restore it again."))


def put_sample(dev, k, d, name):
    ln = len(d) - USR_DATA
    sound = d[USR_DATA:]
    ns = -(-(ln + USR_DATA) // USR_SEC)
    b = dev.ask("BEGIN", bytes([k, ns]), timeout=8)
    if b[0]:
        raise SystemExit("BEGIN: " + RC.get(b[0], str(b[0])) + (" (no room: erase a MY slot you do not need)" if b[0] == 6 else ""))
    for off in range(0, len(sound), 256):
        b = dev.ask("WRITE", bytes([k]) + le3(off) + sound[off:off + 256], timeout=3)
        if b[0]:
            raise SystemExit(f"WRITE at {off}: {RC.get(b[0], b[0])}; MY {k + 1} is left empty")
        print(f"\r  {min(off + 256, len(sound))}/{len(sound)}", end="", flush=True)
    b = dev.ask("END", bytes([k]) + d[:HDR], timeout=8)
    if b[0]:
        raise SystemExit(f"\nEND: {RC.get(b[0], b[0])}; MY {k + 1} is empty")
    back = read_sample(dev, k, ln)
    print(f"\nMY {k + 1}: {name}, " + ("read back and the same sound." if back[USR_DATA:] == sound and back[:28] == d[:28] else "READ BACK DIFFERENT: restore it again."))


def do_restore_one(dev, slot, file):
    d = Path(file).read_bytes()
    if file.endswith(".kawasample"):
        try:
            rate, name = smp_ok(d)
        except ValueError as e:
            raise SystemExit(f"{file}: {e}")
        if not 1 <= slot <= NSMP:
            raise SystemExit("a sample goes to MY 1 to 16")
        cur = smp_list(dev)[slot - 1]
        print(f"MY {slot}: " + (f"{cur[3]} will be replaced by " if cur[0] else "empty, will get ") + f"{name} ({rate} Hz).")
        if cur[0] and input("Type YES to go on: ").strip() != "YES":
            raise SystemExit("not done")
        print("Sending: do not switch the FM-1 off.")
        put_sample(dev, slot - 1, d, name)
        return
    try:
        ver, name = song_ok(d)
    except ValueError as e:
        raise SystemExit(f"{file}: {e}")
    if not 1 <= slot <= 3:
        raise SystemExit("a song goes to slot 1, 2 or 3")
    cur = song_list(dev)[slot]
    print(f"slot {slot}: " + (f"{cur[1]} (format {cur[0]}) will be replaced by " if cur[0] else "empty, will get ") + f"{name} (format {ver}).")
    if cur[0] and input("Type YES to go on: ").strip() != "YES":
        raise SystemExit("not done")
    print("Sending: do not switch the FM-1 off.")
    put_song(dev, slot, d, name)


def do_restore_all(dev, file, clear):
    try:
        items = unbundle(Path(file).read_bytes())
        for kind, slot, d in items:
            (song_ok if kind == 1 else smp_ok)(d)
    except ValueError as e:
        raise SystemExit(f"{file}: {e}")
    songs = [(s, d) for kind, s, d in items if kind == 1]
    smps = [(s, d) for kind, s, d in items if kind == 2]
    if any(s < 1 or s > 3 for s, _ in songs) and any(s == 0 for s, _ in songs):
        print("(the autosave in the file is not restored: it is the song the FM-1 starts with, and it is never written)")
    songs = [(s, d) for s, d in songs if 1 <= s <= 3]
    cur_s, cur_m = song_list(dev), smp_list(dev)
    print(f"{file} holds {len(smps)} sample(s) and {len(songs)} song(s). It will replace:")
    for s, d in smps:
        print(f"  MY {s + 1}: {cur_m[s][3] if cur_m[s][0] else 'empty'} -> {smp_ok(d)[1]}")
    for s, d in songs:
        print(f"  song {s}: {cur_s[s][1] if cur_s[s][0] else 'empty'} -> {song_ok(d)[1]}")
    if clear:
        gone = [k for k in range(NSMP) if cur_m[k][0]]
        print("  after first emptying every MY slot in use (the ones the file refills too): " + (", ".join(str(k + 1) for k in gone) or "none are in use"))
    if input("Type YES to go on: ").strip() != "YES":
        raise SystemExit("not done")
    print("Sending: do not switch the FM-1 off. KAWA must be stopped.")
    if clear:                                   # (first: the room they held may be needed)
        for k in range(NSMP):
            if cur_m[k][0]:
                b = dev.ask("ERASE", bytes([k]), timeout=8)
                if b[0]:
                    raise SystemExit(f"ERASE MY {k + 1}: {RC.get(b[0], b[0])}")
    for s, d in sorted(smps, key=lambda x: -len(x[1])):   # (the long ones first: they need the room all in one piece)
        put_sample(dev, s, d, smp_ok(d)[1])
    for s, d in songs:
        put_song(dev, s, d, song_ok(d)[1])
    print("Done. Load the song on the FM-1 (PROJECT page, LOAD).")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("list")
    b = sub.add_parser("backup")
    b.add_argument("folder", nargs="?")
    b.add_argument("--songs-only", action="store_true")
    r = sub.add_parser("restore")
    r.add_argument("first", help="a slot number (with a .kawasong or .kawasample), or a .kawabackup")
    r.add_argument("second", nargs="?")
    r.add_argument("--clear", action="store_true", help="with a .kawabackup: empty every MY slot first, so the samples fit")
    c = sub.add_parser("check")
    c.add_argument("file")
    a = ap.parse_args()
    if a.cmd == "check":
        d = Path(a.file).read_bytes()
        try:
            if a.file.endswith(".kawabackup"):
                items = unbundle(d)
                for kind, slot, x in items:
                    (song_ok if kind == 1 else smp_ok)(x)
                print(f"{a.file}: {sum(1 for i in items if i[0] == 2)} sample(s), {sum(1 for i in items if i[0] == 1)} song(s): whole")
            elif a.file.endswith(".kawasample"):
                rate, name = smp_ok(d)
                print(f"{a.file}: {name}, {rate} Hz: whole")
            else:
                ver, name = song_ok(d)
                print(f"{a.file}: {name}, format {ver}: whole")
        except ValueError as e:
            raise SystemExit(f"{a.file}: {e}")
        return
    if a.cmd == "restore":
        if a.first.endswith(".kawabackup"):
            file, slot = a.first, None
        elif a.first.isdigit() and a.second:
            file, slot = a.second, int(a.first)
        else:
            raise SystemExit("restore SLOT FILE (a song to 1 to 3, a sample to MY 1 to 16), or restore FILE.kawabackup")
    dev = connect()
    if a.cmd == "list":
        do_list(dev)
    elif a.cmd == "backup":
        do_backup(dev, a.folder, a.songs_only)
    elif slot is None:
        do_restore_all(dev, file, a.clear)
    else:
        do_restore_one(dev, slot, file)


if __name__ == "__main__":
    main()
