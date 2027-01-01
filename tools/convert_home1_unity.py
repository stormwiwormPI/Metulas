"""Convert the official Oculus Home 1.0 (CV1, Oculus 1.7) HomeEnvironment Unity scene into a V40S v2 scene.bin + textures."""
import UnityPy, os, sys, struct, io, json
from UnityPy.helpers.MeshHelper import MeshHandler
import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
H1 = os.environ.get('HOME1_UNITY_DIR', os.path.join(ROOT, 'work', 'rift_fw', 'home1_unity'))
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'app', 'assets', 'env', 'home1')
os.makedirs(OUT, exist_ok=True)
env = UnityPy.load(os.path.join(H1, 'level0'), os.path.join(H1, 'sharedassets0.assets'))

def comps(go):
    for c in go.m_Component:
        try:
            yield (c.component if hasattr(c, 'component') else c[1]).deref()
        except Exception:
            pass

def qmat(q):
    x, y, z, w = q.x, q.y, q.z, q.w
    return np.array([[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)],
                     [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)],
                     [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]])

wcache = {}
def world_m(tr):
    if tr.path_id in wcache: return wcache[tr.path_id]
    d = tr.read()
    M = np.eye(4)
    M[:3, :3] = qmat(d.m_LocalRotation) * np.array([d.m_LocalScale.x, d.m_LocalScale.y, d.m_LocalScale.z])
    M[:3, 3] = [d.m_LocalPosition.x, d.m_LocalPosition.y, d.m_LocalPosition.z]
    if d.m_Father is not None and d.m_Father.path_id != 0:
        M = world_m(d.m_Father.deref()) @ M
    wcache[tr.path_id] = M
    return M

SKIP_TRANSFORM = ('Reflection Probe Bake', 'HOME_FX')
SKIP_MESH_WORDS = ('aoplane', 'ao_plane', 'emissive_plane', 'fx_', 'glass', 'probe')
SKIP_MAT_WORDS = ('ao_plane', 'emissive_plane', 'glass', 'scanner', 'bake')

def collect(tr, out, depth=0):
    d = tr.read()
    go = d.m_GameObject.deref().read()
    if go.m_Name in SKIP_TRANSFORM:
        return
    mr = mf = None
    for c in comps(go):
        if c.type.name == 'MeshRenderer': mr = c
        elif c.type.name == 'MeshFilter': mf = c
    if mr is not None and mf is not None:
        out.append((tr, go.m_Name, mr, mf))
    for ch in d.m_Children:
        collect(ch.deref(), out, depth + 1)

root = None
for o in env.objects:
    if o.type.name == 'GameObject':
        g = o.read()
        if g.m_Name == 'HomeEnvironment':
            for c in comps(g):
                if c.type.name == 'Transform': root = c
assert root is not None
items = []
collect(root, items)
print('renderers under HomeEnvironment:', len(items))

tex_names = {}
def tex_of(mat):
    """returns (texture object or None, color rgba, name)"""
    d = mat.read()
    tex = None
    col = [1, 1, 1, 1]
    envs = d.m_SavedProperties.m_TexEnvs
    items_ = envs.items() if isinstance(envs, dict) else envs
    for k, v in items_:
        key = k if isinstance(k, str) else getattr(k, 'name', str(k))
        if key == '_MainTex' and v.m_Texture.path_id != 0:
            tex = v.m_Texture.deref()
    cols = d.m_SavedProperties.m_Colors
    items_ = cols.items() if isinstance(cols, dict) else cols
    for k, v in items_:
        key = k if isinstance(k, str) else getattr(k, 'name', str(k))
        if key == '_Color':
            col = [v.r, v.g, v.b, v.a]
    return tex, col, d.m_Name

# group key -> data
groups = {}
tex_png = {}
used_tex = {}

def export_tex(tobj):
    pid = tobj.path_id
    if pid in used_tex: return used_tex[pid]
    t = tobj.read()
    try:
        im = t.image.convert('RGBA')
    except Exception as e:
        print('  tex fail', t.m_Name, e)
        used_tex[pid] = None
        return None
    cap = 1024 if im.width >= 2048 else 512
    if max(im.size) > cap:
        s = cap / max(im.size)
        im = im.resize((max(1, int(im.width * s)), max(1, int(im.height * s))), Image.LANCZOS)
    has_alpha = np.array(im)[:, :, 3].min() < 250
    name = f'{len(used_tex):03d}_{"".join(ch if ch.isalnum() else "_" for ch in t.m_Name)[:24]}'
    if has_alpha:
        name += '.png'
        im.save(os.path.join(OUT, name), 'PNG', optimize=True)
    else:
        name += '.jpg'
        im.convert('RGB').save(os.path.join(OUT, name), 'JPEG', quality=82, optimize=True)
    used_tex[pid] = (name, has_alpha)
    return used_tex[pid]

skipped = 0
for tr, name, mr, mf in items:
    mrd = mr.read()
    mfd = mf.read()
    if not mrd.m_Enabled or mfd.m_Mesh.path_id == 0:
        continue
    if any(w in name.lower() for w in SKIP_MESH_WORDS):
        skipped += 1
        continue
    mesh = mfd.m_Mesh.deref().read()
    if any(w in mesh.m_Name.lower() for w in SKIP_MESH_WORDS):
        skipped += 1
        continue
    try:
        h = MeshHandler(mesh); h.process()
        verts = np.array(h.m_Vertices, dtype=np.float32).reshape(-1, 3)
        uv = np.array(h.m_UV0, dtype=np.float32).reshape(-1, 2) if h.m_UV0 is not None and len(h.m_UV0) else np.zeros((len(verts), 2), np.float32)
        if len(uv) != len(verts):
            uv = np.zeros((len(verts), 2), np.float32)
        tri_lists = h.get_triangles()
    except Exception as e:
        print('mesh fail', mesh.m_Name, repr(e))
        continue
    W = world_m(tr)
    wv = (np.c_[verts, np.ones(len(verts), np.float32)] @ W.T)[:, :3]
    wv[:, 2] *= -1.0   # Unity (left-handed, +Z forward) -> right-handed, -Z forward
    flip = np.linalg.det(W[:3, :3]) < 0
    for si in range(len(tri_lists)):
        if si >= len(mrd.m_Materials): break
        mptr = mrd.m_Materials[si]
        if mptr.path_id == 0: continue
        try:
            tex, col, mname = tex_of(mptr.deref())
        except Exception as e:
            continue
        if any(w in mname.lower() for w in SKIP_MAT_WORDS):
            continue
        tris = np.array(tri_lists[si], dtype=np.uint32).reshape(-1, 3)
        if len(tris) < 1: continue
        if flip:
            tris = tris[:, [0, 2, 1]]
        key = (tex.path_id if tex is not None else -1, tuple(round(c, 2) for c in col), 'leav' in mname.lower() or 'vista_trees' in mname.lower())
        g = groups.setdefault(key, {'tex': tex, 'col': col, 'mask': key[2], 'v': [], 'i': [], 'n': 0, 'name': mname})
        used = np.unique(tris)
        remap = np.zeros(len(verts), dtype=np.uint32)
        remap[used] = np.arange(len(used), dtype=np.uint32) + g['n']
        v5 = np.c_[wv[used], uv[used]].astype(np.float32)
        g['v'].append(v5)
        g['i'].append(remap[tris].ravel())
        g['n'] += len(used)

print('skipped by name:', skipped, ' groups:', len(groups))
mats = []
prims = []
images = []
radius = 1.0
total_v = 0
for key, g in groups.items():
    img_idx = -1
    alpha = 0
    if g['tex'] is not None:
        r = export_tex(g['tex'])
        if r is not None:
            nm, has_a = r
            if nm not in images: images.append(nm)
            img_idx = images.index(nm)
            if g['mask'] and has_a: alpha = 2
    col = list(g['col'])
    if img_idx < 0 and g['tex'] is not None:
        try:
            tn = g['tex'].read().m_Name.lower()
        except Exception:
            tn = ''
        for kw, rgb in (('cherry', (0.42, 0.19, 0.11)), ('beech', (0.60, 0.40, 0.21)), ('planks', (0.50, 0.33, 0.19)),
                        ('leather', (0.16, 0.11, 0.09)), ('rust', (0.38, 0.25, 0.18)), ('aluminium', (0.70, 0.71, 0.74)),
                        ('bronze', (0.45, 0.34, 0.18)), ('painted_steel', (0.24, 0.26, 0.29)), ('concrete', (0.55, 0.55, 0.54)),
                        ('carpet', (0.34, 0.29, 0.26)), ('wood', (0.45, 0.30, 0.18)), ('metal', (0.45, 0.46, 0.48))):
            if kw in tn:
                col = [rgb[0] * col[0], rgb[1] * col[1], rgb[2] * col[2], col[3]]
                break
    mats.append((img_idx, alpha, col))
    v = np.concatenate(g['v']); i = np.concatenate(g['i'])
    radius = max(radius, float(np.linalg.norm(v[:, :3], axis=1).max()))
    prims.append((len(mats) - 1, v, i))
    total_v += len(v)
print('prims', len(prims), 'verts', total_v, 'images', len(images), 'radius', radius)

o = bytearray(b'V40S') + struct.pack('<If', 2, min(radius, 3200.0))
o += struct.pack('<I', 1)
o += struct.pack('<i3f4f3fii', -1, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 0, -1)
o += struct.pack('<I', 1)
o += struct.pack('<I', len(prims))
for mi, v, i in prims:
    o += struct.pack('<4I', mi, len(v), len(i), 0) + np.ascontiguousarray(v, dtype='<f4').tobytes() + np.ascontiguousarray(i, dtype='<u4').tobytes()
o += struct.pack('<I', len(mats))
for img, al, col in mats:
    o += struct.pack('<iI4f', img, al, *col)
o += struct.pack('<I', len(images))
for nm in images:
    b = nm.encode()
    o += struct.pack('<I', len(b)) + b
o += struct.pack('<I', 0)   # skins
o += struct.pack('<I', 0)   # channels
open(os.path.join(OUT, 'scene.bin'), 'wb').write(o)
tot = sum(os.path.getsize(os.path.join(OUT, f)) for f in os.listdir(OUT))
print('scene.bin %.1f MB, folder total %.1f MB' % (len(o) / 1e6, tot / 1e6))
