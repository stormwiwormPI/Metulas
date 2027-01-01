# blender -b -P build_controller.py -- L.npz R.npz controllers_q3.bin outdir
# Turns Valve's Steam Frame controller surfaces into the app's controller model (V40E) plus one painted texture per hand.
# Shape: Steam Frame Controller CAD (c) Valve Corporation, CC BY-NC-SA 4.0. Paint, labels and part tags are made here.
import bpy,sys,math,struct,os,numpy as np
a=sys.argv[sys.argv.index('--')+1:]; OUT=os.path.abspath(a[3])
TW,TH=1536,1024; PLATE=1024; MM=PLATE/75.0     # plate picture: 75 mm square
P={'body':0,'plate':1,'gloss':2,'stick':3,'cap':4,'grip':5,'trig':6,'bump':7,'pill':8,'steam':9}
COL={0:(.105,.105,.110),1:(.170,.170,.176),2:(.045,.045,.048),3:(.070,.070,.073),4:(.120,.120,.125),5:(.085,.085,.09),6:(.085,.085,.09),7:(.085,.085,.09),8:(.09,.09,.094),9:(.085,.085,.09)}
def seg(x,y,ax,ay,bx,by,w):
    dx,dy=bx-ax,by-ay; t=np.clip(((x-ax)*dx+(y-ay)*dy)/(dx*dx+dy*dy),0,1); return np.hypot(x-ax-t*dx,y-ay-t*dy)-w/2
def ring(x,y,cx,cy,r0,r1): d=np.hypot(x-cx,y-cy); return np.maximum(d-r1,r0-d)
def glyph(ch,x,y):      # signed distance (mm) of a label about 4 mm tall, centred on 0,0
    w=.72; m=lambda *s:np.minimum.reduce(s)
    if ch=='A': return m(seg(x,y,-1.45,-1.8,0,1.8,w),seg(x,y,1.45,-1.8,0,1.8,w),seg(x,y,-.95,-.75,.95,-.75,w*.9))
    if ch=='X': return m(seg(x,y,-1.35,-1.8,1.35,1.8,w),seg(x,y,1.35,-1.8,-1.35,1.8,w))
    if ch=='Y': return m(seg(x,y,0,-1.8,0,-.1,w),seg(x,y,0,-.1,-1.4,1.8,w),seg(x,y,0,-.1,1.4,1.8,w))
    if ch=='B':
        lobe=lambda cy,r,x1:np.maximum(np.abs(np.hypot(np.maximum(x-x1,0),y-cy)-r)-w/2,-(x+1.2))
        return m(seg(x,y,-1.1,-1.8,-1.1,1.8,w),lobe(.95,.85,.25),lobe(-.88,.92,.35))
    if ch=='menu': return m(*[seg(x,y,-1.7,k,1.7,k,.42) for k in(-1,0,1)])
    if ch=='view':
        box=lambda cx,cy,s:np.maximum(np.abs(x-cx),np.abs(y-cy))-s
        o=lambda cx,cy,s:np.maximum(box(cx,cy,s),-(box(cx,cy,s-.36)))
        return np.minimum(np.maximum(o(-.5,.42,.98),-box(.55,-.42,1.2)),o(.55,-.42,.98))
    if ch=='steam':
        s=3.55; x=x/s; y=y/s
        d=m(ring(x,y,.33,.30,.17,.34),ring(x,y,.33,.30,-1,.10),ring(x,y,-.20,-.36,.13,.24),seg(x,y,.12,.06,-.12,-.22,.26),seg(x,y,-.98,-.06,-.30,-.34,.24))
        return np.maximum(d,np.hypot(x,y)-1)*s
LAB={'L':[('view',.55,9.4),('steam',-3.75,-23.7)],'R':[('A',14.95,-12.05),('B',23.85,-3.2),('X',6.15,-3.2),('Y',14.95,5.65),('menu',-.55,9.4),('steam',3.75,-23.7)]}
def smooth(d,px): return np.clip(.5-d*px,0,1)
def tags(s,V,F,fid):
    nf=fid.max()+1; bx=np.array([np.r_[V[F[fid==f].ravel()].min(0),V[F[fid==f].ravel()].max(0)] if (fid==f).any() else np.r_[[9e9]*3,[-9e9]*3] for f in range(nf)]); part=np.zeros(nf,int); btn=np.zeros(nf,int)
    if s=='L':
        rng={(461,516):('gloss',12),(399,413):('steam',0),(388,398):('pill',3),(517,526):('grip',6),(320,337):('trig',5),(339,352):('bump',0)}
        for (i,j),(p,b) in rng.items(): part[i:j+1]=P[p]; btn[i:j+1]=b
    else:
        rng={(347,361):('steam',0),(305,316):('gloss',1),(317,328):('gloss',2),(335,346):('gloss',0),(329,334):('gloss',0),(362,372):('pill',3),(474,483):('grip',6)}
        for (i,j),(p,b) in rng.items(): part[i:j+1]=P[p]; btn[i:j+1]=b
        m=bx.copy(); m[:,0],m[:,3]=-bx[:,3],-bx[:,0]
        for f in range(nf):      # trigger and bumper: the mirror image of the left hand's faces
            e=np.abs(Lbox-m[f]).max(1); k=int(e.argmin())
            if e[k]<.6 and (320<=k<=337 or 339<=k<=352): part[f]=P['trig'] if k<=337 else P['bump']; btn[f]=5 if k<=337 else 0
    sx=13.1 if s=='L' else -13.1; st=(bx[:,2]>=.5)&(np.hypot((bx[:,0]+bx[:,3])/2-sx,(bx[:,1]+bx[:,4])/2+10.2)<9.5); part[st]=P['stick']; btn[st]=4
    return part,btn,bx,sx
def handle(p):          # centre line of the grip, two points
    n=(p[:,1]<-18)&(p[:,2]>24); q=p[n]; c=q.mean(0); u,_,vt=np.linalg.svd(q-c,full_matrices=False); d=vt[0]; d=d if d[2]>0 else -d; return c,d,p@d
def q3(path):
    b=open(path,'rb').read(); o=4; r=[]
    for h in range(2): nv,ni=struct.unpack_from('<2I',b,o); o+=8; r.append(np.frombuffer(b,'<f4',nv*9,o).reshape(-1,9)[:,:3]*1000); o+=nv*36+ni*2
    return r
Q3=q3(a[2]); D={s:np.load(a[i]) for i,s in enumerate('LR')}; Lbox=None; blob=bytearray(b'V40E'); piv=[]
scene=bpy.context.scene
for hi,s in enumerate('LR'):
    d=D[s]; V,N,F,fid=d['V'].astype(float),d['N'].astype(float),d['F'],d['fid']; part,btn,bx,sx=tags(s,V,F,fid)
    if s=='L': Lbox=bx
    ar=np.linalg.norm(np.cross(V[F[:,1]]-V[F[:,0]],V[F[:,2]]-V[F[:,0]]),axis=1); k=ar>1e-7; F,fid=F[k],fid[k]; tp,tb=part[fid],btn[fid]
    tn=N[F].mean(1); tc=V[F].mean(1); ar=ar[k]; fw=np.bincount(fid,ar,minlength=len(part))+1e-9; fnz=np.bincount(fid,ar*tn[:,2],minlength=len(part))/fw; fcz=np.bincount(fid,ar*tc[:,2],minlength=len(part))/fw
    facetop=(fnz>.42)&(fcz>-9)&(bx[:,2]>-14); top=facetop[fid]&(tn[:,2]>.04)&(tp!=P['stick']); cap=(tp==P['stick'])&(tc[:,2]>6.3)&(tn[:,2]>.3)&(np.hypot(tc[:,0]-sx,tc[:,1]+10.2)<8.8)
    tp=np.where((tp==0)&top&(tc[:,2]>-20),P['plate'],tp); tp=np.where(cap,P['cap'],tp)
    bpy.ops.wm.read_factory_settings(use_empty=True); scene=bpy.context.scene
    me=bpy.data.meshes.new('m'); me.from_pydata((V/1000).tolist(),[],F.tolist()); me.update(); ob=bpy.data.objects.new('m',me); scene.collection.objects.link(ob); bpy.context.view_layer.objects.active=ob; ob.select_set(True)
    for p in me.polygons: p.use_smooth=True
    me.uv_layers.new(name='uv'); rest=~(top|cap)
    bpy.ops.object.mode_set(mode='EDIT'); bpy.ops.mesh.select_all(action='DESELECT'); bpy.ops.object.mode_set(mode='OBJECT'); me.polygons.foreach_set('select',rest); bpy.ops.object.mode_set(mode='EDIT')
    # weld first so islands stay in one piece
    bpy.ops.mesh.select_mode(type='FACE'); bpy.ops.uv.smart_project(angle_limit=math.radians(62),island_margin=.004); bpy.ops.object.mode_set(mode='OBJECT')
    uv=np.empty(len(me.loops)*2,np.float32); me.uv_layers[0].data.foreach_get('uv',uv); uv=uv.reshape(-1,3,2).astype(float); X=V[F]
    uv[rest]=uv[rest]*np.array([500/TW,740/TH])+np.array([(PLATE+6)/TW,8/TH])
    uv[top]=np.stack([(X[top][:,:,0]*MM+PLATE/2)/TW,(X[top][:,:,1]*MM+PLATE/2)/TH],2)
    uv[cap]=np.stack([(PLATE+256+(X[cap][:,:,0]-sx)*14.5)/TW,(890+(X[cap][:,:,1]+10.2)*14.5)/TH],2)
    me.uv_layers[0].data.foreach_set('uv',uv.astype(np.float32).ravel())
    # soft contact shadows
    im=bpy.data.images.new('ao',TW,TH); mat=bpy.data.materials.new('m'); mat.use_nodes=True; nt=mat.node_tree; n=nt.nodes.new('ShaderNodeTexImage'); n.image=im; nt.nodes.active=n; me.materials.append(mat)
    scene.render.engine='CYCLES'; scene.cycles.device='CPU'; scene.cycles.samples=24; w=bpy.data.worlds.new('w'); scene.world=w; w.light_settings.distance=.012; scene.render.bake.margin=6; scene.render.threads_mode='FIXED'; scene.render.threads=6
    bpy.ops.object.bake(type='AO'); ao=np.empty(TW*TH*4,np.float32); im.pixels.foreach_get(ao); ao=ao.reshape(TH,TW,4)[:,:,0]
    # paint
    img=np.zeros((TH,TW,3)); img[:]=COL[0]; idx=np.zeros((TH,TW),int)
    pu=uv*np.array([TW,TH])
    for t in np.where(rest&(tp!=0))[0]:
        q=pu[t]; x0,y0=np.floor(q.min(0)-2).astype(int); x1,y1=np.ceil(q.max(0)+2).astype(int); idx[max(0,y0):y1,max(0,x0):x1]=tp[t]
    order=np.argsort(np.where(tp==1,0,1),kind='stable')
    for t in order:
        if not (top|cap)[t]: continue
        q=pu[t]; x0,y0=np.maximum(0,np.floor(q.min(0)-1)).astype(int); x1,y1=np.ceil(q.max(0)+1).astype(int); gx,gy=np.meshgrid(np.arange(x0,min(TW,x1+1))+.5,np.arange(y0,min(TH,y1+1))+.5); 
        e=lambda A,B:(B[0]-A[0])*(gy-A[1])-(B[1]-A[1])*(gx-A[0]); ar2=(q[1,0]-q[0,0])*(q[2,1]-q[0,1])-(q[1,1]-q[0,1])*(q[2,0]-q[0,0]); sg=1 if ar2>0 else -1; g=.8
        L_=lambda A,B:max(1e-6,math.hypot(B[0]-A[0],B[1]-A[1])); ins=(sg*e(q[0],q[1])>-g*L_(q[0],q[1]))&(sg*e(q[1],q[2])>-g*L_(q[1],q[2]))&(sg*e(q[2],q[0])>-g*L_(q[2],q[0])); sub=idx[y0:y0+ins.shape[0],x0:x0+ins.shape[1]]; sub[ins]=tp[t]
    for k_,c in COL.items(): img[idx==k_]=c
    gx,gy=np.meshgrid((np.arange(PLATE)+.5-PLATE/2)/MM,(np.arange(TH)+.5-PLATE/2)/MM); lab=np.zeros((TH,PLATE))
    for ch,cx,cy in LAB[s]: lab=np.maximum(lab,np.where(np.hypot(gx-cx,gy-cy)<5.2,smooth(glyph(ch,gx-cx,gy-cy),MM),0))
    pl=img[:,:PLATE]; pl[:]=pl*(1-lab[...,None])+np.array([.56,.56,.57])*lab[...,None]
    led=smooth(np.hypot(gx-(.55 if s=='L' else -.55),gy-16.35)-.75,MM)[...,None]; pl[:]=pl*(1-led)+np.array([.93,.95,.92])*led
    gx,gy=np.meshgrid(np.arange(PLATE,TW)+.5-(PLATE+256),np.arange(TH)+.5-890); r=np.hypot(gx,gy)/14.5; th=np.arctan2(gy,gx); m_=(idx[:,PLATE:]==P['cap']); br=.115+.085*np.abs(np.cos(th*2+.5))**3; img[:,PLATE:][m_]=np.where(r<6.1,br,.075)[m_][:,None]
    sh=np.clip(ao,0,1)**.8; sh=.22+.78*sh; sh[:,:PLATE][led[...,0]>.4]=1; img*=sh[...,None]; rg=np.random.default_rng(3); img*=1+(rg.random((TH,TW,1))-.5)*.05*(np.isin(idx,(0,1))[...,None])
    o=bpy.data.images.new('o',TW,TH); px=np.ones((TH,TW,4),np.float32); px[...,:3]=np.clip(img,0,1); o.pixels.foreach_set(px.ravel()); o.filepath_raw=os.path.join(OUT,f'controller_frame_{s.lower()}.png'); o.file_format='PNG'; o.save()
    # to the app's frame: x right, y up, z towards the player, then laid along the Quest controller's grip
    M=lambda p:np.stack([p[...,0],p[...,2],-p[...,1]],-1); A=M(V); An=M(N); q=Q3[hi]; pw=np.array([[-38,-9,-18,-21,1.],[-31,33,-34,26,1.6],[-78,88,-77,75,1.6],[0,0,-1,0,1.2]]); w_=pw[:,4]/pw[:,4].sum()     # (y,z) pairs: trigger, grip button, end of the handle, plate
    ca=(pw[:,:2]*w_[:,None]).sum(0); cb=(pw[:,2:4]*w_[:,None]).sum(0); H=((pw[:,:2]-ca)*w_[:,None]).T@(pw[:,2:4]-cb); ang=math.atan2(H[0,1]-H[1,0],H[0,0]+H[1,1]); R=np.array([[1,0,0],[0,math.cos(ang),-math.sin(ang)],[0,math.sin(ang),math.cos(ang)]])
    hx=lambda p:p[(p[:,1]<-30)&(p[:,2]>30)][:,0]; mid=lambda x:(x.min()+x.max())/2
    sh_=np.array([mid(hx(q))-mid(hx(A[np.unique(F[tp==0])])),*(cb-R[1:,1:]@ca)]); print(s,'turned %.1f deg, moved'%math.degrees(ang),sh_.round(1))
    A=(R@A.T).T+sh_; An=(R@An.T).T
    # corners with the same point, normal, picture position and part become one vertex
    vb=np.repeat(tb[:,None],3,1); dp=vb==12; yy=X[:,:,1]+3.2; vb=np.where(dp,np.where(yy<-6,1,np.where(yy>6,2,0)),vb)
    rows=np.concatenate([A[F].reshape(-1,3)/1000,An[F].reshape(-1,3),uv.reshape(-1,2)*[1,-1]+[0,1],vb.reshape(-1,1)],1); key=np.round(rows*[2e4]*1 if False else rows*np.array([2e4]*3+[60]*3+[6000]*2+[1])).astype(np.int64)
    _,fi,inv=np.unique(key,axis=0,return_index=True,return_inverse=True); inv=inv.ravel(); T=inv.reshape(-1,3); T=T[(T[:,0]!=T[:,1])&(T[:,1]!=T[:,2])&(T[:,0]!=T[:,2])]; vv=rows[fi].astype('<f4'); assert len(vv)<65536
    print(s,'vertices',len(vv),'triangles',len(T),'box',(vv[:,:3].min(0)*1000).round(1),(vv[:,:3].max(0)*1000).round(1)); blob+=struct.pack('<2I',len(vv),T.size)+vv.tobytes()+T.astype('<u2').tobytes()
    g=lambda x,y,z:(R@np.array([x,z,-y])+sh_)/1000; k_=1 if s=='L' else -1; piv.append([[0,0,0],g(0,0,0),g(0,0,0),g(0,0,0),g(sx,-10.2,-5),g(-.5*k_,9,-29.5),g(5*k_,-20,-31)])
blob+=np.array(piv,'<f4').tobytes(); open(os.path.join(OUT,'controllers_frame.bin'),'wb').write(blob); print('WROTE',len(blob))
