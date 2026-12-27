"""scene.py <out.bin> <light dump of the frame> <frame.npz> <other views of the same stadium, .npz ...>: the scene for raytest.
Stadium = opaque meshes with the same triangles in two views (or, from the other views, those of the static programs); the rest of this frame moves."""
import os,sys,numpy as np; sys.path.insert(0,os.path.join(os.path.dirname(os.path.abspath(__file__)),'..'))
import check_light as L
views=sys.argv[3:]; i=views[0]
def load(n):
    z=np.load(n); z={k:z[k] for k in z.files}; t0=0; out=[]
    for k in z['K']:
        t=z['T'][t0:t0+int(k[0])]; t0+=int(k[0])
        if not len(t): continue
        a=t.min(); p=z['P'][a:t.max()+1]; key=(len(t),)+tuple(np.round(p.min(0),1))+tuple(np.round(p.max(0),1)); out.append((key,p,t-a,k))
    return out,z
F={n:load(n) for n in views}; count={}
for n in views:
    for k in {m[0] for m in F[n][0]}: count[k]=count.get(k,0)+1
S=[];D=[];seen=set(); alpha=0
fixed={k for k,c in count.items() if c>=2}
prog={int(m[3][5]) for n in views for m in F[n][0] if m[0] in fixed}; moving={int(m[3][5]) for n in views for m in F[n][0] if m[0] not in fixed}
for n in [i]+[v for v in views if v!=i]:
    for key,p,t,k in F[n][0]:
        big=max(p.max(0)-p.min(0))>12
        if key in fixed or (big and int(k[5]) in prog):
            if key in seen: continue
            seen.add(key); 
            if k[4] or k[3]: alpha+=1; continue
            S.append((p,t))
        elif n==i:
            if k[3] or k[4] and p.shape[0]<=0: continue
            D.append((p,t,k[4]))
def pack(l):
    n=0; P=[];T=[]
    for m in l: P.append(m[0]); T.append(m[1]+n); n+=len(m[0])
    return np.concatenate(P).astype('<f4'),np.concatenate(T).astype('<u4')
crowd=[m for m in D if m[2]]; D=[m for m in D if not m[2]]
sp,st=pack(S); dp,dt=pack(D); print(i,'stadium: meshes',len(S),'triangles',len(st),'(left out, see-through:',alpha,') moving: meshes',len(D),'triangles',len(dt),'vertices',len(dp),'left out, see-through:',len(crowd),sum(len(m[1]) for m in crowd))
print('  moving extent',dp.min(0),dp.max(0),' stadium extent',sp.min(0),sp.max(0))
z=F[i][1]
d=L.load(sys.argv[2]); h,w=d['depth'].shape
with open(sys.argv[1],'wb') as f:
    np.array([len(sp),len(st),len(dp),len(dt),w,h],'<u4').tofile(f); np.concatenate([d['world'].ravel(),d['lens'],d['sun'],[0]]).astype('<f4').tofile(f)
    for a in (sp,st,dp,dt): a.tofile(f)
    d['depth'].astype('<f4').tofile(f)
print('  ',w,h)
