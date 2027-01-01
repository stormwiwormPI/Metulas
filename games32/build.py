#!/usr/bin/env python3
"""Builds the app for 32-bit games that Metulas carries in its own APK (assets/games32.apk).
    py games32/build.py <out folder> <classes of Metulas, jar>
Its code is Metulas' own GameHost, cut down to what a game needs; its one library is the menu, compiled with 32 bits."""
import glob, os, re, subprocess, sys, zipfile
D = os.path.dirname(os.path.abspath(__file__)); R = os.path.dirname(D); TOP = R; O, JAR = os.path.abspath(sys.argv[1]), sys.argv[2]
SDK = os.environ.get('ANDROID_SDK_ROOT') or os.path.expandvars(r'%LOCALAPPDATA%\Android\Sdk'); JAVA = os.environ.get('METULAS_JAVA') or r'C:\Program Files\Android\Android Studio\jbr'; BT = SDK + r'\build-tools\36.0.0'
ndk = os.environ.get('ANDROID_NDK_ROOT') or next(iter(sorted(glob.glob(SDK + r'\ndk\*'), reverse=True) + sorted(glob.glob(r'C:\Program Files\Unity\Hub\Editor\*\Editor\Data\PlaybackEngines\AndroidPlayer\NDK'), reverse=True)), None)
P = sorted(glob.glob(SDK + r'\platforms\android-3*\android.jar'))[-1]; os.makedirs(O + r'\dex', exist_ok=True); o = lambda *p: os.path.join(O, *p); J = JAVA + r'\bin\\'

def run(*a):
    r = subprocess.run(a, capture_output=True, text=True)
    if r.returncode: sys.exit(f'{os.path.basename(a[0])} FAILED\n{(r.stdout + r.stderr)[-5000:]}')
    return r.stdout + r.stderr

so = o('libmetulas_menu.so'); srcs = glob.glob(R + r'\app\cpp\*')
if not os.path.exists(so) or os.path.getmtime(so) < max(map(os.path.getmtime, srcs)):
    run(ndk + r'\toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe', '--target=armv7a-linux-androideabi29', '-shared', '-O3', '-fPIC', '-std=c++17', '-fvisibility=hidden', '-fvisibility-inlines-hidden', '-ffunction-sections', '-fdata-sections',
        '-static-libstdc++', '-w', '-I' + R + r'\third_party\openxr\prefab\modules\headers\include', R + r'\app\cpp\xr_shim.cpp', '-o', so, '-llog', '-ldl', '-lGLESv3', '-lEGL', '-Wl,-soname,libopenxr_loader.so',
        '-Wl,--gc-sections', '-Wl,--strip-all', '-Wl,--exclude-libs,ALL')
open(o('keep.pro'), 'w').write('''-dontobfuscate
-dontwarn **
-keep class com.stormwiwormpi.metulas.HostStart { *; }
-keep class com.stormwiwormpi.metulas.HostActivity { *; }
-keep class com.stormwiwormpi.metulas.GameHost$Ctx { *; }
-keep class com.stormwiwormpi.metulas.GameHost$Starter { *; }
''')
run(J + 'java.exe', '-Xmx1g', '-cp', BT + r'\lib\d8.jar', 'com.android.tools.r8.R8', '--release', '--min-api', '29', '--lib', P, '--pg-conf', o('keep.pro'), '--output', o('dex'), JAR, R + r'\third_party\litert\litert.jar', R + r'\third_party\litert\litert-api.jar')
m = open(D + r'\AndroidManifest.xml', encoding='utf-8').read(); ver = re.search(r'versionCode="(\d+)"', open(R + r'\app\AndroidManifest.xml', encoding='utf-8').read())[1]
m = re.sub(r'versionCode="\d+"', f'versionCode="{ver}"', m, count=1)          # always the same as Metulas': a new Metulas brings a new one
open(o('AndroidManifest.xml'), 'w', encoding='utf-8').write(m)
run(BT + r'\aapt2.exe', 'link', '-o', o('base.apk'), '-I', P, '--manifest', o('AndroidManifest.xml'))
with zipfile.ZipFile(o('base.apk'), 'a') as z: z.write(o('dex', 'classes.dex'), 'classes.dex', zipfile.ZIP_DEFLATED); z.write(so, 'lib/armeabi-v7a/libmetulas_menu.so', zipfile.ZIP_DEFLATED)
run(BT + r'\zipalign.exe', '-f', '4', o('base.apk'), o('al.apk'))
ps = open(R + r'\tools\build_release.ps1', encoding='utf-8-sig').read(); pw, kp = (re.search(r'--%s pass:(\S+)' % k, ps).group(1) for k in ('ks-pass', 'key-pass'))
out = o('games32.apk')
run(J + 'java.exe', '-jar', BT + r'\lib\apksigner.jar', 'sign', '--ks', TOP + r'\tools\v44shell.keystore', '--ks-pass', 'pass:' + pw, '--key-pass', 'pass:' + kp, '--v4-signing-enabled', 'false', '--out', out, o('al.apk'))
print(os.path.basename(out), os.path.getsize(out), 'dex', os.path.getsize(o('dex', 'classes.dex')))
