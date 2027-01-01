"""Convert an Oculus environment glTF (+KTX textures) into the compact V40S scene used by the app.
Usage: python convert_env.py <dir with models.gltf> <out dir>"""
import sys, os, json, struct, shutil

src, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
g = json.load(open(os.path.join(src, 'models.gltf')))
buf = open(os.path.join(src, g['buffers'][0]['uri']), 'rb').read()
CT = {5120: 'b', 5121: 'B', 5122: 'h', 5123: 'H', 5125: 'I', 5126: 'f'}
NC = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4, 'MAT4': 16}


def acc(i):
    a = g['accessors'][i]; bv = g['bufferViews'][a['bufferView']]
    fmt = CT[a['componentType']]; n = NC[a['type']]; sz = struct.calcsize(fmt)
    stride = bv.get('byteStride') or sz * n
    base = bv.get('byteOffset', 0) + a.get('byteOffset', 0)
    res = []
    for k in range(a['count']):
        v = struct.unpack_from('<%d%s' % (n, fmt), buf, base + k * stride)
        if a.get('normalized'):
            d = {'B': 255., 'H': 65535., 'b': 127., 'h': 32767.}[fmt]
            v = tuple(max(x / d, -1.) for x in v)
        res.append(v)
    return res


o = bytearray(b'V40S') + struct.pack('<I', 1)
nodes = g['nodes']; parent = [-1] * len(nodes)
for i, n in enumerate(nodes):
    for c in n.get('children', []): parent[c] = i
o += struct.pack('<I', len(nodes))
for i, n in enumerate(nodes):
    o += struct.pack('<i3f4f3fi', parent[i], *n.get('translation', [0, 0, 0]), *n.get('rotation', [0, 0, 0, 1]),
                     *n.get('scale', [1, 1, 1]), n.get('mesh', -1))

meshes = []
for m in g['meshes']:
    p = m['primitives'][0]; at = p['attributes']
    pos = acc(at['POSITION']); uv = acc(at['TEXCOORD_0']) if 'TEXCOORD_0' in at else [(0, 0)] * len(pos)
    sk = 'JOINTS_0' in at
    jo = acc(at['JOINTS_0']) if sk else None; we = acc(at['WEIGHTS_0']) if sk else None
    idx = [x[0] for x in acc(p['indices'])] if 'indices' in p else list(range(len(pos)))
    vb = bytearray()
    for k in range(len(pos)):
        vb += struct.pack('<5f', *pos[k], *uv[k])
        if sk: vb += struct.pack('<8f', *[float(j) for j in jo[k]], *we[k])
    meshes.append(struct.pack('<4I', p.get('material', 0), len(pos), len(idx), int(sk)) + vb + struct.pack('<%dI' % len(idx), *idx))
o += struct.pack('<I', len(meshes))
for m in meshes: o += m

o += struct.pack('<I', len(g['materials']))
for m in g['materials']:
    pbr = m.get('pbrMetallicRoughness', {})
    bt = pbr.get('baseColorTexture')
    o += struct.pack('<iI4f', g['textures'][bt['index']]['source'] if bt else -1,
                     {'OPAQUE': 0, 'BLEND': 1, 'MASK': 2}[m.get('alphaMode', 'OPAQUE')], *pbr.get('baseColorFactor', [1, 1, 1, 1]))

o += struct.pack('<I', len(g['images']))
for im in g['images']:
    name = im['uri'].encode(); o += struct.pack('<I', len(name)) + name
    shutil.copy(os.path.join(src, im['uri']), os.path.join(out, im['uri']))

skins = g.get('skins', [])
if skins:
    sk = skins[0]
    o += struct.pack('<I', len(sk['joints']))
    for j, mtx in zip(sk['joints'], acc(sk['inverseBindMatrices'])): o += struct.pack('<i16f', j, *mtx)
else:
    o += struct.pack('<I', 0)

anims = g.get('animations', [])
an = anims[-1] if anims else {'channels': [], 'samplers': []}
o += struct.pack('<I', len(an['channels']))
for c in an['channels']:
    smp = an['samplers'][c['sampler']]
    times = [x[0] for x in acc(smp['input'])]; vals = acc(smp['output'])
    o += struct.pack('<iII', c['target']['node'], {'translation': 0, 'rotation': 1, 'scale': 2}[c['target']['path']], len(times))
    o += struct.pack('<%df' % len(times), *times)
    for v in vals: o += struct.pack('<%df' % len(v), *v)
open(os.path.join(out, 'scene.bin'), 'wb').write(o)
print('scene.bin', len(o), 'bytes')
