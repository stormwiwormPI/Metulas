# STEP (AP242) -> triangles, run with Blender's python (numpy + mathutils): blender -b -P step2mesh.py -- in.stp out.npz [tol]
import sys,re,math,time
import numpy as np
from mathutils import Vector
from mathutils.geometry import delaunay_2d_cdt
a=sys.argv[sys.argv.index('--')+1:]; src,out=a[0],a[1]; T0=time.time()
txt=open(src,encoding='latin1').read(); txt=txt[txt.index('DATA;')+5:]
ent={}
for m in re.finditer(r"#(\d+)\s*=\s*((?:'[^']*'|[^;'])*);",txt,re.S): ent[int(m.group(1))]=m.group(2)
tok=re.compile(r"\s*('(?:[^']|'')*'|#\d+|\.[A-Z_0-9]+\.|[-+]?\d+\.?\d*(?:E[-+]?\d+)?|[A-Z_][A-Z0-9_]*|[(),$*])")
def parse(s):
    ts=tok.findall(s); i=0
    def val():
        nonlocal i
        t=ts[i]; i+=1
        if t=='(':
            L=[]
            while ts[i]!=')':
                if ts[i]==',': i+=1; continue
                L.append(val())
            i+=1; return L
        if t[0]=='#': return ('r',int(t[1:]))
        if t[0]=="'": return t[1:-1]
        if t[0] in '.$*' and not t[1:2].isdigit(): return t
        if t[0].isalpha():
            if i<len(ts) and ts[i]=='(': return (t,val())
            return t
        return float(t)
    if ts[0]=='(':     # complex entity: list of (NAME,args)
        v=val(); return {x[0]:x[1] for x in v if isinstance(x,tuple)}
    v=val(); return {v[0]:v[1],'':v[0]}
cache={}
def E(r):
    r=r[1] if isinstance(r,tuple) else r
    if r not in cache: cache[r]=parse(ent[r])
    return cache[r]
def pt(r): return np.array(E(r)['CARTESIAN_POINT'][1],float)
def dr(r): v=np.array(E(r)['DIRECTION'][1],float); return v/np.linalg.norm(v)
def ax(r):
    d_=E(r); p=d_[d_['']]; o=pt(p[1]); z=dr(p[2]) if p[2]!='$' else np.array([0,0,1.]); x=dr(p[3]) if p[3]!='$' else np.array([1.,0,0])
    x=x-z*x.dot(z); x/=np.linalg.norm(x); return o,x,np.cross(z,x),z
def knots(mult,k): return np.concatenate([[v]*int(m) for m,v in zip(mult,k)])
def basis(U,p,u):    # all nonzero basis values: returns span idx array, N (len(u),p+1), and derivative
    u=np.asarray(u,float); n=len(U)-p-2; s=np.clip(np.searchsorted(U,u,side='right')-1,p,n)
    N=np.zeros((len(u),p+1)); N[:,0]=1; prev=None
    L=np.zeros((len(u),p+1)); R=np.zeros((len(u),p+1))
    for j in range(1,p+1):
        if j==p: prev=N[:,:p].copy()
        L[:,j]=u-U[s+1-j]; R[:,j]=U[s+j]-u; sv=np.zeros(len(u))
        for r in range(j):
            d=R[:,r+1]+L[:,j-r]; t=np.where(d!=0,N[:,r]/np.where(d==0,1,d),0); N[:,r]=sv+R[:,r+1]*t; sv=L[:,j-r]*t
        N[:,j]=sv
    D=np.zeros((len(u),p+1))
    if p>0:
        for r in range(p+1):
            a=0
            if r>0: d=U[s+r]-U[s+r-p]; a=a+np.where(d!=0,prev[:,r-1]/np.where(d==0,1,d),0)
            if r<p: d=U[s+r+1]-U[s+r+1-p]; a=a-np.where(d!=0,prev[:,r]/np.where(d==0,1,d),0)
            D[:,r]=p*a
    return s,N,D
class BC:
    def __init__(s,d):
        if '' in d: q=d['B_SPLINE_CURVE_WITH_KNOTS']; s.p=int(q[1]); P=q[2]; m,k=q[6],q[7]; w=None
        else:
            q=d['B_SPLINE_CURVE']; s.p=int(q[0]); P=q[1]; m,k=d['B_SPLINE_CURVE_WITH_KNOTS'][:2]; w=d.get('RATIONAL_B_SPLINE_CURVE'); w=w[0] if w else None
        s.P=np.array([pt(x) for x in P]); s.w=np.ones(len(P)) if w is None else np.array(w,float); s.U=knots(m,k); s.a,s.b=s.U[s.p],s.U[-s.p-1]
    def ev(s,u):
        i,N,_=basis(s.U,s.p,u); ix=i[:,None]-s.p+np.arange(s.p+1); W=N*s.w[ix]; return (W[:,:,None]*s.P[ix]).sum(1)/W.sum(1)[:,None]
def curve_pts(c,p0,p1,same,tol):
    d=E(c); n=d.get('')
    if n in('SURFACE_CURVE','SEAM_CURVE','INTERSECTION_CURVE'): return curve_pts(d[n][1],p0,p1,same,tol)
    if n=='LINE': k=int(np.linalg.norm(p1-p0)//2.2)+2; return p0+np.linspace(0,1,k)[:,None]*(p1-p0)
    if n=='CIRCLE' or n=='ELLIPSE':
        o,x,y,z=ax(d[n][1]); ra=d[n][2]; rb=d[n][3] if n=='ELLIPSE' else ra
        an=lambda q:math.atan2((q-o).dot(y)/rb,(q-o).dot(x)/ra)
        t0,t1=an(p0),an(p1)
        if not same: t0,t1=t1,t0
        if t1<=t0+1e-7: t1+=2*math.pi
        k=max(3,int(math.ceil((t1-t0)/max(0.05,2*math.acos(max(-1,1-min(1,tol/max(ra,1e-6)))))))+1)
        t=np.linspace(t0,t1,k); q=o+ra*np.cos(t)[:,None]*x+rb*np.sin(t)[:,None]*y
        return q if same else q[::-1]
    b=BC(d); u=np.unique(np.concatenate([np.linspace(x,y,9) for x,y in zip(np.unique(b.U)[:-1],np.unique(b.U)[1:]) if y>b.a-1e-12 and x<b.b+1e-12]+[[b.a,b.b]])); u=u[(u>=b.a)&(u<=b.b)]
    q=b.ev(u); keep=[0]
    def rdp(i,j):
        if j<=i+1: return []
        ab=q[j]-q[i]; l=np.linalg.norm(ab); v=q[i+1:j]-q[i]; dd=np.linalg.norm(np.cross(v,ab/l),axis=1) if l>1e-9 else np.linalg.norm(v,axis=1)
        k=int(dd.argmax()); return rdp(i,i+1+k)+[i+1+k]+rdp(i+1+k,j) if dd[k]>tol else []
    q=q[[0]+rdp(0,len(q)-1)+[len(q)-1]]
    if np.linalg.norm(q[0]-p0)>np.linalg.norm(q[-1]-p0): q=q[::-1]
    Q_=b.ev(np.linspace(b.a,b.b,600)); L_=np.concatenate([[0],np.cumsum(np.linalg.norm(np.diff(Q_,axis=0),axis=1))]); pos=lambda x:L_[((Q_-x)**2).sum(1).argmin()]
    t=np.array([pos(x) for x in q]); out=[q[0]]      # and no step longer than 3 mm, so the outline also bends with the surface
    for i in range(1,len(q)):
        k=int(abs(t[i]-t[i-1])//3)
        for j in range(1,k+1): g=t[i-1]+(t[i]-t[i-1])*j/(k+1); out.append(np.array([np.interp(g,L_,Q_[:,z]) for z in range(3)]))
        out.append(q[i])
    return np.array(out)
class Srf:
    per=(0,0)
    def nrm(s,u,v):
        e=1e-4*s.scale; a=s.ev(u+e[0],v)-s.ev(u-e[0],v); b=s.ev(u,v+e[1])-s.ev(u,v-e[1]); n=np.cross(a,b); l=np.linalg.norm(n,axis=1); return n/np.where(l<1e-12,1,l)[:,None]
class Quad(Srf):
    def __init__(s,n,q):
        s.n=n; s.o,s.x,s.y,s.z=ax(q[1]); s.r=[float(t) for t in q[2:]]; s.scale=np.array([1.,1.]); s.per=(0 if n=='PLANE' else 2*math.pi, 2*math.pi if n=='TOROIDAL_SURFACE' else 0)
        if n=='CONICAL_SURFACE': s.t=math.tan(math.radians(s.r[1])) 
    def ev(s,u,v):
        u=np.asarray(u,float)[:,None]; v=np.asarray(v,float)[:,None]; n=s.n
        if n=='PLANE': return s.o+u*s.x+v*s.y
        c=np.cos(u)*s.x+np.sin(u)*s.y
        if n=='CYLINDRICAL_SURFACE': return s.o+s.r[0]*c+v*s.z
        if n=='CONICAL_SURFACE': return s.o+(s.r[0]+v*s.t)*c+v*s.z
        if n=='SPHERICAL_SURFACE': return s.o+s.r[0]*(np.cos(v)*c+np.sin(v)*s.z)
        return s.o+(s.r[0]+s.r[1]*np.cos(v))*c+s.r[1]*np.sin(v)*s.z
    def nrm(s,u,v):
        u=np.asarray(u,float)[:,None]; v=np.asarray(v,float)[:,None]; n=s.n
        if n=='PLANE': return np.repeat(s.z[None],len(u),0)
        c=np.cos(u)*s.x+np.sin(u)*s.y
        if n=='CYLINDRICAL_SURFACE': return c
        if n=='CONICAL_SURFACE': r=c-s.t*s.z; return r/np.linalg.norm(r,axis=1)[:,None]
        return np.cos(v)*c+np.sin(v)*s.z
    def inv(s,P):
        d=P-s.o; x,y,z=d@s.x,d@s.y,d@s.z; n=s.n
        if n=='PLANE': return x,y
        u=np.arctan2(y,x)
        if n in('CYLINDRICAL_SURFACE','CONICAL_SURFACE'): return u,z
        if n=='SPHERICAL_SURFACE': return u,np.arctan2(z,np.hypot(x,y))
        return u,np.arctan2(z,np.hypot(x,y)-s.r[0])
    def step(s,tol):
        f=lambda r:max(0.12,2*math.acos(max(-1,1-min(1,tol/max(r,1e-6)))))
        n=s.n
        if n=='PLANE': return None
        if n in('CYLINDRICAL_SURFACE','CONICAL_SURFACE'): return f(s.r[0]),1e9
        if n=='SPHERICAL_SURFACE': return f(s.r[0]),f(s.r[0])
        return f(s.r[0]+s.r[1]),f(s.r[1])
class Bsp(Srf):
    def __init__(s,d):
        if '' in d: q=d['B_SPLINE_SURFACE_WITH_KNOTS']; s.p,s.q=int(q[1]),int(q[2]); P=q[3]; mu,mv,ku,kv=q[8:12]; w=None
        else:
            q=d['B_SPLINE_SURFACE']; s.p,s.q=int(q[0]),int(q[1]); P=q[2]; mu,mv,ku,kv=d['B_SPLINE_SURFACE_WITH_KNOTS'][:4]; w=d.get('RATIONAL_B_SPLINE_SURFACE'); w=w[0] if w else None
        s.P=np.array([[pt(x) for x in r] for r in P]); s.w=np.ones(s.P.shape[:2]) if w is None else np.array(w,float); s.U,s.V=knots(mu,ku),knots(mv,kv); s.setup()
    def setup(s):
        s.u0,s.u1,s.v0,s.v1=s.U[s.p],s.U[-s.p-1],s.V[s.q],s.V[-s.q-1]; s.scale=np.array([s.u1-s.u0,s.v1-s.v0]); g=24
        s.gu,s.gv=np.meshgrid(np.linspace(s.u0,s.u1,g),np.linspace(s.v0,s.v1,g),indexing='ij'); s.G=s.ev(s.gu.ravel(),s.gv.ravel())
    def raw(s,u,v):
        u=np.clip(u,s.u0,s.u1); v=np.clip(v,s.v0,s.v1); i,N,Du=basis(s.U,s.p,u); j,M,Dv=basis(s.V,s.q,v)
        ix=(i[:,None]-s.p+np.arange(s.p+1))[:,:,None]; jx=(j[:,None]-s.q+np.arange(s.q+1))[:,None,:]; w=s.w[ix,jx]; P=s.P[ix,jx]
        def c(A,B): k=A[:,:,None]*B[:,None,:]*w; return (k[...,None]*P).sum((1,2)),k.sum((1,2))[:,None]
        S,W=c(N,M); Su,Wu=c(Du,M); Sv,Wv=c(N,Dv); C=S/W; return C,(Su-C*Wu)/W,(Sv-C*Wv)/W
    def ev(s,u,v): return s.raw(np.atleast_1d(np.asarray(u,float)),np.atleast_1d(np.asarray(v,float)))[0]
    def nrm(s,u,v): _,a,b=s.raw(u,v); n=np.cross(a,b); l=np.linalg.norm(n,axis=1); return n/np.where(l<1e-12,1,l)[:,None]
    def newton(s,P,u,v):
        for _ in range(40):
            C,a,b=s.raw(u,v); r=P-C; A=(a*a).sum(1);B=(a*b).sum(1);D=(b*b).sum(1);x=(a*r).sum(1);y=(b*r).sum(1);det=A*D-B*B; det=np.where(det<1e-14*(A*D+1e-30),1e30,det)
            du,dv=(x*D-y*B)/det,(y*A-x*B)/det; u=np.clip(u+du,s.u0,s.u1); v=np.clip(v+dv,s.v0,s.v1)
            if max(abs(du).max()/s.scale[0],abs(dv).max()/s.scale[1])<1e-11: break
        return u,v,np.linalg.norm(P-s.raw(u,v)[0],axis=1)
    def inv(s,P):
        k=((P[:,None]-s.G[None])**2).sum(2).argmin(1); u,v,e=s.newton(P,s.gu.ravel()[k].copy(),s.gv.ravel()[k].copy())
        bad=np.where(e>2e-3)[0]
        if len(bad):
            g=90; gu,gv=np.meshgrid(np.linspace(s.u0,s.u1,g),np.linspace(s.v0,s.v1,g),indexing='ij'); G=s.ev(gu.ravel(),gv.ravel())
            for i in bad:     # start again from the best few places on a finer grid and keep the closest answer
                d=((G-P[i])**2).sum(1); ks=np.argsort(d)[:12]; uu,vv,ee=s.newton(np.repeat(P[i][None],12,0),gu.ravel()[ks].copy(),gv.ravel()[ks].copy()); j=ee.argmin()
                if ee[j]<e[i]: u[i],v[i],e[i]=uu[j],vv[j],ee[j]
            if e.max()>0.05: print('far',round(float(e.max()),3),int((e>0.05).sum()))
        return u,v
    def step(s,tol):
        G=s.G.reshape(24,24,3); 
        def ang(D): D=D/np.maximum(1e-12,np.linalg.norm(D,axis=2))[:,:,None]; return D
        du=ang(np.diff(G,axis=0)); dv=ang(np.diff(G,axis=1)); tu=np.arccos(np.clip((du[1:]*du[:-1]).sum(2),-1,1)).sum(0).max(); tv=np.arccos(np.clip((dv[:,1:]*dv[:,:-1]).sum(2),-1,1)).sum(1).max()
        Lu=np.linalg.norm(np.diff(G,axis=0),axis=2).sum(0).max(); Lv=np.linalg.norm(np.diff(G,axis=1),axis=2).sum(1).max()
        nn=lambda t,L:max(1,min(28,int(math.ceil(math.sqrt(max(0,t*L)/(8*tol))))))
        return s.scale[0]/nn(tu,Lu),s.scale[1]/nn(tv,Lv)
class Ext(Srf):     # linear extrusion of a curve
    def __init__(s,q):
        d=E(q[1]); s.c=BC(d) if d.get('') not in('CIRCLE','ELLIPSE','LINE') else None; v=E(q[2])['VECTOR']; s.d=dr(v[1]); s.dd=d
        if s.c is None: s.a4=ax(d[d['']][1]) if d['']!='LINE' else None; assert s.a4 is not None,'line extrusion'; s.R=(d[d['']][2],d[d['']][3] if d['']=='ELLIPSE' else d[d['']][2]); s.lo,s.hi=0,2*math.pi; s.per=(2*math.pi,0)
        else: s.lo,s.hi=s.c.a,s.c.b
        s.scale=np.array([s.hi-s.lo,1.]); s.t=np.linspace(s.lo,s.hi,400); s.Q=s.C(s.t)
    def C(s,u):
        if s.c: return s.c.ev(np.clip(u,s.lo,s.hi))
        o,x,y,z=s.a4; return o+s.R[0]*np.cos(u)[:,None]*x+s.R[1]*np.sin(u)[:,None]*y
    def ev(s,u,v): u=np.atleast_1d(np.asarray(u,float)); return s.C(u)+np.atleast_1d(np.asarray(v,float))[:,None]*s.d
    def inv(s,P):
        pr=lambda q:q-(q@s.d)[:,None]*s.d
        A,B=pr(P),pr(s.Q); k=((A[:,None]-B[None])**2).sum(2).argmin(1); u=s.t[k]; h=(s.hi-s.lo)/400
        for _ in range(30):
            c=[((A-pr(s.C(u+q*h)))**2).sum(1) for q in(-1,0,1)]; b=np.argmin(c,axis=0); u=np.clip(u+(b-1)*h,s.lo,s.hi); h*=np.where(b==1,.5,1).min() if (b==1).all() else .7
        return u,((P-s.C(u))@s.d)
    def step(s,tol): return (s.hi-s.lo)/24,1e9
class Rev(Srf):     # surface of revolution of a curve
    def __init__(s,q):
        s.c=BC(E(q[1])); p=E(q[2])['AXIS1_PLACEMENT']; s.o=pt(p[1]); s.z=dr(p[2]); s.lo,s.hi=s.c.a,s.c.b; s.per=(2*math.pi,0); s.n='REV'; s.scale=np.array([1.,s.hi-s.lo])
        x=np.array([1.,0,0]) if abs(s.z[0])<.9 else np.array([0,1.,0]); s.x=x-s.z*x.dot(s.z); s.x/=np.linalg.norm(s.x); s.y=np.cross(s.z,s.x)
        q0=s.c.ev(np.array([(s.lo+s.hi)/2]))[0]-s.o; s.th=math.atan2(q0@s.y,q0@s.x); s.t=np.linspace(s.lo,s.hi,400); s.pr=s.prof(s.t)
    def prof(s,v): d=s.c.ev(np.clip(v,s.lo,s.hi))-s.o; return np.stack([d@s.x*math.cos(s.th)+d@s.y*math.sin(s.th),d@s.z],1)
    def ev(s,u,v): u=np.atleast_1d(np.asarray(u,float)); p=s.prof(np.atleast_1d(np.asarray(v,float))); a_=u+s.th; return s.o+(p[:,0]*np.cos(a_))[:,None]*s.x+(p[:,0]*np.sin(a_))[:,None]*s.y+p[:,1][:,None]*s.z
    def inv(s,P): d=P-s.o; x,y,z=d@s.x,d@s.y,d@s.z; k=((np.hypot(x,y)[:,None]-s.pr[None,:,0])**2+(z[:,None]-s.pr[None,:,1])**2).argmin(1); return np.arctan2(y,x)-s.th,s.t[k]
    def step(s,tol): return .35,(s.hi-s.lo)/8
def surf(r):
    d=E(r); n=d.get('')
    if n in('PLANE','CYLINDRICAL_SURFACE','CONICAL_SURFACE','SPHERICAL_SURFACE','TOROIDAL_SURFACE'): return Quad(n,d[n])
    if n=='SURFACE_OF_LINEAR_EXTRUSION': return Ext(d[n])
    if n=='SURFACE_OF_REVOLUTION': return Rev(d[n])
    return Bsp(d)
TOL=float(a[2]) if len(a)>2 else 0.04
ec={}
def edge(r):   # points of an oriented edge
    q=E(r)['ORIENTED_EDGE']; k=q[3][1]; 
    if k not in ec:
        c=E(k)['EDGE_CURVE']; p0,p1=pt(E(c[1])['VERTEX_POINT'][1]),pt(E(c[2])['VERTEX_POINT'][1]); ec[k]=curve_pts(c[3],p0,p1,c[4]=='.T.',TOL); ec[k][0]=p0; ec[k][-1]=p1
    p=ec[k]; return p if q[4]=='.T.' else p[::-1]
V,Nn,F,Fid,info=[],[],[],[],[]; bad=0; base=0
faces=[k for k,v in ent.items() if v.startswith('ADVANCED_FACE')]
for fi,fk in enumerate(faces):
    q=E(fk)['ADVANCED_FACE']
    try:
        S=surf(q[2]); loops=[]; LP=[]
        for b in q[1]:
            d=E(b); L=E(d[d['']][1])['EDGE_LOOP'][1]; LP.append(np.concatenate([edge(e)[:-1] for e in L]))
        if getattr(S,'n','')=='SPHERICAL_SURFACE':    # look at the patch from straight above it
            z=max(LP,key=len).mean(0)-S.o
            if np.linalg.norm(z)>1e-3*S.r[0]: S.z=z/np.linalg.norm(z); x=np.array([1.,0,0]) if abs(S.z[0])<.9 else np.array([0,1.,0]); S.x=x-S.z*x.dot(S.z); S.x/=np.linalg.norm(S.x); S.y=np.cross(S.z,S.x)
        for P in LP: u,v=S.inv(P); loops.append([P,np.array(u),np.array(v)])
        # unwrap periodic directions along each loop
        wrapv=[]
        for L in loops:
            for ax_,per in enumerate(S.per):
                if per:
                    t=L[1+ax_]
                    if S.n=='SPHERICAL_SURFACE' if isinstance(S,Quad) else False:
                        pole=np.abs(np.abs(L[2])-math.pi/2)<1e-4
                        if pole.any() and not pole.all(): idx=np.arange(len(t)); t=np.where(pole,np.interp(idx,idx[~pole],t[~pole]),t)
                    d=np.diff(np.concatenate([t,t[:1]])); d-=per*np.round(d/per); L[1+ax_]=np.concatenate([[t[0]],t[0]+np.cumsum(d[:-1])]); wrapv.append((ax_,d.sum()))
        full=[w for w in wrapv if abs(w[1])>3]
        if full and S.per[0]:    # closed around the axis: cut open with a seam between the two rims (or a rim and a pole)
            rims=[L for L in loops]; per=S.per[0]; 
            if len(rims)==1 and S.n=='SPHERICAL_SURFACE': rims.append(None)
            A=rims[0]; ua=A[1]; o=np.argsort(ua); 
            def strip(L,u0):
                u=L[1]; s_=1 if (u[-1]-u[0])>0 else -1; u=u[::s_]; v=L[2][::s_]; P=L[0][::s_]; k=np.argmin(np.abs(((u-u0+per/2)%per)-per/2)); u=np.roll(u,-k); v=np.roll(v,-k); P=np.roll(P,-k,axis=0); u=u0+((u-u0+1e-6)%per); 
                return np.append(u,u0+per),np.append(v,v[0]),np.vstack([P,P[:1]])
            u0=A[1][0]; ua,va,Pa=strip(A,u0)
            if len(rims)>1 and rims[1] is not None: ub,vb,Pb=strip(rims[1],u0)
            else:
                sg=1; ub=np.array([u0,u0+per]); vb=np.array([sg*math.pi/2]*2); Pb=np.repeat((S.o+sg*S.r[0]*S.z)[None],2,0)
            loops=[[np.vstack([Pa,Pb[::-1]]),np.concatenate([ua,ub[::-1]]),np.concatenate([va,vb[::-1]])]]+[L for L in rims[2:]]
        # put inner loops into the same period as the outer one
        for L in loops[1:]:
            for ax_,per in enumerate(S.per):
                if per: c=(loops[0][1+ax_].min()+loops[0][1+ax_].max())/2; L[1+ax_]+=per*round((c-L[1+ax_].mean())/per)
        st=S.step(TOL); allu=np.concatenate([L[1] for L in loops]); allv=np.concatenate([L[2] for L in loops]); ref=np.concatenate([L[0] for L in loops])
        # metric scale so the triangulation is shaped by real distances
        um,vm=(allu.min()+allu.max())/2,(allv.min()+allv.max())/2; e=1e-3*np.array([max(1e-9,np.ptp(allu)),max(1e-9,np.ptp(allv))])
        su=np.linalg.norm(S.ev(np.array([um+e[0]]),np.array([vm]))-S.ev(np.array([um-e[0]]),np.array([vm])))/(2*e[0]) or 1; sv=np.linalg.norm(S.ev(np.array([um]),np.array([vm+e[1]]))-S.ev(np.array([um]),np.array([vm-e[1]])))/(2*e[1]) or 1
        uv=[];ed=[];n0=0
        for L in loops: n=len(L[1]); uv+=list(zip(L[1],L[2])); ed+=[(n0+i,n0+(i+1)%n) for i in range(n)]; n0+=n
        nb=len(uv)
        if st is not None:
            gu=np.linspace(allu.min(),allu.max(),max(2,int(math.ceil(np.ptp(allu)/st[0]-1e-6))+1))[1:-1] if np.ptp(allu)>st[0] else []; gv=np.linspace(allv.min(),allv.max(),max(2,int(math.ceil(np.ptp(allv)/st[1]-1e-6))+1))[1:-1] if np.ptp(allv)>st[1] else []
            if len(gu) and not len(gv): gv=[vm]
            if len(gv) and not len(gu): gu=[um]
            # keep grid points inside, and not too close to the border
            if len(gu) and len(gv):
                A,B=np.meshgrid(gu,gv,indexing='ij'); A,B=A.ravel(),B.ravel(); ins=np.zeros(len(A),int)
                x0=np.array([uv[i] for i,_ in ed]); x1=np.array([uv[j] for _,j in ed]); m_=np.array([su,sv]); near=np.full(len(A),1e9)
                for p0,p1 in zip(x0,x1):
                    c=((p0[1]>B)!=(p1[1]>B)); 
                    if c.any(): t=(B-p0[1])/((p1[1]-p0[1]) or 1e-30); ins+=(c&(A<p0[0]+t*(p1[0]-p0[0]))).astype(int)
                    d=(p1-p0)*m_; ll=d@d or 1e-30; tt=np.clip(((A-p0[0])*m_[0]*d[0]+(B-p0[1])*m_[1]*d[1])/ll,0,1); near=np.minimum(near,np.hypot((A-p0[0])*m_[0]-tt*d[0],(B-p0[1])*m_[1]-tt*d[1]))
                gap=.35*min(st[0]*su,st[1]*sv); ok=(ins%2==1)&(near>gap); uv+=list(zip(A[ok],B[ok]))
        vs=[Vector(((x-um)*su,(y-vm)*sv)) for x,y in uv]
        r=delaunay_2d_cdt(vs,ed,[],0,1e-7); co,tri,orig=r[0],r[2],r[3]
        pu=np.array([c[0]/su+um for c in co]); pv=np.array([c[1]/sv+vm for c in co]); X=S.ev(pu,pv)
        for i,o in enumerate(orig):
            k=[t for t in o if t<nb]
            if k: X[i]=ref[k[0]]
        # drop triangles outside the outline
        T=np.array([t for t in tri],int).reshape(-1,3); cu=pu[T].mean(1); cv=pv[T].mean(1); ins=np.zeros(len(T),int)
        for i,j in ed:
            p0,p1=uv[i],uv[j]; c=((p0[1]>cv)!=(p1[1]>cv)); t=(cv-p0[1])/((p1[1]-p0[1]) or 1e-30); ins+=(c&(cu<p0[0]+t*(p1[0]-p0[0]))).astype(int)
        T=T[ins%2==1]; N=S.nrm(pu,pv); 
        if q[3]!='.T.': N=-N
        fn=np.cross(X[T[:,1]]-X[T[:,0]],X[T[:,2]]-X[T[:,0]]); flip=(fn*N[T].sum(1)).sum(1)<0; T[flip]=T[flip][:,::-1]
        if not len(T): raise ValueError('empty')
        V.append(X);Nn.append(N);F.append(T+base);Fid+= [fi]*len(T); base+=len(X); info.append((type(S).__name__,getattr(S,'n','')))
    except Exception as ex:
        bad+=1; info.append(('BAD',str(ex)[:80])); print('face',fk,E(q[2]).get('','bspline'),type(ex).__name__,str(ex)[:90])
V=np.vstack(V);N=np.vstack(Nn);F=np.vstack(F); np.savez(out,V=V,N=N,F=F,fid=np.array(Fid))
print('faces',len(faces),'bad',bad,'verts',len(V),'tris',len(F),'bbox',V.min(0).round(1),V.max(0).round(1),'%.1fs'%(time.time()-T0))

# open borders: edges used by one triangle only, after welding equal points
k=np.round(V/0.002).astype(np.int64); _,w=np.unique(k,axis=0,return_inverse=True); w=w.ravel(); W=w[F]; ed=np.sort(np.concatenate([W[:,[0,1]],W[:,[1,2]],W[:,[2,0]]]),1); fidd=np.tile(np.array(Fid),3); u,inv,cn=np.unique(ed,axis=0,return_inverse=True,return_counts=True); op=cn[inv.ravel()]==1
first=np.zeros(w.max()+1,int); first[w]=np.arange(len(w)); ln=np.linalg.norm(V[first[ed[:,0]]]-V[first[ed[:,1]]],axis=1)
tot={}
for f_,l_ in zip(fidd[op],ln[op]): tot[f_]=tot.get(f_,0)+l_
for f_,l_ in sorted(tot.items(),key=lambda t:-t[1])[:8]: m=np.array(Fid)==f_; c=V[F[m].ravel()]; print('open',f_,faces[f_],info[f_],round(l_,1),c.min(0).round(1),c.max(0).round(1))
print('open edges',int(op.sum()),'of',len(u))
