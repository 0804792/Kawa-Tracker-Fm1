import sys, wave, math
import numpy as np
sys.path.insert(0, __import__('os').path.dirname(__import__('os').path.abspath(__file__)))
import sf2
S = sf2.load('' + __import__('os').environ.get('GUGS_SF2', 'GeneralUser-GS.sf2') + '')
OUT = sys.argv[1]

def rng(v):
    return (v & 0xFF, (v >> 8) & 0xFF)

def zones(prog, bank=0):
    pi = next(i for i, (n, p, b, _) in enumerate(S['ph']) if p == prog and b == bank)
    res = []
    pz = sf2.pgens(S, pi)
    pglob = pz[0] if pz and 41 not in pz[0] else {}
    for z in pz:
        if 41 not in z:
            continue
        pg = {**pglob, **z}
        iz = sf2.igens(S, pg[41])
        iglob = iz[0] if iz and 53 not in iz[0] else {}
        for q in iz:
            if 53 not in q:
                continue
            g = {**iglob, **q}
            vr = rng(g[44]) if 44 in g else (0, 127)
            pvr = rng(pg[44]) if 44 in pg else (0, 127)
            if not (vr[0] <= 100 <= vr[1] and pvr[0] <= 100 <= pvr[1]):
                continue
            res.append((pg, g))
    return res

def pick(prog, knat, bank=0, left=True, minlen=0, noshift=False):
    best = None
    for pg, g in zones(prog, bank):
        a, info = sf2.pcm(S, g[53])
        if len(a) < minlen:
            continue
        root = g.get(58, info['pitch'])
        if root == -1 or root > 127:
            root = info['pitch']
        d = abs(root - knat)
        # stereo pairs: take the left (pan -500) one if there are two
        pan = g.get(17, 0)
        score = (d, 0 if pan <= 0 else 1)
        if best is None or score < best[0]:
            best = (score, a, info, g, pg, root)
    _, a, info, g, pg, root = best
    coarse = g.get(51, 0) + pg.get(51, 0)
    fine = g.get(52, 0) + pg.get(52, 0)
    shift = (60 - root) + coarse + fine / 100.0 + (info['corr'] / 100.0)
    sr_eff = info['rate'] * (1.0 if noshift else 2 ** (shift / 12.0))
    loopmode = g.get(54, 0) & 3
    return a, info, sr_eff, loopmode, root

def resample(x, sr_in, sr_out):
    if sr_out < sr_in:
        half = int(8 * sr_in / sr_out)
        n = np.arange(-half, half + 1)
        h = np.sinc(0.9 * sr_out / sr_in * n) * np.kaiser(2 * half + 1, 8.0)
        x = np.convolve(x, h / h.sum(), mode='same')
    t = np.arange(0, int(len(x) * sr_out / sr_in)) * sr_in / sr_out
    return np.interp(t, np.arange(len(x)), x).astype(np.float32)

def save(name, x, rate):
    x = x / max(1e-9, np.max(np.abs(x))) * 0.95
    with wave.open(f'{OUT}/{name}.wav', 'wb') as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(rate)
        w.writeframes(np.round(x * 32767).astype('<i2').tobytes())
    print(f'{name:<14}{rate:>6} Hz {len(x):>6} frames {len(x) / rate:5.2f} s')

def decay(name, prog, knat, dur, rate, bank=0, fade=0.0, minlen=0, noshift=False, ext=0.0):
    a, info, sr_eff, lm, root = pick(prog, knat, bank, minlen=minlen, noshift=noshift)
    n = int(dur * sr_eff)
    if ext:                                   # a short sample with a loop: its attack, then the loop carried on and left to die away (ext = seconds of the decay)
        ls, le = info['loop']
        seg = a[ls:le]
        x = np.concatenate([a[:ls], np.tile(seg, int(np.ceil(n / max(1, len(seg)))) + 1)])[:n]
        t = np.arange(len(x)) / sr_eff
        x = x * np.exp(-t / ext).astype(np.float32)
    else:
        x = a[:n]
    x = resample(x, sr_eff, rate)
    m = int(len(x) * 0.0)
    save(name, x, rate)
    print('    root', root, 'src rate', info['rate'], 'eff', round(sr_eff))
    return x

def loopclip(name, prog, knat, dur, rate, bank=0, xf=0.25, minlen=0, noshift=False):
    a, info, sr_eff, lm, root = pick(prog, knat, bank, minlen=minlen, noshift=noshift)
    ls, le = info['loop']
    ls = max(0, ls); le = min(len(a), le)
    if le - ls < 64 or lm != 1:
        # no loop in the sample: use the middle of the held part
        ls = int(len(a) * 0.3); le = int(len(a) * 0.8)
    seg = a[ls:le]
    # work in the output domain: resample the loop segment, tile, crossfade
    segr = resample(seg, sr_eff, rate)
    L = int(dur * rate)
    M = int(min(L * xf, len(segr) * 0.5)) if L < len(segr) * 4 else 0
    tiles = int(np.ceil((L + 2 * M + 4) / len(segr))) + 2
    t = np.tile(segr, tiles)
    S0 = M + len(segr)            # start well inside, with material before it
    if len(segr) * 1.0 >= 1 and abs(L / len(segr) - round(L / len(segr))) < 0.02 and L >= len(segr):
        L = int(round(L / len(segr))) * len(segr)   # a whole number of loops: seamless
        M = 0
    out = t[S0:S0 + L].copy()
    if M:
        w = np.linspace(0, 1, M)
        out[L - M:] = t[S0 + L - M:S0 + L] * (1 - w) + t[S0 - M:S0] * w
    save(name, out, rate)
    print('    root', root, 'src rate', info['rate'], 'eff', round(sr_eff), 'loop', le - ls, 'frames', 'mode', lm, '-> L', L, 'M', M)
    return out

def osc_cycle(prog, knat, pat):
    pi = next(i for i, (n, p, b, _) in enumerate(S['ph']) if p == prog and b == 0)
    for pg in sf2.pgens(S, pi):
        if 41 in pg and pat in S['in'][pg[41]][0]:
            iz = [q for q in sf2.igens(S, pg[41]) if 53 in q]
            best = min(iz, key=lambda q: abs(S['sh'][q[53]][6] - knat))
            a, info = sf2.pcm(S, best[53])
            ls, le = info['loop']
            return a[ls:le]
    raise SystemExit('no ' + pat)

def osc(cyc, f, n, sr=44100, det=0.0):
    ph = (np.arange(n) * f * 2 ** (det / 1200) / sr) % 1.0 * len(cyc)
    i = ph.astype(int); fr = ph - i
    return cyc[i % len(cyc)] * (1 - fr) + cyc[(i + 1) % len(cyc)] * fr

def svf(x, fc, q, sr=44100):                 # resonant low-pass; fc may be an array (a filter envelope)
    out = np.zeros_like(x); lo = bp = 0.0
    k = 1.0 / q
    f = 2 * np.sin(np.pi * np.minimum(fc, sr * 0.25) / sr)
    for i in range(len(x)):
        lo += f[i] * bp
        hi = x[i] - lo - k * bp
        bp += f[i] * hi
        out[i] = lo
    return out

def synth(name, prog, pat, voices, dur, rate, fc0, fc1, tau_f, q, tau_a, atk=0.002, knat=60):
    cyc = osc_cycle(prog, knat, pat)
    n = int(dur * 44100); t = np.arange(n) / 44100
    f0 = 440 * 2 ** ((60 - 69) / 12)
    x = sum(osc(cyc, f0 * 2 ** (st / 12), n, det=d) for st, d in voices) / len(voices)
    fc = fc1 + (fc0 - fc1) * np.exp(-t / tau_f)
    y = svf(x.astype(np.float64), fc, q)
    env = np.exp(-t / tau_a) * np.minimum(1, t / atk)
    y = y * env
    y = resample(y.astype(np.float32), 44100, rate)
    save(name, y, rate)

if __name__ == '__main__':
    import json
    for spec in json.load(open(sys.argv[2])):
        t = spec.pop('type'); nm = spec.pop('name')
        {'decay': decay, 'loop': loopclip, 'synth': synth}[t](nm, **spec)
