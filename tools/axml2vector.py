"""Decode compiled (binary) Android XML. decode() turns a compiled VectorDrawable back into source
XML that aapt2 can recompile (resource/theme colour references become white; the shell tints
icons when drawing). decode(b, keep_refs=True) keeps references as @0x.. / ?0x.. for inspection.
Usage: python axml2vector.py <apk> <outdir> name...   (oc_icon_<name> from res/drawable-anydpi-v21)"""
import sys, os, struct, zipfile


def decode(b, keep_refs=False):
    def strpool(off):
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
                res.append(b[p:p + 2 * l].decode('utf-16le', 'replace'))
        return res

    t, hs, total = struct.unpack_from('<HHI', b, 0)
    off = hs; strings = []; out = []; depth = 0
    while off < total:
        ct, chs, csz = struct.unpack_from('<HHI', b, off)
        if ct == 0x0001:
            strings = strpool(off)
        elif ct == 0x0102:
            ns, name = struct.unpack_from('<iI', b, off + 16)
            ao, asz, ac = struct.unpack_from('<HHH', b, off + 24)
            tag = strings[name]; attrs = []
            for k in range(ac):
                a = off + 16 + ao + k * asz
                ans, an, araw, vsz, _, vt, vd = struct.unpack_from('<iiiHBBI', b, a)
                nm = strings[an]
                if vt == 0x03: v = strings[vd]
                elif vt == 0x04: v = repr(struct.unpack('<f', struct.pack('<I', vd))[0])
                elif vt == 0x05:
                    mant = struct.unpack('<i', struct.pack('<I', vd & 0xFFFFFF00))[0]
                    val = mant * [1.0, 1 / 128., 1 / 32768., 1 / 8388608.][(vd >> 4) & 3] / 256.
                    v = '%g%s' % (val, ['px', 'dp', 'sp', 'pt', 'in', 'mm'][vd & 0xF])
                elif 0x1c <= vt <= 0x1f: v = '#%08X' % vd
                elif vt == 0x10: v = str(struct.unpack('<i', struct.pack('<I', vd))[0])
                elif vt == 0x11: v = '0x%x' % vd
                elif vt == 0x12: v = 'true' if vd else 'false'
                elif vt in (0x01, 0x02):
                    if keep_refs: v = ('@' if vt == 1 else '?') + '0x%08x' % vd
                    else: v = '#FFFFFFFF' if 'Color' in nm else None
                else: v = None
                if v is None: continue
                if not keep_refs:
                    if nm in ('fillColor', 'strokeColor') and not v.startswith('#'): v = '#FFFFFFFF'
                    if nm == 'tint': continue
                    if nm == 'fillType': v = 'evenOdd' if v == '1' else 'nonZero'
                attrs.append('android:%s="%s"' % (nm, v.replace('"', '&quot;')))
            xmlns = ' xmlns:android="http://schemas.android.com/apk/res/android"' if depth == 0 else ''
            out.append('  ' * depth + '<%s%s %s>' % (tag, xmlns, ' '.join(attrs)))
            depth += 1
        elif ct == 0x0103:
            depth -= 1
            out.append('  ' * depth + '</%s>' % strings[struct.unpack_from('<I', b, off + 20)[0]])
        off += csz
    return '<?xml version="1.0" encoding="utf-8"?>\n' + '\n'.join(out) + '\n'


if __name__ == '__main__':
    apk, outdir, names = sys.argv[1], sys.argv[2], sys.argv[3:]
    z = zipfile.ZipFile(apk); os.makedirs(outdir, exist_ok=True)
    for n in names:
        x = decode(z.read('res/drawable-anydpi-v21/oc_icon_%s.xml' % n))
        open(os.path.join(outdir, 'v40_' + n + '.xml'), 'w').write(x)
