"""Convert VrShell's hand-on-controller poses (assets/hand_animations/profile2/*, the Quest 2 controller) into
hand_poses.bin: "V4H2", u32 pose count, then per hand (l, r) and pose: the 26 OpenXR hand joints as pos3 + quat4 in
the controller model's space (-Z front, the same space as Metulas' controller model). VrShell's rig already uses the
OpenXR joint axes (-Z along each bone, +Y out of the back of the hand); OVR bone names map onto the XR joints.
Pose order must match HP_* in app/cpp/hands.h. Usage: python convert_hand_poses.py <VrShell.apk> <outdir>"""
import sys, os, io, json, struct, zipfile

apk, out = sys.argv[1], sys.argv[2]
z = zipfile.ZipFile(apk)
POSES = ['default', 'trigger_rest', 'trigger_pull', 'point', 'grip_rest', 'grip_pull', 'thumb_rest', 'thumb_up',
         'button01_rest', 'button01_press', 'button02_rest', 'button02_press',
         'button01_button02_rest', 'button01_button02_press', 'button03_press',
         'joy_center', 'joy_N', 'joy_NE', 'joy_E', 'joy_SE', 'joy_S', 'joy_SW', 'joy_W', 'joy_NW']


def qmul(a, b):
    ax, ay, az, aw = a; bx, by, bz, bw = b
    return (aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz)


def qrot(q, v):
    x, y, z_, w = q
    t = [2 * (y * v[2] - z_ * v[1]), 2 * (z_ * v[0] - x * v[2]), 2 * (x * v[1] - y * v[0])]
    c = [y * t[2] - z_ * t[1], z_ * t[0] - x * t[2], x * t[1] - y * t[0]]
    return tuple(v[i] + w * t[i] + c[i] for i in range(3))


def world_poses(name):
    s = zipfile.ZipFile(io.BytesIO(z.read('assets/hand_animations/profile2/%s.gltf.ovrscene' % name)))
    g = json.loads(s.read([x for x in s.namelist() if x.endswith('.gltf')][0]))
    nodes = g['nodes']; parent = {}
    for i, n in enumerate(nodes):
        for c in n.get('children', []): parent[c] = i

    def world(i):
        t = nodes[i].get('translation', [0, 0, 0]); r = tuple(nodes[i].get('rotation', [0, 0, 0, 1]))
        if i in parent:
            pp, pr = world(parent[i])
            rt = qrot(pr, t)
            return tuple(pp[k] + rt[k] for k in range(3)), qmul(pr, r)
        return tuple(t), r
    return {n.get('name', '').replace('EXPORT:', ''): world(i) for i, n in enumerate(nodes)}


def xr_joints(p, side):
    b = lambda n: p['b_%s_%s' % (side, n)]
    mid0, mid1 = b('middle0'), b('middle1')
    palm = (tuple((mid0[0][k] + mid1[0][k]) / 2 for k in range(3)), mid0[1])   # XR palm: middle of the middle metacarpal
    names = ['wrist', 'thumb1', 'thumb2', 'thumb3', 'thumb_null']
    for f in ['index', 'middle', 'ring', 'pinky']: names += [f + '0', f + '1', f + '2', f + '3', f + '_null']
    return [palm] + [b(n) for n in names]


o = bytearray(b'V4H2') + struct.pack('<I', len(POSES))
for side in 'lr':
    for pose in POSES:
        for pos, rot in xr_joints(world_poses('%s_hand_controller_%s' % (side, pose)), side):
            o += struct.pack('<7f', *pos, *rot)
os.makedirs(out, exist_ok=True)
open(os.path.join(out, 'hand_poses.bin'), 'wb').write(o)
print('hand_poses.bin', len(POSES), 'poses,', len(o), 'bytes')
