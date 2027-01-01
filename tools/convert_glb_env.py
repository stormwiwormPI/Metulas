"""Convert an official Oculus Home 2.0 GLB (cafe.glb / theater.glb) into clean V40S v2 scene.bin + baked textures.
Fixes:
- Skips Unreal shadebox / NoNav blocker cubes
- Separates TEXCOORD_0 (tiling albedo) from TEXCOORD_1 (baked Unreal lightmaps!) so lightmaps never stretch/glitch across walls
- For Oculus Home 2.0 template slots (OCULUS_FLOOR / OCULUS_WALL / OCULUS_CEILING), combines authentic architectural materials
  with the real baked TEXCOORD_1 Unreal lightmap so ambient occlusion and lighting match the real rooms
- Makes cafe glass cleanly translucent + adds a sunlit outdoor sky dome
- Places user spawn in the open center of each room facing the main architectural view
"""
import sys, os, json, struct, io, math
import numpy as np
from PIL import Image, ImageFilter

src_glb, out_dir = sys.argv[1], sys.argv[2]
os.makedirs(out_dir, exist_ok=True)
for fn in os.listdir(out_dir):
    if fn.startswith(('tex_', 'baked_', 'sky')) or fn == 'scene.bin':
        os.remove(os.path.join(out_dir, fn))

raw = open(src_glb, 'rb').read()
magic, ver, length = struct.unpack_from('<4sII', raw, 0)
assert magic == b'glTF' and ver == 2, f'Not GLB v2: {magic} {ver}'
pos = 12
g = None
buf = b''
while pos + 8 <= len(raw):
    clen, ctype = struct.unpack_from('<I4s', raw, pos)
    pos += 8
    cdata = raw[pos:pos + clen]
    pos += clen
    if ctype == b'JSON':
        g = json.loads(cdata.decode('utf-8'))
    elif ctype == b'BIN\x00':
        buf = cdata

CT = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
NC = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4, 'MAT4': 16}
NORM = {np.uint8: 255., np.uint16: 65535., np.int8: 127., np.int16: 32767.}

def acc(i):
    a = g['accessors'][i]
    bv = g['bufferViews'][a['bufferView']]
    dt = CT[a['componentType']]
    n = NC[a['type']]
    isz = np.dtype(dt).itemsize
    stride = bv.get('byteStride') or isz * n
    base = bv.get('byteOffset', 0) + a.get('byteOffset', 0)
    arr = np.ndarray((a['count'], n), dtype=dt, buffer=buf, offset=base, strides=(stride, isz)).astype(np.float32)
    if a.get('normalized'):
        arr = np.maximum(arr / NORM[dt], -1.0)
    return arr

def decompose(m):
    m = np.array(m, dtype=np.float64).reshape(4, 4).T
    t = m[:3, 3]
    s = np.linalg.norm(m[:3, :3], axis=0)
    r = m[:3, :3] / np.where(s == 0, 1, s)
    if np.linalg.det(r) < 0:
        s[0] = -s[0]; r[:, 0] = -r[:, 0]
    w = np.sqrt(max(0, 1 + r[0, 0] + r[1, 1] + r[2, 2])) / 2
    x = np.sqrt(max(0, 1 + r[0, 0] - r[1, 1] - r[2, 2])) / 2
    y = np.sqrt(max(0, 1 - r[0, 0] + r[1, 1] - r[2, 2])) / 2
    z = np.sqrt(max(0, 1 - r[0, 0] - r[1, 1] + r[2, 2])) / 2
    x = np.copysign(x, r[2, 1] - r[1, 2]); y = np.copysign(y, r[0, 2] - r[2, 0]); z = np.copysign(z, r[1, 0] - r[0, 1])
    return list(t), [x, y, z, w], list(s)

def load_img(img_idx, max_sz=1024):
    im = g['images'][img_idx]
    bv = g['bufferViews'][im['bufferView']]
    ib = buf[bv.get('byteOffset', 0):bv.get('byteOffset', 0) + bv['byteLength']]
    pil = Image.open(io.BytesIO(ib)).convert('RGBA')
    if max(pil.size) > max_sz:
        s = float(max_sz) / max(pil.size)
        pil = pil.resize((max(1, int(pil.width * s)), max(1, int(pil.height * s))), Image.LANCZOS)
    return pil

def make_arch_pattern(kind, w=1024, h=1024):
    """Smooth, distortion-free architectural surface color for Oculus Home 2.0 OCULUS_FLOOR/WALL/CEILING UV1 lightmap slots.
    Never puts directional grids/tiles/ribs onto UV1 (lightmap islands have arbitrary scales & rotations!)."""
    rng = np.random.RandomState(42 + len(kind))
    # Ultra-fine isotropic plaster/fabric micro-grain only (zero stretched lines or warped tiles)
    noise = rng.normal(0.0, 1.0, (h // 2, w // 2)).astype(np.float32)
    noise = np.array(Image.fromarray(((noise * 0.12 + 0.5).clip(0, 1) * 255).astype(np.uint8)).resize((w, h), Image.BILINEAR), dtype=np.float32) / 255.0 - 0.5
    pal = {
        'cafe_floor':      (214.0, 204.0, 188.0, 6.0),  # warm sunlit limestone / travertine
        'cafe_wall':       (232.0, 224.0, 212.0, 5.0),  # warm cream Venetian plaster
        'cafe_ceiling':    (240.0, 237.0, 232.0, 4.0),  # clean architectural off-white ceiling
        'theater_wall':    (138.0,  54.0,  58.0, 6.0),  # rich warm burgundy acoustic velvet walls
        'theater_floor':   (104.0,  54.0,  58.0, 6.0),  # plush deep burgundy cinema carpet
        'theater_ceiling': (108.0, 102.0, 108.0, 5.0),  # warm charcoal acoustic ceiling
    }
    r, g, b, ns = pal.get(kind, (180.0, 176.0, 172.0, 5.0))
    base = np.zeros((h, w, 3), dtype=np.float32)
    base[:, :, 0] = r + noise * ns
    base[:, :, 1] = g + noise * ns
    base[:, :, 2] = b + noise * ns
    return np.clip(base, 0, 255)

base_name = os.path.basename(src_glb).lower()
is_cafe = 'cafe' in base_name
is_theater = 'theater' in base_name

nodes = g['nodes']
parent = [-1] * len(nodes)
for i, n in enumerate(nodes):
    for c in n.get('children', []):
        parent[c] = i

img_names = []
mat_entries = []
mat_uses_uv1 = {}  # mat_idx -> bool (true if this material samples baked UV1 lightmap!)

for mi, m in enumerate(g.get('materials', [{}])):
    mname = (m.get('name') or '').lower()
    pbr = m.get('pbrMetallicRoughness', {})
    col = list(pbr.get('baseColorFactor', [1.0, 1.0, 1.0, 1.0]))
    if len(col) < 4: col.append(1.0)
    bct = pbr.get('baseColorTexture')
    emt = m.get('emissiveTexture')
    al = {'OPAQUE': 0, 'BLEND': 1, 'MASK': 2}.get(m.get('alphaMode', 'OPAQUE'), 0)

    if 'shade_box' in mname or 'room_unlit' in mname:
        mat_entries.append((-1, 1, [0.0, 0.0, 0.0, 0.0]))
        mat_uses_uv1[mi] = False
        continue

    if 'glass' in mname:
        # Must bind a real white/sky texture (OpenGL ES samples texture 0 as black!)
        al = 1
        col = [0.84, 0.93, 1.00, 0.20]
        g_nm = f'baked_{mi:02d}.jpg'
        Image.new('RGB', (16, 16), (220, 238, 252)).save(os.path.join(out_dir, g_nm), 'JPEG', quality=90)
        tex_idx = len(img_names)
        img_names.append(g_nm)
        mat_entries.append((tex_idx, al, col))
        mat_uses_uv1[mi] = False
        continue

    is_oculus_slot = ('oculus_floor' in mname or 'oculus_wall' in mname or 'oculus_ceiling' in mname)
    tex_idx = -1

    if is_oculus_slot:
        # Authentic Oculus Home 2.0 placeholder slot: use its real TEXCOORD_1 baked Unreal lightmap over architectural surface!
        mat_uses_uv1[mi] = True
        if is_cafe:
            kind = 'cafe_floor' if 'floor' in mname else ('cafe_ceiling' if 'ceiling' in mname else 'cafe_wall')
        else:
            kind = 'theater_floor' if 'floor' in mname else ('theater_ceiling' if 'ceiling' in mname else 'theater_wall')
        if emt is not None:
            pil_e = load_img(g['textures'][emt['index']]['source'], 1024).convert('RGB').filter(ImageFilter.GaussianBlur(radius=2.0))
            ae = np.array(pil_e, dtype=np.float32) / 255.0
            # Soft, natural baked AO & recessed lamp pools (eliminates harsh dark seams & blocky lightmap edges)
            p95 = max(0.35, float(np.percentile(ae, 95)))
            lm = np.clip(ae / p95, 0.0, 1.05)
            lm = (0.70 + 0.34 * lm) if is_cafe else (0.68 + 0.40 * lm)
            surf = make_arch_pattern(kind, pil_e.width, pil_e.height)
            out_rgb = np.clip(surf * lm, 0, 255).astype(np.uint8)
        else:
            out_rgb = make_arch_pattern(kind, 512, 512).astype(np.uint8)
        nm = f'baked_{mi:02d}.jpg'
        Image.fromarray(out_rgb, 'RGB').save(os.path.join(out_dir, nm), 'JPEG', quality=88, optimize=True)
        tex_idx = len(img_names)
        img_names.append(nm)
        col = [1.0, 1.0, 1.0, 1.0]
    elif bct is not None:
        # Real tiling PBR material (wood, carpet, brass, sconces): KEEP CLEAN TEXCOORD_0 ALBEDO ONLY!
        # Never mix UV1 lightmap onto UV0 tiling texture (that caused stretched glitch triangles!).
        mat_uses_uv1[mi] = False
        pil_b = load_img(g['textures'][bct['index']]['source'], 1024)
        ab = np.array(pil_b, dtype=np.float32)
        if is_theater and 'sconce' in mname:
            # Make warm glowing cinema wall sconces pop nicely
            ab[:, :, :3] = np.clip(ab[:, :, :3] * 1.25 + 22.0, 0, 255)
        elif is_theater and ('carpet' in mname or 'wood' in mname):
            ab[:, :, :3] = np.clip(ab[:, :, :3] * 1.28 + 10.0, 0, 255)
        elif is_cafe and 'wood' in mname:
            ab[:, :, :3] = np.clip(ab[:, :, :3] * 1.18 + 8.0, 0, 255)
        pil_out = Image.fromarray(ab.astype(np.uint8), 'RGBA')
        nm = f'baked_{mi:02d}.jpg'
        pil_out.convert('RGB').save(os.path.join(out_dir, nm), 'JPEG', quality=88, optimize=True)
        tex_idx = len(img_names)
        img_names.append(nm)
        if is_theater and 'wood' in mname:
            col = [min(1.0, col[0] * 1.45), min(1.0, col[1] * 1.45), min(1.0, col[2] * 1.45), col[3]]
    else:
        mat_uses_uv1[mi] = False

    mat_entries.append((tex_idx, al, col))

# Bright sunlit daylight sky dome visible through the cafe windows
add_sky = is_cafe
sky_mat_idx = len(mat_entries)
if add_sky:
    sw, sh = 512, 256
    sky = np.zeros((sh, sw, 3), dtype=np.uint8)
    for y in range(sh):
        t = y / float(sh - 1)
        if t < 0.5:
            k = (t / 0.5) ** 1.35
            c = np.array([98, 168, 238]) * (1 - k) + np.array([232, 240, 248]) * k
        else:
            k = min(1.0, (t - 0.5) / 0.35)
            c = np.array([232, 240, 248]) * (1 - k) + np.array([148, 158, 168]) * k
        sky[y, :, :] = np.clip(c, 0, 255).astype(np.uint8)
    Image.fromarray(sky, 'RGB').save(os.path.join(out_dir, 'sky.jpg'), 'JPEG', quality=88)
    sky_tex_idx = len(img_names)
    img_names.append('sky.jpg')
    mat_entries.append((sky_tex_idx, 0, [1.0, 1.0, 1.0, 1.0]))

def build_sky_sphere(r=72.0, seg_u=24, seg_v=14):
    verts, idxs = [], []
    for iv in range(seg_v + 1):
        v = iv / float(seg_v)
        phi = v * math.pi
        y = r * math.cos(phi)
        rr = r * math.sin(phi)
        for iu in range(seg_u + 1):
            u = iu / float(seg_u)
            th = u * 2.0 * math.pi
            verts.append([rr * math.cos(th), y, rr * math.sin(th), u, v])
    for iv in range(seg_v):
        for iu in range(seg_u):
            a = iv * (seg_u + 1) + iu
            b = a + 1; c = a + (seg_u + 1); d = c + 1
            idxs.extend([a, b, c, b, d, c])
    return np.array(verts, dtype='<f4'), np.array(idxs, dtype='<u4')

out_nodes = []
for i, n in enumerate(nodes):
    nname = (n.get('name') or '').lower()
    if 'matrix' in n:
        t, r, s = decompose(n['matrix'])
    else:
        t, r, s = list(n.get('translation', [0, 0, 0])), list(n.get('rotation', [0, 0, 0, 1])), list(n.get('scale', [1, 1, 1]))
    mi = n.get('mesh', -1)
    if 'nonav' in nname or 'shadebox' in nname:
        mi = -1
    if parent[i] < 0:
        if is_cafe:
            # Open sunlit cafe main hall facing panoramic windows & wood beams!
            t = [4.5, 0.0, 2.4]
            r = [0.0, -0.7071068, 0.0, 0.7071068]
        elif is_theater:
            # Open grand cinema center facing the golden steps & main stage!
            t = [0.0, 0.0, 1.4]
            r = [0.0, 1.0, 0.0, 0.0]
    out_nodes.append((parent[i], t, r, s, mi))

if add_sky:
    out_nodes.append((-1, [0.0, 0.0, 0.0], [0.0, 0.0, 0.0, 1.0], [1.0, 1.0, 1.0], len(g['meshes'])))

o = bytearray(b'V40S') + struct.pack('<If', 2, 75.0)
o += struct.pack('<I', len(out_nodes))
for par, t, r, s, mi in out_nodes:
    o += struct.pack('<i3f4f3fii', par, *t, *r, *s, mi, -1)

o += struct.pack('<I', len(g['meshes']) + (1 if add_sky else 0))
nverts = 0
for m in g['meshes']:
    prims = [p for p in m['primitives'] if p.get('mode', 4) == 4]
    o += struct.pack('<I', len(prims))
    for p in prims:
        at = p['attributes']
        mi = p.get('material', 0)
        pos_a = acc(at['POSITION'])
        if mat_uses_uv1.get(mi, False) and 'TEXCOORD_1' in at:
            uv = acc(at['TEXCOORD_1'])
        elif 'TEXCOORD_0' in at:
            uv = acc(at['TEXCOORD_0'])
        else:
            uv = np.zeros((len(pos_a), 2), np.float32)
        vb = np.ascontiguousarray(np.concatenate([pos_a, uv], axis=1), dtype='<f4')
        idx = acc(p['indices']).astype('<u4').ravel() if 'indices' in p else np.arange(len(pos_a), dtype='<u4')
        o += struct.pack('<4I', mi, len(pos_a), len(idx), 0) + vb.tobytes() + idx.tobytes()
        nverts += len(pos_a)

if add_sky:
    sv, si = build_sky_sphere()
    o += struct.pack('<I', 1)
    o += struct.pack('<4I', sky_mat_idx, len(sv), len(si), 0) + sv.tobytes() + si.tobytes()
    nverts += len(sv)

o += struct.pack('<I', len(mat_entries))
for tex_idx, al, col in mat_entries:
    o += struct.pack('<iI4f', tex_idx, al, *col)

o += struct.pack('<I', len(img_names))
for nm in img_names:
    b = nm.encode()
    o += struct.pack('<I', len(b)) + b

o += struct.pack('<I', 0)
o += struct.pack('<I', 0)
open(os.path.join(out_dir, 'scene.bin'), 'wb').write(o)
tot = sum(os.path.getsize(os.path.join(out_dir, f)) for f in os.listdir(out_dir))
print(f'Converted {os.path.basename(src_glb)} -> {out_dir}: {len(out_nodes)} nodes, {nverts} verts, {len(img_names)} baked imgs, total={tot/1e6:.2f} MB')
