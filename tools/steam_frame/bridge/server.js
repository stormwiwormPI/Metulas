// test server: 8801 = Steam client UI, 8802 = SteamVR dashboard; bridge scripts injected first
const http=require('http'),fs=require('fs'),path=require('path');
const R=process.env.STEAM_FRAME_DIR||path.resolve(__dirname,'../../../work/steam_frame')+'/';
const ROOT={8801:[R+'steam/steamui',R+'steam/controller_base/images/api/dark',R+'steam'],8802:[R+'fs/opt/steamvr/resources/webinterface',R+'fs/opt/steamvr/resources']};
const T={'.html':'text/html; charset=utf-8','.js':'text/javascript; charset=utf-8','.css':'text/css','.json':'application/json','.png':'image/png','.jpg':'image/jpeg','.svg':'image/svg+xml','.webm':'video/webm','.wav':'audio/wav','.ttf':'font/ttf','.m4a':'audio/mp4','.vrsettings':'application/json'};
const miss=new Set();
for(const port of [8801,8802]) http.createServer((q,s)=>{
  let u=decodeURIComponent(q.url.split('?')[0]); const qs=new URLSearchParams(q.url.split('?')[1]||'');
  let vr=false; if(port==8801&&u.startsWith('/vr/')){vr=true;u=u.slice(3)}
  if(u=='/__miss'){s.end([...miss].join('\n'));return}
  const ci=/^\/(?:customimages|assets)\/(\d+)(?:\/)?(p|_hero|_logo|_icon|[a-z_0-9]*)\.(?:jpg|png)$/.exec(u);
  if(ci){const n=+ci[1]%1000,h=(n*47)%360,k=ci[2]; const [w,hh]=k=='p'||/600x900/.test(k)?[600,900]:/hero/.test(k)?[1920,620]:/logo/.test(k)?[640,240]:/icon/.test(k)?[128,128]:[920,430]; if(/logo/.test(k)){s.writeHead(404);s.end();return}
   s.writeHead(200,{'Content-Type':'image/svg+xml'});s.end(`<svg xmlns="http://www.w3.org/2000/svg" width="${w}" height="${hh}"><defs><linearGradient id="g" x2="1" y2="1"><stop stop-color="hsl(${h},70%,45%)"/><stop offset="1" stop-color="hsl(${h+60},70%,18%)"/></linearGradient></defs><rect width="100%" height="100%" fill="url(#g)"/><circle cx="70%" cy="35%" r="${hh/4}" fill="#fff3"/><text x="50%" y="88%" font-family="sans-serif" font-weight="700" font-size="${Math.min(w,hh)/8}" fill="#fff" text-anchor="middle">APP ${n}</text></svg>`);return}
  if(u=='/overlays/thumbnail'){const k=qs.get('key'),n=k.length*37%360; s.writeHead(200,{'Content-Type':'image/svg+xml'}); s.end(`<svg xmlns="http://www.w3.org/2000/svg" width="64" height="64"><rect width="64" height="64" rx="14" fill="hsl(${n},60%,45%)"/><text x="32" y="42" font-size="28" fill="#fff" text-anchor="middle" font-family="Arial">${k.split('.').pop()[0].toUpperCase()}</text></svg>`); return}
  if(u.startsWith('/avatars/')){const n=parseInt(u.slice(9,15),16)%360||200; s.writeHead(200,{'Content-Type':'image/svg+xml'}); s.end(`<svg xmlns="http://www.w3.org/2000/svg" width="184" height="184"><rect width="184" height="184" fill="hsl(${n},45%,40%)"/><circle cx="92" cy="72" r="34" fill="#fff"/><path d="M30 184c0-80 124-80 124 0z" fill="#fff"/></svg>`); return}
  let f; if(u.startsWith('/__m/')) f=path.join(__dirname,u.slice(5)); else {
    if(u=='/') u=port==8801?'/index.html':'/dashboard/systemui.html';
    if(u.startsWith('/steaminputglyphs/')) u='/'+u.slice(18);
    if(u=='/fonts/get_font'||u=='/custom_fonts/clientui.uifont'){ const n=(q.url.split('?')[1]||'').toLowerCase(), F=path.resolve(__dirname,'../../../app/assets/steam/fonts/MotivaSans-'); f=F+(/bold|black/.test(n)?'Bold':/medium/.test(n)?'Medium':/light|thin/.test(n)?'Light':'Regular')+'.ttf' }
    for(const r of ROOT[vr?8802:port]){const p=path.join(r,u); if(p.startsWith(path.normalize(r))&&fs.existsSync(p)&&fs.statSync(p).isFile()){f=p;break}}
  }
  if(!f||!fs.existsSync(f)){miss.add(port+u);s.writeHead(404,{'Access-Control-Allow-Origin':'*'});s.end();return}
  let b=fs.readFileSync(f); const P=(JSON.parse(fs.readFileSync(path.join(__dirname,'patches.json')))[vr?8802:port]||{})[u]; if(P){let t=b.toString();for(const [x,y] of P){if(!t.includes(x))console.log('PATCH MISSES',u,x.slice(0,60));t=t.replace(x,()=>y)}b=Buffer.from(t)} const e=path.extname(f).toLowerCase();
  if(e=='.js'&&u[1]!='_') b=Buffer.from(b.toString().replaceAll('https://steamloopback.host/','/'));
  if(e=='.html') b=Buffer.from(b.toString().replace('<head>','<head>'+(port==8801&&!vr?'<script src="/__m/csdef.js"></script><script src="/__m/test.js"></script><script src="/__m/room.js"></script><script src="/__m/scene.js"></script>':'<script src="/__m/vrdata.js"></script>')+'<script src="/__m/'+(port==8801&&!vr?'steam.js':'vr.js')+'"></script>'+(port==8801&&!vr?'<script src="/__m/layers.js"></script><script src="/__m/metulas.js"></script>':'')));
  s.writeHead(200,{'Content-Type':T[e]||'application/octet-stream','Cache-Control':'no-store','Access-Control-Allow-Origin':'*'});s.end(b);
}).listen(port,'127.0.0.1');
console.log('up');
