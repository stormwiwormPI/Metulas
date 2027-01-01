# Hardened Metulas release build for Windows PowerShell 5.1 (same pipeline as build.sh):
# stripped hidden-visibility native lib, javac -g:none + R8, M4X1-encrypted native assets, zipalign 16K, signed.
param([switch]$Install)
$ErrorActionPreference = 'Continue'
$ROOT = (Resolve-Path "$PSScriptRoot\..").Path
$SDK = "$env:LOCALAPPDATA\Android\Sdk"
$NDK = "$SDK\ndk\27.2.12479018"
$BT = "$SDK\build-tools\36.0.0"
$PLATFORM = "$SDK\platforms\android-36.1\android.jar"
$JBR = if ($env:JAVA_HOME) { $env:JAVA_HOME } else { "C:\Program Files\Android\Android Studio\jbr" }
$env:JAVA_HOME = $JBR
$env:PATH = "$JBR\bin;$env:PATH"
$LLVM = "$NDK\toolchains\llvm\prebuilt\windows-x86_64\bin"
$OXR = "$ROOT\third_party\openxr"
$OUT = "$ROOT\build"
$GLUE = "$NDK\sources\android\native_app_glue"
function Fail($m) { Write-Host "BUILD FAILED: $m"; exit 1 }

Set-Location $ROOT
if (Test-Path $OUT) { Remove-Item -Recurse -Force $OUT }
New-Item -ItemType Directory -Force "$OUT\obj", "$OUT\lib\arm64-v8a", "$OUT\res", "$OUT\classes", "$OUT\apk", "$OUT\gen" | Out-Null

Write-Host "== native"
& "$LLVM\clang.exe" --target=aarch64-linux-android29 -c -O3 -fPIC -ffunction-sections -fdata-sections "-I$GLUE" "$GLUE\android_native_app_glue.c" -o "$OUT\obj\glue.o"
if ($LASTEXITCODE -ne 0) { Fail "glue.c" }
& "$LLVM\clang++.exe" --target=aarch64-linux-android29 -c -O3 -fPIC -std=c++17 -fvisibility=hidden -fvisibility-inlines-hidden -ffunction-sections -fdata-sections -Wall -Wno-unused-function -Wno-missing-field-initializers "-I$GLUE" "-I$OXR\prefab\modules\headers\include" "app\cpp\main.cpp" -o "$OUT\obj\main.o"
if ($LASTEXITCODE -ne 0) { Fail "main.cpp" }
& "$LLVM\clang++.exe" --target=aarch64-linux-android29 -shared -static-libstdc++ -o "$OUT\lib\arm64-v8a\libv40shell.so" "$OUT\obj\main.o" "$OUT\obj\glue.o" -u ANativeActivity_onCreate "-L$OXR\jni\arm64-v8a" -lopenxr_loader -landroid -llog -lEGL -lGLESv3 -ljnigraphics "-Wl,--no-undefined" "-Wl,-z,max-page-size=16384" "-Wl,--gc-sections" "-Wl,--strip-all" "-Wl,--exclude-libs,ALL"
if ($LASTEXITCODE -ne 0) { Fail "link" }
Copy-Item "$OXR\jni\arm64-v8a\libopenxr_loader.so" "$OUT\lib\arm64-v8a\"
$litertSo = "$ROOT\third_party\litert\arm64-v8a\libtensorflowlite_jni.so"
if (Test-Path $litertSo) { Copy-Item $litertSo "$OUT\lib\arm64-v8a\" }
New-Item -ItemType Directory -Force "$ROOT\app\assets\shim" | Out-Null
& "$LLVM\clang++.exe" --target=aarch64-linux-android29 -shared -O3 -fPIC -std=c++17 -fvisibility=hidden -fvisibility-inlines-hidden -ffunction-sections -fdata-sections -static-libstdc++ "-I$OXR\prefab\modules\headers\include" "app\cpp\xr_shim.cpp" -o "$ROOT\app\assets\shim\libopenxr_loader.so" -llog -ldl -lGLESv3 -lEGL "-Wl,-soname,libopenxr_loader.so" "-Wl,-z,max-page-size=16384" "-Wl,--gc-sections" "-Wl,--strip-all" "-Wl,--exclude-libs,ALL"
if ($LASTEXITCODE -ne 0) { Fail "xr_shim.cpp (arm64-v8a)" }

Write-Host "== resources"
& "$BT\aapt2.exe" compile --dir "app\res" -o "$OUT\res\res.zip"
if ($LASTEXITCODE -ne 0) { Fail "aapt2 compile res" }
& "$BT\aapt2.exe" compile --dir "app\res_gen" -o "$OUT\res\res_gen.zip"
if ($LASTEXITCODE -ne 0) { Fail "aapt2 compile res_gen" }
& "$BT\aapt2.exe" link -o "$OUT\apk\base_raw.apk" -I "$PLATFORM" --manifest "app\AndroidManifest.xml" -A "app\assets" -0 pak -0 ogg -0 wav -0 mp3 -0 ktx -0 bin -0 tflite --java "$OUT\gen" "$OUT\res\res.zip" "$OUT\res\res_gen.zip"
if ($LASTEXITCODE -ne 0) { Fail "aapt2 link" }
& "$BT\aapt2.exe" optimize --shorten-resource-paths -o "$OUT\apk\base.apk" "$OUT\apk\base_raw.apk"
if ($LASTEXITCODE -ne 0) { Fail "aapt2 optimize" }

Write-Host "== java + R8"
$litertJars = @("$ROOT\third_party\litert\litert.jar", "$ROOT\third_party\litert\litert-api.jar") | Where-Object { Test-Path $_ }
$javacCp = (@($PLATFORM) + $litertJars) -join ";"
$javaFiles = @(Get-ChildItem -Path "app\java", "$OUT\gen" -Recurse -Filter "*.java" | ForEach-Object { $_.FullName })
$jlog = "$OUT\javac.log"
$p = Start-Process -FilePath "$JBR\bin\javac.exe" -ArgumentList (@("-g:none", "-nowarn", "-source", "11", "-target", "11", "-encoding", "UTF-8", "-classpath", "`"$javacCp`"", "-d", "`"$OUT\classes`"") + ($javaFiles | ForEach-Object { "`"$_`"" })) -NoNewWindow -Wait -PassThru -RedirectStandardError $jlog
Get-Content $jlog | Where-Object { $_ -notmatch 'bootstrap class path|source value 11|target value 11|Xlint:-options|^Note:' } | ForEach-Object { Write-Host $_ }
if ($p.ExitCode -ne 0) { Fail "javac" }
$classFiles = @(Get-ChildItem -Path "$OUT\classes" -Recurse -Filter "*.class" | ForEach-Object { $_.FullName })
$r8Inputs = $classFiles + $litertJars
& "$JBR\bin\java.exe" -Xmx1024m -cp "$BT\lib\d8.jar" com.android.tools.r8.R8 --release --min-api 29 --lib "$PLATFORM" --pg-conf "app\proguard-rules.pro" --output "$OUT\apk" @r8Inputs 2>&1 | Out-Null
if (-not (Test-Path "$OUT\apk\classes.dex")) { Fail "R8" }

Write-Host "== package (M4P1 single encrypted container)"
$py = @'
import sys, zipfile, os, struct, hashlib, array
out = sys.argv[1]
MASK64 = (1 << 64) - 1

def fnv1a64(rel_path):
    h = 14695981039346656037
    for b in rel_path.encode('utf-8'):
        h = ((h ^ b) * 1099511628211) & MASK64
    return h

def xor_stream(raw, seed):
    st = seed & MASK64
    n = len(raw)
    n8 = n // 8
    out_b = bytearray(n)
    if n8:
        a = array.array('Q')
        a.frombytes(raw[:n8 * 8])
        for idx in range(n8):
            st = (st + 0x9E3779B97F4A7C15) & MASK64
            z = st
            z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK64
            z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK64
            a[idx] ^= (z ^ (z >> 31)) & MASK64
        out_b[:n8 * 8] = a.tobytes()
    rem = n - n8 * 8
    if rem:
        st = (st + 0x9E3779B97F4A7C15) & MASK64
        z = st
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & MASK64
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & MASK64
        zb = struct.pack('<Q', (z ^ (z >> 31)) & MASK64)
        base = n8 * 8
        for k in range(rem):
            out_b[base + k] = raw[base + k] ^ zb[k]
    return bytes(out_b)

src = zipfile.ZipFile(f'{out}/apk/base.apk')
z = zipfile.ZipFile(f'{out}/apk/unaligned.apk', 'w')

# Collect 100% of assets/* into ONE opaque encrypted container (assets/m.pak) with ZERO plain-text filenames!
pak_items = []
seen_hashes = set()
for i in src.infolist():
    data = src.read(i)
    if i.filename.startswith('assets/'):
        rel = i.filename[len('assets/'):]
        if not rel or rel.endswith('/'):
            continue
        h = fnv1a64(rel)
        if h in seen_hashes:
            raise RuntimeError(f'Hash collision for {rel}')
        seen_hashes.add(h)
        salt = struct.unpack('<I', hashlib.sha256(rel.encode('utf-8')).digest()[:4])[0]
        seed = (h ^ ((salt * 0x9E3779B97F4A7C15) & MASK64) ^ 0xA54FF53A5F1D36F1) & MASK64
        enc = xor_stream(data, seed)
        pak_items.append((h, salt, enc))
    else:
        z.writestr(zipfile.ZipInfo(i.filename, (2009, 1, 1, 0, 0, 0)), data, i.compress_type)

pak_items.sort(key=lambda t: t[0])
count = len(pak_items)
toc_salt = 0x7A4E91C3
header_len = 16
toc_len = count * 24
cur_off = header_len + toc_len
toc_raw = bytearray(toc_len)
for idx, (h, salt, enc) in enumerate(pak_items):
    struct.pack_into('<QQII', toc_raw, idx * 24, h, cur_off, len(enc), salt)
    cur_off += len(enc)

toc_seed = (0x51A7F3C9D2E8B401 ^ ((toc_salt * 0x9E3779B97F4A7C15) & MASK64)) & MASK64
toc_enc = xor_stream(bytes(toc_raw), toc_seed)

pak_path = f'{out}/apk/m.pak'
with open(pak_path, 'wb') as pf:
    pf.write(struct.pack('<4sIII', b'M4P1', count, toc_salt, 0))
    pf.write(toc_enc)
    for _, _, enc in pak_items:
        pf.write(enc)

# Store m.pak UNCOMPRESSED (ZIP_STORED) so both Java openFd() and C++ AAsset_openFileDescriptor() pread() in O(1)!
zi_pak = zipfile.ZipInfo('assets/m.pak', (2009, 1, 1, 0, 0, 0))
zi_pak.compress_type = zipfile.ZIP_STORED
with open(pak_path, 'rb') as pf:
    z.writestr(zi_pak, pf.read(), zipfile.ZIP_STORED)
print(f'M4P1 packed & encrypted {count} assets into single opaque assets/m.pak ({os.path.getsize(pak_path)} bytes)')

z.write(f'{out}/apk/classes.dex', 'classes.dex', zipfile.ZIP_DEFLATED)
for so in sorted(os.listdir(f'{out}/lib/arm64-v8a')):
    z.write(f'{out}/lib/arm64-v8a/{so}', f'lib/arm64-v8a/{so}', zipfile.ZIP_DEFLATED)
z.close()
'@
$py | python -I - "$OUT"
if ($LASTEXITCODE -ne 0) { Fail "package" }

Write-Host "== align + sign"
& "$BT\zipalign.exe" -P 16 -f 4 "$OUT\apk\unaligned.apk" "$OUT\apk\aligned.apk"
if ($LASTEXITCODE -ne 0) { Fail "zipalign" }
$KS = Join-Path $ROOT "tools\v44shell.keystore"
if (-not (Test-Path $KS)) {
    & "$JBR\bin\keytool.exe" -genkeypair -keystore $KS -storepass v44shell -keypass v44shell -alias v44shell -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Metulas Local" | Out-Null
}
& "$BT\apksigner.bat" sign --ks "$KS" --ks-pass pass:v44shell --key-pass pass:v44shell --out "$ROOT\Metulas.apk" "$OUT\apk\aligned.apk"
if ($LASTEXITCODE -ne 0) { Fail "apksigner sign" }
Remove-Item -Force -ErrorAction SilentlyContinue "$ROOT\Metulas.apk.idsig"
& "$BT\apksigner.bat" verify "$ROOT\Metulas.apk"
if ($LASTEXITCODE -ne 0) { Fail "apksigner verify" }
& "$BT\aapt2.exe" dump badging "$ROOT\Metulas.apk" | Select-Object -First 1
Remove-Item -Recurse -Force $OUT
$fi = Get-Item "$ROOT\Metulas.apk"
Write-Host "BUILT OK: $($fi.FullName) ($($fi.Length) bytes)"
$sha = (Get-FileHash "$ROOT\Metulas.apk" -Algorithm SHA256).Hash.ToLower()
Write-Host "sha256:$sha"
if ($Install) {
    $adb = "$SDK\platform-tools\adb.exe"
    $devs = & $adb devices | Where-Object { $_ -match "\tdevice$" }
    if ($devs) { & $adb install -r "$ROOT\Metulas.apk" } else { Write-Host "No headset connected via ADB." }
}
