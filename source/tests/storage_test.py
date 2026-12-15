#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The sample area (kawa_sysex.c): entries of any size, first-fit placement, delete, a cut upload, a restart.
Builds the host program, sends SysEx frames to it (tests/host.c "sysex" and "rescan") and reads the replies."""
import re, subprocess, struct, sys, zlib, pathlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / "build" / "host"


def pack7(b):
    out, acc, nb = [], 0, 0
    for x in b:
        acc |= x << nb
        nb += 8
        while nb >= 7:
            out.append(acc & 0x7F); acc >>= 7; nb -= 7
    if nb:
        out.append(acc & 0x7F)
    return out


def unpack7(b):
    out, acc, nb = [], 0, 0
    for x in b:
        acc |= (x & 0x7F) << nb
        nb += 7
        if nb >= 8:
            out.append(acc & 0xFF); acc >>= 8; nb -= 8
    return bytes(out)


def frame(cmd, args):
    return bytes([0xF0, 0x7D, 0x4B, 0x57, cmd] + pack7(args) + [0xF7])


INFO, BEGIN, WRITE, END, ERASE, LIST = 1, 2, 3, 4, 5, 6


class Script:
    def __init__(self):
        self.lines, self.t, self.n = [], 100, 0

    def send(self, cmd, args=b""):
        self.t += 10
        self.lines.append("%d sysex %s" % (self.t, frame(cmd, args).hex()))
        self.n += 1

    def rescan(self):
        self.t += 10
        self.lines.append("%d rescan" % self.t)

    def upload(self, k, ns, data, name, rate=22050, cut=False):
        self.send(BEGIN, bytes([k] + ([ns] if ns else [])))
        for off in range(0, len(data), 256):
            self.send(WRITE, bytes([k, off & 255, (off >> 8) & 255, off >> 16]) + data[off:off + 256])
        if cut:
            return
        hdr = struct.pack("<III12sIII", 0x504D534B, len(data), rate, name.encode().ljust(12, b"\0"), zlib.crc32(data), 0, 0)
        self.send(END, bytes([k]) + hdr)

    def text(self):
        return "\n".join(self.lines + ["%d end" % (self.t + 50)]) + "\n"


def run(script):
    OUT.mkdir(parents=True, exist_ok=True)
    subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-function", "-Wno-unused-parameter", "-DDINGHY_HOST",
                    '-DAPP_VER="dev"', "-Ifirmware/src", "-Ifirmware/gen", "-o", str(OUT / "kawa"), "firmware/src/kawa.c"],
                   cwd=ROOT, check=True)
    path = OUT / "storage_script.txt"
    path.write_text(script.text())
    p = subprocess.run([str(OUT / "kawa"), str(OUT / "storage"), str(path)], cwd=ROOT, capture_output=True, text=True, check=True)
    replies = []
    for line in p.stdout.splitlines():
        m = re.search(r"sysex <((?: [0-9A-F]{2})+)", line)
        if m:
            raw = bytes(int(x, 16) for x in m.group(1).split())
            assert raw[:4] == b"\xF0\x7D\x4B\x57" and raw[-1] == 0xF7, raw
            replies.append((raw[4], unpack7(raw[5:-1])))
    return replies


fails = []


def check(cond, what):
    print(("ok    " if cond else "FAIL  ") + what)
    if not cond:
        fails.append(what)


def data(n, seed):
    return bytes((seed * 31 + i * 7 + (i >> 8)) & 0xFF for i in range(n))


def entries(rep):
    """LIST replies (first, count, 20 B each) -> {entry: (used, rate, len, name, sectors, first sector)}"""
    d = {}
    for b in rep:
        first, cnt = b[1], b[2]
        for i in range(cnt):
            q = b[3 + i * 20:3 + (i + 1) * 20]
            d[first + i] = (q[0], q[1] | q[2] << 8, q[3] | q[4] << 8 | q[5] << 16, q[6:18].split(b"\0")[0].decode(), q[18], q[19])
    return d


def lists(s):
    for first in range(0, 16, 4):
        s.send(LIST, bytes([first]))


s = Script()
s.send(INFO)                                          # 0
A, B, C = data(3000, 1), data(10000, 2), data(36608, 3)
s.upload(0, 1, A, "HIT A")                            # 1 sector (3840 B of sound)
s.upload(1, 3, B, "LOOP B")                           # 3 sectors
s.upload(2, 0, C, "LEGACY C")                         # BEGIN without a size: 9 sectors, as KAWA 0.10 tools do
s.send(INFO)
lists(s)
mark1 = len(s.lines)
s.send(ERASE, bytes([1]))                             # frees sectors 1 to 3
D, E = data(5000, 4), data(1000, 5)
s.upload(3, 2, D, "D")                                # first fit: sectors 1 and 2
s.upload(4, 1, E, "E")                                # sector 3
s.send(BEGIN, bytes([5, 30]))                         # 30 sectors do not fit (only 24 are free)
s.send(BEGIN, bytes([6, 0]))                          # 0 sectors: bad arguments
s.send(BEGIN, bytes([16, 1]))                         # entry 16 does not exist
s.send(INFO)
lists(s)
s.upload(7, 1, data(2000, 7), "CUT", cut=True)        # a cut upload: no header
s.rescan()                                            # a restart
s.send(INFO)
lists(s)
s.upload(8, 1, data(3000, 9), "R8000", rate=8000)    # any rate from 2000 to 48000 Hz
s.upload(9, 1, data(3000, 10), "R48000", rate=48000)
s.upload(10, 1, data(3000, 11), "R1000", rate=1000)   # below the range: refused at END (CRC / header check)
s.upload(11, 1, data(3000, 12), "R49000", rate=49000) # above it
s.upload(12, 1, data(3000, 13), "R16000", rate=16000)
s.send(INFO)
lists(s)
s.upload(1, 3, data(9000, 8), "LOOP B2")              # entry 1 again: it was erased, 3 sectors fit nowhere before 13? see below
s.send(INFO)
lists(s)
r = run(s)

it = iter(r)
def nxt(cmd):
    c, b = next(it)
    assert c == cmd, (c, cmd)
    return b

def upload_rcs(k):
    """the reply codes of one upload: BEGIN, each WRITE, END"""
    pass

# walk the replies in the order they were sent
def take_upload(nwrites):
    b = nxt(BEGIN); rcs = [b[0]]
    for _ in range(nwrites):
        rcs.append(nxt(WRITE)[0])
    rcs.append(nxt(END)[0])
    return rcs

def n_chunks(n): return (n + 255) // 256

b = nxt(INFO)
check(b[0] == 0 and bytes(b[1:5]) == b"KAWA" and b[9] == 16 and b[13] == 37 and b[14] == 37 and b[15] == 3, "INFO: 16 entries, 37 sectors, all free, protocol 3")
check(all(x == 0 for x in take_upload(n_chunks(3000))), "entry 0: 1 sector, 3000 B accepted")
check(all(x == 0 for x in take_upload(n_chunks(10000))), "entry 1: 3 sectors, 10000 B accepted")
check(all(x == 0 for x in take_upload(n_chunks(36608))), "entry 2: BEGIN without a size takes 9 sectors, 36608 B accepted")
b = nxt(INFO)
check(b[14] == 37 - 13, "INFO: 24 sectors free")
L1 = entries([nxt(LIST) for _ in range(4)])
check(L1[0][4:] == (1, 0) and L1[1][4:] == (3, 1) and L1[2][4:] == (9, 4), "placement: 0 at sector 0, 1 at 1 (3), 2 at 4 (9)")
check(L1[0][2] == 3000 and L1[1][2] == 10000 and L1[2][2] == 36608 and L1[0][3] == "HIT A" and L1[2][3] == "LEGACY C", "lengths and names")
b = nxt(ERASE)
check(b[0] == 0, "entry 1 deleted")
check(all(x == 0 for x in take_upload(n_chunks(5000))), "entry 3: 2 sectors, in the freed gap")
check(all(x == 0 for x in take_upload(n_chunks(1000))), "entry 4: 1 sector, in the rest of the gap")
b = nxt(BEGIN); check(b[0] == 6, "30 sectors: no room (rc 6)")
b = nxt(BEGIN); check(b[0] == 1, "0 sectors: bad arguments")
b = nxt(BEGIN); check(b[0] == 1, "entry 16: bad arguments")
b = nxt(INFO); check(b[14] == 37 - 13 + 3 - 3, "INFO: 24 sectors free after the delete and the two uploads")
L2 = entries([nxt(LIST) for _ in range(4)])
check(L2[3][4:] == (2, 1) and L2[4][4:] == (1, 3) and not L2[1][0], "first fit: entry 3 at sector 1 (2), entry 4 at sector 3 (1), entry 1 empty")
b = nxt(BEGIN); w = [nxt(WRITE)[0] for _ in range(n_chunks(2000))]
check(b[0] == 0 and all(x == 0 for x in w), "entry 7: a cut upload (no END)")
b = nxt(INFO)
check(b[14] == 24, "INFO after the restart: 24 sectors free (the cut upload left nothing)")
L3 = entries([nxt(LIST) for _ in range(4)])
same = all(L3[k] == L2[k] for k in (0, 2, 3, 4)) and not L3[1][0] and not L3[7][0]
check(same, "after the restart the entries are read back from their headers, as they were; the cut one is not there")
check(all(x == 0 for x in take_upload(n_chunks(3000))), "entry 8 at 8000 Hz accepted")
check(all(x == 0 for x in take_upload(n_chunks(3000))), "entry 9 at 48000 Hz accepted")
r10 = take_upload(n_chunks(3000)); check(r10[-1] == 4 and not any(r10[:-1]), "entry 10 at 1000 Hz: refused at END (rc 4)")
r11 = take_upload(n_chunks(3000)); check(r11[-1] == 4 and not any(r11[:-1]), "entry 11 at 49000 Hz: refused at END (rc 4)")
check(all(x == 0 for x in take_upload(n_chunks(3000))), "entry 12 at 16000 Hz accepted")
b = nxt(INFO)
check(b[14] == 24 - 3, "INFO: 21 sectors free (the refused ones took none)")
L5 = entries([nxt(LIST) for _ in range(4)])
check(L5[8][1] == 8000 and L5[9][1] == 48000 and L5[12][1] == 16000 and not L5[10][0] and not L5[11][0], "LIST: the rates as sent; the refused entries are empty")
check(all(x == 0 for x in take_upload(n_chunks(9000))), "entry 1 again: 3 sectors")
b = nxt(INFO)
check(b[14] == 18, "INFO: 18 sectors free")
L4 = entries([nxt(LIST) for _ in range(4)])
check(L4[1][4] == 3 and L4[1][3] == "LOOP B2" and L4[8][1] == 8000, "entry 1 lands in the free space; the other rates are still there")
print("storage_test: %s" % ("passed" if not fails else "FAILED (%d)" % len(fails)))
sys.exit(1 if fails else 0)
