"""export.py <capture.rrc> <out.npz>: every triangle of the scene pass and of the players' shadow pass, in world space.
Positions come from running each vertex program and undoing the view-projection of the same draw."""
import frame as rf,sys,numpy as np,time
def tris(prim,n):
    i=np.arange(n)
    if prim==5: t=i[:n//3*3].reshape(-1,3)
    elif prim==6: t=np.stack([i[:-2],i[1:-1],i[2:]],1); t[1::2]=t[1::2][:,[1,0,2]]
    elif prim==7: t=np.stack([np.zeros(n-2,int),i[1:-1],i[2:]],1)
    elif prim==8: q=i[:n//4*4].reshape(-1,4); t=np.concatenate([q[:,[0,1,2]],q[:,[0,2,3]]])
    else: return None
    return t
def world(d):
    ix,o,v=rf.run(d); c=d.c.astype(float); VP=c[164:168]@c[160:164]; w=o[0]@np.linalg.inv(VP); return ix,w[:,:3]/w[:,3:]
if __name__=='__main__':
    i=sys.argv[1]; t0=time.time(); f=rf.Frame(i); P=[];T=[];K=[];n0=0; skipped={}
    sc=[d for d in f.draws if (rf.rg(d,0x208)&31)==0xB]; cam=sc[50].c
    def skip(w): skipped[w]=skipped.get(w,0)+1
    for d in f.draws:
        fmt=rf.rg(d,0x208)&31; scene=fmt==0xB; mask=rf.rg(d,0x324)
        depthonly=rf.rg(d,0x200)>>16==1024
        if not scene and not depthonly: continue
        if scene and not (rf.rg(d,0xA74) and rf.rg(d,0xA70)): skip('no depth test or write'); continue
        try: ix,w=world(d)
        except Exception as e: skip(type(e).__name__); continue
        if not len(ix): continue
        if scene and np.abs(d.c[164:168]-cam[164:168]).max()>1e-3: skip('other camera'); continue
        if depthonly: skip('1024 map'); continue
        t=tris(d.prim,len(ix)); 
        if t is None: skip('prim %d'%d.prim); continue
        if not np.isfinite(w).all() or np.abs(w).max()>3000: skip('sky or not finite'); continue
        u,inv=np.unique(ix,return_inverse=True)
        pos=np.zeros((len(u),3),np.float32); pos[inv]=w
        t=inv[t]; t=t[(t[:,0]!=t[:,1])&(t[:,1]!=t[:,2])&(t[:,0]!=t[:,2])]
        blend=rf.rg(d,0x310)&1; alpha=rf.rg(d,0x304)&1
        P.append(pos); T.append(t.astype(np.uint32)+n0); n0+=len(pos); c=d.c; rigid=0
        K.append((len(t),len(pos),d.i,blend,alpha,int(rf.vph(d),16),*pos.min(0),*pos.max(0)))
    np.savez(sys.argv[2],P=np.concatenate(P),T=np.concatenate(T),K=np.array(K,float),sun=cam[204],inv=cam[168:172],lens=np.array([-cam[162][2],-cam[163][2],cam[160][0],cam[161][1]]))
    k=np.array(K,float); print(i,'draws',len(K),'triangles',int(k[:,0].sum()),'vertices',n0,'blend',int((k[:,3]>0).sum()),'alpha test',int((k[:,4]>0).sum()),'skipped',skipped,'%.1f s'%(time.time()-t0))
