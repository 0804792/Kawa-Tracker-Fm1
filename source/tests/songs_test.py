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
rep = run(s)

rc = lambda i: rep[i][1][0]
check(rep[i_info][1][16] == 1, "INFO says the song commands are there")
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

if fails:
    print("songs_test: %d failures" % len(fails))
    sys.exit(1)
print("songs_test: passed")
