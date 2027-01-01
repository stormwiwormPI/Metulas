// Where every surface of Valve's interface lies on this page, and where Metulas has to show it in the room.
(()=>{
'use strict';
const PRE='valve.steam.gamepadui.', kind=k=>String(k||'').replace(PRE,'').replace(/\.\d+$/,'');
// this page is one sheet of 2200 x 2350: each surface has its own place on it
const spots={main:[[0,0]],bar:[[0,720]],floatingfooter:[[0,800]],tooltip:[[600,800],[1200,800]],keyboard:[[0,840]],notifications:[[860,840]],volumelevel:[[860,920]],barpopup:[[1280,0],[1580,0]],'frame.menu':[[1880,0]],mainmenu:[[1880,0]]};
const taken=new Map();
window.__place=(f,key)=>{const k=kind(key), s=spots[k]; let p=null; if(s){ for(const c of s){const t=c.join(); const by=taken.get(t); if(!by||by===key||!document.contains(by.f||null)){p=c; taken.set(t,{f,key}); break} } p=p||s[s.length-1] } if(/^appoverlay/.test(k)){p=[1122,1728]; f.__z=.84; f.style.transformOrigin='0 0'; f.style.transform='scale(.84)'}      // the running game's pages: below SteamVR's settings
 p=p||[4000,0]; f.style.left=p[0]+'px'; f.style.top=p[1]+'px'; f.__key=key; f.__at=p.join(); f.style.zIndex=10; if(window.__room) {const tab=k==='main'||/^appoverlay/.test(k); window.__room.overlay(key,{eOverlayType:tab?1:0,unFlags:32768|(tab?16777216:0),sOverlayName:k==='main'?'Steam':key})}; later()};
const frames=()=>[...document.querySelectorAll('iframe')].filter(f=>f.__key||f.__vr);
const find=key=>frames().find(f=>f.__key===key);
const S=()=>window.__vrs, Rm=window.__room;
let kb={open:false,app:false};
const later=()=>Rm.later&&Rm.later(); window.__popupsChanged=later; window.__relayout=later;
// ---- the keyboard: Valve's own, for Steam's fields and for those of Metulas
// 5 = key by key (1), with arrow keys (4). Without the 1 it collects a whole line first and sends all of it again with every key.
let field=null; const KEYS=5; const kbSay=(on,flags,text,app,key)=>{flags=on?flags||KEYS:0; kb={open:on,app:!!app,flags}; Rm.kbOpen=on; Rm.keyboard({visible:on,dockedInDashboard:true,overlayKey:on?key||(app?Rm.ownKey||'metulas.metulas':PRE+'main'):null,keyboardFlags:flags||0}); Rm.changed&&Rm.changed(); window.__fire('KB.status',on,flags||0,text||'',0,!!app,on?(app?'metulas.field':PRE+'main'):''); later()};
const key=(el,k,code)=>{const w=el.ownerDocument.defaultView; let go=true; for(const t of ['keydown','keypress','keyup']) if(t!=='keypress'||k==='Enter') go=el.dispatchEvent(new w.KeyboardEvent(t,{key:k,code:k,keyCode:code,which:code,bubbles:true,cancelable:true,composed:true}))&&go; return go};
const CODE={'\x01':'\n','\x02':'\b','\x03':'\x1b[D','\x04':'\x1b[C','\x05':'\x1b[A','\x06':'\x1b[B'};
const type=t=>{ t=CODE[t]||t; if(kb.app){window.__native('text',t); return} const el=field&&field.isConnected?field:null; if(!el) return; const d=el.ownerDocument; el.focus({preventScroll:true});
 const rich=el.isContentEditable; const move=n=>{try{if(rich){d.getSelection().modify('move',n<0?'backward':'forward','character');return}const p=Math.max(0,Math.min(el.value.length,(el.selectionEnd??0)+n)); el.setSelectionRange(p,p)}catch{}};
 if(t==='\b'||t==='\x7f'){d.execCommand('delete');return} if(t==='\n'||t==='\r'){if(rich){if(key(el,'Enter',13)) d.execCommand('insertParagraph'); return} if(el.tagName==='TEXTAREA'&&!key(el,'Enter',13)) return; if(el.tagName!=='TEXTAREA') key(el,'Enter',13); else d.execCommand('insertText',false,'\n'); return}
 if(/^\x1b\[?[A-D]$|^\x1bO[A-D]$/.test(t)){const c=t.slice(-1); c==='D'?move(-1):c==='C'?move(1):key(el,c==='A'?'ArrowUp':'ArrowDown',c==='A'?38:40); return} d.execCommand('insertText',false,t)};
window.__type=type; window.__kb=(on,text,flags)=>kbSay(!!on,flags,text||'',true); window.__kbState=()=>kb; window.__kbFor=key=>kbSay(true,0,field&&(field.value??field.textContent)||'',/^metulas\./.test(key),key);
window.__keyboard={RegisterForStatus:(...a)=>window.__reg('KB.status',()=>window.__args(kb.open,kb.flags||0,'',0,kb.app,kb.open?(kb.app?'metulas.field':PRE+'main'):''))(...a),Show(){kbSay(true,0,field&&(field.value??field.textContent)||'',false)},Hide(){if(kb.open) {const app=kb.app; kbSay(false); if(app) window.__native('text','\x1b')}},SendText:type,SendDone(){const app=kb.app; if(app) window.__native('textDone'); kbSay(false)}};
// ---- what the pointer does in one surface matters to the others (a press beside a pop-up closes it)
const seen=new WeakSet(); setInterval(()=>{ if(false) return; for(const f of frames()){ let d; try{d=f.contentDocument}catch{} if(!d||seen.has(d)||!d.body) continue; seen.add(d); const k=f.__key;
 for(const [t,on] of [['mousedown',true],['mouseup',false]]) d.addEventListener(t,e=>window.__fire('OpenVR.VROverlay.RegisterForOverlayMousePressEvents',k,on,e.clientX*(d.defaultView.devicePixelRatio||1),e.clientY*(d.defaultView.devicePixelRatio||1),0),true);
 d.addEventListener('click',e=>{const r=e.target.closest&&e.target.closest('[contenteditable="true"]'); if(r&&!kb.open){field=r; window.__keyboard.Show()}},true);      // notes: a tap in the text opens the keyboard, as in Steam's own fields
 d.addEventListener('focusin',e=>{const t=e.target; if(/^(INPUT|TEXTAREA)$/.test(t.tagName)&&!/^(checkbox|radio|range|button)$/.test(t.type||'')) field=t; else if(t.isContentEditable) field=t},true) } },400);
// ---- SteamVR's own settings page: a window of the dashboard like any other
window.__sheet={f:null,show(page){ let f=this.f; if(!f){f=this.f=document.createElement('iframe'); f.__vr=true; f.__key='system.settings'; f.__z=.84; f.style.cssText='position:fixed;left:1122px;top:1122px;width:1280px;height:720px;border:0;z-index:9;background:transparent;transform-origin:0 0;transform:scale(.84)'; f.src='/vr/dashboard/settings_desktop.html#'+(page||'general_settings'); document.body.appendChild(f)} else if(page) f.contentWindow.location.hash=page;
 Rm.overlay('system.settings',{sOverlayName:'SteamVR Settings',eOverlayType:1,unFlags:32768|33554432}); Rm.openTab('system.settings')},hide(){Rm.overlay('system.settings',null)}};
})();
