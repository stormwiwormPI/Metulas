"""Minimal resources.arsc reader: resource id -> (type, name, value). Style bags come back as
{'parent': id, 'items': [(attr_id, value_type, data)]}.
Usage: python arsc.py <apk> [type/name filter]"""
import struct, sys, zipfile


def strpool(b, off):
    _, hsz, sz, n, ns, flags, so, sso = struct.unpack_from('<HHIIIIII', b, off)
    utf8 = flags & 0x100
    offs = struct.unpack_from('<%dI' % n, b, off + hsz)
    res = []
    for o in offs:
        p = off + so + o
        if utf8:
            l = b[p]; p += 2 if l & 0x80 else 1
            l = b[p]
            if l & 0x80: l = ((l & 0x7f) << 8) | b[p + 1]; p += 2
            else: p += 1
            res.append(b[p:p + l].decode('utf-8', 'replace'))
        else:
            l = struct.unpack_from('<H', b, p)[0]; p += 2
            if l & 0x8000: l = ((l & 0x7fff) << 16) | struct.unpack_from('<H', b, p)[0]; p += 2
            res.append(b[p:p + 2 * l].decode('utf-16le', 'replace'))
    return res


def dim(vd):
    mant = struct.unpack('<i', struct.pack('<I', vd & 0xFFFFFF00))[0]
    v = mant * [1.0, 1 / 128., 1 / 32768., 1 / 8388608.][(vd >> 4) & 3] / 256.
    return '%g%s' % (v, ['px', 'dp', 'sp', 'pt', 'in', 'mm'][vd & 0xF])


def parse(b):
    out = {}
    t, hs, size, npk = struct.unpack_from('<HHII', b, 0)
    off = hs
    gstr = None
    while off < size:
        ct, chs, csz = struct.unpack_from('<HHI', b, off)
        if ct == 0x0001:
            gstr = strpool(b, off)
        elif ct == 0x0200:
            pid = struct.unpack_from('<I', b, off + 8)[0]
            type_off, _, key_off = struct.unpack_from('<III', b, off + 268)
            types = strpool(b, off + type_off)
            keys = strpool(b, off + key_off)
            p = off + chs
            while p < off + csz:
                ct2, chs2, csz2 = struct.unpack_from('<HHI', b, p)
                if ct2 == 0x0201:
                    tid, flags, _, cnt, start = struct.unpack_from('<BBHII', b, p + 8)
                    offs = struct.unpack_from('<%dI' % cnt, b, p + chs2)
                    for i, eo in enumerate(offs):
                        if eo == 0xFFFFFFFF: continue
                        e = p + start + eo
                        esz, eflags, kidx = struct.unpack_from('<HHI', b, e)
                        rid = (pid << 24) | (tid << 16) | i
                        if rid in out: continue
                        if not eflags & 1:
                            _, _, vt, vd = struct.unpack_from('<HBBI', b, e + esz)
                            if vt == 3 and gstr: val = gstr[vd]
                            elif vt == 5: val = dim(vd)
                            elif 0x1c <= vt <= 0x1f: val = '#%08X' % vd
                            elif vt == 1: val = '@0x%08x' % vd
                            elif vt == 2: val = '?0x%08x' % vd
                            elif vt == 4: val = repr(struct.unpack('<f', struct.pack('<I', vd))[0])
                            else: val = '%d:0x%x' % (vt, vd)
                        else:
                            parent, cnt2 = struct.unpack_from('<II', b, e + 8)
                            items = []
                            for k in range(cnt2):
                                nm, _, _, vt, vd = struct.unpack_from('<IHBBI', b, e + esz + k * 12)
                                items.append((nm, vt, vd))
                            val = {'parent': parent, 'items': items}
                        out[rid] = (types[tid - 1], keys[kidx], val)
                p += csz2
        off += csz
    return out


if __name__ == '__main__':
    tab = parse(zipfile.ZipFile(sys.argv[1]).read('resources.arsc'))
    flt = sys.argv[2] if len(sys.argv) > 2 else ''
    for rid, (t, n, v) in sorted(tab.items()):
        if flt in '%s/%s' % (t, n) and not isinstance(v, dict):
            print(('0x%08x %s/%s = %s' % (rid, t, n, v)).encode('ascii', 'replace').decode())
