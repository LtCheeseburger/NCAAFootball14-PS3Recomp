"""Recorded frame (.rrc) -> its draws: registers, vertex constants, programs and memory; and what a vertex program gives for
every vertex, by turning the decompiled program into numpy. decomp.dll comes from build.bat."""
import sys, struct, ctypes, os, hashlib
import numpy as np
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'rpcs3ref'))
import rrc
_d = ctypes.CDLL(os.environ.get('RAYTEST_DECOMP', 'decomp.dll'))
def vp_hlsl(words, start):
    b = struct.pack('<%dI' % len(words), *words)[start*16:]
    out = ctypes.create_string_buffer(1 << 18)
    _d.rsx_vp_set_branch_base(start)
    n = _d.rsx_vp_decompile(b, len(b), out, len(out)); return out.value.decode() if n > 0 else ''
def fp_hlsl(code, ctrl=0):
    out = ctypes.create_string_buffer(1 << 18)
    n = _d.rsx_fp_decompile(code, len(code), ctrl, out, len(out)); return out.value.decode() if n > 0 else ''
class Draw: pass
class Frame:
    def __init__(self, path):
        cap = rrc.load(path); self.cap = cap
        data = {i: d for d, i in cap['data']}
        self.blk = {i: (off, loc, data[d]) for off, loc, d, i in cap['mem']}
        vp, regs = rrc.split_state(cap)
        R = list(regs); VP = list(vp); C = np.zeros((512, 4), np.uint32)
        # constants already loaded before the frame are not in the file
        self.draws = []; self.clears = []; count = 0; reg = 0; per = {}; mem = {}
        vpload = R[0x1E9C >> 2]; cur = None; cver = 0; pver = 0; cache = None; pcache = None
        order = 0; pend = []
        for hdr, val, mems, tile, disp in cap['cmds']:
            if count == 0:
                count = (hdr >> 18) & 0x7FF; reg = hdr & 0xFFFC; step = 0 if hdr & 0x40000000 else 4
                if count == 0:
                    pend += mems; continue
            else: reg += step
            count -= 1
            for m in mems:
                off, loc, b = self.blk[m]; mem[off] = b
            R[reg >> 2] = val
            if 0x1F00 <= reg < 0x1F80:
                s = R[0x1EFC >> 2] + ((reg - 0x1F00) >> 4)
                if s < 512: C[s, ((reg - 0x1F00) >> 2) & 3] = val; cache = None
            elif 0x0B80 <= reg < 0x0C00:
                if vpload * 4 + ((reg >> 2) & 3) < len(VP): VP[vpload * 4 + ((reg >> 2) & 3)] = val; pcache = None
                if (reg >> 2) & 3 == 3: vpload += 1
            elif reg == 0x1E9C: vpload = val
            elif reg == 0x1D94:
                self.clears.append((order, R[0x210 >> 2], val, R[0x1D90 >> 2], R[0x200>>2], R[0x204>>2], R[0x214>>2]))
                order += 1
            elif reg == 0x1808:
                if val:
                    d = Draw(); d.i = order; order += 1; d.prim = val; d.R = None; d.parts = []; cur = d
                    if cache is None: cache = C.view(np.float32).copy()
                    if pcache is None: pcache = tuple(VP)
                    d.c = cache; d.vpw = pcache; d.R = tuple(R)
                elif cur is not None:
                    cur.blk = getattr(cur,'blk',[]) + list(mems)
                    cur.fpaddr = cur.R[0x8E4 >> 2]
                    fo = cur.fpaddr & ~3; cur.fp = mem.get(fo)
                    cur.frame = self
                    self.draws.append(cur); cur = None
            elif reg in (0x1814, 0x1824) and cur is not None:
                cur.parts.append((reg == 0x1824, val & 0xFFFFFF, (val >> 24) + 1))
            if cur is not None and mems: cur.blk = getattr(cur, 'blk', []) + list(mems)
        self.mem = mem
def rg(d, r): return d.R[r >> 2]
def f32(u): return struct.unpack('<f', struct.pack('<I', u))[0]
def info(d):
    ch, cv = rg(d, 0x200), rg(d, 0x204)
    t = []
    for u in range(16):
        b = 0x1A00 + u * 0x20
        if rg(d, b + 0xC) >> 31:
            wh = rg(d, b + 0x18); t.append('t%d=%08X/%02X %dx%d' % (u, rg(d, b), (rg(d, b + 4) >> 8) & 0xFF, wh >> 16, wh & 0xFFFF))
    vps = rg(d, 0x1EA0)
    n = sum(p[2] for p in d.parts)
    return 'op%04d rt=%08X fmt=%X %dx%d z=%08X prim=%d n=%d vp@%d fp=%08X mask=%08X bl=%d  %s' % (d.i, rg(d, 0x210), rg(d, 0x208) & 0xFFF, ch >> 16, cv >> 16, rg(d, 0x214), d.prim, n, vps, d.fpaddr, rg(d, 0x324), rg(d, 0x310), ' '.join(t))
def vph(d):
    return hashlib.md5(struct.pack('<%dI' % (len(d.vpw) - rg(d, 0x1EA0) * 4), *d.vpw[rg(d, 0x1EA0) * 4:])).hexdigest()[:8]

import re
AX={'x':0,'y':1,'z':2,'w':3}
def _sw(m):
    k=[AX[c] for c in m.group(1)]
    return '[...,%s]'%k
def _expr(e):
    e=re.sub(r'(?<=[\w\)])(\d)u\b',r'\1',e); e=re.sub(r'\b(\d+)u\b',r'\1',e)
    e=re.sub(r'\b(a[01])\.([xyzw])\b',lambda m:'%s[...,%d]'%(m.group(1),AX[m.group(2)]),e)
    e=re.sub(r'\.([xyzw]{1,4})\b',_sw,e)
    return e.replace('(float4)(','F4(').replace('(int4)floor','np.floor')
_cc={}
def _build(hlsl):
    body=hlsl[hlsl.find('cc[1] = (float4)0;')+18:hlsl.find('VSOutput Out;')]
    py=['def prog(v,C,N):',' r=[np.zeros((N,4)) for _ in range(32)]; o=[np.tile([0.,0,0,1],(N,1)) for _ in range(16)]; cc=[np.zeros((N,4)),np.zeros((N,4))]; a0=np.zeros((N,4),int); a1=np.zeros((N,4),int); _v=None']
    body=re.sub(r'\s*\n\s*',' ',body).replace('{',' ').replace('}',' ')
    for st in re.split(r';',body):
        st=st.strip()
        if not st: continue
        m=re.match(r'float4 _v = (.*)$',st)
        if m: py.append(' _v=np.broadcast_to(%s,(N,4)).copy()'%_expr(m.group(1))); continue
        m=re.match(r'int4 _a = (.*)$',st)
        if m: py.append(' _a=np.broadcast_to(%s,(N,4)).astype(int)'%_expr(m.group(1))); continue
        if st=='_v = saturate(_v)': py.append(' _v=np.clip(_v,0,1)'); continue
        m=re.match(r'(?:if \((.*?)\) )?(r|o|cc|a0|a1)(?:\[(\d+)\])?\.([xyzw]+) = (_v|_a)\.([xyzw]+)$',st)
        if not m: raise ValueError(st)
        cond,arr,idx,mk,src,sm=m.groups()
        tgt=arr+('[%s]'%idx if idx else '')
        for a,b in zip(mk,sm):
            if cond: py.append(' _m=%s[...,0]; %s[_m,%d]=%s[_m,%d]'%(('(%s)'%_expr(cond)) ,tgt,AX[a],src,AX[b]))
            else: py.append(' %s[:,%d]=%s[:,%d]'%(tgt,AX[a],src,AX[b]))
    py.append(' return o')
    g={'np':np,'F4':lambda x:x*1.0,'max':np.maximum,'min':np.minimum,'abs':np.abs,'saturate':lambda x:np.clip(x,0,1),'frac':lambda x:x-np.floor(x),'floor':np.floor,
       'rsqrt':lambda x:1/np.sqrt(x),'log2':np.log2,'exp2':np.exp2,'sin':np.sin,'cos':np.cos,'sign':np.sign,'vp_c':None,
       'vp_mul':lambda a,b:np.where((a==0)|(b==0),0,a*b),'vp_mul1':lambda a,b:np.where((a==0)|(b==0),0,a*b),
       'vp_dot3':lambda a,b:np.sum(np.where((a==0)|(b==0),0,a*b)[...,:3],-1,keepdims=True),'vp_dot4':lambda a,b:np.sum(np.where((a==0)|(b==0),0,a*b),-1,keepdims=True)}
    src='\n'.join(py).replace('vp_c[','C[')
    exec(compile(src,'vp','exec'),g); return g['prog']
def read(d,off,n):
    fr=d.frame
    for m in reversed(d.blk):
        o,l,b=fr.blk[m]
        if o<=off and off+n<=o+len(b): return b[off-o:off-o+n]
    for o,b in fr.mem.items():
        if o<=off and off+n<=o+len(b): return b[off-o:off-o+n]
    # gather from pieces
    out=bytearray(n); got=0
    for m in d.blk:
        o,l,b=fr.blk[m]; a=max(o,off); e=min(o+len(b),off+n)
        if a<e: out[a-off:e-off]=b[a-o:e-o]; got+=e-a
    return bytes(out)
def indices(d):
    out=[]
    for idx,first,n in d.parts:
        if idx:
            a=rg(d,0x181C)&0x7FFFFFFF; u16=(rg(d,0x1820)>>4)&15
            sz=2 if u16 else 4; b=read(d,a+first*sz,n*sz); out.append(np.frombuffer(b,'>u2' if u16 else '>u4').astype(np.int64)+rg(d,0x173C))
        else: out.append(np.arange(first,first+n,dtype=np.int64))
    return np.concatenate(out) if out else np.zeros(0,np.int64)
def attrib(d,i,vi):
    N=len(vi); fmt=rg(d,0x1740+i*4); ty,sz,st,fr=fmt&15,(fmt>>4)&15,(fmt>>8)&255,fmt>>16
    c=[f32(rg(d,0x1C00+i*16+k*4)) for k in range(4)]
    out=np.tile(np.array(c,float),(N,1))
    if not sz or not st: return out
    if fr>1: vi=vi%fr if (rg(d,0x1FC0)>>i)&1 else vi//fr
    base=(rg(d,0x1680+i*4)&0x7FFFFFFF)+rg(d,0x1738)
    lo,hi=int(vi.min()),int(vi.max()); w={1:2,2:4,3:2,4:1,5:2,6:4,7:1}[ty]*(1 if ty==6 else sz)
    b=np.frombuffer(read(d,base+lo*st,(hi-lo)*st+w),np.uint8); k=(vi-lo)*st
    raw=b[k[:,None]+np.arange(w)[None]].tobytes()
    if ty==6:
        x=np.frombuffer(raw,'>u4').astype(np.int64); f=lambda v,b:np.where(v>>(b-1)&1,v-(1<<b),v)
        out[:,0]=f(x&0x7FF,11)/1023; out[:,1]=f((x>>11)&0x7FF,11)/1023; out[:,2]=f((x>>22)&0x3FF,10)/511; out[:,3]=1; return out
    a=np.frombuffer(raw,{1:'>i2',2:'>f4',3:'>f2',4:'u1',5:'>i2',7:'u1'}[ty]).reshape(N,sz).astype(float)
    if ty==1: a=a/32767
    if ty==4: a=a/255
    out[:,:]=[0,0,0,1]; out[:,:sz]=a; return out
def run(d,vi=None):
    """(indices, outputs o[16]) with o[0] the clip position before the viewport"""
    h=vph(d)
    if h not in _cc: _cc[h]=_build(vp_hlsl(d.vpw,rg(d,0x1EA0)))
    if vi is None: vi=indices(d)
    u,inv=np.unique(vi,return_inverse=True)
    v=[attrib(d,i,u) for i in range(16)]
    with np.errstate(all='ignore'): o=_cc[h](v,d.c.astype(float),len(u))
    return vi,[x[inv] for x in o],[x[inv] for x in v]
