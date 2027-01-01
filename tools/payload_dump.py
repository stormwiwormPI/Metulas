"""Minimal Android A/B OTA payload.bin extractor (full OTAs only).
Usage: python payload_dump.py <ota.zip> <outdir> [partition ...]   (no partitions = list only)"""
import sys, os, struct, zipfile, bz2, lzma


def varint(b, i):
    r = s = 0
    while True:
        c = b[i]; i += 1
        r |= (c & 0x7f) << s; s += 7
        if c < 0x80: return r, i


def fields(b):
    i, out = 0, []
    while i < len(b):
        key, i = varint(b, i)
        f, wt = key >> 3, key & 7
        if wt == 0: v, i = varint(b, i)
        elif wt == 1: v = b[i:i + 8]; i += 8
        elif wt == 5: v = b[i:i + 4]; i += 4
        elif wt == 2:
            n, i = varint(b, i); v = b[i:i + n]; i += n
        else: raise ValueError(wt)
        out.append((f, v))
    return out


def get(fl, n): return [v for f, v in fl if f == n]


def main():
    zpath, outdir, wanted = sys.argv[1], sys.argv[2], set(sys.argv[3:])
    z = zipfile.ZipFile(zpath)
    info = z.getinfo('payload.bin')
    f = open(zpath, 'rb')
    f.seek(info.header_offset); lh = f.read(30)
    base = info.header_offset + 30 + struct.unpack('<H', lh[26:28])[0] + struct.unpack('<H', lh[28:30])[0]
    f.seek(base)
    hdr = f.read(24)
    assert hdr[:4] == b'CrAU', hdr[:4]
    ver, msize = struct.unpack('>QQ', hdr[4:20])
    sigsize = struct.unpack('>I', hdr[20:24])[0] if ver >= 2 else 0
    hlen = 24 if ver >= 2 else 20
    f.seek(base + hlen); manifest = f.read(msize)
    data_off = base + hlen + msize + sigsize
    m = fields(manifest)
    bs = get(m, 3)[0] if get(m, 3) else 4096
    os.makedirs(outdir, exist_ok=True)
    for p in get(m, 13):
        pf = fields(p)
        name = get(pf, 1)[0].decode()
        ops = [fields(o) for o in get(pf, 8)]
        npi = get(pf, 7)
        size = (get(fields(npi[0]), 1) or [0])[0] if npi else 0
        print(f'{name:24s} {size / 1048576:9.1f} MiB  {len(ops)} ops', flush=True)
        if name not in wanted: continue
        out = open(os.path.join(outdir, name + '.img'), 'wb')
        for o in ops:
            t = (get(o, 1) or [0])[0]
            doff = (get(o, 2) or [0])[0]; dlen = (get(o, 3) or [0])[0]
            exts = [fields(e) for e in get(o, 6)]
            if t in (0, 1, 8):
                f.seek(data_off + doff); d = f.read(dlen)
                if t == 1: d = bz2.decompress(d)
                elif t == 8: d = lzma.decompress(d)
                pos = 0
                for e in exts:
                    sb = (get(e, 1) or [0])[0]; nb = (get(e, 2) or [0])[0]
                    out.seek(sb * bs); out.write(d[pos:pos + nb * bs]); pos += nb * bs
            elif t in (6, 7):
                for e in exts:
                    sb = (get(e, 1) or [0])[0]; nb = (get(e, 2) or [0])[0]
                    out.seek(sb * bs); out.write(b'\0' * (nb * bs))
            else:
                raise SystemExit(f'{name}: unsupported op {t} (incremental OTA?)')
        if size: out.truncate(size)
        out.close()
        print('  -> extracted', flush=True)


main()
