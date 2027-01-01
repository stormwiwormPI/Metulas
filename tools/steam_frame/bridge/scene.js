// Does what the Frame's compositor does with the 3D scene of SteamVR's dashboard: works out where every panel is,
// how it is curved, sized, docked, dragged and faded, and hands Metulas a flat list to draw.
(()=>{
'use strict';
const R=window.__room; if(!R) return;
const L=(...a)=>{const l=window.__log; if(l) l.push(a.map(x=>typeof x==='string'?x:JSON.stringify(x)).join(' ').slice(0,300))};
// ---- 4x4 matrices, columns first
const I=()=>[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1];
const mul=(a,b)=>{const o=new Array(16); for(let c=0;c<4;c++) for(let r=0;r<4;r++) o[c*4+r]=a[r]*b[c*4]+a[4+r]*b[c*4+1]+a[8+r]*b[c*4+2]+a[12+r]*b[c*4+3]; return o};
const T=(x,y,z)=>[1,0,0,0,0,1,0,0,0,0,1,0,x,y,z,1], Sc=(x,y,z)=>[x,0,0,0,0,y,0,0,0,0,z,0,0,0,0,1];
const Q=([w,x,y,z])=>{const n=Math.hypot(w,x,y,z)||1; w/=n;x/=n;y/=n;z/=n; return [1-2*(y*y+z*z),2*(x*y+z*w),2*(x*z-y*w),0,2*(x*y-z*w),1-2*(x*x+z*z),2*(y*z+x*w),0,2*(x*z+y*w),2*(y*z-x*w),1-2*(x*x+y*y),0,0,0,0,1]};
const Ry=a=>{const c=Math.cos(a),s=Math.sin(a); return [c,0,-s,0,0,1,0,0,s,0,c,0,0,0,0,1]}, Rx=a=>{const c=Math.cos(a),s=Math.sin(a); return [1,0,0,0,0,c,s,0,0,-s,c,0,0,0,0,1]};
const pt=(m,x,y,z)=>[m[0]*x+m[4]*y+m[8]*z+m[12],m[1]*x+m[5]*y+m[9]*z+m[13],m[2]*x+m[6]*y+m[10]*z+m[14]];
const len=(m,c)=>Math.hypot(m[c*4],m[c*4+1],m[c*4+2]);
// rotation and place only
const rigid=m=>{const o=m.slice(); for(let c=0;c<3;c++){const l=len(m,c)||1; o[c*4]/=l;o[c*4+1]/=l;o[c*4+2]/=l} if(len(m,0)<1e-9){const i=I(); i[12]=m[12];i[13]=m[13];i[14]=m[14]; return i} return o};
const invR=m=>{const o=[m[0],m[4],m[8],0,m[1],m[5],m[9],0,m[2],m[6],m[10],0,0,0,0,1]; o[12]=-(o[0]*m[12]+o[4]*m[13]+o[8]*m[14]); o[13]=-(o[1]*m[12]+o[5]*m[13]+o[9]*m[14]); o[14]=-(o[2]*m[12]+o[6]*m[13]+o[10]*m[14]); return o};
const inv=m=>{const s=[len(m,0)||1,len(m,1)||1,len(m,2)||1]; return mul(Sc(1/s[0],1/s[1],1/s[2]),invR(rigid(m)))};
const quat=m=>{const r=rigid(m),t=r[0]+r[5]+r[10]; let w,x,y,z,s; if(t>0){s=Math.sqrt(t+1)*2;w=s/4;x=(r[6]-r[9])/s;y=(r[8]-r[2])/s;z=(r[1]-r[4])/s} else if(r[0]>r[5]&&r[0]>r[10]){s=Math.sqrt(1+r[0]-r[5]-r[10])*2;w=(r[6]-r[9])/s;x=s/4;y=(r[4]+r[1])/s;z=(r[8]+r[2])/s} else if(r[5]>r[10]){s=Math.sqrt(1+r[5]-r[0]-r[10])*2;w=(r[8]-r[2])/s;x=(r[4]+r[1])/s;y=s/4;z=(r[9]+r[6])/s} else {s=Math.sqrt(1+r[10]-r[0]-r[5])*2;w=(r[1]-r[4])/s;x=(r[8]+r[2])/s;y=(r[9]+r[6])/s;z=s/4} return [w,x,y,z]};
const xf=m=>{const q=quat(m); return {translation:{x:m[12],y:m[13],z:m[14]},rotation:{w:q[0],x:q[1],y:q[2],z:q[3]},scale:{x:len(m,0),y:len(m,1),z:len(m,2)}}};
const un=t=>{if(!t) return I(); const s=t.scale||{x:1,y:1,z:1},r=t.rotation||{w:1,x:0,y:0,z:0},p=t.translation||{x:0,y:0,z:0}; return mul(mul(T(p.x,p.y,p.z),Q([r.w,r.x,r.y,r.z])),Sc(s.x,s.y,s.z))};
R.math={mul,inv,xf,un,I};
// ---- the head and the hands. Metulas says where they are: 7 numbers each, x y z and the turn w x y z
const DEV={'/user/head':1,'/user/hand/left':2,'/user/hand/right':3};
const fake={h:[0,1.6,0,1,0,0,0],l:[-.25,1.2,-.35,1,0,0,0],r:[.25,1.2,-.35,1,0,0,0]};
// (one answer for a whole pass: a slow device needs longer than a frame, and a hand that moves meanwhile would shake what hangs on it)
let poseAt=0,poses=fake,frozen=false; const getPoses=()=>{ if(frozen) return poses; const t=performance.now(); if(t-poseAt<6) return poses; poseAt=t; try{const s=window.MetulasSteam&&MetulasSteam.call('pose','[]'); if(s){poses=JSON.parse(s); R.hand=poses.n}}catch{} return poses};
const dev=(i,ray)=>{const o=getPoses(),p=ray&&o[['','h','a','b'][i]]||o[['','h','l','r'][i]]; return p?mul(T(p[0],p[1],p[2]),Q([p[3],p[4],p[5],p[6]])):null};      // ray: the hand's pointer instead of the hand
R.pose=path=>{const i=DEV[path]||0,m=i?dev(i,i>1&&getPoses().t):null;      // t: a finger on a phone, which has no hand to hang things on
 return m?{xfDeviceToAbsoluteTracking:xf(m),vVelocity:{x:0,y:0,z:0},eTrackingResult:200,bPoseIsValid:true}:{xfDeviceToAbsoluteTracking:xf(I()),vVelocity:{x:0,y:0,z:0},eTrackingResult:1,bPoseIsValid:false}};
// the dashboard hangs where the head was when it was opened, level, turned the way the head looked
const level=m=>{const fx=-m[8],fz=-m[10]; let a=Math.atan2(-fx,-fz); if(Math.hypot(fx,fz)<.05) a=Math.atan2(m[4],m[6]); return mul(T(m[12],m[13],m[14]),Ry(a))};
R.dashOf=x=>xf(level(un(x)));
let dash=null; const latch=()=>{dash=level(dev(1)||I()); later()};
R.relatch=()=>{ for(const [k,g] of grabs) if(g.relatch){g.m=I()} latch() };
// ---- animated values: [channel, curve, from..., to...]. The channels follow theater mode.
const chan=[{v:0,to:0,s:.25},{v:0,to:0,s:1}]; const curve=(k,t)=>k===0?0:k===1?(t<.5?0:1):k===2?t:k===3?t*t*(3-2*t):t*t*t*(t*(t*6-15)+10);
const val=(a,n,d)=>{ if(!a||!a.length) return d; if(a.length===n) return a; if(a.length===1&&n===3) return [a[0],a[0],a[0]]; if(a.length===2+2*n){const c=chan[a[0]]||chan[0],t=curve(a[1],c.v); return a.slice(2,2+n).map((x,i)=>x+(a[2+n+i]-x)*t)} return a.slice(0,n) };
// ---- what the user moved: drag offsets and window sizes
const grabs=new Map(), sizes=new Map(); let stored={}; try{stored=JSON.parse(localStorage.getItem('metulas.scene')||'{}')}catch{} const keep=()=>localStorage.setItem('metulas.scene',JSON.stringify(stored));
// ---- the standalone windows: every plain surface gets a panel with named points on it
const surface=key=>{const o=R.overlays.get(key); if(o&&o.own) return {own:o.own,x:0,y:0,z:1,w:o.w||1600,h:o.h||900}; const f=R.frameOf(key); if(!f) return null; return {f,z:f.__z||1,w:parseFloat(f.style.width)||1,h:parseFloat(f.style.height)||1,x:parseFloat(f.style.left)||0,y:parseFloat(f.style.top)||0}};
const ANCH={TopCenter:[.5,0],CenterLeft:[0,.5],CenterRight:[1,.5],BottomCenter:[.5,1],BottomRight:[1,1]};
const alone=key=>{ const n='system.standalone::'+key, kb=/keyboard/.test(key); return {type:'mountable',properties:{id:n},children:[{type:'transform',properties:{id:n+'_Transform'},children:[{type:'panel',properties:{id:n+'_Panel',key,width:kb?1:2.667,'curvature-origin-id':n+'_CurvatureOrigin',origin:kb?[0,1]:[0,0],interactive:true,visibility:0,main:!kb,sgid:'s'+key},children:Object.entries(ANCH).map(([a,[u,v]])=>({type:'panel-anchor',properties:{id:n+'_'+a,'anchor-u':u,'anchor-v':v}}))}]}]} };
// ---- the whole scene, with every node knowing its parent
let byId,byKey,mounts,order,built=0,dirty=true; const link=(n,p,fr)=>{ n.p=p; n.w=undefined; n.fr=n.type==='frame-node'?n:fr; const q=n.properties||(n.properties={}); if(q.id) byId.set(q.id,n); if(n.type==='mountable') mounts.set(q.id,n); if(n.type==='panel'&&q.key&&q.key!=='system.systemui'){const l=byKey.get(q.key); l?l.push(n):byKey.set(q.key,[n])} for(const c of n.children||[]) link(c,n,n.fr) };
const build=()=>{ byId=new Map(); byKey=new Map(); mounts=new Map(); for(const key of R.overlays.keys()) if(!/\.(bar|barpopup|tooltip|frame\.menu|floatingfooter|volumelevel|mainmenu|notifications)(\.|$)/.test(key)&&(R.kbOpen||!/keyboard$/.test(key))) link(alone(key),null,null); for(const g of R.graphs.values()) link(g,null,null); if(nv.id) link(noteTree(),null,null); R.handles=[...byId.values()].filter(n=>n.type==='resize-handle'); built++ };
const panelOf=key=>{ for(const p of byKey.get(key)||[]) if(!p.dead) return p; return null };
// the panel a node is attached to (through anchors, too)
const host=n=>{ for(let k=n.p,i=0;k&&i<400;i++){ if(k.type==='panel') return k; if(k.type==='reparent-to-panel') return panelOf(k.properties['parent-overlay-key']); if(k.type==='mountable') k=k.at; else if(k.type==='transform'&&k.properties['parent-id']) k=byId.get(k.properties['parent-id']); else if(k.type==='transform'&&(k.properties['parent-path']||k.properties['parent-origin'])) return null; else k=k.p } return null };
const originOf=n=>{ for(let k=n,i=0;k&&i<20;k=host(k),i++){ const q=k.properties; if(q['curvature-origin-id']) return q['curvature-origin-id']; if(q.curvature!=='inherit-from-parent-panel') return null } return null };
const mounted=n=>{for(let q=n.p;q;q=q.p) if(q.type==='mountable') return q; return null};
const world=n=>{ if(!n) return I(); if(n.w!==undefined) return n.w; n.w=I(); n.c=false; const q=n.properties; let P;
 if(n.type==='mountable') P=n.at?world(n.at):I(); else P=world(n.p); { const u=n.type==='mountable'?n.at:n.p; n.c=!!(u&&u.c) }      // c: it hangs on the window that is being carried
 if(n.type==='transform'){ if(q['parent-id']){const t=byId.get(q['parent-id']); n.lost=!t; P=t?world(t):I(); n.c=!!(t&&t.c)} else if(q['parent-path']){const i=DEV[q['parent-path']]; const f=i>1&&getPoses().t&&held(n); P=(i&&dev(i,f))||I(); n.dev=f?i+4:i; n.c=false} else if(q['parent-origin']){P=I(); n.c=false}
  if(q['ignore-parent-scale']) P=rigid(P); if(q['invert-parent-panel-pitch']){const h=host(n), g=h&&geo(h); if(g&&g.pitch) P=mul(P,Rx(-g.pitch))} const t=val(q.translation,3,[0,0,0]),s=val(q.scale,3,[1,1,1]),r=val(q.rotation,4,[1,0,0,0]); return n.w=mul(P,mul(mul(T(t[0],t[1],t[2]),Q(r)),Sc(s[0],s[1],s[2]))) }
 if(n.type==='dashboardtransform') return n.w=dash||(dash=level(dev(1)||I()));
 if(n.type==='grab-transform'){ n.w=grab(n,P); if(drag&&drag.n===n) n.c=true; return n.w }
 if(n.type==='panel-anchor'){ const k=host(n); if(!k){n.lost=true; return n.w=P} const g=geo(k); n.c=!!(k.p&&k.p.c); if(!g) return n.w=P; let u=q['anchor-u']??.5,v=q['anchor-v']??.5; if(k.properties.key==='system.systemui'&&k.properties.uv_min){const a=k.properties.uv_min,b=k.properties.uv_max; u=(u-a[0])/(b[0]-a[0]); v=(v-a[1])/(b[1]-a[1])} return n.w=surf(g,g.x0+(g.x1-g.x0)*u,g.y1+(g.y0-g.y1)*v) }
 if(n.type==='head-facing-transform'){ const h=dev(1); if(h){const y=Math.atan2(h[12]-P[12],h[14]-P[14]),s=len(P,0); return n.w=mul(mul(T(P[12],P[13],P[14]),Ry(y)),Sc(s,s,s))} }
 if(n.type==='elasticheadtransform') return n.w=elastic(n,P);
 if(n.type==='grab-scale') return n.w=push(n,P);
 return n.w=P };
// a point on a curved (and maybe tilted) panel
const surf=(g,x,y)=>{ if(!g.R) return mul(mul(g.m,Rx(g.pitch)),T(x,y,0)); const a=x/g.R; return mul(mul(mul(mul(g.m,T(g.R*Math.sin(a),0,g.R*(1-Math.cos(a)))),Ry(-a)),Rx(g.pitch)),T(0,y,0)) };
const sizeOf=n=>{ const f=n.fr||(()=>{const m=mounted(n); return m&&m.at&&m.at.fr})(); return f?[f,sizes.get(f.properties['frame-id'])||1]:[null,1] };
// size and shape of a panel: its corners in its own metres, the radius of its curve and its tilt
const geo=n=>{ if(n.g!==undefined) return n.g; n.g=null; const q=n.properties, sf=surface(q.key); if(!sf) return null; let u0=0,v0=0,u1=1,v1=1; if(q.uv_min&&q.uv_max){[u0,v0]=q.uv_min; [u1,v1]=q.uv_max} const pw=sf.w*(u1-u0),ph=sf.h*(v1-v0); if(!(pw>0&&ph>0)) return null;
 let W=world(n.p), pitch=0, flat=false; for(let k=n.p;k&&k.type!=='panel';k=k.p) { const c=k.properties; if(c['curvature-pitch']) pitch+=c['curvature-pitch']*Math.PI/180; if(c['invert-parent-panel-pitch']||c['parent-id']||c['parent-path']){flat=true; break} } if(!flat){const h=host(n), g=h&&geo(h); if(g) pitch+=g.pitch}
 let w=q.width,h=q.height,org=q.origin||[0,0]; const [f,S]=sizeOf(n); let push=0;
 if(q.main&&f){ const o=f.properties['override-pre-resize-main-panel-height']; if(o){h=o; w=undefined} org=f.properties['main-panel-origin']||org }
 if(q['meters-per-pixel']) w=pw*q['meters-per-pixel']; if(q['target-dpi-panel-id']){const t=byId.get(q['target-dpi-panel-id']), tg=t&&geo(t); if(!tg) return null; const k=tg.mpp*(q['target-dpi-multiplier']??1)*tg.sc/(len(W,0)||1); w=pw*k; }
 if(q['subview-parent-panel-id']||q['subview-parent-panel-key']) return null; if(w==null&&h==null) w=1; if(w==null) w=h*pw/ph; if(h==null) h=w*ph/pw; if(q['min-width']&&w<q['min-width']){h*=q['min-width']/w; w=q['min-width']}
 const k=q.main?1:q['frame-resize-scale-factor']; if(k!=null&&f&&!f.properties['ignore-resize-amount']){const z=1+(S-1)*k; w*=z; h*=z}
 if(q['sort-depth-bias']) push=q['sort-depth-bias'];
 const sc=len(W,0); let rad=0; const oi=originOf(n), co=oi&&byId.get(oi); let M=mul(W,Rx(-pitch)); if(co&&sc>1e-6){const c=world(co), d=pt(inv(rigid(M)),c[12],c[13],c[14]); rad=Math.hypot(d[0],d[2])/(f&&f.properties['dock-location']===5?len(c,0)||sc:sc); if(rad>60||d[2]<=0) rad=0}
 return n.g={m:M,R:rad,pitch,x0:-(org[0]+1)/2*w,x1:(1-org[0])/2*w,y0:-(org[1]+1)/2*h,y1:(1-org[1])/2*h,w,h,mpp:w/pw,sc,src:[sf.x+sf.w*u0*sf.z,sf.y+sf.h*v0*sf.z,pw*sf.z,ph*sf.z],own:sf.own||0,push} };
// ---- dragging: while the bar is held the window follows the hand, facing the head
// The renderer does it, at the headset's own frame rate: the page tells it which surfaces belong to the window and how it may move
// ("grab"), and asks for the last place when the bar is let go. drag: the window that is carried now.
let drag=null,dragN=0; const seven=m=>{const q=quat(m); return [m[12],m[13],m[14],...q]};
const grab=(n,P)=>{ const q=n.properties,id=q['stored-transform']!=null?'t'+q['stored-transform']:'g'+q.sgid; let g=grabs.get(id); if(!g){g={m:stored[id]?stored[id].slice():I(),relatch:!!q['reset-on-dashboard-relatch']}; if(g.relatch) g.m=I(); grabs.set(id,g)}
 g.seen=built; g.n=n; const path=q['parent-path'], i=path?DEV[path]:0;
 if(i&&!g.on&&NAT()){ const at=mul(P,g.m); g.on=++dragN; g.sc=len(P,0)||1; drag=g; g.at=rigid(at);
   window.__native('grab',[g.on,i,...seven(g.at),q['min-distance']||0,q['max-distance']||0,q['should-head-align']?1:0,q['lerp-speed']??1,q['scroll-speed']||0]) }
 else if(!i&&g.on){ const p=grabEnd(g.on); if(p){ const W=mul(T(p[0],p[1],p[2]),Q([p[3],p[4],p[5],p[6]])); g.m=mul(inv(P),mul(W,Sc(g.sc,g.sc,g.sc))) } g.on=0; if(drag===g) drag=null; if(q['stored-transform']!=null&&!g.relatch){stored[id]=g.m; keep()} }
 return mul(P,g.m) };
const NAT=()=>!!window.MetulasSteam, grabEnd=k=>{ try{ return JSON.parse(MetulasSteam.call('grabEnd','['+k+']')||'null') }catch{return null} };
// a free window that is being carried hangs on the hand itself; the stick pushes it away or pulls it closer
const held=n=>(n.children||[]).some(c=>c.type==='grab-scale'&&c.properties['event-panel-sgid']);
const pushes=new Map(); const push=(n,P)=>{ const q=n.properties; let g=pushes.get(q.sgid); if(!g||g.gen!==q['reset-generation']) pushes.set(q.sgid,g={gen:q['reset-generation'],d:0,t:0});
 if(q['is-active']&&q['event-panel-sgid']){ const y=getPoses().y||0,t=performance.now(),dt=Math.min(.05,(t-(g.t||t))/1000),b=q['base-distance']||1; g.t=t; busy=true; if(Math.abs(y)>.15){ const D=(b+g.d)*(1+y*dt*(q['scroll-speed']||10)*.2); g.d=Math.max(q['min-distance']||.25,Math.min(q['max-distance']||5,D))-b } } else g.t=0;
 return g.d?mul(P,T(0,0,-g.d)):P };
const mix=(a,b,t)=>{ const qa=quat(a),qb=quat(b); let d=0; for(let i=0;i<4;i++) d+=qa[i]*qb[i]; const s=d<0?-1:1,q=qa.map((x,i)=>x+(qb[i]*s-x)*t); const l=(i)=>a[12+i]+(b[12+i]-a[12+i])*t; const sa=len(a,0),sb=len(b,0),k=sa+(sb-sa)*t; return mul(mul(T(l(0),l(1),l(2)),Q(q)),Sc(k,k,k)) };
// ---- things that follow the head lazily (messages, the lock screen, first start)
const els=new Map(); const elastic=(n,P)=>{ const q=n.properties,k=q.sgid; const h=dev(1)||I(); const want=q['lock-to-horizon']?level(P):rigid(P); let e=els.get(k); if(!e||q.enabled===false&&!e){e={m:want,go:false}; els.set(k,e)} if(q.enabled!==false){ const f=(m)=>[-m[8],-m[9],-m[10]],a=f(e.m),b=f(want),ang=Math.acos(Math.max(-1,Math.min(1,a[0]*b[0]+a[1]*b[1]+a[2]*b[2]))), ds=Math.hypot(e.m[12]-want[12],e.m[13]-want[13],e.m[14]-want[14]); const s1=q['rotation-start-angle-threshold']??.17,s2=q['rotation-stop-angle-threshold']??.05,d1=q['translation-start-distance-threshold']??.02,d2=q['translation-stop-distance-threshold']??.01; if(ang>s1||ds>d1) e.go=true; if(e.go){e.m=mix(e.m,want,.09); if(ang<s2&&ds<d2) e.go=false} busy=true } return e.m };
// ---- one pass over the scene
// ---- Steam's messages: a small window that comes along with the head, also while the dashboard is closed. (On a Frame the
// compositor places them, and its numbers are not in the pages: distance, height and size here are Metulas' own.)
const NK='valve.steam.gamepadui.notifications', nv={v:0,to:0,id:0}; let noteAt=null,noteN=0,noteT=0;
const noteTree=()=>noteAt={type:'transform',properties:{'parent-path':'/user/head'},children:[{type:'elasticheadtransform',properties:{sgid:'metulas.note','lock-to-horizon':true,'rotation-start-angle-threshold':.3,'rotation-stop-angle-threshold':.03,'translation-start-distance-threshold':.12},children:[{type:'transform',properties:{translation:[0,-.3,-1.05],rotation:[.9914,-.1305,0,0]},children:[{type:'panel',properties:{key:NK,sgid:'metulas.note.p',width:.46,interactive:true,'sort-order':50}}]}]}]};
R.note=(key,ms)=>{ if(nv.id) R.noteEnd(nv.id); nv.id=++noteN; nv.to=1; els.delete('metulas.note'); clearTimeout(noteT); const id=nv.id; noteT=setTimeout(()=>R.noteEnd(id),ms); R.changed(); window.__fire('VR.note',600,id); return id };
R.noteEnd=id=>{ if(id!==nv.id||!nv.to) return; clearTimeout(noteT); nv.to=0; later(); setTimeout(()=>window.__fire('VR.note',601,id),220) };
let busy=false,last='',shown=0; const vis={v:1,to:1};
const pass=()=>{ busy=false; if(dirty||!byId){build(); dirty=false} else { const z=n=>{n.w=undefined;n.g=undefined;n.lost=false;for(const c of n.children||[]) z(c)}; for(const m of mounts.values()) if(!m.p) z(m); for(const g of R.graphs.values()) z(g); if(noteAt) z(noteAt) }
 const out=[]; R.panels=out; const seen=new Set();
 // a mounted window belongs to the place that shows it
 const place=n=>{ if(n.type==='mountedscenegraph'){const m=mounts.get(n.properties.mountable_id); if(m) m.at=n} for(const c of n.children||[]) place(c)}; for(const m of mounts.values()) m.at=null; for(const g of R.graphs.values()) place(g); for(const m of [...mounts.values()]) if(!m.p) place(m);
 const walk=(n,a,tint,base)=>{ const q=n.properties; if(a<=.002) return; switch(n.type){
  case 'mountable': return;
  case 'mountedscenegraph': {const m=mounts.get(q.mountable_id); if(!m||seen.has(m)) return; seen.add(m); for(const c of m.children||[]) walk(c,a,tint,base); return}
  case 'panel-anchor': case 'reparent-to-panel': if(n.type==='panel-anchor'?(world(n),n.lost):!panelOf(q['parent-overlay-key'])) return; break;
  case 'transform': {const w=world(n); if(n.lost||len(w,0)<1e-6) return; if(n.dev) base=n.dev; else if(q['parent-id']||q['parent-origin']) base=0; break}
  case 'dashboardtransform': base=0; break;
  case 'opacity': if(q.opacity!=null) a*=Array.isArray(q.opacity)?val(q.opacity,1,[1])[0]:q.opacity; break;
  case 'tint': if(Array.isArray(q.color)) tint=tint.map((x,i)=>x*val(q.color,3,[1,1,1])[i]); break;
  case 'trackingstatevisibility': if(q['visible-6dof']===false) return; break;
  case 'elasticheadtransform': if(n===noteAt||n.p===noteAt) base=0; break;
  case 'constructglobals': R.globals=q; break; case 'tilefloor': R.floor=q; break;
  case 'panel': {const g=geo(n); if(g&&g.sc>1e-6&&q.visibility!==1&&q.visibility!==2) out.push({n,g,a:q.visibility===3?0:a,tint,q,base}); break}
 } for(const c of n.children||[]) walk(c,a,tint,base) };
 for(const g of R.graphs.values()) walk(g,1,[1,1,1],0); if(noteAt&&nv.id) walk(noteAt,1,[1,1,1],0);
 const e=dev(1)||I(), far=p=>{const c=surf(p.g,(p.g.x0+p.g.x1)/2,(p.g.y0+p.g.y1)/2); return Math.hypot(c[12]-e[12],c[13]-e[13],c[14]-e[14])+p.g.push*p.g.sc}; out.forEach(p=>p.d=far(p)); out.sort((x,y)=>(x.q['sort-order']||0)-(y.q['sort-order']||0)||y.d-x.d);
 heights(); return out };
// 29 numbers for each: id, flags (1 pointer, 2 only while pointed at, 4 bar to drag, 8 scrolls, 16.. what it hangs on, 64.. picture of a Metulas panel), opacity, colour 3,
// radius, tilt, left right bottom top, place on the page 4, the matrix 12, nearer or further when sorting. What hangs on the head or a hand is given relative to it.
const list=()=>{ getPoses(); frozen=true; try{return list0()} finally{frozen=false} };
// Some windows share one place on the page (the side menu of the home and the one of the running game). Only the one that is shown may lie on top there:
// a game that was quit leaves its menu behind, and that would catch every press meant for the other.
const front=out=>{ const best=new Map(); for(const p of out){ if(p.g.own||p.a<=.002) continue; const f=R.frameOf(p.q.key); if(!f||!f.__at) continue; const v=p.a+(p.q.interactive?1:0), b=best.get(f.__at); if(!b||v>=b.v) best.set(f.__at,{f,v}) }
 for(const f of document.querySelectorAll('iframe')){ const b=f.__at&&best.get(f.__at); if(!b) continue; const z=b.f===f?'11':'10', o=b.f===f?'':'0'; if(f.style.zIndex!==z) f.style.zIndex=z; if(f.style.opacity!==o) f.style.opacity=o } };
const list0=()=>{ const l=[], all=pass(); front(all); for(const p of all){ const g=p.g,see=p.q.key===NK?nv.v:vis.v; if(see<=0) continue; const ray=p.base>4,b0=ray?p.base-4:p.base,b=b0&&dev(b0,ray)?b0:0,m=b?mul(invR(rigid(dev(b,ray))),g.m):g.m,f=(p.q.interactive?1:0)|(p.q['only-visible-with-laser']?2:0)|(p.q['is-grab-handle']?4:0)|(p.q.scrollable?8:0)|b<<4|g.own<<6|(drag&&!b&&p.n.p&&p.n.p.c?1024:0)|(b&&ray?2048:0); const id=typeof p.q.sgid==='number'?p.q.sgid:/keyboard$/.test(p.q.key)?8999999:9000000+[...R.overlays.keys()].indexOf(p.q.key); l.push(id,f,r4(p.a*see),...p.tint.map(r4),r4(g.R),r4(g.pitch),r4(g.x0),r4(g.x1),r4(g.y0),r4(g.y1),...g.src.map(r2),r5(m[0]),r5(m[1]),r5(m[2]),r5(m[4]),r5(m[5]),r5(m[6]),r5(m[8]),r5(m[9]),r5(m[10]),r5(m[12]),r5(m[13]),r5(m[14]),r4(g.push)) } return l };
const r2=x=>Math.round(x*100)/100,r4=x=>Math.round(x*1e4)/1e4,r5=x=>Math.round(x*1e5)/1e5;
let q=false; const later=()=>{ if(!q){q=true; requestAnimationFrame(run)} };
const run=()=>{ q=false; const t=performance.now(),dt=Math.min(.05,(t-(run.t||t))/1000); run.t=t; let move=false; for(const c of chan){ if(c.v!==c.to){c.v=c.v<c.to?Math.min(c.to,c.v+dt/c.s):Math.max(c.to,c.v-dt/c.s); move=true} }
 if(vis.v!==vis.to){vis.v=vis.v<vis.to?Math.min(vis.to,vis.v+dt/.2):Math.max(vis.to,vis.v-dt/.16); move=true; if(vis.v===0&&!vis.to) R.post('vrwebui_dashboard',{type:'hide_dashboard_requested'})}
 if(nv.v!==nv.to){nv.v=nv.v<nv.to?Math.min(nv.to,nv.v+dt/.2):Math.max(nv.to,nv.v-dt/.2); move=true; if(nv.v===0&&!nv.to){nv.id=0; noteAt=null; dirty=true}}
 sizing(); const l=vis.v>0||nv.v>0?list():[], j=l.join(); if(R.ownShown&&vis.v>0){const o=R.panels.find(p=>p.g.own); R.ownShown(o?o.q.key:'')} if(j!==last){last=j; window.__native&&window.__native('scene',l); if(!shown&&(R.panels||[]).some(p=>/gamepadui\.main$/.test(p.q.key))&&R.panels.some(p=>/gamepadui\.bar$/.test(p.q.key))){shown=1; setTimeout(()=>window.__native&&window.__native('ready'),250)}} handles(); if(busy||move||resize) later(); else run.t=0 };
// the dashboard is opened and closed by the controller's button
R.dash=on=>{ if(on===!!vis.to) return; vis.to=on?1:0; if(on){latch(); R.post('vrwebui_dashboard',{type:'show_dashboard_requested'})} later() }; R.shown=()=>!!vis.to;
R.changed=()=>{dirty=true; later()}; R.later=later; R.list=list; const tell0=R.tell; R.tell=()=>{dirty=true; later(); tell0()};
R.theater=on=>{for(const c of chan) c.to=on?1:0; later()};
// ---- questions the dashboard asks the compositor
const subs=new Set(), told=new Map(); const heights=()=>{ const l=[]; for(const id of subs){const n=byId.get(id), g=n&&geo(n); if(!g||g.sc<1e-6) continue; const [f,S]=sizeOf(n), k=[r4(g.h),r4(g.sc)].join(); if(told.get(id)===k) continue; told.set(id,k); l.push({panel_id:id,panel_height:g.h,transform_scale_during_measure:g.sc})} if(l.length) R.post('sgqueryservice',{type:'panel_height_update',panels:l}) };
R.scene=m=>{ if(m.type==='update_panel_height_subscriptions'){ if(m.unsubscribe_all){subs.clear();told.clear()} for(const i of m.unsubscribe_panel_ids||[]){subs.delete(i);told.delete(i)} for(const i of m.subscribe_panel_ids||[]) subs.add(i); later(); return } };
R.compositor=m=>{ if(m.type==='transform_request'){ pass(); const t=byId.get(m.id); if(!t) return {type:'transform_response',id:m.id,from_id:m.from_id,error:'unknown'}; let w=world(t); if(m.from_id){const f=byId.get(m.from_id); if(!f) return {type:'transform_response',id:m.id,from_id:m.from_id,error:'unknown'}; w=mul(inv(world(f)),w)} return {type:'transform_response',id:m.id,from_id:m.from_id,transform:xf(w)} } };
// ---- making a window bigger or smaller by its corner: the corner follows the pointer
let resize=null; const sizing=()=>{ if(!resize) return; const p=getPoses(), a=p[p.n===2?'a':'b']; if(a){const m=Q([a[3],a[4],a[5],a[6]]); R.ray([a[0],a[1],a[2]],[-m[8],-m[9],-m[10]])} };
const handles=()=>{ let h=null; for(const n of R.handles||[]) if(n.properties['is-active']) h=n; if(h&&!resize){ const t=byId.get(h.properties['target-id']); if(t){const [f,S]=sizeOf(t); if(f) resize={t,f,S,id:f.properties['frame-id'],target:h.properties['target-id'],r0:null}} } else if(!h&&resize) resize=null };
// where the pointer's ray meets the plane of the window: Metulas gives start and direction in the room
R.ray=(o,d)=>{ if(!resize||!byId) return; const t=byId.get(resize.target), g=t&&geo(t); if(!g) return; const W=mul(g.m,Rx(g.pitch)), i=inv(W), a=pt(i,o[0],o[1],o[2]), b=pt(i,o[0]+d[0],o[1]+d[1],o[2]+d[2]), k=a[2]/(a[2]-b[2]); if(!(k>0)) return; const x=a[0]+(b[0]-a[0])*k,y=a[1]+(b[1]-a[1])*k, org=resize.f.properties['main-panel-origin']||[0,-1]; const wx=(1-org[0])/2, r=Math.max(.05,x/wx)/(g.w/ (sizes.get(resize.id)||1)); if(resize.r0===null) resize.r0=r/resize.S; const mn=resize.f.properties['frame-resize-scale-min']||.25,mx=resize.f.properties['frame-resize-scale-max']||2; sizes.set(resize.id,Math.max(mn,Math.min(mx,r/resize.r0))); later() };
// a finger that rests longer than half a second is no click for the browser, a pointer with its trigger held is: Metulas calls these when a press begins and when a long one ends
const under=(x,y)=>{ let w=window,e; for(;;){ e=w.document.elementFromPoint(x,y); if(!e||e.tagName!=='IFRAME'||!e.contentDocument) return {w,e,x,y}; const r=e.getBoundingClientRect(),k=r.width/e.offsetWidth||1; x=(x-r.left)/k; y=(y-r.top)/k; w=e.contentWindow } };
let pressed=null;
R.down=(x,y)=>{ const h=under(x,y); pressed={el:h.e,done:false}; if(h.w.__late) return; h.w.__late=1; for(const n of ['click','contextmenu']) h.w.addEventListener(n,e=>{ if(pressed&&(n==='click'||e.defaultPrevented)) pressed.done=true }) };
R.late=(x,y)=>setTimeout(()=>{ const p=pressed, h=under(x,y); pressed=null; if(!p||p.done||!h.e||R.f&&h.w===R.f.contentWindow||!(p.el&&(p.el===h.e||p.el.contains(h.e)||h.e.contains(p.el)))) return; h.e.dispatchEvent(new h.w.MouseEvent('click',{bubbles:true,cancelable:true,composed:true,view:h.w,clientX:h.x,clientY:h.y,detail:1})) },40);
R.touch=(w,d)=>{ let el=null; const p=t=>({bubbles:true,cancelable:true,composed:true,view:w,clientX:t.clientX,clientY:t.clientY,screenX:t.clientX,screenY:t.clientY,button:0}); const at=t=>d.elementFromPoint(t.clientX,t.clientY)||el||d.body;
 const say=(e,type,t,o)=>e.dispatchEvent(new (type.startsWith('p')?w.PointerEvent:w.MouseEvent)(type,Object.assign(p(t),o)));
 d.addEventListener('touchstart',e=>{const t=e.changedTouches[0]; e.preventDefault(); getPoses(); el=at(t); say(el,'mousemove',t,{buttons:0}); say(el,'pointerdown',t,{buttons:1}); say(el,'mousedown',t,{buttons:1,detail:1})},{passive:false,capture:true});
 d.addEventListener('touchmove',e=>{const t=e.changedTouches[0]; e.preventDefault(); say(at(t),'pointermove',t,{buttons:1}); say(at(t),'mousemove',t,{buttons:1})},{passive:false,capture:true});
 const end=(e,ok)=>{const t=e.changedTouches[0]; e.preventDefault(); const n=at(t); say(n,'pointerup',t,{buttons:0}); say(n,'mouseup',t,{buttons:0,detail:1}); if(ok&&el&&(n===el||el.contains(n)||n.contains(el))) say(n,'click',t,{detail:1}); el=null; later()}; d.addEventListener('touchend',e=>end(e,true),{passive:false,capture:true}); d.addEventListener('touchcancel',e=>end(e,false),{passive:false,capture:true});
 // which hand presses is told with two modifier keys
 const old=w.MouseEvent.prototype.getModifierState; w.MouseEvent.prototype.getModifierState=function(k){ const h=R.hand||3; return k==='CapsLock'?!!(h&1):k==='NumLock'?!!(h&2):old.call(this,k) } };
// ---- walking through the windows with the stick (StickNav on the Metulas side): the next button is searched by what you see, so by the angles
// at which the buttons of all windows stand around the head. The choice is only a point for the pointer; the page never notices the difference.
const NAV={el:null,d:null,x:0,y:0,t:0,css:null};
const propKey=new WeakMap(), props=e=>{ const d=e.ownerDocument; let k=propKey.get(d); if(!k||!(k in e)){ k=null; for(const n in e) if(n.startsWith('__reactProps$')){k=n; propKey.set(d,k); break} } return k?e[k]:null };
const PLAIN='button,a[href],input,textarea,select,[role=button],[role=tab],[role=switch],[role=checkbox],[role=menuitem],[role=option],[role=slider]', DO=['onClick','onMouseDown','onPointerDown','onMouseUp','onPointerUp','onTouchStart'];
const acts=e=>{ if(e.matches(PLAIN)) return !e.disabled; const p=props(e); return !!p&&DO.some(n=>typeof p[n]==='function') };
const onPage=(w,x,y)=>{ while(w!==window){ const f=w.frameElement, r=f.getBoundingClientRect(), k=r.width/f.offsetWidth||1; x=r.left+x*k; y=r.top+y*k; w=w.parent } return [x,y] };
const scroller=e=>{ for(let n=e.parentElement;n;n=n.parentElement){ const s=n.ownerDocument.defaultView.getComputedStyle(n); if(/auto|scroll/.test(s.overflowY)&&n.scrollHeight>n.clientHeight+4||/auto|scroll/.test(s.overflowX)&&n.scrollWidth>n.clientWidth+4) return n } return null };
// how a place on the page looks from the head: angle to the right and upwards, in thousandths
const angle=(p,x,y)=>{ const g=p.g,[sx,sy,sw,sh]=g.src, m=surf(g,g.x0+(x-sx)/sw*(g.x1-g.x0),g.y1-(y-sy)/sh*(g.y1-g.y0)), h=inv(dev(1)||I()), a=pt(h,m[12],m[13],m[14]); return [Math.atan2(a[0],-a[2])*1000,Math.atan2(a[1],Math.hypot(a[0],a[2]))*1000] };
const boxOf=(p,x0,y0,x1,y1)=>{ const a=angle(p,x0,(y0+y1)/2),b=angle(p,x1,(y0+y1)/2),c=angle(p,(x0+x1)/2,y0),d=angle(p,(x0+x1)/2,y1); return {l:a[0],r:b[0],t:-c[1],b:-d[1]} };
const POINTS=[[.5,.5],[.2,.5],[.8,.5],[.5,.2],[.5,.8],[.12,.15]];
// the buttons of one page: those that a press can reach, and those that wait below or above in a list
const buttons=d=>{ const w=d.defaultView, W=w.innerWidth, H=w.innerHeight, all=[]; for(const e of d.body.querySelectorAll('*')){ if(e.tagName==='IFRAME'||!acts(e)) continue; const r=e.getBoundingClientRect(); if(r.width<8||r.height<8||r.width*r.height>W*H*.55) continue; all.push({e,r}) }
 const set=new Set(all.map(o=>o.e)), top=e=>{ for(;e;e=e.parentElement) if(set.has(e)) return e; return null }, out=[];
 for(const o of all){ const r=o.r; let at=null; for(const [a,b] of POINTS){ const x=r.left+r.width*a,y=r.top+r.height*b; if(x<0||y<0||x>=W||y>=H) continue; const h=d.elementFromPoint(x,y); if(h&&top(h)===o.e){at=[x,y]; break} }
  if(at){ out.push({e:o.e,r,at,w}); continue }
  const s=scroller(o.e); if(!s) continue; const q=s.getBoundingClientRect(); if(q.width<20||q.height<20) continue; const cx=r.left+r.width/2, cy=r.top+r.height/2; if(cx>=q.left&&cx<=q.right&&cy>=q.top&&cy<=q.bottom||Math.abs(cy-(q.top+q.bottom)/2)>q.height*1.6||Math.abs(cx-(q.left+q.right)/2)>q.width*1.6) continue;
  if(set.has(o.e.parentElement)&&o.e.parentElement.getBoundingClientRect().width<=r.width*1.05) continue; out.push({e:o.e,r,at:[cx,cy],w,far:true}) }
 return out };
const ring=e=>{ if(NAV.old&&NAV.old!==e){ NAV.old.removeAttribute('data-mt-nav'); NAV.old=null } if(e){ const d=e.ownerDocument; if(!d.getElementById('mt-nav')){ const s=d.createElement('style'); s.id='mt-nav'; s.textContent='[data-mt-nav]{outline:2px solid #fff!important;outline-offset:2px!important}'; (d.head||d.documentElement).append(s) } e.setAttribute('data-mt-nav',''); NAV.old=e } };
const spot=()=>{ const e=NAV.el; if(!e||!e.isConnected) return null; const r=e.getBoundingClientRect(), w=e.ownerDocument.defaultView; if(!r.width) return null; for(const [a,b] of POINTS){ const x=r.left+r.width*a,y=r.top+r.height*b,h=e.ownerDocument.elementFromPoint(x,y); if(h&&(h===e||e.contains(h))) return onPage(w,x,y) } const x=r.left+r.width/2,y=r.top+r.height/2; return x<0||y<0||x>w.innerWidth||y>w.innerHeight?null:onPage(w,x,y) };
const watch=()=>{ clearInterval(NAV.t); let lost=0; NAV.t=setInterval(()=>{ const p=spot(); if(p){ lost=0; if(Math.hypot(p[0]-NAV.x,p[1]-NAV.y)>1){ [NAV.x,NAV.y]=p; window.__native&&window.__native('navAt',p[0],p[1]) } return } if(++lost<4) return; lost=0; const n=nearest(); if(n) take(n,true); else { R.navEnd(); window.__native&&window.__native('navAt',-1,-1) } },90) };
const take=(c,say)=>{ NAV.el=c.e; NAV.key=c.p.q.key; NAV.box=c.box; ring(c.e); const s=c.far||scroller(c.e); if(s) c.e.scrollIntoView({block:'nearest',inline:'nearest',behavior:'smooth'}); const p=spot()||onPage(c.w,c.at[0],c.at[1]); [NAV.x,NAV.y]=p; watch(); if(say&&window.__native) window.__native('navAt',p[0],p[1]); return {x:p[0],y:p[1]} };
const gather=()=>{ const l=[], done=new Map(); R.list(); for(const p of R.panels||[]){ const g=p.g; if(p.a<.3||!p.q.interactive||g.own||p.q.key===NK||p.q['is-grab-handle']||p.base) continue; const f=R.frameOf(p.q.key); let d; try{d=f&&f.contentDocument}catch{} if(!d||!d.body) continue; let b=done.get(d); if(!b) done.set(d,b=buttons(d).map(c=>{ const a=onPage(c.w,c.r.left,c.r.top), z=onPage(c.w,c.r.right,c.r.bottom); return Object.assign(c,{px:[a[0],a[1],z[0],z[1]]}) }));
  const [sx,sy,sw,sh]=g.src; for(const c of b){ const [x0,y0,x1,y1]=c.px, mx=(x0+x1)/2, my=(y0+y1)/2; if(c.p||!c.far&&(mx<sx||mx>sx+sw||my<sy||my>sy+sh)||c.far&&(sw<600||mx<sx-sw||mx>sx+2*sw)) continue; c.p=p; c.box=boxOf(p,x0,y0,x1,y1); l.push(c) } } return l };
const nearest=()=>near2(gather()), near2=l=>{ const o=NAV.box; if(!o) return null; let b=null,s=1e9; for(const c of l){ if(c.far||c.own!=null) continue; const v=Math.hypot(c.box.l+c.box.r-o.l-o.r,(c.box.t+c.box.b-o.t-o.b)*2)/2+(c.p.q.key===NAV.key?0:2000); if(v<s){s=v; b=c} } return b };       // its window may have drawn itself anew: the same place in it
// dir 1 up 2 down 3 left 4 right; me: the chosen button of the Metulas window, -1 the page's own choice, -2 none yet (x and y: where the laser stands)
R.nav=(dir,me,x,y,own)=>{ const l=gather(), op=(R.panels||[]).find(p=>p.g.own&&p.a>.3);
 if(op&&own.length){ const [sx,sy,sw,sh]=op.g.src; own.forEach((o,i)=>l.push({own:i,p:op,box:boxOf(op,sx+o[0]*sw,sy+o[1]*sh,sx+o[2]*sw,sy+o[3]*sh)})) } if(!l.length) return null;
 const give=c=>{ if(!c) return null; if(c.own!=null){ R.navEnd(); return {own:c.own} } return take(c) };
 if(me===-2||me===-1&&!NAV.box){ if(x!=null&&me===-2){ const h=under(x,y); for(let e=h.e;e;e=e.parentElement){ const c=l.find(c=>c.e===e); if(c) return give(c) } }
  const big=l.filter(c=>c.own!=null||/main$|appoverlay|settings$/.test(c.p.q.key)), m=big.length?big:l; let b=null,s=1e9; for(const c of m){ if(c.far) continue; const v=Math.hypot((c.box.l+c.box.r)/4,(c.box.t+c.box.b)/2-60)+(/^(INPUT|TEXTAREA)$/.test(c.e&&c.e.tagName)?400:0); if(v<s){s=v; b=c} } return give(b) }
 const from=me>=0?l.find(c=>c.own===me):l.find(c=>c.e===NAV.el)||near2(l); if(!from) return null; const F=from.box; let b=null,s=1e9;
 for(const c of l){ if(c===from) continue; const B=c.box, same=c.p===from.p; let side,gap,off,go; if(dir>2){ side=dir===4?B.l-F.r:F.l-B.r; go=(B.l+B.r-F.l-F.r)*(dir===4?1:-1); gap=Math.max(0,B.t-F.b,F.t-B.b); off=Math.abs(B.t+B.b-F.t-F.b)/2; if(go<4||side<-.5*Math.min(B.r-B.l,F.r-F.l)) continue } else { side=dir===2?B.t-F.b:F.t-B.b; go=(B.t+B.b-F.t-F.b)*(dir===2?1:-1); gap=Math.max(0,B.l-F.r,F.l-B.r); off=Math.abs(B.l+B.r-F.l-F.r)/2; if(go<4||side<-.5*Math.min(B.b-B.t,F.b-F.t)) continue }
  const v=Math.max(0,side)+gap*(dir>2&&same?7:2.5)+off*.25+(same?0:150); if(v<s){s=v; b=c} }
 return give(b)||(from.own!=null?{own:from.own}:{x:NAV.x,y:NAV.y}) };
R.navEnd=()=>{ clearInterval(NAV.t); ring(null); NAV.el=null };
R.sizes=sizes; R.isBusy=()=>busy||!!resize; R.latch=latch;
})();
