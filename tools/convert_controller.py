"""Convert the Avatar SDK Quest 2 controller GLB (ShellEnv.apk OvrAvatar2Assets.zip, zstd-decompressed)
into controllers.bin (left/right meshes in bind pose: pos3 nrm3 uv2 button + u16 indices) + controller_color.png.
button = the firmware joint a vertex follows: 0 body, 1 A/X, 2 B/Y, 3 menu/Oculus, 4 thumbstick, 5 trigger, 6 grip.
Usage: python convert_controller.py <controller_rainier.glb> <outdir>"""
import sys, os, json, struct, base64

src, out = sys.argv[1], sys.argv[2]
d = open(src, 'rb').read()
jl = struct.unpack('<I', d[12:16])[0]
g = json.loads(d[20:20 + jl])
uri = g['buffers'][0].get('uri')
buf = base64.b64decode(uri.split(',', 1)[1]) if uri and uri.startswith('data:') else d[20 + jl + 8:]
CT = {5120: 'b', 5121: 'B', 5122: 'h', 5123: 'H', 5125: 'I', 5126: 'f'}
NC = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4, 'MAT4': 16}


def acc(i):
    a = g['accessors'][i]; bv = g['bufferViews'][a['bufferView']]
    fmt = CT[a['componentType']]; n = NC[a['type']]; sz = struct.calcsize(fmt)
    stride = bv.get('byteStride') or sz * n
    base = bv.get('byteOffset', 0) + a.get('byteOffset', 0)
    return [struct.unpack_from('<%d%s' % (n, fmt), buf, base + k * stride) for k in range(a['count'])]


def trs(q, t, s):
    x, y, z, w = q
    r = [[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
         [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
         [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]
    return [[r[i][j] * s[j] for j in range(3)] + [t[i]] for i in range(3)] + [[0, 0, 0, 1]]


def mm(a, b): return [[sum(a[i][k] * b[k][j] for k in range(4)) for j in range(4)] for i in range(4)]
def colmajor(v): return [[v[c * 4 + r] for c in range(4)] for r in range(4)]


par = {}
for i, n in enumerate(g['nodes']):
    for c in n.get('children', []): par[c] = i


def world(i):
    n = g['nodes'][i]
    m = trs(n.get('rotation', [0, 0, 0, 1]), n.get('translation', [0, 0, 0]), n.get('scale', [1, 1, 1]))
    return mm(world(par[i]), m) if i in par else m


meshes = {}
for n in g['nodes']:
    if 'mesh' not in n: continue
    side = 'l' if '_l_' in n['name'] else 'r'
    skin = g['skins'][n['skin']]
    jm = [mm(world(j), colmajor(ib)) for j, ib in zip(skin['joints'], acc(skin['inverseBindMatrices']))]

    def button(jname):
        for key, b in (('button_a', 1), ('button_x', 1), ('button_b', 2), ('button_y', 2), ('button_oculus', 3),
                       ('thumbst', 4), ('trigger_front', 5), ('trigger_grip', 6)):
            if key in jname: return b
        return 0
    jbtn = [button(g['nodes'][j].get('name', '')) for j in skin['joints']]
    p = g['meshes'][n['mesh']]['primitives'][0]; at = p['attributes']
    pos, nrm, uv = acc(at['POSITION']), acc(at['NORMAL']), acc(at['TEXCOORD_0'])
    jo, we = acc(at['JOINTS_0']), acc(at['WEIGHTS_0'])
    idx = [x[0] for x in acc(p['indices'])]
    verts = []
    for k in range(len(pos)):
        M = [[sum(we[k][w] * jm[jo[k][w]][r][c] for w in range(4)) for c in range(4)] for r in range(4)]
        P = [sum(M[r][c] * (list(pos[k]) + [1])[c] for c in range(4)) for r in range(3)]
        N = [sum(M[r][c] * nrm[k][c] for c in range(3)) for r in range(3)]
        l = max(1e-9, sum(x * x for x in N) ** .5)
        dom = max(range(4), key=lambda w: we[k][w])
        verts.append(P + [x / l for x in N] + list(uv[k]) + [float(jbtn[jo[k][dom]] if we[k][dom] > 0.5 else 0)])
    mv, mi = meshes.setdefault(side, ([], []))
    base = len(mv); mv.extend(verts); mi.extend(i + base for i in idx)

os.makedirs(out, exist_ok=True)
o = bytearray(b'V40D')
for side in 'lr':
    v, i = meshes[side]
    o += struct.pack('<II', len(v), len(i))
    for x in v: o += struct.pack('<9f', *x)
    o += struct.pack('<%dH' % len(i), *i)
open(os.path.join(out, 'controllers.bin'), 'wb').write(o)
img = g['images'][g['textures'][g['materials'][0]['pbrMetallicRoughness']['baseColorTexture']['index']]['source']]
bv = g['bufferViews'][img['bufferView']]
open(os.path.join(out, 'controller_color.png'), 'wb').write(buf[bv.get('byteOffset', 0):bv.get('byteOffset', 0) + bv['byteLength']])
print('controllers.bin', len(o), 'bytes; button vertices', sum(1 for s_ in 'lr' for v in meshes[s_][0] if v[8] > 0))
