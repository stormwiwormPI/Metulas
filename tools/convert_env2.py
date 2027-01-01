"""Convert an Oculus home environment (glTF + KTX, as shipped in the environment APKs' scene.zip) into the
compact V40S v2 scene the app renders.
Usage: python convert_env2.py <dir with *.gltf> <out dir>

V40S v2 (little endian):
  'V40S' u32 2 f32 radius (static-pose distance from the origin to the farthest geometry, metres)
  u32 nNodes  { i32 parent, f32 t[3], r[4], s[3], i32 mesh, i32 skin }
  u32 nMeshes { u32 nPrims { u32 material, u32 nv, u32 ni, u32 skinned, f32 vtx[nv*(5|13)], u32 idx[ni] } }
  u32 nMats   { i32 image, u32 alpha(0 opaque,1 blend,2 mask), f32 color[4] }
  u32 nImages { u32 len, char name[len] }
  u32 nSkins  { u32 nJoints { i32 node, f32 inverseBind[16] } }
  u32 nChans  { i32 node, u32 path(0 t,1 r,2 s), u32 interp(0 linear,1 step), f32 clipLength, u32 n, f32 times[n], f32 values[n*(3|4)] }
Every animation clip plays at once and loops on its own length (duplicate clips that drive the same targets are
dropped). Vertex colours are not used: in these scenes they are shader masks, not tints.
"""
import sys, os, json, struct, shutil
import numpy as np

src, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
gname = [n for n in os.listdir(src) if n.endswith('.gltf')][0]
g = json.load(open(os.path.join(src, gname)))
buf = open(os.path.join(src, g['buffers'][0]['uri']), 'rb').read()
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
    m = np.array(m, dtype=np.float64).reshape(4, 4).T   # column-major -> rows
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


nodes = g['nodes']
parent = [-1] * len(nodes)
for i, n in enumerate(nodes):
    for c in n.get('children', []):
        parent[c] = i


def local(n):
    if 'matrix' in n:
        return np.array(n['matrix'], dtype=np.float64).reshape(4, 4).T
    x, y, z, w = n.get('rotation', [0, 0, 0, 1])
    R = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                  [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                  [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])
    M = np.eye(4)
    M[:3, :3] = R * np.array(n.get('scale', [1, 1, 1]))
    M[:3, 3] = n.get('translation', [0, 0, 0])
    return M


world = [None] * len(nodes)
def wm(i):
    if world[i] is None:
        world[i] = local(nodes[i]) if parent[i] < 0 else wm(parent[i]) @ local(nodes[i])
    return world[i]


radius = 1.0
for i, n in enumerate(nodes):
    if n.get('mesh', -1) < 0:
        continue
    for p in g['meshes'][n['mesh']]['primitives']:
        a = g['accessors'][p['attributes']['POSITION']]
        lo, hi = np.array(a['min']), np.array(a['max'])
        corners = np.array([[x, y, z, 1] for x in (lo[0], hi[0]) for y in (lo[1], hi[1]) for z in (lo[2], hi[2])])
        radius = max(radius, float(np.linalg.norm((wm(i) @ corners.T)[:3].T, axis=1).max()))

o = bytearray(b'V40S') + struct.pack('<If', 2, radius)
o += struct.pack('<I', len(nodes))
for i, n in enumerate(nodes):
    if 'matrix' in n:
        t, r, s = decompose(n['matrix'])
    else:
        t, r, s = n.get('translation', [0, 0, 0]), n.get('rotation', [0, 0, 0, 1]), n.get('scale', [1, 1, 1])
    o += struct.pack('<i3f4f3fii', parent[i], *t, *r, *s, n.get('mesh', -1), n.get('skin', -1))

o += struct.pack('<I', len(g['meshes']))
nverts = 0
for m in g['meshes']:
    prims = [p for p in m['primitives'] if p.get('mode', 4) == 4]
    o += struct.pack('<I', len(prims))
    for p in prims:
        at = p['attributes']
        pos = acc(at['POSITION'])
        uv = acc(at['TEXCOORD_0']) if 'TEXCOORD_0' in at else np.zeros((len(pos), 2), np.float32)
        sk = 'JOINTS_0' in at and 'WEIGHTS_0' in at
        cols = [pos, uv]
        if sk:
            w = acc(at['WEIGHTS_0'])
            w = w / np.maximum(w.sum(1, keepdims=True), 1e-6)
            cols += [acc(at['JOINTS_0']), w]
        vb = np.ascontiguousarray(np.concatenate(cols, axis=1), dtype='<f4')
        idx = acc(p['indices']).astype('<u4').ravel() if 'indices' in p else np.arange(len(pos), dtype='<u4')
        o += struct.pack('<4I', p.get('material', 0), len(pos), len(idx), int(sk)) + vb.tobytes() + idx.tobytes()
        nverts += len(pos)

mats = g.get('materials', [{}])
o += struct.pack('<I', len(mats))
for m in mats:
    pbr = m.get('pbrMetallicRoughness', {})
    bt = pbr.get('baseColorTexture') or m.get('emissiveTexture')   # unlit: baked colour lives in the base texture
    img = g['textures'][bt['index']]['source'] if bt else -1
    o += struct.pack('<iI4f', img, {'OPAQUE': 0, 'BLEND': 1, 'MASK': 2}[m.get('alphaMode', 'OPAQUE')],
                     *pbr.get('baseColorFactor', [1, 1, 1, 1]))

images = g.get('images', [])
o += struct.pack('<I', len(images))
for im in images:
    name = im['uri'].encode()
    o += struct.pack('<I', len(name)) + name
    shutil.copy(os.path.join(src, im['uri']), os.path.join(out, im['uri']))

skins = g.get('skins', [])
o += struct.pack('<I', len(skins))
for sk in skins:
    ibm = acc(sk['inverseBindMatrices']) if 'inverseBindMatrices' in sk else np.tile(np.eye(4, dtype=np.float32).ravel(), (len(sk['joints']), 1))
    o += struct.pack('<I', len(sk['joints']))
    for j, mtx in zip(sk['joints'], ibm):
        o += struct.pack('<i16f', j, *mtx)

# every clip at once; a later clip that drives the same (node, path) replaces the earlier one
chans = {}
for an in g.get('animations', []):
    clip = 0.0
    for s in an['samplers']:
        clip = max(clip, float(acc(s['input']).max()))
    for c in an['channels']:
        tg = c['target']
        if 'node' not in tg or tg['path'] not in ('translation', 'rotation', 'scale'):
            continue
        smp = an['samplers'][c['sampler']]
        times = acc(smp['input']).ravel()
        vals = acc(smp['output'])
        interp = smp.get('interpolation', 'LINEAR')
        if interp == 'CUBICSPLINE':   # keep the key values, drop the tangents
            vals = vals.reshape(len(times), 3, -1)[:, 1, :]
        chans[(tg['node'], tg['path'])] = (tg['node'], {'translation': 0, 'rotation': 1, 'scale': 2}[tg['path']],
                                           1 if interp == 'STEP' else 0, clip, times, vals)
o += struct.pack('<I', len(chans))
for node, path, interp, clip, times, vals in chans.values():
    o += struct.pack('<iIIfI', node, path, interp, clip, len(times))
    o += np.ascontiguousarray(times, dtype='<f4').tobytes() + np.ascontiguousarray(vals, dtype='<f4').tobytes()

open(os.path.join(out, 'scene.bin'), 'wb').write(o)
print('radius %.1f m' % radius)
print('%s: %d nodes, %d meshes, %d verts, %d images, %d skins, %d channels, scene.bin %.1f MB'
      % (gname, len(nodes), len(g['meshes']), nverts, len(images), len(skins), len(chans), len(o) / 1e6))
