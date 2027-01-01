#!/usr/bin/env python3
"""Compiles the Vulkan form of the shader in compose.h -> compose_spv.h.   py shader.py <glslc.exe>"""
import os, re, struct, subprocess, sys, tempfile
D = os.path.dirname(os.path.abspath(__file__)); s = open(os.path.join(D, 'compose.h'), encoding='utf-8').read()
body = re.search(r'#define COMPOSE_BODY R"\((.*?)\)"', s, re.S).group(1); block = re.search(r'#define COMPOSE_BLOCK "(.*?)\\n"', s).group(1)
vs = '#version 450\nlayout(location=0) out vec2 vUV;\nvoid main() { vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2); vUV = vec2(p.x, 1.0 - p.y); gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }\n'
fs = '#version 450\nlayout(location=0) in vec2 vUV; layout(location=0) out vec4 o;\nlayout(set=0, binding=1) uniform sampler2D tex;\nlayout(std140, set=0, binding=0) uniform B ' + block + body.replace('FETCH', 'textureLod(tex, uv, 0.0)')
out = '// made by shader.py from compose.h\n#pragma once\n#include <stdint.h>\n'
with tempfile.TemporaryDirectory() as t:
    for n, src in (('vert', vs), ('frag', fs)):
        p = os.path.join(t, 'a.' + n); open(p, 'w').write(src)
        r = subprocess.run([sys.argv[1], '-O', p, '-o', p + '.spv'], capture_output=True, text=True)
        if r.returncode: sys.exit(r.stderr)
        b = open(p + '.spv', 'rb').read(); w = struct.unpack('<%dI' % (len(b) // 4), b)
        out += 'static const uint32_t COMPOSE_%s[] = {%s};\n' % (n.upper(), ','.join('0x%x' % x for x in w))
open(os.path.join(D, 'compose_spv.h'), 'w', newline='\n').write(out); print('compose_spv.h', len(out))
