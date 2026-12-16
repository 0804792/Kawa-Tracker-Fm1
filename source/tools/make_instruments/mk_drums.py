"""the drum sounds of the factory set, from GeneralUser GS's drum kits: python3 mk_drums.py OUTDIR spec_drums.json
(GUGS_SF2=/path/GeneralUser-GS.sf2).  A spec line: name, kit (the preset number of the kit), sample (its name in the soundfont),
dur (seconds kept), rate (Hz it is stored at), key (optional: the drum key to play it from; toms are one sample on three keys),
hp (optional: a high-pass in Hz), fade (optional: seconds of fade at the end)."""
import sys, os, json, wave
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sf2
S = sf2.load(os.environ.get('GUGS_SF2', 'GeneralUser-GS.sf2'))

def rng(v): return (v & 0xFF, (v >> 8) & 0xFF)

def render(prog, key):
    pi = next(i for i, (n, p, b, _) in enumerate(S['ph']) if b == 128 and p == prog)
    pz = sf2.pgens(S, pi)
    glob = pz[0] if pz and 41 not in pz[0] else {}
    out = []
    for z in pz:
        if 41 not in z: continue
        pg = {**glob, **z}
        kr = rng(pg[43]) if 43 in pg else (0, 127)
        if not kr[0] <= key <= kr[1]: continue
        iz = sf2.igens(S, pg[41]); ig = iz[0] if iz and 53 not in iz[0] else {}
        for q in iz:
            if 53 not in q: continue
            g = {**ig, **q}
            ikr = rng(g[43]) if 43 in g else (0, 127)
            vr = rng(g[44]) if 44 in g else (0, 127)
            if not (ikr[0] <= key <= ikr[1] and vr[0] <= 100 <= vr[1]): continue
            a, info = sf2.pcm(S, g[53])
            root = g.get(58, info['pitch'])
            if root < 0 or root > 127: root = info['pitch']
            shift = (key - root) * g.get(56, 100) / 100.0 + g.get(51, 0) + pg.get(51, 0) + (g.get(52, 0) + pg.get(52, 0)) / 100.0 + info['corr'] / 100.0
            out.append((g.get(17, 0), a, info['rate'] * 2 ** (shift / 12), info['name']))
    out.sort(key=lambda t: t[0])
    return out[0][1:] if out else None

def resample(x, sr_in, sr_out):
    if sr_out < sr_in:
        half = int(8 * sr_in / sr_out)
        n = np.arange(-half, half + 1)
        h = np.sinc(0.9 * sr_out / sr_in * n) * np.kaiser(2 * half + 1, 8.0)
        x = np.convolve(x, h / h.sum(), mode='same')
    t = np.arange(0, int(len(x) * sr_out / sr_in)) * sr_in / sr_out
    return np.interp(t, np.arange(len(x)), x).astype(np.float32)

for spec in json.load(open(sys.argv[2])):
    keys = [spec['key']] if 'key' in spec else range(35, 82)
    for key in keys:
        r = render(spec['kit'], key)
        if r and r[2] == spec['sample']: break
    else:
        raise SystemExit('not found: ' + spec['sample'])
    a, sr, nm = r
    x = resample(a[:int(spec['dur'] * sr)], sr, spec['rate'])
    if spec.get('hp'):                           # hp: a high-pass (Hz) to take out the DC and the rumble of a noisy sample
        a1 = np.exp(-2 * np.pi * spec['hp'] / spec['rate']); y = np.zeros_like(x); px = py = 0.0
        for i, v in enumerate(x):
            py = a1 * (py + v - px); px = v; y[i] = py
        x = y.astype(np.float32)
    if spec.get('fade'):                         # fade: seconds of a smooth fade to nothing at the end (no click where the sample stops)
        n = min(len(x), int(spec['fade'] * spec['rate'])); x[len(x) - n:] *= (0.5 + 0.5 * np.cos(np.pi * np.arange(n) / max(1, n))).astype(np.float32)
    x = x / max(1e-9, np.abs(x).max()) * 0.95
    with wave.open(f"{sys.argv[1]}/{spec['name']}.wav", 'wb') as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(spec['rate'])
        w.writeframes(np.round(x * 32767).astype('<i2').tobytes())
    print(f"{spec['name']:<14}{spec['rate']:>6} Hz {len(x) / spec['rate']:5.2f} s  key {key}  {nm}")
