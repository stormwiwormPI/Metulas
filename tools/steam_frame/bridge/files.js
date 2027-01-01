// Pictures, videos and downloads: what the Quest has, in the shape in which Steam's Media and Downloads pages ask for it.
(()=>{
'use strict';
const I=window.__impl, S=window.__svc, M=window.__M, reg=window.__reg, fire=window.__fire;
const ask=(f,d,...a)=>{const r=window.__native(f,...a); if(r===undefined||r===null||r==='') return d; try{return JSON.parse(r)}catch{return d}};
const AT=location.origin+'/__media/';
// ---------------------------------------------------------------- media
const X=window.__media={list:[],ok:true,ready:false};
const shots=()=>X.list.filter(m=>!m.v), films=()=>X.list.filter(m=>m.v), byH=h=>X.list.find(m=>m.h===+h);
const shot=m=>m&&{strGameID:String(m.g),hHandle:m.h,nWidth:m.w,nHeight:m.t,nCreated:m.d,strUrl:AT+'p/'+m.h+'.jpg',bUploaded:false,ugcHandle:'',strShortcutName:m.a?'':m.n,strCaption:'',bSpoilers:false,ePrivacy:2};
const size=n=>n>=1073741824?(n/1073741824).toFixed(2)+' GB':n>=1048576?(n/1048576).toFixed(1)+' MB':Math.round(n/1024)+' KB';
const first=()=>new Promise(r=>{let n=0; const f=()=>X.ready||++n>60?r():setTimeout(f,50); f()});
I.Screenshots={GetAllAppsLocalScreenshotsCount:async()=>{await first(); return shots().length},GetAllAppsLocalScreenshotsRange:async(a,b)=>shots().slice(a,b+1).map(shot),GetAllLocalScreenshots:async()=>shots().map(shot),
 GetLocalScreenshotCount:async g=>shots().filter(m=>String(m.g)===String(g)).length,GetLastScreenshotTaken:async()=>shot(shots()[0]),GetLocalScreenshotByHandle:async(g,h)=>shot(byH(h)),GetLocalScreenshotPath:async(g,h)=>(byH(h)||{}).p||'',
 GetTotalDiskSpaceUsage:async()=>shots().reduce((n,m)=>n+m.s,0),GetGameWithLocalScreenshots:async()=>[],GetNumGamesWithLocalScreenshots:async()=>new Set(shots().map(m=>m.g)).size,
 DeleteLocalScreenshots:async l=>{const bad=ask('mediaDel',[],l.flatMap(x=>x.rgHandles)); const rg=l.map((x,i)=>x.rgHandles.some(h=>bad.includes(h))?i:-1).filter(i=>i>=0); return {bSuccess:!rg.length,rgFailedRequestIndices:rg}},
 DeleteLocalScreenshot:async(g,h)=>!ask('mediaDel',[],[h]).length,ShowScreenshotsOnDisk:async g=>{const m=shots().find(m=>String(m.g)===String(g)); window.__native('mediaFolder',m?m.h:0)},ShowScreenshotInSystemViewer:async(g,h)=>window.__native('mediaFolder',h),
 UploadLocalScreenshot:async(g,h)=>{const m=byH(h); m&&window.__native('mediaShare',[m.p]); return false}};
Object.assign(I.Apps,{GetDetailsForScreenshotUpload:async(g,h)=>{const s=(byH(h)||{s:0}).s; return {strSizeOnDisk:size(s),unSizeOnDisk:s,strCloudAvailable:'',strCloudTotal:''}},
 GetDetailsForScreenshotUploads:async(g,l)=>{const s=l.reduce((n,h)=>n+(byH(h)||{s:0}).s,0); return {strSizeOnDisk:size(s),unSizeOnDisk:s,strCloudAvailable:'',strCloudTotal:''}},
 SetLocalScreenshotCaption:async()=>true,SetLocalScreenshotPrivacy:async()=>true,SetLocalScreenshotSpoiler:async()=>true});
// what Steam copies, a Quest hands to Android's share window
I.System.CopyFilesToClipboard=l=>{window.__native('mediaShare',l)}; I.System.CopyFile=async()=>true;
// a video of the headset is one of Steam's clips with a single recording in it
const film=m=>({clip_id:'q'+m.h,game_id:String(m.g),duration_ms:String(m.l),date_recorded:Math.max(1,m.d-Math.round(m.l/1000)),start_timeline_id:'q'+m.h,start_offset_ms:'0',file_size:String(m.s),name:when(m),date_clipped:m.d,temporary:false,thumbnail_url:AT+'t/'+m.h+'.jpg',thumbnail_width:m.w,thumbnail_height:m.t});
const filmOf=id=>byH(String(id||'').replace(/^q/,''));
Object.assign(S,{'GameRecording.GetClips#1':async()=>{await first(); return {clip:films().map(film)}},'GameRecording.GetAppsWithBackgroundVideo#1':{apps:[]},'cm:PublishedFile.GetUserFiles#1':{total:0,startindex:0,publishedfiledetails:[],apps:[]},
 'GameRecording.GetTimelinesForClip#1':q=>{const m=filmOf(q.clip_id); return m?{game_id:String(m.g),timelines:[{timeline_id:'q'+m.h,game_id:String(m.g),date_recorded:film(m).date_recorded,duration_ms:String(m.l),recordings:[{recording_id:'q'+m.h,start_offset_ms:'0',duration_ms:String(m.l),recording_type:1}]}],first_timeline_start_offset_ms:'0'}:false},
 'GameRecording.DeleteClip#1':q=>{const m=filmOf(q.clip_id); return m&&!ask('mediaDel',[],[m.h]).length?{}:false},'GameRecording.GetThumbnails#1':{thumbnails:[]},'GameRecording.GetTags#1':{tags:[]},'GameRecording.QueryPhases#1':{phases:[]},
 'GameRecording.GetTotalDiskSpaceUsage#1':()=>({size:String(films().reduce((n,m)=>n+m.s,0))}),'GameRecording.GetAvailableDiskSpace#1':()=>({size:String(M.disk?M.disk.free:0)}),
 'GameRecording.ExportClip#1':q=>{const m=filmOf(q.clip_id); return m?{result:1,exported_filepath:m.p,actual_path:m.p}:false},'GameRecording.GetClipExportPath#1':{},'GameRecording.GetEnoughDiskSpace#1':()=>({enough_space:!M.disk||M.disk.free>1e9})});
// Steam's own share menu needs a Steam account; the headset's share window works for everyone
window.__shareClip=q=>{const m=q&&filmOf(q.strSrcClipID); if(m) window.__native('mediaShare',[m.p]); return !!m};
window.__shareShot=x=>{const l=x&&x.local, m=byH(l?l.hHandle:0); if(m) window.__native('mediaShare',[m.p]); return !!m};
const when=m=>m.n+', '+new Date(m.d*1000).toLocaleString([],{day:'numeric',month:'short',hour:'numeric',minute:'2-digit'});
window.__clipName=id=>{const m=filmOf(id); return m?when(m):id};
const mpd=m=>`<?xml version="1.0"?><MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" mediaPresentationDuration="PT${(m.l/1000).toFixed(3)}S" minBufferTime="PT3S"><Period id="0" start="PT0S"><AdaptationSet id="0" contentType="video" mimeType="video/mp4" segmentAlignment="true"><SegmentTemplate media="x-$Number$.m4s" initialization="x.m4s" duration="3000" startNumber="1" timescale="1000"/><Representation id="0" bandwidth="8000000" codecs="avc1.4d4028" width="${m.w}" height="${m.t}"/></AdaptationSet></Period></MPD>`;
// the pages load these two by themselves
const answer=u=>{const c=/\/gamerecordings\/clips\/(q\d+)\/(timelines|video)\//.exec(u), m=c&&filmOf(c[1]); return m&&(c[2]==='video'?new Blob([mpd(m)],{type:'application/dash+xml'}):new Blob([JSON.stringify({version:1,starttime:String(film(m).date_recorded),entries:[]})],{type:'application/json'}))};
window.__mediaOpen=w=>{const p=w.XMLHttpRequest.prototype; if(p.__mt) return; p.__mt=1; const o=p.open; p.open=function(k,u,...r){const b=answer(String(u)); return o.call(this,k,b?w.URL.createObjectURL(b):u,...r)}};
window.__mediaOpen(window);
window.__clipFile=u=>{const c=/\/gamerecordings\/clips\/(q\d+)\/video\//.exec(String(u)), m=c&&filmOf(c[1]); return m?AT+'v/'+m.h+'.mp4':null};
let told=false;
X.set=v=>{ const was=new Map(X.list.map(m=>[m.h,m])), had=X.ready; X.ok=v.ok!==false; X.list=v.list||[]; X.ready=true; const now=new Set(X.list.map(m=>m.h)); if(!had) return;
 const T=Date.now()/1000, C=window.__clips; let pics=false;
 for(const m of X.list) if(!was.has(m.h)||was.get(m.h).s!==m.s||was.get(m.h).n!==m.n){ if(m.v){C&&C.m_bClipLoadingTriggered&&C.InternalAddClipSummary(film(m))} else {pics=true; if(T-m.d<25) fire('GameSessions.RegisterForScreenshotNotification',{strOperation:'written',details:shot(m),unAppID:m.g,hScreenshot:m.h})} }
 for(const [h,m] of was) if(!now.has(h)){ if(!m.v) pics=true; else if(C&&C.m_clips.has('q'+h)){C.m_clips.delete('q'+h); const g=C.m_clipsGroupByGame.get(String(m.g)); g&&C.m_clipsGroupByGame.set(String(m.g),g.filter(c=>c.clip_id!=='q'+h))} }
 if(pics&&window.__qc) window.__qc.invalidateQueries({queryKey:['screenshots']}) };
// without this permission Android hides the headset's own captures: say so on the page itself
setInterval(()=>{ if(X.ok||!X.ready||!/\/media/.test(location.pathname)){ if(!/\/media/.test(location.pathname)) told=false; return } if(!told){told=true; window.__mtNote&&window.__mtNote('Media','Metulas may not see your captures yet. Select this to allow access to files.','/overlays/thumbnail?key=metulas.metulas','files_access')} },800);
// ---------------------------------------------------------------- downloads
const D=window.__dl={items:[],hist:[],stopped:false}; const pseudo=()=>D.items.filter(i=>!i.app&&!(M.base||[]).some(a=>a.id===i.id));
const zero=()=>({bytes_in_progress:0,bytes_total:0,estimated_time_remaining_sec:-1});
const steps=(i,left)=>Array.from({length:7},(_,k)=>k===2||k===3?{bytes_in_progress:i.got,bytes_total:Math.max(i.total,i.got),estimated_time_remaining_sec:k===2?left:-1}:zero());
const waits=()=>D.items.filter(i=>i.st==='load'||i.st==='wait'||i.st==='install'), left=i=>i.rate>0&&i.total>i.got?Math.round((i.total-i.got)/i.rate):-1;
const overview=()=>{ const i=waits()[0], inst=i&&i.st==='install', stop=D.stopped&&!inst; return {remote_client_id:'0',paused:D.stopped,update_appid:i?i.id:0,update_start_time:i?i.start:0,update_state_flags:0,update_state:!i?'None':stop?'Paused':inst?'Installing':i.got?'Downloading':'Starting',update_bytes_downloaded:i?i.got:0,update_bytes_to_download:i?i.total:0,
 update_is_install:!!i&&!i.had,update_is_workshop:false,update_publishedfileid:'',update_is_shader:false,update_is_prefetch_estimate:false,update_network_bytes_per_second:i&&!stop?i.rate:0,update_peak_network_bytes_per_second:i?i.peak:0,update_disc_bytes_per_second:i&&!stop?i.rate:0,throttling_suspended:false,lan_peer_hostname:'',update_is_upload:false,
 overall_estimated_time_remaining_sec:i&&!stop?left(i):-1,overall_percent_complete:i?i.pct:0,download_throttle_rate:0,restrict_auto_updates:false,restrict_auto_updates_start:0,restrict_auto_updates_end:0,progress:i?steps(i,left(i)):Array.from({length:7},zero),
 history:D.hist.map(h=>({appid:h[0],rt_sample_time:h[1],network_bytes_per_second:h[2],disc_bytes_per_second:h[2],is_upload:false}))} };
const items=()=>{ let n=0; return [{remote_client_id:'0',item_data:D.items.map(i=>{ const q=['load','wait','install'].includes(i.st), k=q?n++:-1, done=i.st==='done'; const none=()=>({has_update:false,completed:false,progress:Array.from({length:7},zero)});
 return {appid:i.id,active:k===0,completed:done,completed_time:done?i.done:0,queue_index:k,deferred_time:0,paused:i.st==='pause'||i.st==='ready'||i.st==='error',buildid:done||i.had?1:0,target_buildid:2,launch_on_completion:!!i.go,overall_percent_complete:i.pct,update_result:i.st==='error'?2:0,update_error:i.err||'',
  update_type_info:[{has_update:!done,completed:done,total_update_size:i.total,progress:steps(i,-1)},none(),none()]} })}] };
const DL='Downloads.'; let shape='';
D.set=v=>{ D.stopped=!!v.stopped; D.hist=v.hist||[]; D.items=v.items||[]; const s=JSON.stringify(D.items.map(i=>[i.id,i.st,i.name,i.app?0:1,i.art,i.go])), changed=s!==shape; shape=s;
 // things that are not installed yet need a place in Steam's list of apps, or the page has no name and picture for them
 const p=JSON.stringify(pseudo().map(i=>[i.id,i.name,i.st,i.art])); if(p!==D.p){D.p=p; window.__setApps(M.base||[])}
 fire(DL+'RegisterForDownloadOverview',overview()); fire(DL+'RegisterForDownloadItems',changed,items()) };
const state={load:7,wait:7,pause:6,install:3,ready:9,error:6,done:11}, setApps=window.__setApps;
window.__setApps=l=>{ M.base=l; const p=pseudo().map(i=>({id:i.id,name:i.name,mins:0,last:0,mru:0,size:i.total,installed:i.start,vr:true,tool:i.file,side:true,art:i.art,state:state[i.st]??7,pct:i.pct,local:i.st==='done'})); setApps(p.length?[...l,...p]:l) };
const go=(f,...a)=>{window.__native(f,...a); return Promise.resolve()};
I.Downloads={RegisterForDownloadOverview:reg(DL+'RegisterForDownloadOverview',()=>overview()),RegisterForDownloadItems:reg(DL+'RegisterForDownloadItems',()=>window.__args(true,items())),RegisterForRemoteClientsConnected:reg(DL+'RegisterForRemoteClientsConnected',()=>window.__args([])),
 ResumeAppUpdate:id=>go('dlTop',id),QueueAppUpdate:id=>go('dlQueue',id),PauseAppUpdate:id=>go('dlPause',id),EnableAllDownloads:on=>go('dlStop',!on),RemoveFromDownloadList:id=>go('dlRemove',id),SetQueueIndex:(id,n)=>go('dlIndex',id,n),SetLaunchOnUpdateComplete:id=>go('dlLaunch',id,true),ClearLaunchOnUpdateComplete:id=>go('dlLaunch',id,false),SuspendDownloadThrottling:()=>go('dlStop',false),SuspendLanPeerContent:async()=>{},MoveAppUpdateUp:async()=>{},MoveAppUpdateDown:async()=>{}};
// ---------------------------------------------------------------- the ways out of Steam's window
// notes about a game, written in the in-game menu: kept on the headset
const NK='mt.notes.'; I.GameNotes={SyncToClient:async()=>1,SyncToServer:async()=>1,ResolveSyncConflicts:async()=>1,DeleteImage:async()=>true,GetQuota:async()=>({result:1,bytes:0,totalBytes:1e8}),
 GetNotes:async f=>({result:1,notes:localStorage.getItem(NK+f)||'{"notes":[]}',images:[]}),SaveNotes:async(f,v)=>{localStorage.setItem(NK+f,v); return 1}};
const RM=window.__room, main=()=>RM.openTab('valve.steam.gamepadui.main');
window.__goto=p=>{ main(); window.__win().Navigate(p) };
// the controller's buttons: Valve's own pages know best what they mean where they are. 2 B, 3 X, 4 Y
window.__press=n=>{
 if(n===2&&window.__kbState().open){window.__keyboard.Hide(); return}
 const w=window.__win(); if(!w||!w.BrowserWindow) return;
 const d=w.BrowserWindow.document, c=w.GetFocusNavContext(), l=c.m_LastActiveNavTree, t=l&&l.Window===w.BrowserWindow&&l.m_ID!=='vr-null-tree'?l:c.FindNavTreeInWindow(w.BrowserWindow), f=t&&t.GetLastFocusedNode(), on=e=>e&&e.isConnected&&e!==d.body;
 steamInFront(); SteamUIStore.NavigationManager.DispatchVirtualButtonClick(n,on(d.activeElement)?d.activeElement:on(f&&f.Element)?f.Element:t&&t.Root&&t.Root.Element) };
window.__back=()=>window.__press(2);
// SteamVR says this when one of Steam's windows is in front; without it Steam drops every button, also the hints that are clicked at the bottom of a window
const steamInFront=()=>{ const G=window.vrGamepadInput; if(G&&!G.m_bFocusedVROverlayOwnedBySteam) G.m_bFocusedVROverlayOwnedBySteam=true };
setInterval(steamInFront,3000);
// Steam's shop sells no Quest apps: its button opens Metulas' Store, other addresses go to the browser
window.__mtWeb=u=>{ window.__native('web',String(u||'')); return true };
})();
