#!/usr/bin/env python3
"""Builds the Metulas APK from this folder -> Metulas-build.apk (test it, then rename it). There is one, for headsets and phones.

    py tools/make_release.py [--skip-native] [--skip-assets]

--skip-...      takes that part from the last run (work/build)

Takes anything it does not build itself (hand-tracking and controller libraries) from the existing Metulas.apk, and the signing
passwords from build_release.ps1. Needs the Android SDK (build-tools 36.0.0), Android Studio's Java, an NDK, and
work/steam_frame/steamos.pak (made by tools/steam_frame/make_ui.py).
"""
import glob, os, re, shutil, subprocess, sys, zipfile
from concurrent.futures import ThreadPoolExecutor
R = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); TOP = R; O = os.path.join(TOP, 'work', 'build')
SDK = os.environ.get('ANDROID_SDK_ROOT') or os.path.expandvars(r'%LOCALAPPDATA%\Android\Sdk'); BT = SDK + r'\build-tools\36.0.0'
JAVA = os.environ.get('METULAS_JAVA') or r'C:\Program Files\Android\Android Studio\jbr'; os.environ['JAVA_HOME'] = JAVA
J = JAVA + r'\bin\\'
for d in ('cls', 'gen', 'dex'): shutil.rmtree(os.path.join(O, d), ignore_errors=True); os.makedirs(os.path.join(O, d))
o = lambda *p: os.path.join(O, *p)

# the app compares its own number with the newest release: a forgotten one would offer the same update forever
ver = re.search(r'versionName="([^"]+)"', open(R + r'\app\AndroidManifest.xml', encoding='utf-8').read())[1]; tag = re.search(r'METULAS_RELEASE_TAG = "v([^"]+)"', open(R + r'\app\java\com\stormwiwormpi\metulas\Shell.java', encoding='utf-8').read())[1]
if ver != tag: sys.exit(f'AndroidManifest.xml says {ver}, METULAS_RELEASE_TAG in Shell.java says {tag}')

def run(*a, **k):
    r = subprocess.run(a, capture_output=True, text=True, **k)
    if r.returncode: sys.exit(f'{os.path.basename(a[0])} FAILED\n{(r.stdout + r.stderr)[-3000:]}')
    return r.stdout + r.stderr

# ---- the native part
if '--skip-native' not in sys.argv:
    ndk = os.environ.get('ANDROID_NDK_ROOT') or next(iter(sorted(glob.glob(SDK + r'\ndk\*'), reverse=True) + sorted(glob.glob(r'C:\Program Files\Unity\Hub\Editor\*\Editor\Data\PlaybackEngines\AndroidPlayer\NDK'), reverse=True)), None)
    if not ndk: sys.exit('No NDK found: set ANDROID_NDK_ROOT')
    L = ndk + r'\toolchains\llvm\prebuilt\windows-x86_64\bin\\'; G = ndk + r'\sources\android\native_app_glue'; X = R + r'\third_party\openxr'
    T = ['--target=aarch64-linux-android29', '-c', '-O3', '-fPIC', '-ffunction-sections', '-fdata-sections', '-I' + G]
    def shim():       # the menu library for games (GameHost.java)
        run(L + 'clang++.exe', '--target=aarch64-linux-android29', '-shared', '-O3', '-fPIC', '-std=c++17', '-fvisibility=hidden', '-fvisibility-inlines-hidden', '-ffunction-sections', '-fdata-sections', '-static-libstdc++', '-I' + X + r'\prefab\modules\headers\include',
            R + r'\app\cpp\xr_shim.cpp', '-o', R + r'\app\assets\shim\libopenxr_loader.so', '-llog', '-ldl', '-lGLESv3', '-lEGL', '-Wl,-soname,libopenxr_loader.so', '-Wl,-z,max-page-size=16384', '-Wl,--gc-sections', '-Wl,--strip-all', '-Wl,--exclude-libs,ALL')
    phone = lambda: run(sys.executable, R + r'\phone_vr\build.py', o('phone_vr'))       # what a VR game gets for a headset when Metulas runs on a phone
    more = ThreadPoolExecutor(2); jobs = [more.submit(shim), more.submit(phone)]
    run(L + 'clang.exe', *T, G + r'\android_native_app_glue.c', '-o', o('glue.o'))
    run(L + 'clang++.exe', *T, '-std=c++17', '-fvisibility=hidden', '-fvisibility-inlines-hidden', '-I' + X + r'\prefab\modules\headers\include', R + r'\app\cpp\main.cpp', '-o', o('main.o'))
    run(L + 'clang++.exe', '--target=aarch64-linux-android29', '-shared', '-static-libstdc++', '-o', o('libv40shell.so'), o('main.o'), o('glue.o'), '-u', 'ANativeActivity_onCreate', '-L' + X + r'\jni\arm64-v8a',
        '-lopenxr_loader', '-landroid', '-llog', '-lEGL', '-lGLESv3', '-ljnigraphics', '-Wl,--no-undefined', '-Wl,-z,max-page-size=16384', '-Wl,--gc-sections', '-Wl,--strip-all', '-Wl,--exclude-libs,ALL')
    for j in jobs: j.result()
    print('native', os.path.getsize(o('libv40shell.so')))
# ---- pictures, sounds, films, homes
if '--skip-assets' not in sys.argv:
    blender = next(iter(glob.glob(r'C:\Program Files (x86)\Steam\steamapps\common\Blender\*\python\bin\python.exe')), None)    # its Python has numpy, which makes packing fast
    run(blender or sys.executable, R + r'\tools\pack_assets.py', R + r'\app\assets', o('m.pak'))
    print('assets', os.path.getsize(o('m.pak')))
# ---- resources and manifest
P = sorted(glob.glob(SDK + r'\platforms\android-3*\android.jar'))[-1]; LIB = [R + r'\third_party\litert\litert.jar', R + r'\third_party\litert\litert-api.jar']; AA = BT + r'\aapt2.exe'
for d in ('res', 'res_gen'): run(AA, 'compile', '--dir', f'{R}\\app\\{d}', '-o', o(d + '.zip'))
run(AA, 'link', '-o', o('raw.apk'), '-I', P, '--manifest', R + r'\app\AndroidManifest.xml', '--java', o('gen'), o('res.zip'), o('res_gen.zip'))
run(AA, 'optimize', '--shorten-resource-paths', '-o', o('base.apk'), o('raw.apk'))
# ---- Java
src = [f for b in (R + r'\app\java', o('gen')) for f in glob.glob(b + r'\**\*.java', recursive=True)]
open(o('src.txt'), 'w').write('\n'.join('"%s"' % f.replace('\\', '/') for f in src))
run(J + 'javac.exe', '-g:none', '-nowarn', '-source', '11', '-target', '11', '-encoding', 'UTF-8', '-cp', ';'.join([P] + LIB), '-d', o('cls'), '@' + o('src.txt'))
run(J + 'jar.exe', 'cf', o('app.jar'), '-C', o('cls'), '.')
run(J + 'java.exe', '-Xmx2g', '-cp', BT + r'\lib\d8.jar', 'com.android.tools.r8.R8', '--release', '--min-api', '29', '--lib', P, '--pg-conf', R + r'\app\proguard-rules.pro', '--output', o('dex'), o('app.jar'), *LIB)
# ---- the app for 32-bit games, which Metulas installs when one is opened (GameHost.java)
print(run(sys.executable, R + r'\games32\build.py', o('games32'), o('app.jar')).strip())
# ---- together
new = {'lib/arm64-v8a/libv40shell.so': o('libv40shell.so'), 'assets/m.pak': o('m.pak')}
isres = lambda n: n in ('AndroidManifest.xml', 'resources.arsc') or n.startswith('res/')
ps = open(R + r'\tools\build_release.ps1', encoding='utf-8-sig').read(); pw, kp = (re.search(r'--%s pass:(\S+)' % k, ps).group(1) for k in ('ks-pass', 'key-pass'))
signer = (J + 'java.exe', '-jar', BT + r'\lib\apksigner.jar')
who = lambda f: re.findall(r'SHA-256 digest: (\w+)', run(*signer, 'verify', '--print-certs', f))[:1]

def pack():
    u, l = o('u.apk'), o('a.apk')
    with zipfile.ZipFile(R + r'\Metulas.apk') as a, zipfile.ZipFile(o('base.apk')) as b, zipfile.ZipFile(u, 'w') as z:
        for i in b.infolist():
            zi = zipfile.ZipInfo(i.filename, (2009, 1, 1, 0, 0, 0)); zi.compress_type = i.compress_type; z.writestr(zi, b.read(i))
        for i in a.infolist():
            if i.filename.startswith('META-INF/') or isres(i.filename) or i.filename == 'assets/steamos.pak': continue
            if i.filename.endswith('libovrplatformloader.so'): continue      # Meta's library closes the app when the headset's own part is missing or old
            zi = zipfile.ZipInfo(i.filename, (2009, 1, 1, 0, 0, 0)); zi.compress_type = i.compress_type
            if i.filename == 'classes.dex': z.write(o('dex', 'classes.dex'), 'classes.dex', zipfile.ZIP_DEFLATED)
            elif i.filename in new: z.write(new[i.filename], i.filename, i.compress_type)
            else:
                with a.open(i) as f, z.open(zi, 'w') as t: shutil.copyfileobj(f, t, 1 << 20)
        z.write(os.path.join(TOP, 'work', 'steam_frame', 'steamos.pak'), 'assets/steamos.pak', zipfile.ZIP_STORED)
        z.write(o('games32', 'games32.apk'), 'assets/games32.apk', zipfile.ZIP_STORED)
        for n in ('libmetulas_xr.so', 'libmetulas_menu.so'): z.write(o('phone_vr', n), 'lib/arm64-v8a/' + n, zipfile.ZIP_DEFLATED)
    run(BT + r'\zipalign.exe', '-P', '16', '-f', '4', u, l); os.remove(u)
    out = R + r'\Metulas-build.apk'
    run(*signer, 'sign', '--ks', TOP + r'\tools\v44shell.keystore', '--ks-pass', 'pass:' + pw, '--key-pass', 'pass:' + kp, '--v4-signing-enabled', 'false', '--out', out, l); os.remove(l)
    return f'{os.path.basename(out)} {os.path.getsize(out)} bytes, same signer as Metulas.apk: {who(out) == who(R + chr(92) + "Metulas.apk")}'
print(pack())
