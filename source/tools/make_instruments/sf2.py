import struct
def load(path):
    d=open(path,'rb').read()
    assert d[:4]==b'RIFF' and d[8:12]==b'sfbk'
    pos=12; ch={}
    while pos<len(d):
        cid=d[pos:pos+4]; sz=struct.unpack('<I',d[pos+4:pos+8])[0]
        if cid==b'LIST':
            t=d[pos+8:pos+12]; p=pos+12; end=pos+8+sz
            while p<end:
                c=d[p:p+4]; s=struct.unpack('<I',d[p+4:p+8])[0]
                ch[(t,c)]=(p+8,s); p+=8+s+(s&1)
        pos+=8+sz+(sz&1)
    g=lambda t,c:d[ch[(t,c)][0]:ch[(t,c)][0]+ch[(t,c)][1]]
    def recs(b,n):return [b[i:i+n] for i in range(0,len(b)-n+1,n)]
    S={}
    S['ph']=[(r[:20].split(b'\0')[0].decode('latin1'),)+struct.unpack('<HHH',r[20:26]) for r in recs(g(b'pdta',b'phdr'),38)]
    S['pb']=[struct.unpack('<HH',r) for r in recs(g(b'pdta',b'pbag'),4)]
    S['pg']=[struct.unpack('<Hh',r) for r in recs(g(b'pdta',b'pgen'),4)]
    S['in']=[(r[:20].split(b'\0')[0].decode('latin1'),struct.unpack('<H',r[20:22])[0]) for r in recs(g(b'pdta',b'inst'),22)]
    S['ib']=[struct.unpack('<HH',r) for r in recs(g(b'pdta',b'ibag'),4)]
    S['ig']=[struct.unpack('<Hh',r) for r in recs(g(b'pdta',b'igen'),4)]
    S['sh']=[(r[:20].split(b'\0')[0].decode('latin1'),)+struct.unpack('<IIIIIBbHH',r[20:46]) for r in recs(g(b'pdta',b'shdr'),46)]
    o,s=ch[(b'sdta',b'smpl')]; S['smpl']=(d,o,s)
    return S
def pgens(S,pi):
    ph=S['ph'];b0=ph[pi][3];b1=ph[pi+1][3];z=[]
    for b in range(b0,b1):
        g0=S['pb'][b][0];g1=S['pb'][b+1][0];z.append({k:v for k,v in S['pg'][g0:g1]})
    return z
def igens(S,ii):
    b0=S['in'][ii][1];b1=S['in'][ii+1][1];z=[]
    for b in range(b0,b1):
        g0=S['ib'][b][0];g1=S['ib'][b+1][0];z.append(dict(S['ig'][g0:g1]))
    return z
def pcm(S,si):
    n,st,en,ls,le,rate,pitch,corr,link,typ=S["sh"][si]
    d,o,_=S['smpl']
    import numpy as np
    a=np.frombuffer(d[o+2*st:o+2*en],dtype='<i2').astype(np.float32)/32768
    return a,dict(name=n,rate=rate,pitch=pitch,corr=corr,loop=(ls-st,le-st),typ=typ)
