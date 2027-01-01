// The room: carries the messages between Valve's two programs (Steam's pages and SteamVR's dashboard, "systemui"),
// keeps the values they share, and receives the 3D scene that SteamVR's dashboard builds.
(()=>{
'use strict';
if(window.__noRoom) return;
const L=(...a)=>{const l=window.__log; if(l){l.push(a.map(x=>typeof x==='string'?x:JSON.stringify(x)).join(' ').slice(0,400)); if(l.length>4000) l.shift()}};
const b64=u=>{let s=''; for(let i=0;i<u.length;i+=8192) s+=String.fromCharCode.apply(null,u.subarray(i,i+8192)); return btoa(s)};
const socks=new Set(), waits=[], seen={};
const R=window.__room={ up:false, graphs:new Map(), socks, seen,
 open(s){ socks.add(s); for(const w of [...waits]) if(s.name===w.name||s.name.startsWith(w.name+'/')){waits.splice(waits.indexOf(w),1); w.say()} if(s.name.startsWith('vrgamepadui_messages')&&!R.up){R.up=true; setTimeout(()=>{window.__vrUp&&window.__vrUp(true)},0)} },
 close(s){socks.delete(s)},
 find(name){return [...socks].filter(s=>s.name===name||s.name.startsWith(name+'/'))},
 post(name,msg){const l=R.find(name), d=JSON.stringify(msg); for(const s of l) s.say(d); return l.length},
 send(to,msg,from){
  if(to==='web_server_mailbox'&&msg.type==='request_mailbox_registration_notification'){ const say=()=>from.say(JSON.stringify({type:'mailbox_registered',message_id:msg.message_id})); if(R.find(msg.mailbox_name).length||own[msg.mailbox_name]) say(); else {waits.push({name:msg.mailbox_name,say}); L('waits for mailbox',msg.mailbox_name)} return }
  if(to==='web_steam_mailbox'&&msg.type==='vrgamepadui_message'){ window.__vrIn?window.__vrIn(msg.header,msg.payload):early.push(msg); return }
  const o=own[to]; if(o){ const r=o(msg,from); if(r&&msg.returnAddress) R.reply(msg,r); return }
  if(!R.post(to,msg)&&!seen[to+msg.type]){seen[to+msg.type]=1; L('nobody at',to,msg)} },
 reply(msg,r){ const d=Object.assign({message_id:msg.message_id},r); for(const s of socks) if(s.name===msg.returnAddress) s.say(JSON.stringify(d)) },
 frameOf(key){ if(key==='system.systemui') return R.f; for(const f of document.querySelectorAll('iframe')) if(f.__key===key) return f; return null },
 fromSteam(h,p){ return R.post('vrgamepadui_messages',{type:'vrgamepadui_message',header:b64(h),payload:b64(p)})>0 },
 // brings a window to the front of the dashboard, opening the dashboard when needed
 openTab(key){ setTimeout(()=>R.post('vrwebui_dashboard',{type:'show_dashboard_requested',overlay_key:key}),60) },
 // Valve's own page to draw the play area
 setup(){ R.post('vrwebui_dashboardstore',{type:'guided_tour_room_setup'}) },
 kbSubs:new Set(), kbInfo:null, keyboard(i){R.kbInfo=i; for(const f of R.kbSubs) try{f(i)}catch(e){L('[keyboard]',String(e.stack))}},
 // ---- overlays: every surface that can be shown in the room. type 1 = has a place in the dashboard, 2 = thumbnail
 overlays:new Map(), subs:new Set(),
 overlay(key,o){ if(!o){ if(!R.overlays.delete(key)) return } else R.overlays.set(key,Object.assign({sOverlayKey:key,sOverlayName:key,eOverlayType:0,unFlags:0,unAssociatedAppID:0,unStandalonePanelSGID:0,bHasTexture:true},R.overlays.get(key),o)); R.tell() },
 tell(){ if(R.q) return; R.q=setTimeout(()=>{R.q=0; const l=[...R.overlays.values()].map(o=>({...o})); for(const f of R.subs) try{f(l)}catch(e){L('[overlays]',String(e.stack))}},0) },
};
const early=[]; const own={
 vrcompositor_systemlayer(m){ if(m.type==='update_scene_graph'){ R.graphs.set(m.owning_overlay_key,m.scene_graph); R.changed&&R.changed(m.owning_overlay_key); return } if(m.type==='relatch_dashboard'){R.relatch&&R.relatch(m.deadzone); return} const r=R.compositor&&R.compositor(m); if(!r&&!seen['c'+m.type]){seen['c'+m.type]=1; L('compositor?',m)} return r },
 vrcompositor_mailbox(m){ if(!seen['m'+m.type]){seen['m'+m.type]=1; L('compositor mailbox?',m)} }, ogs(){}, web_server_mailbox(){}, scene_graph(m){ if(R.scene) R.scene(m) },
 lasermouse(m){ if(!seen['l'+m.type]){seen['l'+m.type]=1; L('lasermouse?',m)} },
 input_server(m){ if(!seen['i'+m.type]){seen['i'+m.type]=1; L('input_server?',m)} },
};
for(const k of Object.keys(sessionStorage)) if(/StoreSessionStorage/.test(k)) sessionStorage.removeItem(k);
sessionStorage.setItem('startup-movie-played','true');   // Metulas has shown the start film already, full size; Steam would play it again in its window
const drain=setInterval(()=>{if(window.__vrIn){clearInterval(drain); for(const m of early) window.__vrIn(m.header,m.payload)}},50);
addEventListener('DOMContentLoaded',()=>R.start());
// SteamVR's dashboard runs in its own frame on this page
R.start=()=>{ if(R.f) return R.f; const f=R.f=document.createElement('iframe'); f.dataset.name='systemui'; f.__vr=true; f.__z=.6; f.style.cssText='position:fixed;left:0;top:1121px;width:1860px;height:2048px;border:0;z-index:5;background:transparent;transform-origin:0 0;transform:scale(.6)'; f.src='/vr/dashboard/systemui.html'; f.onload=()=>{try{R.touch(f.contentWindow,f.contentDocument)}catch(e){L('touch',String(e))}}; document.body.appendChild(f); return f };
})();
