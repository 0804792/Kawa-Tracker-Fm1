import sys, wave
import numpy as np
OUT=sys.argv[1]
N=32; RATE=int(round(261.6256*N)); CYC=64          # 32 samples a cycle at 8372 Hz = C4
def save(name,x,rate):
    x=x/np.max(np.abs(x))*0.95
    with wave.open(f'{OUT}/{name}.wav','wb') as w:
        w.setnchannels(1);w.setsampwidth(2);w.setframerate(rate);w.writeframes(np.round(x*32767).astype('<i2').tobytes())
    print(name,rate,len(x))
ph=(np.arange(N)+0.0)/N
def band(f):                                  # additive, harmonics below Nyquist (<= N/2-1)
    return sum(f(h,2*np.pi*h*ph) for h in range(1,N//2))
sine=np.sin(2*np.pi*ph)
tri=band(lambda h,p: (8/np.pi**2)*((-1)**((h-1)//2))*np.sin(p)/h**2 if h%2 else 0*p)
saw=band(lambda h,p: np.sin(p)/h)
sq=band(lambda h,p: np.sin(p)/h if h%2 else 0*p)
pul=band(lambda h,p: (np.sin(p*1)*0+ (2/(np.pi*h))*np.sin(np.pi*h*0.25)*np.cos(p-np.pi*h*0.25)*2)) # 25 % pulse
for nm,c in [('wave_sine',sine),('wave_tri',tri),('wave_saw',saw),('wave_square',sq),('wave_pulse25',pul)]:
    save(nm,np.tile(c,CYC),RATE)
rng=np.random.default_rng(7)
save('wave_noise',rng.uniform(-1,1,4000),8000)
