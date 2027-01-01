"""Tiny read-only ext4 reader. Usage:
  python ext4x.py <img> list                       -> prints every path with size
  python ext4x.py <img> extract <outdir> <path-prefix> [...]
Run with MSYS_NO_PATHCONV=1 under Git Bash so /system/... arguments are not rewritten."""
import sys, os, struct


class Ext4:
    def __init__(s, path):
        s.f = open(path, 'rb'); s.f.seek(1024); sb = s.f.read(1024)
        assert struct.unpack_from('<H', sb, 56)[0] == 0xEF53
        s.bs = 1024 << struct.unpack_from('<I', sb, 24)[0]
        s.ipg = struct.unpack_from('<I', sb, 40)[0]
        s.isz = struct.unpack_from('<H', sb, 88)[0]
        inc = struct.unpack_from('<I', sb, 96)[0]
        s.dsz = (struct.unpack_from('<H', sb, 254)[0] if inc & 0x80 else 32) or 32
        s.gdt = (1 if s.bs > 1024 else 2) * s.bs

    def rd(s, off, n): s.f.seek(off); return s.f.read(n)

    def inode(s, ino):
        g, i = divmod(ino - 1, s.ipg)
        d = s.rd(s.gdt + g * s.dsz, s.dsz)
        it = struct.unpack_from('<I', d, 8)[0] | ((struct.unpack_from('<I', d, 0x28)[0] << 32) if s.dsz >= 64 else 0)
        return s.rd(it * s.bs + i * s.isz, s.isz)

    def extents(s, blk):
        magic, n, _, depth = struct.unpack_from('<HHHH', blk, 0)
        assert magic == 0xF30A
        for k in range(n):
            e = blk[12 + 12 * k: 24 + 12 * k]
            if depth == 0:
                lb, ln, hi, lo = struct.unpack('<IHHI', e)
                if ln > 32768: ln -= 32768
                yield lb, (hi << 32) | lo, ln
            else:
                lb, lo, hi = struct.unpack_from('<IIH', e)
                yield from s.extents(s.rd(((hi << 32) | lo) * s.bs, s.bs))

    def data(s, ino_b, out=None):
        size = struct.unpack_from('<I', ino_b, 4)[0] | (struct.unpack_from('<I', ino_b, 108)[0] << 32)
        flags = struct.unpack_from('<I', ino_b, 32)[0]
        iblock = ino_b[40:100]
        if flags & 0x10000000: return iblock[:size]
        buf = bytearray(size) if out is None else None

        def put(off, chunk):
            if out: out.seek(off); out.write(chunk)
            else: buf[off:off + len(chunk)] = chunk
        if flags & 0x80000:
            for lb, pb, ln in s.extents(iblock):
                off = lb * s.bs
                if off >= size: continue
                put(off, s.rd(pb * s.bs, min(ln * s.bs, size - off)))
        else:
            ptrs = struct.unpack('<15I', iblock)
            blocks = list(ptrs[:12])

            def ind(b, lvl):
                if not b: return []
                ps = struct.unpack('<%dI' % (s.bs // 4), s.rd(b * s.bs, s.bs))
                return list(ps) if lvl == 1 else [x for p in ps for x in ind(p, lvl - 1)]
            blocks += ind(ptrs[12], 1) + ind(ptrs[13], 2) + ind(ptrs[14], 3)
            for k, b in enumerate(blocks):
                off = k * s.bs
                if off >= size: break
                n = min(s.bs, size - off)
                put(off, s.rd(b * s.bs, n) if b else b'\0' * n)
        if out: out.truncate(size); return None
        return bytes(buf)

    def walk(s, ino=2, path=''):
        d = s.data(s.inode(ino)); i = 0
        while i < len(d):
            child, rl, nl, ft = struct.unpack_from('<IHBB', d, i)
            if rl == 0: break
            name = d[i + 8:i + 8 + nl].decode('utf-8', 'replace')
            if child and name not in ('.', '..'):
                p = path + '/' + name
                cb = s.inode(child)
                mode = struct.unpack_from('<H', cb, 0)[0] & 0xF000
                yield p, child, mode, struct.unpack_from('<I', cb, 4)[0]
                if mode == 0x4000: yield from s.walk(child, p)
            i += rl


if __name__ == '__main__':
    fs = Ext4(sys.argv[1])
    if sys.argv[2] == 'list':
        for p, ino, mode, size in fs.walk():
            print({0x4000: 'd', 0xA000: 'l'}.get(mode, 'f'), size, p)
    else:
        outdir, prefixes = sys.argv[3], sys.argv[4:]
        for p, ino, mode, size in fs.walk():
            if not any(p.startswith(x) for x in prefixes): continue
            dst = os.path.join(outdir, p.lstrip('/'))
            if mode == 0x4000: os.makedirs(dst, exist_ok=True)
            elif mode == 0x8000:
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                with open(dst, 'wb') as o: fs.data(fs.inode(ino), o)
