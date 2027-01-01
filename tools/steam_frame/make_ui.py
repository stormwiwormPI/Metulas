"""make_ui.py <out steamos.pak>
Packs the Steam and SteamVR menu pages from a Steam Frame recovery image (unpacked in work/steam_frame, never in git)
together with the bridge scripts of this folder. For the owner's own headset only: Valve's files may not be passed on.
Format: 'SUI1', count, then per file: path length (u16), path, packed (u8: 1 = gzip), offset (u32), length (u32); then the data."""
import concurrent.futures, gzip, hashlib, io, json, os, re, struct, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__)); W = os.path.normpath(os.path.join(HERE, '../../work/steam_frame'))
BR = os.path.join(HERE, 'bridge'); files = {}
patches = json.load(open(os.path.join(BR, 'patches.json'), encoding='utf-8'))
MOVIES = {'steamframe_startup_450x450.webm', 'deck_startup.webm', 'bigpicture_startup.webm', 'steam_os_startup.webm', 'oled_startup.webm', 'startup_machine.webm', 'steam_os_family_startup.webm',
          'controller_generic_thumbstick_move.webm', 'controller_generic_mouse_move_trigger_click.webm', 'controller_generic_trackpad_and_thumbsticks_move.webm'}
def read(p): return open(p, 'rb').read()
def tree(root, prefix, keep=lambda r: True):
    root = os.path.join(W, root)
    for d, _, fs in os.walk(root):
        for f in fs:
            p = os.path.join(d, f); r = os.path.relpath(p, root).replace('\\', '/')
            if f != 'empty.dir' and keep(r): files.setdefault(prefix + r, read(p))
def ui(r):
    if r.startswith('localization/'): return bool(re.search(r'english[-.\w]*\.(json|js)$', r))
    if r.startswith('movies/'): return r[7:] in MOVIES
    return not r.startswith('licenses') and not r.endswith('.map')
tree('steam/steamui', '/', ui)
tree('steam/controller_base/images/api/dark', '/steaminputglyphs/')
tree('steam/graphics', '/graphics/', lambda r: re.search(r'\.(png|jpg|svg)$', r)); tree('steam/public', '/public/', lambda r: re.search(r'\.(png|jpg|svg|wav)$', r))
def dash(r):
    if r.startswith('localization/'): return r.endswith('_english.json')
    return not r.startswith(('suggestions/', 'keyboards/', 'sounds/')) and not re.match(r'(systemreportviewer|debugcommands|messageoverlay|notificationtoast|keyboard|scenegraphtest)\.', r)
tree('steamvr/webinterface/dashboard', '/vr/dashboard/', dash)
for n in ('deck_ui_misc_10.wav', 'deck_ui_navigation.wav', 'volume_change.wav'):
    p = os.path.join(W, 'steamvr/webinterface/dashboard/sounds', n)
    if os.path.exists(p): files['/dashboard/sounds/' + n] = read(p)
tree('steamvr/icons', '/vr/icons/')
tree('steamvr/backgrounds', '/bg/', lambda r: 'thumbnail' in r or 'skybox' in r)
FONTS = os.path.join(HERE, '../../app/assets/steam/fonts')      # SteamVR's own font files are scrambled; Metulas has the same typeface
for n in ('Regular', 'Light', 'Medium', 'Bold'): files['/fonts/MotivaSans-%s.ttf' % n] = read(os.path.join(FONTS, 'MotivaSans-%s.ttf' % n))
for r in list(files):                                   # the settings page asks for its own pictures from the top
    if r.startswith('/vr/dashboard/images/'): files.setdefault(r[3:], files[r])
# big background pictures: 4096 x 2048 JPEG
src = os.path.join(HERE, 'Shrink.java'); big = [n for n in ('aurorasky', 'night_mountains', 'transition_background')]
java = os.environ.get('JAVA', 'C:/Program Files/Android/Android Studio/jbr/bin/java.exe'); tmp = os.path.join(W, 'jpg'); os.makedirs(tmp, exist_ok=True)
for n in big:
    o = os.path.join(tmp, n + '.jpg')
    if not os.path.exists(o): subprocess.run([java, src, os.path.join(W, 'steamvr/backgrounds', n + '.png'), o, '4096'], check=True)
    files['/bg/' + n + '.jpg'] = read(o)
# our changes to Valve's pages: the same ones the test server makes
for port, pre in (('8801', ''), ('8802', '/vr')):
    for u, ps in patches.get(port, {}).items():
        t = files[pre + u].decode('utf-8')
        for a, b in ps:
            assert a in t, ('patch no longer fits', u, a[:60]); t = t.replace(a, b, 1)
        files[pre + u] = t.encode('utf-8')
for u in list(files):
    if u.endswith('.js'):
        b = files[u]
        if b'https://steamloopback.host/' in b: files[u] = b.replace(b'https://steamloopback.host/', b'/')
def page(u, tags): files[u] = files[u].replace(b'<head>', b'<head>' + ''.join('<script src="/__m/%s"></script>' % t for t in tags).encode(), 1)
page('/index.html', ('csdef.js', 'room.js', 'scene.js', 'steam.js', 'layers.js', 'files.js', 'metulas.js'))
for n in ('settings_desktop', 'systemui'): page('/vr/dashboard/%s.html' % n, ('vrdata.js', 'vr.js'))
for n in ('csdef.js', 'room.js', 'scene.js', 'steam.js', 'layers.js', 'files.js', 'metulas.js', 'vr.js', 'vrdata.js'): files['/__m/' + n] = read(os.path.join(BR, n))
head = bytearray(); data = io.BytesIO(); items = []; raw = 0
def pack(u):                                            # zlib lets other threads run, so this uses every core
    b = files[u]
    if re.search(r'\.(js|css|json|html|svg|ttf|txt|vdf|vrsettings)$', u):
        c = gzip.compress(b, 6, mtime=0)
        if len(c) < len(b) * .92: return c, 1
    return b, 0
names = sorted(files)
with concurrent.futures.ThreadPoolExecutor() as ex: packed = list(ex.map(pack, names))
same = {}                                               # the same file under two names is stored once
for u, (b, z) in zip(names, packed):
    raw += len(files[u]); k = hashlib.sha1(b).digest()
    if k not in same: same[k] = data.tell(); data.write(b)
    items.append((u.encode(), z, same[k], len(b)))
size = 8 + sum(2 + len(u) + 9 for u, _, _, _ in items)
with open(sys.argv[1], 'wb') as w:
    w.write(b'SUI1' + struct.pack('<I', len(items)))
    for u, z, o, n in items: w.write(struct.pack('<H', len(u)) + u + struct.pack('<BII', z, size + o, n))
    w.write(data.getvalue())
if '-v' in sys.argv:
    for n, u in sorted(((len(b), u) for u, (b, z) in zip(names, packed)), reverse=True)[:45]: print(n, u)
print(len(items), 'files,', raw // 1048576, 'MB, packed', os.path.getsize(sys.argv[1]) // 1048576, 'MB')
