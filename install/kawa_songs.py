#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Back up and restore KAWA's songs over USB (the FM-1 running KAWA with step 36 or later).

  python3 install/kawa_songs.py list
  python3 install/kawa_songs.py backup [folder]          every song on the FM-1 into a folder (default: kawa-songs-DATE)
  python3 install/kawa_songs.py restore 2 song.kawasong  a file into slot 1, 2 or 3 (not the autosave)
  python3 install/kawa_songs.py check song.kawasong      is the file whole (no FM-1 needed)

The slots are the ones on the PROJECT page: AUTO (the autosave, what the FM-1 starts with), 1, 2 and 3.
A backup is the slot as it lies in the FM-1's flash (about 34 KB each), so it is also a copy of the
format your firmware writes: restore it into a firmware of the same or a later step. The files are
checked (the song's own CRC) when they are read and again before they are sent.
Backing up is read only and can be done while KAWA plays; if a file does not pass its check (an
autosave ran at that moment) the slot is read again. Restoring needs KAWA stopped, replaces the slot
at once (back it up first) and writes the song's first bytes last, so a cut upload leaves the slot empty.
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

CMD = {"INFO": 1, "LIST": 6, "SONG_LIST": 7, "SONG_READ": 8, "SONG_BEGIN": 9, "SONG_WRITE": 10, "SONG_END": 11}
RC = {0: "ok", 1: "bad arguments", 2: "busy: stop KAWA first", 3: "flash error", 4: "not a whole song (CRC)",
      5: "out of order / no session", 6: "no room"}
PRJ_MAGIC = 0x4157414B                          # "KAWA"
FORMATS = range(4, 13)
SLOT_SIZE = 0x9000
SLOT_LABEL = ["AUTO", "1", "2", "3"]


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


def connect():
    dev = Device()
    info = dev.ask("INFO")
    if info[:5] != b"\0KAWA":
        raise SystemExit("the FM-1 does not run KAWA")
    if len(info) < 17 or info[16] != 1:
        raise SystemExit("this KAWA does not have the song commands: install step 36 or later first")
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


def read_slot(dev, k, length):
    d = bytearray()
    while len(d) < length:
        n = min(80, length - len(d))
        b = dev.ask("SONG_READ", bytes([k]) + le3(len(d)) + bytes([n]))
        if b[0] or len(b) != 5 + n:
            raise SystemExit(f"SONG_READ: {RC.get(b[0], b[0])}")
        d += b[5:]
        print(f"\r  {len(d)}/{length}", end="", flush=True)
    print("\r" + " " * 24 + "\r", end="")
    return bytes(d)


def safe_name(s):
    return re.sub(r"[^A-Za-z0-9._-]+", "_", s).strip("_") or "SONG"


def do_list(dev):
    for k, (ver, name, n) in enumerate(song_list(dev)):
        print(f"{SLOT_LABEL[k]:>4}: " + (f"{name}  (format {ver}, {n} B)" if ver else "empty"))


def do_backup(dev, folder):
    folder = Path(folder or "kawa-songs-" + datetime.date.today().isoformat())
    folder.mkdir(parents=True, exist_ok=True)
    got = 0
    for k, (ver, name, n) in enumerate(song_list(dev)):
        if not ver:
            print(f"{SLOT_LABEL[k]:>4}: empty")
            continue
        for attempt in range(3):                # (an autosave in the middle of it: again)
            d = read_slot(dev, k, n)
            try:
                song_ok(d)
                break
            except ValueError as e:
                print(f"  {e}; reading it again")
        else:
            print(f"{SLOT_LABEL[k]:>4}: {name}: could not be read whole, not saved")
            continue
        path = folder / f"slot-{SLOT_LABEL[k].lower()}-{safe_name(name)}.kawasong"
        path.write_bytes(d)
        print(f"{SLOT_LABEL[k]:>4}: {name} -> {path}")
        got += 1
    print(f"{got} song(s) in {folder}")


def do_restore(dev, k, file):
    d = Path(file).read_bytes()
    try:
        ver, name = song_ok(d)
    except ValueError as e:
        raise SystemExit(f"{file}: {e}")
    cur = song_list(dev)[k]
    print(f"slot {k}: " + (f"{cur[1]} (format {cur[0]}) will be replaced by " if cur[0] else "empty, will get ") + f"{name} (format {ver}).")
    if cur[0] and input("Type YES to go on: ").strip() != "YES":
        raise SystemExit("not done")
    b = dev.ask("SONG_BEGIN", bytes([k]) + le3(len(d)), timeout=8)
    if b[0]:
        raise SystemExit("SONG_BEGIN: " + RC.get(b[0], str(b[0])))
    print("Sending: do not switch the FM-1 off.")
    for off in range(0, len(d), 128):
        b = dev.ask("SONG_WRITE", bytes([k]) + le3(off) + d[off:off + 128], timeout=2)
        if b[0]:
            raise SystemExit(f"SONG_WRITE at {off}: {RC.get(b[0], b[0])}; the slot is left empty")
        print(f"\r  {min(off + 128, len(d))}/{len(d)}", end="", flush=True)
    b = dev.ask("SONG_END", bytes([k]), timeout=8)
    if b[0]:
        raise SystemExit(f"\nSONG_END: {RC.get(b[0], b[0])}; the slot is empty")
    back = read_slot(dev, k, len(d))
    print(f"\nslot {k}: {name}, " + ("read back and the same." if back == d else "READ BACK DIFFERENT: restore it again."))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("list")
    b = sub.add_parser("backup")
    b.add_argument("folder", nargs="?")
    r = sub.add_parser("restore")
    r.add_argument("slot", type=int, choices=range(1, 4))
    r.add_argument("file")
    c = sub.add_parser("check")
    c.add_argument("file")
    a = ap.parse_args()
    if a.cmd == "check":
        try:
            ver, name = song_ok(Path(a.file).read_bytes())
        except ValueError as e:
            raise SystemExit(f"{a.file}: {e}")
        print(f"{a.file}: {name}, format {ver}: whole")
        return
    dev = connect()
    {"list": lambda: do_list(dev), "backup": lambda: do_backup(dev, a.folder),
     "restore": lambda: do_restore(dev, a.slot, a.file)}[a.cmd]()


if __name__ == "__main__":
    main()
