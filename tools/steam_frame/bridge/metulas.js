// Brings what Metulas knows (apps, friends, battery, settings...) into Valve's pages. Metulas calls __mx(key, value) when something changes.
(()=>{
'use strict';
const NX=window.MetulasSteam, M=window.__M, V=window.__vrs; const fire=window.__fire;
let publish=false; const pub=()=>{if(!publish){publish=true; setTimeout(()=>{publish=false; window.__vrPublish()},30)}};
// the 24-hour clock and Do Not Disturb live in Steam's chat settings; what the user changes there goes back to Metulas
const FS={want:{},busy:false}, chat=()=>window.g_FriendsUIApp&&(g_FriendsUIApp.SettingsStore||g_FriendsUIApp.m_SettingsStore);
const friendSet=(k,v)=>{FS.want[k]=!!v; const S=chat(), f=S&&S.FriendsSettings; if(!f){setTimeout(()=>k in FS.want&&friendSet(k,FS.want[k]),500); return}
 if(!FS.hook){FS.hook=1; const up=S.BUpdateFriendsSettings; S.BUpdateFriendsSettings=function(n){const o=this.FriendsSettings,was={c:o.b24HourClock,d:o.bDoNotDisturbMode},r=up.apply(this,arguments); if(!FS.busy&&NX){ if(n.b24HourClock!==was.c) NX.call('pref',JSON.stringify(['clock24',!!n.b24HourClock])); if(n.bDoNotDisturbMode!==was.d) NX.call('pref',JSON.stringify(['dnd',!!n.bDoNotDisturbMode])) } return r}}
 delete FS.want[k]; if(f[k]!==!!v){FS.busy=true; try{ const n={...f,[k]:!!v}; if(!S.BUpdateFriendsSettings(n)) S.OnFriendSettingsChanged(n) }finally{FS.busy=false}} };
const H={
 me(v){M.name=v.name||'You'; M.av=v.av; if(window.__ready){window.__personas()}},
 media(v){window.__media.set(v)}, dl(v){window.__dl.set(v)},
 apps(v){M.vrapps=v; window.__setApps(v)},
 running(v){const was=M.running; M.running=v||0; if(!M.running){window.__exitGone(); if(was) setTimeout(window.__exitGone,400)} for(const a of M.apps) a.running=a.id===v; window.__fire('Apps.over',window.__appChange(M.apps,true)); fire('VR.scene',v||0); fire('Overlay.info'); try{const w=RM.f.contentWindow; w.__vrapps(); w.__vrfire('scene')}catch{} fire('Apps.running',{unAppID:v||0,bRunning:!!v})},
 friends(v){window.__friends(v)},
 power(v){const b=M.batt={'/user/head':v.head/100}; if(v.left>=0) b['/user/hand/left']=v.left/100; if(v.right>=0) b['/user/hand/right']=v.right/100; M.charging={'/user/head':v.charging};
  fire('Batt',{bHasBattery:true,eACState:v.charging?2:1,eBatteryState:v.charging?3:1,flLevel:v.head/100,nSecondsRemaining:0}); for(const k in b) fire('dev '+k,b[k]); fire('VR.dev',Object.keys(b))},
 hmd(v){const h=V.hmd; h.display_brightness_user_value=Math.round(v.brightness*100); fire('Disp.br',{flBrightness:v.brightness}); h.display_refresh_rate_value=v.rate; h.display_refresh_rates_available=v.rates; h.supersample_manual_override=v.manual; h.supersample_scale_value=v.scale; h.supersample_effective_resolution=[Math.round(v.w*Math.sqrt(v.scale)),Math.round(v.h*Math.sqrt(v.scale))]; h.perf_graph_in_hmd_value=v.perf; h.motion_smoothing_value=v.smooth; pub()},
 sound(v){M.volume=v.volume; M.mic=v.mic; fire('System.Audio.RegisterForServiceConnectionStateChanges',true); fire('System.Audio.RegisterForDeviceVolumeChanged',1,1,v.volume)},
 room(v){V.room=v; pub(); const S=RM.rv=RM.rv||{on:false,subs:new Set()}; S.on=!!v; for(const f of S.subs) try{f(S.on,S.on)}catch{} },
 clock24(v){friendSet('b24HourClock',v)}, dnd(v){friendSet('bDoNotDisturbMode',v)}, sleep(v){window.__setting(24003,'v',v); window.__setting(24004,'v',v)},
 // Metulas' own places are windows of the dashboard like all others; their picture comes from Metulas' panel 2
 tabs(v){ V.own=v; for(const t of v) RM.overlay(keyOf(t),{sOverlayName:t.display_name,eOverlayType:1,unFlags:32768|(t.visible_in_dashboard_bar?0:8),own:3,w:V.pw||1536,h:V.ph||960}) },
 panel(v){ V.pw=v.w; V.ph=v.h; for(const o of RM.overlays.values()) if(o.own){o.w=v.w; o.h=v.h} RM.later() },
 extra(v){V.extra=v; pub()},
 net(v){M.net=v; M.online=v.wifi; window.__netChanged&&window.__netChanged()},
 chap(v){ const S=RM.chap=RM.chap||{v:0,subs:new Set()}; S.v=v; for(const f of S.subs) try{f(v)}catch{} },
 dash(v){window.__room&&window.__room.dash&&window.__room.dash(v)}, latch(){window.__room.latch()},
 disk(v){M.disk=v}, sys(v){M.sysinfo=v}
};
// a message of Metulas goes the way of Steam's own ones: its design, sound, list and "do not disturb"
let noteId=77000; window.__mtNote=(title,body,image,open)=>{ const N=window.NotificationStore; if(!N) return false; const all=N.GetNotificationTargets(); if(!all[77001]){ const like=Object.values(all).find(x=>x.showToast===true&&x.sound&&x.eFeature!=null); all[77001]={showToast:true,bEnableInReducedUI:true,sound:like.sound,eFeature:like.eFeature,fnTray:(n,tray)=>{tray.unshift({eType:n.eType,notifications:[n]}); if(tray.length>40) tray.length=40}} }
 N.ProcessNotification(all[77001],{notificationID:++noteId,rtCreated:Math.floor(Date.now()/1000),eType:77001,nToastDurationMS:0,eSource:1,data:{title,body,image,open},bNewIndicator:true},0); return true };
window.__mtNoteOpen=d=>{ d.open&&window.__mtOpen&&window.__mtOpen(d.open) };
window.__mx=(k,v)=>{try{H[k]&&H[k](v)}catch(e){console.error('mx '+k,e)}};
// Valve's question 'Exit game?' locks everything else as long as it is there: without a game it has nothing to ask
window.__exitGone=()=>{ let n=0; for(const f of document.querySelectorAll('iframe')){ let d; try{d=f.contentDocument}catch(e){} if(!d) continue; for(const e of d.querySelectorAll('.GenericConfirmDialog')){ const k=Object.keys(e).find(k=>k.startsWith('__reactFiber$')); for(let q=k&&e[k],i=0;q&&i<40;q=q.return,i++){ const p=q.memoizedProps; if(p&&p.gameid&&'fnAccepted' in p&&p.closeModal){ n++; try{p.closeModal()}catch(x){console.error('exit dialog',x)} break } } } } if(n) console.warn('metulas: '+n+' exit dialog(s) closed'); return n };
const RM=window.__room, keyOf=t=>'metulas.'+t.display_name.toLowerCase();
window.__selectTab=id=>{ if(id===120) return window.__sheet.show(); const t=(V.own||[]).find(t=>t.tab_id===id); RM.openTab(t?keyOf(t):'valve.steam.gamepadui.main') };
// the game's own page in the dashboard: resume, notes, details, exit
window.__gameTab=()=>{ let n=0; const go=()=>{ const k='valve.steam.gamepadui.appoverlay.'+M.running+'.'+M.running; if(M.running&&RM.overlays.has(k)) RM.openTab('system.dashboard.nowplaying'); else if(++n<60) setTimeout(go,100) }; go() };
window.__closeTab=id=>{ if(V.tab===id) RM.openTab('valve.steam.gamepadui.main') };
// tells Metulas which of its places the dashboard shows now
RM.ownShown=key=>{ RM.ownKey=key; const t=(V.own||[]).find(t=>keyOf(t)===key), id=t?t.tab_id:1; if(id!==V.tab){V.tab=id; NX&&NX.call('tab',JSON.stringify([id]))} };
if(NX){ let s={}; try{s=JSON.parse(NX.call('state','[]')||'{}')}catch(e){console.error('state',e)} for(const k in s) window.__mx(k,s[k]); try{const d=JSON.parse(localStorage.getItem('sysset')); if(d) NX.call('dim',JSON.stringify([d[1]]))}catch(e){} }
})();
