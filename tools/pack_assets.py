"""pack_assets.py <assets dir> <out m.pak> [old m.pak or apk to compare with]
Packs app/assets into the encrypted container (M4P1), same format as build_release.ps1 but quick (needs numpy)."""
import sys, os, struct, hashlib, zipfile, numpy as np
M = (1 << 64) - 1
def fnv(s):
    h = 14695981039346656037
    for b in s.encode(): h = ((h ^ b) * 1099511628211) & M
    return h
def xor(raw, seed):
    n = len(raw); k = (n + 7) // 8
    a = np.frombuffer(raw + b'\0' * (k * 8 - n), '<u8')
    st = np.uint64(seed) + np.arange(1, k + 1, dtype=np.uint64) * np.uint64(0x9E3779B97F4A7C15)
    st ^= st >> np.uint64(30); st *= np.uint64(0xBF58476D1CE4E5B9); st ^= st >> np.uint64(27); st *= np.uint64(0x94D049BB133111EB); st ^= st >> np.uint64(31)
    return (a ^ st).tobytes()[:n]
root, out = sys.argv[1], sys.argv[2]; items = []; seen = {}
for d, _, fs in os.walk(root):
    for f in fs:
        p = os.path.join(d, f); rel = os.path.relpath(p, root).replace('\\', '/'); h = fnv(rel)
        assert h not in seen, ('hash collision', rel, seen[h]); seen[h] = rel
        salt = struct.unpack('<I', hashlib.sha256(rel.encode()).digest()[:4])[0]
        items.append((h, salt, p, rel, os.path.getsize(p)))
items.sort(); np.seterr(over='ignore'); off = 16 + len(items) * 24; toc = bytearray()
for h, salt, p, rel, n in items: toc += struct.pack('<QQII', h, off, n, salt); off += n
ts = 0x7A4E91C3; tseed = (0x51A7F3C9D2E8B401 ^ ((ts * 0x9E3779B97F4A7C15) & M)) & M
old = {}
if len(sys.argv) > 3:
    b = zipfile.ZipFile(sys.argv[3]).read('assets/m.pak') if sys.argv[3].endswith('.apk') else open(sys.argv[3], 'rb').read()
    n, s = struct.unpack_from('<II', b, 4); t = xor(b[16:16 + n * 24], (0x51A7F3C9D2E8B401 ^ ((s * 0x9E3779B97F4A7C15) & M)) & M)
    for i in range(n): h, o, l, sa = struct.unpack_from('<QQII', t, i * 24); old[h] = b[o:o + l]
same = 0
with open(out, 'wb') as w:
    w.write(struct.pack('<4sIII', b'M4P1', len(items), ts, 0)); w.write(xor(bytes(toc), tseed))
    for h, salt, p, rel, n in items:
        e = xor(open(p, 'rb').read(), (h ^ ((salt * 0x9E3779B97F4A7C15) & M) ^ 0xA54FF53A5F1D36F1) & M); w.write(e)
        if old:
            if h not in old: print('new    ', rel, n)
            elif old[h] != e: print('changed', rel, len(old[h]), '->', n)
            else: same += 1
if old:
    for h in old:
        if h not in seen: print('gone    hash %016x (%d bytes)' % (h, len(old[h])))
print(len(items), 'files,', same, 'the same as before,', os.path.getsize(out), 'bytes')
