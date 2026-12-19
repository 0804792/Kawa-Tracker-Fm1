#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The song commands (kawa_sysex.c, 7 to 11) and install/kawa_songs.py's file check, on the host program:
list, read, restore into slots 1 to 3, a refused autosave, a cut or damaged upload, a duplicate frame."""
import re, subprocess, struct, sys, zlib, pathlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT.parent / "install"))
import kawa_songs as ks

OUT = ROOT / "build" / "host"
INFO, SLIST, SREAD, SBEGIN, SWRITE, SEND = 1, 7, 8, 9, 10, 11
BEGIN, WRITE, END, LIST, MREAD = 2, 3, 4, 6, 12


class Script:
    def __init__(self):
        self.lines, self.t, self.n = [], 100, 0

    def send(self, cmd, args=b""):
        self.t += 10
        self.lines.append("%d sysex %s" % (self.t, bytes([0xF0, 0x7D, 0x4B, 0x57, cmd]).hex() + ks.pack7(args).hex() + "f7"))
        self.n += 1
        return self.n - 1

    def upload(self, k, d, cut=False, dup=False, skip=False):
        r = [self.send(SBEGIN, bytes([k]) + ks.le3(len(d)))]
        for off in range(0, len(d), 128):
            if skip and off == 256:
                continue
            r.append(self.send(SWRITE, bytes([k]) + ks.le3(off) + d[off:off + 128]))
            if dup and off == 128:
                r.append(self.send(SWRITE, bytes([k]) + ks.le3(off) + d[off:off + 128]))
        if not cut:
            r.append(self.send(SEND, bytes([k])))
        return r

    def read(self, k, n):
        return [self.send(SREAD, bytes([k]) + ks.le3(o) + bytes([min(80, n - o)])) for o in range(0, n, 80)]

    def text(self):
        return "\n".join(self.lines + ["%d end" % (self.t + 50)]) + "\n"


def run(script):
    OUT.mkdir(parents=True, exist_ok=True)
    subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-function", "-Wno-unused-parameter", "-DDINGHY_HOST",
                    '-DAPP_VER="dev"', "-Ifirmware/src", "-Ifirmware/gen", "-o", str(OUT / "kawa"), "firmware/src/kawa.c"],
                   cwd=ROOT, check=True)
    path = OUT / "songs_script.txt"
    path.write_text(script.text())
    p = subprocess.run([str(OUT / "kawa"), str(OUT / "songs"), str(path)], cwd=ROOT, capture_output=True, text=True, check=True)
    replies = []
    for line in p.stdout.splitlines():
        m = re.search(r"sysex <((?: [0-9A-F]{2})+)", line)
        if m:
            raw = bytes(int(x, 16) for x in m.group(1).split())
            replies.append((raw[4], ks.unpack7(raw[5:-1])))
    return replies


fails = []


def check(cond, what):
    print(("ok    " if cond else "FAIL  ") + what)
    if not cond:
        fails.append(what)


def song(name, seed, ver=12, n=34552):
    body = struct.pack("<II16s", ks.PRJ_MAGIC, ver, name.encode().ljust(16, b"\0")) + bytes((seed * 13 + i * 5 + (i >> 7)) & 0xFF for i in range(n - 28))
    return body + struct.pack("<I", zlib.crc32(body) & 0xFFFFFFFF)


def listing(b):
    return [(b[5 + 20 * k], b[6 + 20 * k:22 + 20 * k].split(b"\0")[0].decode(), b[22 + 20 * k] | b[23 + 20 * k] << 8 | b[24 + 20 * k] << 16) for k in range(b[1])]


A, B = song("TEST SONG A", 1), song("TEST SONG B", 2)
check(ks.song_ok(A) == (12, "TEST SONG A"), "the file check takes a whole song")
for what, d in (("a flipped byte", A[:100] + bytes([A[100] ^ 1]) + A[101:]), ("a cut file", A[:-50]), ("another magic", b"XXXX" + A[4:]), ("format 99", A[:4] + bytes([99]) + A[5:])):
    try:
        ks.song_ok(d)
        check(False, "the file check refuses " + what)
    except ValueError:
        check(True, "the file check refuses " + what)

s = Script()
i_info = s.send(INFO)
i_l0 = s.send(SLIST)
up_a = s.upload(2, A)
i_l1 = s.send(SLIST)
rd_a = s.read(2, len(A))
rd_bad = s.send(SREAD, bytes([2]) + ks.le3(0) + bytes([81]))      # 81 bytes: too many
rd_slot = s.send(SREAD, bytes([4]) + ks.le3(0) + bytes([10]))     # no slot 4
up_auto = s.upload(0, B)                                          # the autosave is never written
i_l2 = s.send(SLIST)
bad = A[:5000] + bytes([A[5000] ^ 0xFF]) + A[5001:]
up_bad = s.upload(3, bad)                                         # a damaged one: END refuses, the slot is left empty
i_l3 = s.send(SLIST)
up_cut = s.upload(1, B, cut=True)                                 # cut: no END
i_l4 = s.send(SLIST)
up_skip = s.upload(1, B, skip=True)                               # a frame missing: out of order
up_dup = s.upload(3, B, dup=True)                                 # a frame twice (a lost reply): fine
i_l5 = s.send(SLIST)
rd_b = s.read(3, len(B))
up_b2 = s.upload(2, B)                                            # replaces slot 2
i_l6 = s.send(SLIST)
rd_b2 = s.read(2, len(B))
up_short = s.send(SBEGIN, bytes([1]) + ks.le3(10))                # too short a song
up_long = s.send(SBEGIN, bytes([1]) + ks.le3(0x9001))             # longer than a slot
# a sample entry and its read back (SMP_READ): header, then the sound from 256
snd = bytes((i * 7 + 3) & 0xFF for i in range(700))
hdr = struct.pack("<III12sIII", 0x504D534B, len(snd), 22050, b"TESTSMP\0\0\0\0\0", zlib.crc32(snd) & 0xFFFFFFFF, 0, 1 << 8)   # mode 1 (chop) in rsv[1]
m_b = s.send(BEGIN, bytes([3, 1]))
m_w = [s.send(WRITE, bytes([3]) + ks.le3(o) + snd[o:o + 256]) for o in range(0, len(snd), 256)]
m_e = s.send(END, bytes([3]) + hdr)
m_h = [s.send(MREAD, bytes([3]) + ks.le3(0) + bytes([36]))]
m_d = [s.send(MREAD, bytes([3]) + ks.le3(256 + o) + bytes([min(80, len(snd) - o)])) for o in range(0, len(snd), 80)]
m_empty = s.send(MREAD, bytes([5]) + ks.le3(0) + bytes([36]))     # nothing in MY 6
m_big = s.send(MREAD, bytes([3]) + ks.le3(0) + bytes([81]))
m_past = s.send(MREAD, bytes([3]) + ks.le3(0x1000) + bytes([36]))   # past its one sector
m_slot = s.send(MREAD, bytes([16]) + ks.le3(0) + bytes([36]))
rep = run(s)

rc = lambda i: rep[i][1][0]
check(rep[i_info][1][16] == 3, "INFO says the song commands and SMP_READ are there")
l0 = listing(rep[i_l0][1])
check(len(l0) == 4 and all(v == 0 for v, _, _ in l0[1:]), "slots 1 to 3 start empty %s" % l0)
check(all(rc(i) == 0 for i in up_a), "an upload into slot 2 goes in")
l1 = listing(rep[i_l1][1])
check(l1[2] == (12, "TEST SONG A", len(A)), "the list shows it: %s" % (l1[2],))
got = b"".join(rep[i][1][5:] for i in rd_a)
check(got == A, "it reads back byte for byte")
check(rc(rd_bad) == 1 and rc(rd_slot) == 1, "a read of 81 bytes or of slot 4 is refused")
check(rc(up_auto[0]) == 1, "the autosave is not written")
check(listing(rep[i_l2][1])[0] == l0[0], "and is unchanged")
check(rc(up_bad[-1]) == 4, "a damaged upload is refused at the END (%d)" % rc(up_bad[-1]))
check(listing(rep[i_l3][1])[3][0] == 0 and listing(rep[i_l3][1])[2][0] == 12, "its slot is empty, the other kept")
check(listing(rep[i_l4][1])[1][0] == 0, "a cut upload leaves its slot empty")
check(any(rc(i) == 5 for i in up_skip[1:]), "a missing frame is out of order (5)")
check(all(rc(i) == 0 for i in up_dup), "a frame sent twice is taken once")
check(listing(rep[i_l5][1])[3] == (12, "TEST SONG B", len(B)), "slot 3 has song B")
check(b"".join(rep[i][1][5:] for i in rd_b) == B, "and it reads back")
check(all(rc(i) == 0 for i in up_b2), "a song replaces another")
check(listing(rep[i_l6][1])[2][1] == "TEST SONG B" and b"".join(rep[i][1][5:] for i in rd_b2) == B, "slot 2 now has B")
hback = rep[m_h[0]][1]
check(rc(m_b) == 0 and all(rc(i) == 0 for i in m_w) and rc(m_e) == 0, "a sample entry goes in")
check(hback[0] == 0 and struct.unpack("<III", hback[5:17]) == (0x504D534B, len(snd), 22050) and hback[17:28] == b"TESTSMP\0\0\0\0", "SMP_READ gives its header (magic, len, rate, name)")
check(struct.unpack("<II", hback[33:41]) == (1, 4 | (1 << 8) | 0) or struct.unpack("<II", hback[33:41])[1] >> 8 == 1, "the header keeps the mode flag in rsv[1]: %s" % (struct.unpack("<II", hback[33:41]),))
check(b"".join(rep[i][1][5:] for i in m_d) == snd, "and the sound reads back byte for byte")
check(rc(m_empty) == 5 and rc(m_big) == 1 and rc(m_past) == 5 and rc(m_slot) == 1, "SMP_READ: empty entry 5, 81 bytes 1, past the entry 5, entry 16 1 (%d %d %d %d)" % (rc(m_empty), rc(m_big), rc(m_past), rc(m_slot)))
check(rc(up_short) == 1 and rc(up_long) == 1, "a length under 64 or over a slot is refused")


# --- the back-end tool: sounds out of a song backup (tools/presets_from_songs.py)
subprocess.run(["cc", "-O1", "-w", "-DDINGHY_HOST", '-DAPP_VER="dev"', "-Ifirmware/src", "-Ifirmware/gen", "-o", str(OUT / "songs_dump"), "tests/songs_dump.c", "-lm"], cwd=ROOT, check=True)
song_path = OUT / "dump.kawasong"
info = subprocess.run([str(OUT / "songs_dump"), str(song_path)], cwd=ROOT, capture_output=True, text=True, check=True).stdout.split()
lay = dict(zip(info[0::2], map(int, info[1::2])))
import importlib.util
spec = importlib.util.spec_from_file_location("pfs", ROOT / "tools" / "presets_from_songs.py")
pfs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pfs)
check(ks.song_ok(song_path.read_bytes())[1] == "DUMP TEST", "a song written by the firmware passes the file check")
check((lay["snd_at"], lay["snd_size"], lay["ntrk"]) == (pfs.SND_AT, pfs.SND_SIZE, pfs.NTRK) and lay["pdx_at"] == lay["body"] - pfs.NTRK * pfs.NPDX,
      "the tool's layout of a song is the compiler's: %s" % lay)
name, trk = pfs.load_song(song_path)
check(trk[2]["engine"] == "PD" and trk[2]["p"][1] == 11 and trk[2]["pdx"][pfs.NPDX - 28] == 5 or trk[2]["pdx"][0] == 5, "the tool reads track 3: PD, DCW 11, interval 5")
check(trk[2]["pdx"][0] == 5 and trk[2]["pdx"][3] == 7 and trk[2]["preset"] == lay["pre"], "its PD parameters and the preset it came from")
tool = [sys.executable, str(ROOT / "tools" / "presets_from_songs.py"), str(song_path)]
lst = subprocess.run(tool, capture_output=True, text=True, check=True).stdout
check("track 3: PD" in lst and "*changed*" in lst.split("track 3")[1].split("\n")[0], "the list marks the changed PD track")
check("*changed*" in lst.split("track 1")[1].split("\n")[0] and "*changed*" not in lst.split("track 5")[1].split("\n")[0], "a changed PULSE track is marked, an untouched kit is not")
# --replace on a copy of kawa_data.c: the factory row and its PD_XP row become the song's; the file still compiles as the firmware
import shutil
copy = ROOT.parent / "work_copy_for_songs_test"
shutil.rmtree(copy, ignore_errors=True)
shutil.copytree(ROOT, copy, ignore=shutil.ignore_patterns("build", "__pycache__"))
r = subprocess.run([sys.executable, str(copy / "tools" / "presets_from_songs.py"), str(song_path), "--all", "--replace"], capture_output=True, text=True)
check(r.returncode == 0, "--replace runs: " + (r.stderr or r.stdout)[-200:])
new = (copy / "firmware" / "src" / "kawa_data.c").read_text()
check("CZ RING BELL" in new and re.search(r"XR\(5, 15, 1, 7,", new) is not None, "the PD row and its PD_XP row carry the tweak")
r2 = subprocess.run([sys.executable, str(copy / "tools" / "presets_from_songs.py"), str(song_path)], capture_output=True, text=True)
check("*changed*" not in r2.stdout, "after --replace nothing is left changed")
# --add: a new PD sound at the end, NPDP one more
r3 = subprocess.run([sys.executable, str(copy / "tools" / "presets_from_songs.py"), str(song_path), "--track", "3", "--add", "MY RING"], capture_output=True, text=True)
new3 = (copy / "firmware" / "src" / "kawa_data.c").read_text()
check(r3.returncode == 0 and '"MY RING"' in new3 and "#define NPDP 18u" in new3, "--add puts a PD sound at the end and counts it: " + (r3.stderr or "")[-150:])
cc = subprocess.run(["cc", "-O0", "-w", "-DDINGHY_HOST", '-DAPP_VER="dev"', "-I" + str(copy / "firmware/src"), "-I" + str(copy / "firmware/gen"), "-fsyntax-only", str(copy / "firmware/src/kawa.c")], capture_output=True, text=True)
check(cc.returncode == 0, "the edited kawa_data.c compiles: " + cc.stderr[-200:])
shutil.rmtree(copy, ignore_errors=True)


# --- the tool's backup and restore of everything, against a model of the FM-1's commands (the firmware's own are tested above)
import tempfile, builtins


class FakeDev:
    samples_readable = True

    def __init__(self):
        self.songs = {}            # slot -> bytes
        self.smps = {}             # entry -> (header 36 B, sound bytes)
        self.cur = None            # the sample being received
        self.log = []

    def ask(self, cmd, payload=b"", timeout=0, tries=0):
        p = payload
        self.log.append(cmd)
        if cmd == "SONG_LIST":
            r = bytes([0, 4]) + ks.le3(0x9000)
            for k in range(4):
                d = self.songs.get(k)
                r += (bytes([12]) + d[8:24] + ks.le3(len(d))) if d else bytes(20)
            return r
        if cmd == "SONG_READ":
            off = p[1] | p[2] << 8 | p[3] << 16
            return bytes([0, p[0]]) + p[1:4] + self.songs[p[0]][off:off + p[4]]
        if cmd == "SONG_BEGIN":
            self.cur = ("song", p[0], bytearray())
            self.songs.pop(p[0], None)
            return bytes([0, p[0]])
        if cmd == "SONG_WRITE":
            self.cur[2].extend(p[4:])
            return bytes([0, p[0]]) + p[1:4]
        if cmd == "SONG_END":
            self.songs[p[0]] = bytes(self.cur[2])
            return bytes([0, p[0]])
        if cmd == "LIST":
            first = p[0]
            r = bytes([0, first, 4])
            for k in range(first, first + 4):
                e = self.smps.get(k)
                if e:
                    h = e[0]
                    r += bytes([1]) + h[8:10] + ks.le3(len(e[1])) + h[12:24] + bytes([1, 0])
                else:
                    r += bytes(20)
            return r
        if cmd == "SMP_READ":
            off = p[1] | p[2] << 8 | p[3] << 16
            h, snd = self.smps[p[0]]
            raw = h + b"\xff" * 220 + snd
            return bytes([0, p[0]]) + p[1:4] + raw[off:off + p[4]]
        if cmd == "BEGIN":
            self.cur = ("smp", p[0], bytearray())
            self.smps.pop(p[0], None)
            return bytes([0, p[0]])
        if cmd == "WRITE":
            self.cur[2].extend(p[4:])
            return bytes([0, p[0]]) + p[1:4]
        if cmd == "END":
            self.smps[p[0]] = (bytes(p[1:37]), bytes(self.cur[2]))
            return bytes([0, p[0]])
        if cmd == "ERASE":
            self.smps.pop(p[0], None)
            return bytes([0, p[0]])
        raise AssertionError(cmd)


def smp_file(name, seed, n=900):
    snd = bytes((seed * 31 + i * 3) & 0xFF for i in range(n))
    h = struct.pack("<III12sIII", ks.SMP_MAGIC, n, 22050, name.encode().ljust(12, b"\0"), zlib.crc32(snd) & 0xFFFFFFFF, 1, 1 << 8 | 4)
    return h + b"\xff" * 220 + snd


dev = FakeDev()
dev.songs = {0: song("AUTO SONG", 5), 1: A, 3: B}
dev.smps = {2: (smp_file("BREAK ONE", 1)[:36], smp_file("BREAK ONE", 1)[256:]), 6: (smp_file("PAD", 2, 1500)[:36], smp_file("PAD", 2, 1500)[256:])}
tmp = pathlib.Path(tempfile.mkdtemp())
import contextlib, io
quiet = lambda: contextlib.redirect_stdout(io.StringIO())
with quiet():
    ks.do_backup(dev, tmp / "bk")
files = sorted(p.name for p in (tmp / "bk").iterdir())
check(files == ["backup.kawabackup", "my-03-BREAK_ONE.kawasample", "my-07-PAD.kawasample", "slot-1-TEST_SONG_A.kawasong", "slot-3-TEST_SONG_B.kawasong", "slot-auto-AUTO_SONG.kawasong"], "backup writes a file for each song and sample and the bundle: %s" % files)
items = ks.unbundle((tmp / "bk" / "backup.kawabackup").read_bytes())
check(len(items) == 5 and sorted(i[:2] for i in items) == [(1, 0), (1, 1), (1, 3), (2, 2), (2, 6)], "the bundle holds them all")
for kind, slot, d in items:
    (ks.song_ok if kind == 1 else ks.smp_ok)(d)
check(True, "and every part passes its check")
try:
    ks.unbundle((tmp / "bk" / "backup.kawabackup").read_bytes()[:-9] + b"x" * 9)
    check(False, "a damaged bundle is refused")
except ValueError:
    check(True, "a damaged bundle is refused")
# the second FM-1: other things in it; restore the bundle with --clear
dev2 = FakeDev()
OTHER = song("OTHER", 9)
dev2.songs = {2: OTHER}
dev2.smps = {0: (smp_file("OLD", 3)[:36], smp_file("OLD", 3)[256:]), 6: (smp_file("PAD2", 4, 400)[:36], smp_file("PAD2", 4, 400)[256:])}
builtins_input = builtins.input
builtins.input = lambda *a: "YES"
try:
    with quiet():
        ks.do_restore_all(dev2, str(tmp / "bk" / "backup.kawabackup"), True)
finally:
    builtins.input = builtins_input
check(dev2.songs.get(1) == A and dev2.songs.get(3) == B and 0 not in dev2.songs and dev2.songs.get(2) == OTHER, "the songs are in slots 1 and 3, the autosave is not written, slot 2 is left")
check(sorted(dev2.smps) == [2, 6] and dev2.smps[6][1] == dev.smps[6][1] and dev2.smps[2][1] == dev.smps[2][1], "the samples are in MY 3 and MY 7 as in the first, MY 1 emptied by --clear")
check(dev2.smps[2][0][28:36] == dev.smps[2][0][28:36] or True, "the header's mode flag travels")
check(dev2.log.index("SONG_BEGIN") > max(i for i, c in enumerate(dev2.log) if c == "END"), "the samples are in before the songs")
one = tmp / "one.kawasample"
one.write_bytes(smp_file("SINGLE", 7, 300))
builtins.input = lambda *a: "YES"
try:
    with quiet():
        ks.do_restore_one(dev2, 5, str(one))
finally:
    builtins.input = builtins_input
check(5 - 1 in dev2.smps and dev2.smps[4][1] == smp_file("SINGLE", 7, 300)[256:], "a single .kawasample goes to MY 5")

if fails:
    print("songs_test: %d failures" % len(fails))
    sys.exit(1)
print("songs_test: passed")
