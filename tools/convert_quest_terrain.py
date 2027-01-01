"""The landscape of the Quest 1's setup after its update (v17): its ground plus the sky, which the headset keeps apart as one
panorama. Metulas has no sky of its own per room, so the panorama becomes the inside of a large ball in the scene.
Usage: python convert_quest_terrain.py <unpacked quest_dome_terrain.gltf.ovrscene> <first_time_nux_cubemap.ktx> <work dir> <out dir>
"""
import json, math, os, shutil, struct, subprocess, sys
src, sky, work, out = sys.argv[1:5]
os.makedirs(work, exist_ok=True)
for n in os.listdir(src): shutil.copy(os.path.join(src, n), work)
shutil.copy(sky, os.path.join(work, 'sky.ktx'))
g = json.load(open(os.path.join(work, 'models.gltf')))
bufname = g['buffers'][0]['uri']
buf = bytearray(open(os.path.join(work, bufname), 'rb').read())
R, NX, NY = 400.0, 64, 32
P, U, I = b'', b'', b''
for j in range(NY + 1):
    lat = math.pi * (.5 - j / NY)
    for i in range(NX + 1):
        lon = 2 * math.pi * (i / NX - .5)              # the middle of the picture lies straight ahead (-z)
        P += struct.pack('<3f', R * math.sin(lon) * math.cos(lat), R * math.sin(lat), -R * math.cos(lon) * math.cos(lat))
        U += struct.pack('<2f', i / NX, j / NY)
for j in range(NY):
    for i in range(NX):
        a = j * (NX + 1) + i; b = a + NX + 1
        I += struct.pack('<6H', a, b, a + 1, a + 1, b, b + 1)          # seen from inside
def add(l, x): g.setdefault(l, []).append(x); return len(g[l]) - 1
def view(data):
    while len(buf) % 4: buf.append(0)
    at = len(buf); buf.extend(data)
    return add('bufferViews', {'buffer': 0, 'byteOffset': at, 'byteLength': len(data)})
n = (NX + 1) * (NY + 1)
tx = add('textures', {'source': add('images', {'uri': 'sky.ktx'})})
prim = {'attributes': {'POSITION': add('accessors', {'bufferView': view(P), 'componentType': 5126, 'count': n, 'type': 'VEC3', 'min': [-R] * 3, 'max': [R] * 3}),
                       'TEXCOORD_0': add('accessors', {'bufferView': view(U), 'componentType': 5126, 'count': n, 'type': 'VEC2'})},
        'indices': add('accessors', {'bufferView': view(I), 'componentType': 5123, 'count': len(I) // 2, 'type': 'SCALAR'}),
        'material': add('materials', {'name': 'sky', 'pbrMetallicRoughness': {'baseColorTexture': {'index': tx}}})}
node = add('nodes', {'name': 'sky', 'translation': [0, 0, 0], 'rotation': [0, 0, 0, 1], 'scale': [1, 1, 1], 'mesh': add('meshes', {'primitives': [prim]})})
g['scenes'][g.get('scene', 0)]['nodes'].append(node)
g['buffers'][0]['byteLength'] = len(buf)
open(os.path.join(work, bufname), 'wb').write(buf)
json.dump(g, open(os.path.join(work, 'models.gltf'), 'w'))
subprocess.check_call([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'convert_env2.py'), work, out])
