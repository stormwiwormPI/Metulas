"""Quest 1 ("monterey") controllers from Horizon.apk + Avatar SDK controller_touch.glb:
  assets/avatars/Builtins/Meshes/{l,r}_monterey_controller.mesh
  assets/avatars/Builtins/Textures/monterey_controller_bc.tex (2048x2048 ASTC 6x6 with 12 mips)
Writes controllers_q1.bin ("V40E") and controller_q1.ktx (KTX1 ASTC 6x6 RGBA).
"""
import sys, os, json, struct, zipfile

apk, glb, out = sys.argv[1], sys.argv[2], sys.argv[3]
z = zipfile.ZipFile(apk)
os.makedirs(out, exist_ok=True)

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

o = bytearray(b'V40E')
for side in 'lr':
    m = z.read('assets/avatars/Builtins/Meshes/%s_monterey_controller.mesh' % side)
    nv = struct.unpack('<I', m[4:8])[0]; S = 68; end = 8 + nv * S
    ni = struct.unpack('<I', m[end:end + 4])[0]
    idx = struct.unpack('<%dH' % ni, m[end + 4:end + 4 + ni * 2])
    pos = [struct.unpack('<3f', m[8 + k * S:20 + k * S]) for k in range(nv)]
    nrm = [struct.unpack('<3f', m[20 + k * S:32 + k * S]) for k in range(nv)]
    uv = [struct.unpack('<2f', m[48 + k * S:56 + k * S]) for k in range(nv)]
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
    # Two largest islands are the main body + top faceplate (both static part 0)
    for vs in sorted(isl.values(), key=len, reverse=True)[2:]:
        cen = [sum(pos[v][j] for v in vs) / len(vs) for j in range(3)]
        pid = min(joints[side], key=lambda k: sum((cen[j] - joints[side][k][j]) ** 2 for j in range(3)))
        for v in vs: part[v] = pid
    print(side, 'parts:', sorted(set(part)), 'verts', nv, 'tris', ni // 3)
    o += struct.pack('<II', nv, ni)
    for k in range(nv): o += struct.pack('<9f', *pos[k], *nrm[k], *uv[k], float(part[k]))
    o += struct.pack('<%dH' % ni, *idx)

for side in 'lr':
    for pid in range(7):
        o += struct.pack('<3f', *joints[side].get(pid, [0, 0, 0]))
open(os.path.join(out, 'controllers_q1.bin'), 'wb').write(o)

# ASTC 6x6 texture -> KTX1 (0x93B4 GL_COMPRESSED_RGBA_ASTC_6x6_KHR; loadKTX upgrades to sRGB)
t = z.read('assets/avatars/Builtins/Textures/monterey_controller_bc.tex')
ver, fmt, w, h, mips = struct.unpack('<5I', t[:20])
ktx = bytearray(b'\xABKTX 11\xBB\r\n\x1A\n')
ktx += struct.pack('<13I', 0x04030201, 0, 1, 0, 0x93B4, 0x1908, w, h, 0, 0, 1, mips, 0)
off = 20
cw, ch = w, h
for _ in range(mips):
    sz = ((cw + 5) // 6) * ((ch + 5) // 6) * 16
    ktx += struct.pack('<I', sz) + t[off:off + sz]
    off += sz
    cw = max(1, cw >> 1); ch = max(1, ch >> 1)
assert off == len(t), f'size mismatch {off} != {len(t)}'
open(os.path.join(out, 'controller_q1.ktx'), 'wb').write(ktx)
print('wrote controllers_q1.bin', len(o), 'and controller_q1.ktx', len(ktx))
