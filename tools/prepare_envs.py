"""Unpacks the Oculus home environment APKs and converts each into app/assets/env/<id>/ (scene.bin v2, KTX textures,
ambient.ogg when the environment has a real background loop).
Usage: python prepare_envs.py <dir with environment APKs> <bubbles scene dir> <work dir> <app assets dir>"""
import io, os, shutil, subprocess, sys, zipfile

src_dir, bubbles_dir, work, assets = sys.argv[1:5]
HERE = os.path.dirname(os.path.abspath(__file__))
# package name inside the APK -> asset id (order and names match Shell.ENVS / main.cpp ENV_DIRS)
IDS = {
    'com.environment.winterloft': 'winterlodge',
    'com.environment.oculusoriginaldesert': 'desert',
    'com.oculus.environment.prod.japan': 'ryokan',
    'com.oculus.environment.prod.dome': 'dome',
    'com.environment.spacestation': 'spacestation',
    'com.environment.cyberhome': 'cybercity',
}


def package_of(apk):
    m = apk.read('AndroidManifest.xml').decode('utf-16le', 'ignore')
    for key in IDS:
        if key in m:
            return key
    return None


def convert(scene_dir, out_id, ogg):
    out = os.path.join(assets, 'env', out_id)
    shutil.rmtree(out, ignore_errors=True)
    subprocess.check_call([sys.executable, '-I', os.path.join(HERE, 'convert_env2.py'), scene_dir, out])
    if ogg is not None and len(ogg) > 64 * 1024:   # the Cyber City / Space Station loops are silent placeholders
        open(os.path.join(out, 'ambient.ogg'), 'wb').write(ogg)


done = set()
for name in sorted(os.listdir(src_dir)):
    if not name.endswith('.apk'):
        continue
    try:
        apk = zipfile.ZipFile(os.path.join(src_dir, name))
        pkg = package_of(apk)
        if pkg is None or 'assets/scene.zip' not in apk.namelist():
            continue
        scene = zipfile.ZipFile(io.BytesIO(apk.read('assets/scene.zip')))
    except zipfile.BadZipFile:
        print('skipping damaged', name)
        continue
    out_id = IDS[pkg]
    ex = os.path.join(work, out_id)
    shutil.rmtree(ex, ignore_errors=True)
    zipfile.ZipFile(io.BytesIO(scene.read('_WORLD_MODEL.gltf.ovrscene'))).extractall(ex)
    ogg = scene.read('_BACKGROUND_LOOP.ogg') if '_BACKGROUND_LOOP.ogg' in scene.namelist() else None
    convert(ex, out_id, ogg)
    done.add(out_id)

convert(bubbles_dir, 'bubbles', None)
print('environments:', ', '.join(sorted(done | {'bubbles'})))
missing = set(IDS.values()) - done
if missing:
    print('missing environment APKs for:', ', '.join(sorted(missing)))
