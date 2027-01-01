// The SteamVR side of Valve's own SteamVR settings page: keeps its values and hands every change to Metulas.
(()=>{
'use strict';
const ROOM=(()=>{try{return parent!==window&&parent.__room||null}catch{return null}})(), SYS=/systemui/.test(location.pathname);
const D=window.__vrd, NX=window.MetulasSteam||(()=>{try{return parent!==window&&parent.MetulasSteam}catch{return null}})();
const log=window.__log=window.__log||[]; const L=(...a)=>{log.push(a.map(x=>typeof x==='string'?x:(()=>{try{return JSON.stringify(x)}catch{return String(x)}})()).join(' ').slice(0,400)); if(log.length>3000) log.shift()};
addEventListener('error',e=>L('[uncaught]',e.message,e.filename+':'+e.lineno+':'+e.colno)); addEventListener('unhandledrejection',e=>L('[rejected]',String(e.reason&&e.reason.stack||e.reason)));
const native=(f,...a)=>{L('metulas',f,a); try{return NX?NX.call(f,JSON.stringify(a)):undefined}catch(e){L('metulas!',String(e))}};
window.__native=window.__native||native;
const ask=(f,d,...a)=>{const r=native(f,...a); if(r===undefined||r===null||r==='') return d; try{return JSON.parse(r)}catch{return d}};
const KEY='metulas.vrsettings'; let saved={}; try{saved=JSON.parse(localStorage.getItem(KEY)||'{}')}catch{}
// Some of Valve's sliders hand over their number as text. SteamVR stores a setting as what it is, and the pages stop with an error on anything else.
const like=(k,v)=>{ const d=D.def[k]; if(typeof d==='number'&&typeof v!=='number'){ const n=v===''||v===null||typeof v==='object'?NaN:Number(v); return Number.isFinite(n)?n:d } if(typeof d==='boolean'&&typeof v!=='boolean') return v==='true'||v===1; return v };
const clean=o=>{for(const k in o) o[k]=like(k,o[k]); return o};
// what Metulas itself holds (brightness, refresh rate, room...) wins over what the page remembered
const V=Object.assign({},D.def,{'/settings/LastKnown/HMDManufacturer':'Valve','/settings/LastKnown/HMDModel':'Steam Frame','/settings/steamvr/showAdvancedSettings':false},clean(saved),clean(ask('vrValues',{})));
const socks=new Set();
const tell=(o)=>{const d=JSON.stringify(o); for(const s of socks) if(s.kind==='settings') s.say(d)};
const setValue=window.__vrset=(k,v,quiet)=>{ v=v===null||v===undefined?D.def[k]:like(k,v); if(V[k]===v) return; if(v===undefined) delete V[k]; else V[k]=v; saved[k]=v; if(v===D.def[k]) delete saved[k]; localStorage.setItem(KEY,JSON.stringify(saved)); if(!quiet) native('vrset',k,v??null); tell({jsonid:'vr_settings',values:{[k]:v}}); if(k==='/settings/steamvr/environmentMode'||/background/i.test(k)) fire('env') };
// the settings window and the page in Steam's own window are two documents: what one changes, the other shows
addEventListener('storage',e=>{ if(e.key!==KEY) return; let n={}; try{n=clean(JSON.parse(e.newValue||'{}'))}catch{return} const o={}; for(const k of new Set([...Object.keys(n),...Object.keys(saved)])){ const v=k in n?n[k]:D.def[k]; if(V[k]!==v){ if(v===undefined) delete V[k]; else V[k]=v; o[k]=v??null } } saved=n; if(Object.keys(o).length) tell({jsonid:'vr_settings',values:o}) });
const cbs={}; const fire=(n,...a)=>{for(const f of cbs[n]||[]) try{f(...a)}catch(e){L('[cb]',n,String(e))}};
window.__vrfire=fire;
const reg=(n,first)=>f=>{ if(typeof f!=='function') return {unregister(){}}; (cbs[n]=cbs[n]||new Set()).add(f); if(first!==undefined) setTimeout(()=>f(first),0); return {unregister(){cbs[n].delete(f)}}};
const PP={}; const pp=(def)=>k=>{if(ROOM){const v=parent.__vrp.get(k); return v===undefined?def:v} return k in PP?PP[k]:def}; const ppSet=(k,v)=>{if(ROOM) parent.__vrp.set(k,v); else PP[k]=v}, ppReg=(k,f)=>{ if(!ROOM) return reg('pp'+k)(f); const s=parent.__vrp.on(k,(p,v)=>f(v)); return {unregister(){}} };
// ---- device facts by OpenVR property number, only the ones the pages look at
const floatProps={2098:.05,2087:1,2091:1/*dashboard scale*/,2003:.063,2002:90,2001:.011};
const boolProps={1026:true,1030:true/*camera*/,2085:true/*brightness*/,2037:true/*night mode*/,1060:false/*eye tracking*/,6005:true,11003:true/*its own room setup*/,11004:true}, strProps={}; const info=ask('vrInfo',{});
// the game Metulas came from, for the dashboard: SteamVR's 'scene application' (3 = running)
const game=()=>{const m=(ROOM?parent:window).__M; return m&&m.running&&(m.apps||[]).find(a=>a.id===m.running)||null};
const api={
 VROverlay:{ThisOverlayHandle:()=>SYS?'41':'42',ThisOverlayKey:()=>SYS?'system.systemui':'valve.steam.gamepadui.vrsettings',GetOverlayMouseScale:()=>({x:1,y:1}),BAllowAurora:()=>true,GetAuroraPalettes:()=>D.pal,ParseAuroraUserColor:s=>{try{const h=String(s).replace(/[^0-9a-f]/gi,''); const c=[]; for(let i=0;i+6<=h.length&&c.length<12;i+=6) for(let j=0;j<6;j+=2) c.push(parseInt(h.substr(i+j,2),16)/255); while(c.length&&c.length<12) c.push(...c.slice(0,3)); return c.length?[...c.slice(0,12),0]:null}catch{return null}},SetFlag(){},SetInputMethod(){},GetPrimaryDashboardDevice:()=>0,TriggerOverlayHapticEffect(){native('haptic')},HideKeyboard(){ROOM?parent.__keyboard.Hide():native('keyboard',false)},SetKeyboardPositionForOverlay(){},SetKeyboardForwarding(){},ShowKeyboardForOverlay(k){ROOM?parent.__kbFor(SYS?k:'system.settings'):native('keyboard',true); return 0},GetVisibleTimeInSeconds:()=>1},
 // the camera test shows the room for as long as it runs
 VRTrackedCameraInternal:(()=>{ let was=true; const room=()=>!!((ROOM?parent:window).__room||{}).rv?.on; return {StartCameraTest(){ was=room(); if(!was) native('action',4,true) },StopCameraTest(){ if(!was) native('action',4,false); was=true },GetCameraTestFrame(){ if(!room()) throw new Error('no picture'); return 'data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7' },SetCameraCompatibilityMode:()=>false} })(),
 VROverlayInternal:{HasCameraRoomViewCapability:()=>true,SetCameraRoomViewEnabled:on=>{native('action',4,!!on)}},
 VRSettings:{Get:(s,k)=>V['/settings/'+s+'/'+k],Set:(s,k,v)=>setValue('/settings/'+s+'/'+k,v)},
 VRProperties:{GetBoolProperty:(d,p)=>{const v=boolProps[p]; if(v===undefined&&!cbs['p'+p]){cbs['p'+p]=new Set(); L('bool?',d,p)} return v??false},GetStringProperty:(d,p)=>{if(!cbs['s'+p]){cbs['s'+p]=new Set(); L('str?',d,p)} return strProps[p]??''},GetFloatProperty:(d,p)=>{ if(p in floatProps) return floatProps[p]; if(!cbs['f'+p]){cbs['f'+p]=new Set(); L('float?',d,p)} return 0},GetInt:()=>0,GetInt32Property:()=>0},
 VRPathProperties:{GetStringPathProperty:pp(''),GetBoolPathProperty:pp(false),GetFloatPathProperty:pp(0),GetDoublePathProperty:pp(0),GetInt32PathProperty:pp(0),SetInt32PathProperty(k,v){ppSet(k,v)},SetStringPathProperty(k,v){ppSet(k,v)},SetBoolPathProperty(k,v){ppSet(k,v)},RegisterForStringPathPropertyChangedEvents:(k,f)=>ppReg(k,f),RegisterForBoolPathPropertyChangedEvents:(k,f)=>ppReg(k,f),RegisterForFloatPathPropertyChangedEvents:(k,f)=>ppReg(k,f),RegisterForDoublePathPropertyChangedEvents:(k,f)=>ppReg(k,f),RegisterForInt32PathPropertyChangedEvents:(k,f)=>ppReg(k,f)},
 VRApplications:{GetSceneApplicationKey:()=>game()?'steam.app.'+game().id:'',GetSceneApplicationState:()=>game()?3:0,GetCurrentSceneProcessId:()=>0,GetStartingApplicationKey:()=>'',LaunchApplication:k=>native('launch',k)},
 VRSystem:{IsDevicePathValid:()=>true,GetTrackedDeviceClasses:()=>[1,2,2],GetTrackedDeviceIndexForControllerRole:r=>r},
 VRAudioDevices:{SetMasterSoundVolume:v=>native('volume',v),GetMasterSoundVolume:()=>ask('getVolume',.7),IsMasterSoundVolumeMute:()=>false,SetMasterSoundVolumeMute:b=>native('mute',b),GetMirrorSoundVolume:()=>0,IsMirrorSoundVolumeMute:()=>true,GetMasterMicrophoneVolume:()=>1,IsMasterMicrophoneMute:()=>ask('micMuted',false),SetMasterMicrophoneMute:b=>native('micMute',b),SetMasterMicrophoneVolume(){},SetMirrorSoundVolume(){},SetMirrorSoundVolumeMute(){}},
 VRChaperone:{GetPlayAreaSize:()=>ask('playArea',{x:2,z:2}),ForceBoundsVisible:b=>native('bounds',b),ResetZeroPose:()=>native('action',8,null)},
 VRChaperoneSetup:{ClearRoomSetup:()=>native('guard','clear'),QuickCalibratePlayspace:()=>native('guard','quick'),IsRoomSetupDone:()=>true,SetUpRoomSetupTransform(){},GetLiveCollisionBoundsInfo:()=>[],
  ResetPlayspaceFloorHeight:m=>native('guard','floor',m),ResetPlayspaceBoundsDrawing:()=>native('guard','erase'),ResetPlayspaceRadius:()=>native('guard','radius'),SetPlayspaceMode(){},NotifyRoomSetupStep:(s,no)=>native('guard','step',s,!!no),
  CommitPlayspaceFull:()=>native('guard','keep',1),CommitPlayspaceBoundsDrawing:()=>native('guard','keep',1),CommitPlayspaceCircleBoundary:()=>native('guard','keep',1),CommitPlayspaceFloorHeight:()=>native('guard','keep',0),CommitSilentPlayspaceFloorHeight(){}},
 VRDashboardManager:{HideDashboard:why=>native('hideDash',why||''),GetNightModeEnabled:()=>!!V['/settings/steamvr/nightmode'],SetNightModeEnabled:b=>setValue('/settings/steamvr/nightmode',b),HasMessageOverlay:()=>false,ShouldShowTrackerUI:()=>false,GetKeyboardBuffer:()=>'',CloseKeyboard(){native('keyboard',false)}},
 VRClient:{GetGraphicsHardwareVendorInfo:()=>({bSupportsMotionSmoothing:false}),PostDashboardActivatedEvent(){},ShowDashboardOverlay(k){native('showOverlay',{overlay_key:k})}},
 VRMonitor:{HasVRMonitor:()=>false},VRLink:{IsServer:()=>false,IsRemoteDashboard:()=>false},VRUtil:{},VRCompositor:{IsDashboardVisibleInternal:()=>!!ROOM&&!!ROOM.open0,SetEnvBrightnessMode:m=>native('envMode',m)},
 GetPose:p=>[ROOM?ROOM.pose(p):{bPoseIsValid:false}],CalcDashboardTransform:x=>ROOM?ROOM.dashOf(x):x,GetStoredTransform:()=>undefined,MultiplyTransforms:(a,b)=>{const m=ROOM.math; return m.xf(m.mul(m.un(a),m.un(b)))},ChangeBasis:(a,b)=>{const m=ROOM.math; return m.xf(m.mul(m.inv(m.un(b)),m.un(a)))},
 HasHMD:()=>true,IsSteamFrame:()=>true,GetSteamLanguage:()=>'english',GetSystemLocale:()=>'en-US',GetWebHelperId:()=>'1',NextSGID:(n=>()=>++n)(1),SteamVRVersion:()=>ask('version','2.15.4'),GetRecommendedOverlayRenderQuality:()=>1,BSupportsMultitaskingView:()=>false,SceneAppRunning:()=>!!game(),GetCurrentSceneFocusAppName:()=>game()?game().name:'',GetStartingAppName:()=>'',Environment:()=>SYS?2:1,
 RestartSteamVR:()=>native('restart'),QuitSteamVR:()=>native('action',2,null),QuitSceneApp:()=>native('quitApp'),SystemShutdownMachine:()=>native('action',3,null),SystemRestartMachine:()=>native('restart'),ShowBindingUI:()=>native('bindings'),ShowSettingsUI(){},TurnOffVRController(){},
 GetHostInfo:()=>'quest',RegisterForKeyboardInfoChangedEvents:f=>{ if(ROOM){ROOM.kbSubs.add(f); if(ROOM.kbInfo) f(ROOM.kbInfo)} return {unregister(){ROOM&&ROOM.kbSubs.delete(f)}}},RegisterForHmdCameraStateChanged:f=>{setTimeout(()=>f({bAllowCameraToggle:true,bAllowLightSourceFrequency:false,eCameraExposure:0,bSupportsCompatibilityModes:false,bSupportsRoomViewDepthProjection:true,bRoomViewMonochrome:true}),0); return {unregister(){}}},RegisterForRoomViewChangedEvents:f=>{const T=(ROOM||(parent.__room||{})), S=T.rv=T.rv||{on:false,subs:new Set()}; S.subs.add(f); setTimeout(()=>f(S.on,S.on),0); return {unregister(){S.subs.delete(f)}}},RegisterForCapabilitiesChanged:f=>{const all=Array.from({length:64},(_,i)=>i+1),o={}; for(let i=0;i<7;i++) o[i]=i===2||i===3?[]:all; if(ROOM) f(o); return {unregister(){}}},RegisterForAllOverlayInfo:f=>{if(!ROOM) return {unregister(){}}; ROOM.subs.add(f); ROOM.tell(); return {unregister(){ROOM.subs.delete(f)}}},
 RegisterForSystemBehaviorFlags:reg('flags',0),RegisterForChaperoneStatusEvents:f=>{const T=ROOM||(parent.__room||{}), S=T.chap=T.chap||{v:0,subs:new Set()}; S.subs.add(f); setTimeout(()=>f(S.v),0); return {unregister(){S.subs.delete(f)}}},RegisterForSceneApplicationStateChangedEvents:reg('scene'),
};
const nice=['then','toJSON','$$typeof','constructor','prototype','asymmetricMatch','nodeType','tagName'];
const wrap=(path,o)=>new Proxy(o,{get(t,k){ if(typeof k!=='string'||nice.includes(k)||k in t){const v=t[k]; return v&&typeof v==='object'&&!Array.isArray(v)?wrap(path+k+'.',v):v}
 if(/^Register/.test(k)) return t[k]=reg(path+k); if(/^VR[A-Z]|^XR[A-Z]|^MonitorController/.test(k)&&!path) {t[k]={}; return wrap(k+'.',t[k])} L('? '+path+k); return t[k]=(...a)=>{L('?? '+path+k,a); return undefined}}});
window.VRHTML=wrap('',api);
// ---- its little web server
const T=v=>({status:200,data:v});
const apps=()=>ask('vrApps',[]);
window.__vrapps=()=>tell({jsonid:'vr_app_list',apps:apps()});      // the settings pages keep their own list of apps
const answer=window.__vranswer={
 '/settings_getinfo':()=>({os_type:0,refresh_rates:{supported_rates:V.__rates||info.rates||[72,80,90,120]},render_target_size:{width:info.w||2064,height:info.h||2208},resolution_per_app:true,default_background:'backgrounds/skybox_dome_blue.png'}),
 '/settings_get':q=>V[q.name]??null,'/settings_getugc':()=>({items:[]}),'/settings_reloadschema':()=>({}),'/app/list.json':()=>({apps:apps()}),
 '/settings_set.action':(q,b)=>{for(const c of (b&&b.changes)||[]) setValue(c.name,c.value); return {}},
 '/app/getsettings':q=>Object.assign({resolution:100,resolution_override:0,fovscale:100,fovscale_format:0,worldscale:1,preferred_refresh_rate:0,smoothing:null,sharpening:null,disable_async_reprojection:false},ask('vrAppGet',{},q.app)),
 '/app/setsettings':(q,b)=>{native('vrAppSet',b); return {}},
 '/app/resetsettings':(q,b)=>{native('vrAppSet',{app:b.app,reset:true}); return {}},'/app/resetallresolutionscales':()=>({}),
 '/input/localization.json':()=>({}),'/input/getactions.json':()=>({}),'/properties.json':()=>({}),
 '/app/getinfo':q=>apps().find(a=>a.key===q.app)||{},'/drivers/list.json':()=>({drivers:[]}),'/input/getstate.json':()=>({controllers:[],devices:[],controller_types:[],localization:{},persona_name:'',steam_available:false}),'/input/gettrackerbindings.json':()=>({trackers:[]}),
};
const BASE=location.pathname.startsWith('/vr/')?'/vr':''; const RX=window.XMLHttpRequest;
window.XMLHttpRequest=function(){ const x=new RX(); let hit=null,url,q; const o=x.open; x.open=function(m,u,...r){ if(BASE&&typeof u==='string'&&/^\/(dashboard|fonts)\//.test(u)) u=BASE+u; url=new URL(u,location.href); hit=answer[url.pathname]; if(!hit&&/\.action$|\.json$/.test(url.pathname)&&url.pathname!=='/'&&!/localization/.test(url.pathname)){L('xhr?',m,u); hit=()=>({})} if(!hit) return o.call(this,m,u,...r); q=Object.fromEntries(url.searchParams); o.call(this,'GET','data:application/json,{}',true)};
 const s=x.send; x.send=function(b){ if(!hit) return s.call(this,b); let d; try{d=typeof b==='string'?JSON.parse(b):b}catch{} let r; try{r=hit(q,d)}catch(e){L('[xhr]',url.pathname,String(e)); r={}} const txt=JSON.stringify(r??null); for(const [k,v] of [['readyState',4],['status',200],['statusText','OK'],['responseText',txt],['response',txt],['responseURL',url.href]]) Object.defineProperty(x,k,{configurable:true,get:()=>v}); x.getAllResponseHeaders=()=>'content-type: application/json\r\n'; setTimeout(()=>{x.onreadystatechange&&x.onreadystatechange(); x.onload&&x.onload(); x.onloadend&&x.onloadend(); x.dispatchEvent(new Event('load')); x.dispatchEvent(new Event('loadend'))},0)};
 x.setRequestHeader=new Proxy(x.setRequestHeader,{apply(t,th,a){if(!hit) return Reflect.apply(t,th,a)}}); return x};
// ---- and its message socket
class WS extends EventTarget{ constructor(u){super(); this.url=u; this.readyState=0; this.kind=/27062/.test(u)?'mail':'settings'; socks.add(this); setTimeout(()=>{this.readyState=1; const e=new Event('open'); this.onopen&&this.onopen(e); this.dispatchEvent(e)},0)}
 say(d){setTimeout(()=>{const e=new MessageEvent('message',{data:d}); this.onmessage&&this.onmessage(e); this.dispatchEvent(e)},0)}
 send(d){ if(ROOM&&this.kind==='mail'){ if(d.startsWith('mailbox_open ')){this.name=d.slice(13); ROOM.open(this); return} const m=/^mailbox_send (\S+) ([\s\S]+)$/.exec(d); if(m){ROOM.send(m[1],JSON.parse(m[2]),this); return} if(d==='websocket_close') ROOM.close(this); return }
  if(d==='settings_open'){ this.say(JSON.stringify({jsonid:'vr_settings_schema',schema:D.schema.filter(s=>!(window.__vrhide||[]).includes(s.controller)),is_steamvr_main:false})); this.say(JSON.stringify({jsonid:'vr_settings',values:V})); this.say(JSON.stringify(Object.assign({jsonid:'vr_audio_devices',hmd_settings_key:'default',playback_devices:[{id:'hmd',name:'Headset'}],record_devices:[{id:'hmd',name:'Headset microphone'}],selected_playback_device:'hmd',selected_recording_device:'hmd',selected_mirror_device:'',spatialize:true,spatialize_surround:false},ask('vrAudio',{})))); return }
  const m=/^mailbox_send (\S+) ([\s\S]+)$/.exec(d); if(m){let j={}; try{j=JSON.parse(m[2])}catch{} L('mail',m[1],j.type); if(j.type==='request_mailbox_registration_notification') this.say(JSON.stringify({type:'mailbox_registered',message_id:j.message_id}))} }
 close(){this.readyState=3; socks.delete(this); if(ROOM) ROOM.close(this)} }
WS.CONNECTING=0;WS.OPEN=1;WS.CLOSING=2;WS.CLOSED=3; window.WebSocket=WS;
})();
