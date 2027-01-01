#!/usr/bin/env bash
# Builds Metulas.apk from app/ using the Android SDK/NDK directly (no Gradle).
# The first run extracts everything it needs from the v44 firmware zip.
set -euo pipefail
export MSYS_NO_PATHCONV=1
ROOT="$(cd "$(dirname "$0")" && pwd -W)"
SDK="${ANDROID_SDK_ROOT:-$LOCALAPPDATA/Android/Sdk}"
NDK="${ANDROID_NDK_HOME:-}"
if [ -z "$NDK" ]; then
  for d in "$SDK"/ndk-dl/android-ndk-* "$SDK"/ndk/*; do
    if [ -x "$d/toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe" ]; then NDK="$d"; fi
  done
fi
[ -n "$NDK" ] || { echo "Android NDK not found (set ANDROID_NDK_HOME)"; exit 1; }
BT="$SDK/build-tools/36.0.0"
PLATFORM="$SDK/platforms/android-36.1/android.jar"
JBR="${JAVA_HOME:-C:/Program Files/Android/Android Studio/jbr}"
export JAVA_HOME="$JBR"
LLVM="$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin"
FIRMWARE="$ROOT/q2_44041400838600000.zip"
OXR="$ROOT/third_party/openxr"
OUT="$ROOT/build"
PY="python -I"
cd "$ROOT"

# ---- 1. v44 firmware -> assets (only when missing)
if [ ! -f app/assets/controllers/hand_poses.bin ]; then
  echo "== extracting v44 firmware"
  [ -f work44/img/system.img ] || $PY tools/payload_dump.py "$FIRMWARE" work44/img system
  $PY tools/ext4x.py work44/img/system.img extract work44/fs \
    /system/media/audio/ui/startup.wav /system/product/media/audio/ui /system/priv-app/VrShell/VrShell.apk \
    /system/priv-app/SystemResource/SystemResource.apk /system/priv-app/SystemUX/SystemUX.apk \
    /system/priv-app/ShellEnv/ShellEnv.apk /system/app/Horizon/Horizon.apk /system/app/VrHome/VrHome.apk /system/app/EnvironmentBubbles/EnvironmentBubbles.apk
  mkdir -p work44/ctrl work44/ex
  $PY - <<'PYEOF'
import zipfile, io
apk = zipfile.ZipFile('work44/fs/system/app/EnvironmentBubbles/EnvironmentBubbles.apk')
scene = zipfile.ZipFile(io.BytesIO(apk.read('assets/scene.zip')))
zipfile.ZipFile(io.BytesIO(scene.read('_WORLD_MODEL.gltf.ovrscene'))).extractall('work44/ex/bubbles')
env = zipfile.ZipFile('work44/fs/system/priv-app/ShellEnv/ShellEnv.apk')
av = zipfile.ZipFile(io.BytesIO(env.read('assets/OvrAvatar2Assets.zip')))
open('work44/ctrl/controller_rainier.glb.zst', 'wb').write(av.read('models/props/controllers/controller_rainier.glb.zst'))
PYEOF
  node -e "const z=require('zlib'),f=require('fs');f.writeFileSync('work44/ctrl/controller_rainier.glb',z.zstdDecompressSync(f.readFileSync('work44/ctrl/controller_rainier.glb.zst')))"
  $PY tools/convert_horizon_controller.py work44/fs/system/app/Horizon/Horizon.apk work44/ctrl/controller_rainier.glb work44/conv/controllers
  $PY tools/convert_hand_poses.py work44/fs/system/priv-app/VrShell/VrShell.apk work44/conv/controllers
  $PY tools/prepare_assets.py
fi

# ---- 1b. home environments (environment APKs in work/envs_in -> app/assets/env)
if [ ! -f app/assets/env/desert/scene.bin ]; then
  echo "== converting home environments"
  [ -d work44/ex/bubbles ] || $PY - <<'PYEOF'
import zipfile, io
apk = zipfile.ZipFile('work44/fs/system/app/EnvironmentBubbles/EnvironmentBubbles.apk')
scene = zipfile.ZipFile(io.BytesIO(apk.read('assets/scene.zip')))
zipfile.ZipFile(io.BytesIO(scene.read('_WORLD_MODEL.gltf.ovrscene'))).extractall('work44/ex/bubbles')
PYEOF
  $PY tools/prepare_envs.py work/envs_in work44/ex/bubbles work/envs_ex app/assets
fi

rm -rf "$OUT"; mkdir -p "$OUT"/{obj,lib/arm64-v8a,res,classes,apk}

# ---- 2. native library (hardened: hidden visibility, gc-sections, fully stripped)
echo "== native"
GLUE="$NDK/sources/android/native_app_glue"
"$LLVM/clang.exe" --target=aarch64-linux-android29 -c -O3 -fPIC -ffunction-sections -fdata-sections -I"$GLUE" "$GLUE/android_native_app_glue.c" -o "$OUT/obj/glue.o"
"$LLVM/clang++.exe" --target=aarch64-linux-android29 -c -O3 -fPIC -std=c++17 -fvisibility=hidden -fvisibility-inlines-hidden -ffunction-sections -fdata-sections \
  -Wall -Wno-unused-function -Wno-missing-field-initializers -I"$GLUE" -I"$OXR/prefab/modules/headers/include" app/cpp/main.cpp -o "$OUT/obj/main.o"
"$LLVM/clang++.exe" --target=aarch64-linux-android29 -shared -static-libstdc++ -o "$OUT/lib/arm64-v8a/libv40shell.so" \
  "$OUT/obj/main.o" "$OUT/obj/glue.o" -u ANativeActivity_onCreate -L"$OXR/jni/arm64-v8a" -lopenxr_loader \
  -landroid -llog -lEGL -lGLESv3 -ljnigraphics -Wl,--no-undefined -Wl,-z,max-page-size=16384 -Wl,--gc-sections -Wl,--strip-all -Wl,--exclude-libs,ALL
cp "$OXR/jni/arm64-v8a/libopenxr_loader.so" "$OUT/lib/arm64-v8a/"

# ---- 3. resources + manifest + assets (sounds/textures stored uncompressed)
echo "== resources"
"$BT/aapt2.exe" compile --dir app/res -o "$OUT/res/res.zip"
"$BT/aapt2.exe" compile --dir app/res_gen -o "$OUT/res/res_gen.zip"
"$BT/aapt2.exe" link -o "$OUT/apk/base.apk" -I "$PLATFORM" --manifest app/AndroidManifest.xml \
  -A app/assets -0 ogg -0 wav -0 ktx -0 bin --java build/gen "$OUT/res/res.zip" "$OUT/res/res_gen.zip"

# ---- 4. java -> R8 obfuscated & shrunk dex
echo "== java + R8"
"$JBR/bin/javac.exe" -g:none -nowarn -source 11 -target 11 -encoding UTF-8 -classpath "$PLATFORM" -d "$OUT/classes" \
  $(find app/java build/gen -name '*.java') > "$OUT/javac.log" 2>&1 \
  || { grep -v "bootstrap class path\|source value 11\|target value 11\|-Xlint:-options" "$OUT/javac.log"; exit 1; }
"$JBR/bin/java.exe" -Xmx1024m -cp "$BT/lib/d8.jar" com.android.tools.r8.R8 --release --min-api 29 --lib "$PLATFORM" \
  --pg-conf app/proguard-rules.pro --output "$OUT/apk" $(find build/classes -name '*.class')

# ---- 5. encrypt native assets (M4X1), assemble, align, sign
echo "== package (M4X1 encrypted native assets)"
$PY - "$OUT" <<'PYEOF'
import sys, zipfile, os, struct, hashlib
out = sys.argv[1]
MASK64 = (1 << 64) - 1

def encrypt_m4x1(rel_path: str, raw: bytes) -> bytes:
    h = 14695981039346656037
    for b in rel_path.encode('utf-8'):
        h = ((h ^ b) * 1099511628211) & MASK64
    salt = struct.unpack('<I', hashlib.sha256(rel_path.encode('utf-8')).digest()[:4])[0]
    st = (h ^ ((salt * 0x9E3779B97F4A7C15) & MASK64) ^ 0xA54FF53A5F1D36F1) & MASK64
    n = len(raw)
    ks = bytearray(n)
    i = 0
    while i + 8 <= n:
        st = (st + 0x9E3779B97F4A7C15) & MASK64
        z = st
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK64
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK64
        z = (z ^ (z >> 31)) & MASK64
        struct.pack_into('<Q', ks, i, z)
        i += 8
    if i < n:
        st = (st + 0x9E3779B97F4A7C15) & MASK64
        z = st
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK64
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK64
        z = (z ^ (z >> 31)) & MASK64
        rem = struct.pack('<Q', z)
        for k in range(n - i):
            ks[i + k] = rem[k]
    enc = (int.from_bytes(raw, 'little') ^ int.from_bytes(ks, 'little')).to_bytes(n, 'little')
    return b'M4X1' + struct.pack('<I', salt) + enc

src = zipfile.ZipFile(f'{out}/apk/base.apk')
z = zipfile.ZipFile(f'{out}/apk/unaligned.apk', 'w')
for i in src.infolist():   # keep stored entries (resources.arsc, audio, textures) stored
    data = src.read(i)
    if i.filename.startswith('assets/') and (i.filename.endswith('.av3') or i.filename.endswith('.bin') or i.filename.endswith('.ktx')):
        data = encrypt_m4x1(i.filename[len('assets/'):], data)
    z.writestr(zipfile.ZipInfo(i.filename, (2009, 1, 1, 0, 0, 0)), data, i.compress_type)
z.write(f'{out}/apk/classes.dex', 'classes.dex', zipfile.ZIP_DEFLATED)
for so in sorted(os.listdir(f'{out}/lib/arm64-v8a')):
    z.write(f'{out}/lib/arm64-v8a/{so}', f'lib/arm64-v8a/{so}', zipfile.ZIP_DEFLATED)
z.close()
PYEOF
"$BT/zipalign.exe" -P 16 -f 4 "$OUT/apk/unaligned.apk" "$OUT/apk/aligned.apk"
KS="$ROOT/tools/v44shell.keystore"
[ -f "$KS" ] || "$JBR/bin/keytool.exe" -genkeypair -keystore "$KS" -storepass v44shell -keypass v44shell \
  -alias v44shell -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=v44 Shell" >/dev/null 2>&1
"$BT/apksigner.bat" sign --ks "$KS" --ks-pass pass:v44shell --key-pass pass:v44shell --out "$ROOT/Metulas.apk" "$OUT/apk/aligned.apk"
rm -f "$ROOT/Metulas.apk.idsig"
"$BT/apksigner.bat" verify "$ROOT/Metulas.apk" && echo "== built $ROOT/Metulas.apk ($(du -h "$ROOT/Metulas.apk" | cut -f1))"
