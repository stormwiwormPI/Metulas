#!/usr/bin/env python3
"""Builds the phone's VR runtime: GameView -> dex -> cpp/gameview_dex.h, then libmetulas_xr.so.   py phone_vr/build.py [out folder]"""
import glob, os, shutil, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
D = os.path.dirname(os.path.abspath(__file__)); R = os.path.dirname(D); TOP = R; O = sys.argv[1] if len(sys.argv) > 1 else os.path.join(TOP, 'work', 'phone_vr')
SDK = os.environ.get('ANDROID_SDK_ROOT') or os.path.expandvars(r'%LOCALAPPDATA%\Android\Sdk'); JAVA = os.environ.get('METULAS_JAVA') or r'C:\Program Files\Android\Android Studio\jbr'
ndk = os.environ.get('ANDROID_NDK_ROOT') or next(iter(sorted(glob.glob(SDK + r'\ndk\*'), reverse=True) + sorted(glob.glob(r'C:\Program Files\Unity\Hub\Editor\*\Editor\Data\PlaybackEngines\AndroidPlayer\NDK'), reverse=True)), None)
P = sorted(glob.glob(SDK + r'\platforms\android-*\android.jar'))[-1]

def run(*a):
    r = subprocess.run(a, capture_output=True, text=True)
    if r.returncode: sys.exit(f'{os.path.basename(a[0])} FAILED\n{(r.stdout + r.stderr)[-6000:]}')
    return r.stdout + r.stderr

c = os.path.join(O, 'cls'); shutil.rmtree(c, ignore_errors=True); os.makedirs(c)
run(JAVA + r'\bin\javac.exe', '-nowarn', '-source', '11', '-target', '11', '-encoding', 'UTF-8', '-cp', P, '-d', c, *glob.glob(D + r'\java\com\stormwiwormpi\metulas\vr\*.java'))
run(JAVA + r'\bin\java.exe', '-cp', SDK + r'\build-tools\36.0.0\lib\d8.jar', 'com.android.tools.r8.D8', '--release', '--min-api', '29', '--lib', P, '--output', O, *glob.glob(c + r'\com\stormwiwormpi\metulas\vr\*.class'))
b = open(os.path.join(O, 'classes.dex'), 'rb').read(); h = os.path.join(D, 'cpp', 'gameview_dex.h')
t = '// made by build.py from GameView.java\n#pragma once\nalignas(8) static const unsigned char GAMEVIEW_DEX[] = {' + ','.join(map(str, b)) + '};\n'
if not os.path.exists(h) or open(h).read() != t: open(h, 'w', newline='\n').write(t)
jobs = []; DEFS = os.environ.get('METULAS_VR_DEFS', '').split()      # -DFAKE_HEADSET: the phone's system plays a headset's, to test that side
jobs.append((ndk + r'\toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe', '--target=aarch64-linux-android29', '-shared', '-O2', '-fPIC', '-std=c++17', '-fvisibility=hidden', '-fvisibility-inlines-hidden', '-ffunction-sections', '-fdata-sections', '-static-libstdc++',
    '-Wall', '-Wno-unused-function', '-Wno-missing-field-initializers', '-Wno-misleading-indentation', '-I' + R + r'\third_party\openxr\prefab\modules\headers\include', os.path.join(D, 'cpp', 'phone_xr.cpp'), '-o', os.path.join(O, 'libmetulas_xr.so'),
    '-llog', '-landroid', '-lEGL', '-lGLESv3', '-lvulkan', '-Wl,-soname,libmetulas_xr.so', '-Wl,-z,max-page-size=16384', '-Wl,--gc-sections', '-Wl,--strip-all', '-Wl,--no-undefined', '-Wl,--exclude-libs,ALL'))
# the menu over the game, in front of it: the same source as in patched games
jobs.append((ndk + r'\toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe', '--target=aarch64-linux-android29', '-DMETULAS_RUNTIME', *DEFS, '-shared', '-O3', '-fPIC', '-std=c++17', '-fvisibility=hidden', '-fvisibility-inlines-hidden', '-ffunction-sections', '-fdata-sections',
    '-static-libstdc++', '-w', '-I' + R + r'\third_party\openxr\prefab\modules\headers\include', R + r'\app\cpp\xr_shim.cpp', '-o', os.path.join(O, 'libmetulas_menu.so'), '-llog', '-ldl', '-lGLESv3', '-lEGL', '-Wl,-soname,libmetulas_menu.so',
    '-Wl,-Bsymbolic', '-Wl,-z,max-page-size=16384', '-Wl,--gc-sections', '-Wl,--strip-all', '-Wl,--exclude-libs,ALL'))
list(ThreadPoolExecutor(2).map(lambda a: run(*a), jobs))
print('libmetulas_menu.so', os.path.getsize(os.path.join(O, 'libmetulas_menu.so')), '| libmetulas_xr.so', os.path.getsize(os.path.join(O, 'libmetulas_xr.so')), '| dex', len(b))
