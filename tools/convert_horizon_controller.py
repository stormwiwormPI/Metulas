"""Quest 2 ("rainier") controllers from the v44 firmware's Horizon.apk:
  assets/avatars/Builtins/Meshes/{l,r}_rainier_controller.mesh   (vertex list + u16 indices)
  assets/avatars/Builtins/Textures/rainier_controller_{l,r}_bc.tex (1024x1024 BC3/DXT5 with mips)
Moving parts are separate mesh islands; each is matched to the button joint of the Avatar SDK model
(controller_rainier.glb, same geometry turned 180 degrees about Y) to get its part id and pivot.
Writes controllers.bin ("V40E": per hand pos3 nrm3 uv2 part + u16 indices, then 7 pivots per hand) and
controller_l.png / controller_r.png.
Usage: python convert_horizon_controller.py <Horizon.apk> <controller_rainier.glb> <outdir>"""
import sys, os, json, struct, base64, zipfile
import numpy as np
from PIL import Image

apk, glb, out = sys.argv[1], sys.argv[2], sys.argv[3]
z = zipfile.ZipFile(apk)
os.makedirs(out, exist_ok=True)

# ---- joint pivots from the Avatar SDK model (x and z negated: that model faces +Z, Horizon's faces -Z)
d = open(glb, 'rb').read()
jl = struct.unpack('<I', d[12:16])[0]
g = json.loads(d[20:20 + jl])
par = {}
for i, n in enumerate(g['nodes']):
    for c in n.get('children', []): par[c] = i


def qrot(q, v):
    x, y, zz, w = q
    t = [2 * (y * v[2] - zz * v[1]), 2 * (zz * v[0] - x * v[2]), 2 * (x * v[1] - y * v[0])]
    return [v[0] + w * t[0] + y * t[2] - zz * t[1], v[1] + w * t[1] + zz * t[0] - x * t[2], v[2] + w * t[2] + x * t[1] - y * t[0]]


def qmul(a, b):
    ax, ay, az, aw = a; bx, by, bz, bw = b
    return [aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz]


def world(i):
    n = g['nodes'][i]
    t = n.get('translation', [0, 0, 0]); r = n.get('rotation', [0, 0, 0, 1])
    if i in par:
        pp, pr = world(par[i])
        rt = qrot(pr, t)
        return [pp[k] + rt[k] for k in range(3)], qmul(pr, r)
    return list(t), list(r)


PART = (('button_a', 1), ('button_x', 1), ('button_b', 2), ('button_y', 2), ('button_oculus', 3),
        ('thumbst', 4), ('trigger_front', 5), ('trigger_grip', 6))
joints = {'l': {}, 'r': {}}
for i, n in enumerate(g['nodes']):
    name = n.get('name', '')
    # which hand: walk up to *_oculus_controller_world
    j, side = i, None
    while j in par:
        j = par[j]
        nm = g['nodes'][j].get('name', '')
        if nm.startswith('left_'): side = 'l'
        if nm.startswith('right_'): side = 'r'
    for key, pid in PART:
        if key in name and side:
            p, _ = world(i)
            joints[side][pid] = [-p[0], p[1], -p[2]]


# ---- BC3 (DXT5) decoder
def decode_bc3(data, w, h):
    blocks = np.frombuffer(data[:(w // 4) * (h // 4) * 16], dtype=np.uint8).reshape(-1, 16)
    a0 = blocks[:, 0].astype(np.int32); a1 = blocks[:, 1].astype(np.int32)
    abits = np.zeros(len(blocks), dtype=np.uint64)
    for k in range(6): abits |= blocks[:, 2 + k].astype(np.uint64) << np.uint64(8 * k)
    al = np.zeros((len(blocks), 8), dtype=np.int32)
    al[:, 0] = a0; al[:, 1] = a1
    big = a0 > a1
    for k in range(2, 8):
        al[:, k] = np.where(big, ((8 - k) * a0 + (k - 1) * a1) // 7, 0)
    for k in range(2, 6):
        al[:, k] = np.where(big, al[:, k], ((6 - k) * a0 + (k - 1) * a1) // 5)
    al[:, 6] = np.where(big, al[:, 6], 0); al[:, 7] = np.where(big, al[:, 7], 255)
    c0 = blocks[:, 8].astype(np.int32) | (blocks[:, 9].astype(np.int32) << 8)
    c1 = blocks[:, 10].astype(np.int32) | (blocks[:, 11].astype(np.int32) << 8)

    def rgb(c): return np.stack([((c >> 11) & 31) * 255 // 31, ((c >> 5) & 63) * 255 // 63, (c & 31) * 255 // 31], 1)
    p0, p1 = rgb(c0), rgb(c1)
    pal = np.stack([p0, p1, (2 * p0 + p1) // 3, (p0 + 2 * p1) // 3], 1)
    cbits = blocks[:, 12].astype(np.uint32) | (blocks[:, 13].astype(np.uint32) << 8) | \
        (blocks[:, 14].astype(np.uint32) << 16) | (blocks[:, 15].astype(np.uint32) << 24)
    img = np.zeros((h // 4, w // 4, 4, 4, 4), dtype=np.uint8)
    bi = np.arange(len(blocks))
    for px in range(16):
        ci = (cbits >> np.uint32(2 * px)) & 3
        ai = ((abits >> np.uint64(3 * px)) & np.uint64(7)).astype(np.int64)
        col = pal[bi, ci]
        a = al[bi, ai]
        img[:, :, px // 4, px % 4, :3] = col.reshape(h // 4, w // 4, 3)
        img[:, :, px // 4, px % 4, 3] = a.reshape(h // 4, w // 4)
    return img.transpose(0, 2, 1, 3, 4).reshape(h, w, 4)


o = bytearray(b'V40E')
pivots = {}
for side in 'lr':
    m = z.read('assets/avatars/Builtins/Meshes/%s_rainier_controller.mesh' % side)
    nv = struct.unpack('<I', m[4:8])[0]; S = 68; end = 8 + nv * S
    ni = struct.unpack('<I', m[end:end + 4])[0]
    idx = struct.unpack('<%dH' % ni, m[end + 4:end + 4 + ni * 2])
    pos = [struct.unpack('<3f', m[8 + k * S:20 + k * S]) for k in range(nv)]
    nrm = [struct.unpack('<3f', m[20 + k * S:32 + k * S]) for k in range(nv)]
    uv = [struct.unpack('<2f', m[48 + k * S:56 + k * S]) for k in range(nv)]
    # islands (welded by position)
    key = {}; rep = []
    for p in pos: rep.append(key.setdefault(tuple(round(c, 5) for c in p), len(key)))
    pr = list(range(len(key)))

    def f(a):
        while pr[a] != a: pr[a] = pr[pr[a]]; a = pr[a]
        return a
    for i in range(0, ni, 3):
        a, b, c = rep[idx[i]], rep[idx[i + 1]], rep[idx[i + 2]]
        pr[f(a)] = f(b); pr[f(b)] = f(c)
    isl = {}
    for v in range(nv): isl.setdefault(f(rep[v]), []).append(v)
    part = [0] * nv
    body = max(isl.values(), key=len)
    for vs in isl.values():
        if vs is body: continue
        cen = [sum(pos[v][j] for v in vs) / len(vs) for j in range(3)]
        pid = min(joints[side], key=lambda k: sum((cen[j] - joints[side][k][j]) ** 2 for j in range(3)))
        for v in vs: part[v] = pid
    print(side, 'parts:', sorted(set(part)), 'verts', nv, 'tris', ni // 3)
    o += struct.pack('<II', nv, ni)
    for k in range(nv): o += struct.pack('<9f', *pos[k], *nrm[k], *uv[k], float(part[k]))
    o += struct.pack('<%dH' % ni, *idx)
    pivots[side] = joints[side]
    t = z.read('assets/avatars/Builtins/Textures/rainier_controller_%s_bc.tex' % side)
    ver, fmt, w, h, mips = struct.unpack('<5I', t[:20])
    Image.fromarray(decode_bc3(t[20:], w, h), 'RGBA').save(os.path.join(out, 'controller_%s.png' % side))
for side in 'lr':
    for pid in range(7):
        o += struct.pack('<3f', *pivots[side].get(pid, [0, 0, 0]))
open(os.path.join(out, 'controllers.bin'), 'wb').write(o)
print('controllers.bin', len(o), 'bytes')
