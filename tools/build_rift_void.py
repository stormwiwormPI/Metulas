"""Build official Rift Core 2.0 White Grid Void using the REAL extracted Oculus 1.43 grid_plane_005.png texture."""
import os, struct, shutil
import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RIFT_FW = os.environ.get('RIFT_FW_DIR', os.path.join(ROOT, 'work', 'rift_fw', 'extracted_143'))
SRC_GRID = os.path.join(RIFT_FW, 'oculus-dash', 'dash', 'assets', 'raw', 'textures', 'environment', 'the_void', 'grid_plane_005.png')
SRC_STRIP = os.path.join(RIFT_FW, 'oculus-dash', 'dash', 'data', 'js', 'assets', 'src', 'apps', 'dash', 'the-belt', 'assets', 'strip_texture.png')
OUT = os.path.join(ROOT, 'app', 'assets', 'env', 'rift_void')
R2_ASSETS = os.path.join(ROOT, 'app', 'assets', 'rift2')
os.makedirs(OUT, exist_ok=True)
os.makedirs(R2_ASSETS, exist_ok=True)

# Copy official Rift Dash cyan glow strip texture into app/assets/rift2/
shutil.copy(SRC_STRIP, os.path.join(R2_ASSETS, 'strip_texture.png'))

# Use the REAL Oculus 1.43 grid_plane_005.png (8x8 major/minor tile grid!) composited over pure white
im = Image.open(SRC_GRID).convert('RGBA')
bg = Image.new('RGBA', im.size, (255, 255, 255, 255))
comp = Image.alpha_composite(bg, im).convert('RGB')
comp.save(os.path.join(OUT, 'grid.jpg'), 'JPEG', quality=94, optimize=True)

# Exact u_voidFogColor = (0.78, 0.78, 0.78) horizon sky gradient matching TheVoid.glfx
sky = Image.new('RGB', (16, 256))
px = sky.load()
for y in range(256):
    t = y / 255.0
    d = abs(t - 0.5) * 2.0
    v = int(204 - 16 * (d ** 0.9))
    for x in range(16):
        px[x, y] = (v, v, v)
sky.save(os.path.join(OUT, 'sky.jpg'), 'JPEG', quality=95)

S = 110.0  # 220m x 220m infinite plane
# Each 8x8 tile = 4.0m (so each minor square = 0.50m, major dark line every 4.0m — exact match to screenshots #3 & #4!)
T = (2.0 * S) / 4.0

# Prim 0: Floor at y = 0.0
floor_v = np.array([
    [-S, 0.0, -S, 0.0, 0.0],
    [-S, 0.0,  S, 0.0, T],
    [ S, 0.0,  S, T,   T],
    [ S, 0.0, -S, T,   0.0],
], dtype='<f4')
floor_i = np.array([0, 1, 2, 0, 2, 3], dtype='<u4')

# Prim 1: Ceiling at y = 6.2m
ceil_v = np.array([
    [-S, 6.2, -S, 0.0, 0.0],
    [ S, 6.2, -S, T,   0.0],
    [ S, 6.2,  S, T,   T],
    [-S, 6.2,  S, 0.0, T],
], dtype='<f4')
ceil_i = np.array([0, 1, 2, 0, 2, 3], dtype='<u4')

# Prim 2: Horizon sky dome (radius 160m)
segs, rings = 24, 16
sv, si = [], []
R = 160.0
for iy in range(rings + 1):
    v_t = iy / rings
    phi = v_t * np.pi
    cy, sy = np.cos(phi), np.sin(phi)
    for ix in range(segs + 1):
        u_t = ix / segs
        th = u_t * 2.0 * np.pi
        sv.append([R * sy * np.cos(th), R * cy, R * sy * np.sin(th), u_t, v_t])
for iy in range(rings):
    for ix in range(segs):
        a = iy * (segs + 1) + ix
        b = a + (segs + 1)
        si.extend([a, a + 1, b, a + 1, b + 1, b])
sky_v = np.array(sv, dtype='<f4')
sky_i = np.array(si, dtype='<u4')

o = bytearray(b'V40S') + struct.pack('<If', 2, R)
o += struct.pack('<I', 1)
o += struct.pack('<i3f4f3fii', -1, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 0, -1)
o += struct.pack('<I', 1)
o += struct.pack('<I', 3)
o += struct.pack('<4I', 0, len(floor_v), len(floor_i), 0) + floor_v.tobytes() + floor_i.tobytes()
o += struct.pack('<4I', 1, len(ceil_v), len(ceil_i), 0) + ceil_v.tobytes() + ceil_i.tobytes()
o += struct.pack('<4I', 2, len(sky_v), len(sky_i), 0) + sky_v.tobytes() + sky_i.tobytes()
o += struct.pack('<I', 3)
o += struct.pack('<iI4f', 0, 0, 1.0, 1.0, 1.0, 1.0)
o += struct.pack('<iI4f', 0, 0, 0.90, 0.90, 0.91, 1.0)
o += struct.pack('<iI4f', 1, 0, 1.0, 1.0, 1.0, 1.0)
imgs = [b'grid.jpg', b'sky.jpg']
o += struct.pack('<I', len(imgs))
for b in imgs:
    o += struct.pack('<I', len(b)) + b
o += struct.pack('<I', 0)
o += struct.pack('<I', 0)
open(os.path.join(OUT, 'scene.bin'), 'wb').write(o)
print('Built official rift_void/scene.bin + strip_texture.png:', len(o), 'bytes')
