"""Convert official Oculus 1.43 OpenGEX (.ogex) 3D models into compact binary RMSH v1 (pos[3], nrm[3], uv[2], u16 idx)."""
import os, re, struct
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = os.environ.get('RIFT_DASH_MODELS_DIR', os.path.join(ROOT, 'work', 'rift_fw', 'extracted_143', 'oculus-dash', 'dash', 'assets', 'raw', 'models'))
OUT = os.path.join(ROOT, 'app', 'assets', 'rift2', 'meshes')
os.makedirs(OUT, exist_ok=True)

def parse_float(tok):
    tok = tok.strip()
    if tok.startswith('0x') or tok.startswith('0X'):
        return struct.unpack('<f', struct.pack('<I', int(tok, 16)))[0]
    return float(tok)

def extract_block(txt, start_idx):
    i = txt.find('{', start_idx)
    if i < 0: return '', -1
    depth = 0
    for j in range(i, len(txt)):
        if txt[j] == '{': depth += 1
        elif txt[j] == '}':
            depth -= 1
            if depth == 0:
                return txt[i + 1:j], j + 1
    return '', -1

def parse_vec_array(block, n):
    # Strip C++ comments
    block = re.sub(r'//[^\n]*', '', block)
    # Find inner data block after float[n] { ... } or unsigned_int32[n] { ... }
    m = re.search(r'(?:float|unsigned_int\d+|int\d+)\s*\[\s*' + str(n) + r'\s*\]\s*\{', block)
    if not m: return np.zeros((0, n), dtype=np.float32)
    inner, _ = extract_block(block, m.start())
    tuples = re.findall(r'\{([^}]+)\}', inner)
    rows = []
    for t in tuples:
        parts = [p.strip() for p in t.split(',') if p.strip()]
        if len(parts) == n:
            rows.append([parse_float(p) for p in parts])
    return np.array(rows, dtype=np.float32)

def parse_idx_array(block):
    block = re.sub(r'//[^\n]*', '', block)
    m = re.search(r'(?:unsigned_int\d+|int\d+)\s*\[\s*3\s*\]\s*\{', block)
    if not m: return np.zeros((0, 3), dtype=np.uint32)
    inner, _ = extract_block(block, m.start())
    tuples = re.findall(r'\{([^}]+)\}', inner)
    rows = []
    for t in tuples:
        parts = [int(p.strip(), 0) for p in t.split(',') if p.strip()]
        if len(parts) == 3:
            rows.append(parts)
    return np.array(rows, dtype=np.uint32)

def parse_transform(txt):
    txt_clean = re.sub(r'//[^\n]*', '', txt)
    tm = re.search(r'Transform\s*\{', txt_clean)
    if not tm: return np.eye(4, dtype=np.float32)
    tb, _ = extract_block(txt_clean, tm.start())
    m = re.search(r'float\s*\[\s*16\s*\]\s*\{', tb)
    if not m: return np.eye(4, dtype=np.float32)
    inner, _ = extract_block(tb, m.start())
    toks = [t for t in re.split(r'[\s,{}]+', inner.strip()) if t]
    if len(toks) != 16: return np.eye(4, dtype=np.float32)
    vals = [parse_float(t) for t in toks]
    # OpenGEX column-major float[16] -> row-major 4x4 matrix
    return np.array(vals, dtype=np.float32).reshape(4, 4).T

def convert_ogex(rel_path, out_name, apply_node_tf=True):
    fp = os.path.join(BASE, rel_path)
    txt = open(fp, 'r', errors='ignore').read()
    # Distance metric (usually 0.01 -> cm to m)
    m_dist = re.search(r'Metric\s*\(\s*key\s*=\s*"distance"\s*\)\s*\{\s*float\s*\{\s*([^}]+)\}', txt)
    scale = parse_float(m_dist.group(1)) if m_dist else 1.0

    # GeometryNode Transform (OpenGEX column-major, applied before metric scale!)
    tf = parse_transform(txt) if apply_node_tf else np.eye(4, dtype=np.float32)

    pos = np.zeros((0, 3), np.float32)
    nrm = np.zeros((0, 3), np.float32)
    uv  = np.zeros((0, 2), np.float32)
    idx = np.zeros((0, 3), np.uint32)

    for m in re.finditer(r'VertexArray\s*\(\s*attrib\s*=\s*"([^"]+)"[^)]*\)', txt):
        attr = m.group(1)
        blk, _ = extract_block(txt, m.end())
        if attr == 'position' and len(pos) == 0:
            pos = parse_vec_array(blk, 3)
        elif attr == 'normal' and len(nrm) == 0:
            nrm = parse_vec_array(blk, 3)
        elif attr == 'texcoord' and len(uv) == 0:
            uv = parse_vec_array(blk, 2)

    im = re.search(r'IndexArray[^{]*\{', txt)
    if im:
        blk, _ = extract_block(txt, im.start())
        idx = parse_idx_array(blk)

    assert len(pos) > 0 and len(idx) > 0, f'Failed parse {rel_path}: pos={len(pos)} idx={len(idx)}'
    if len(nrm) != len(pos):
        nrm = np.tile(np.array([[0, 0, 1]], np.float32), (len(pos), 1))
    if len(uv) != len(pos):
        uv = np.zeros((len(pos), 2), np.float32)

    # Apply node transform + metric scale to meters
    p4 = np.c_[pos, np.ones(len(pos), np.float32)] @ tf.T
    pos_m = p4[:, :3] * scale
    nrm_m = (nrm @ tf[:3, :3].T)
    nl = np.linalg.norm(nrm_m, axis=1, keepdims=True)
    nrm_m = nrm_m / np.maximum(nl, 1e-6)

    # Flip UV v for OpenGL
    uv_gl = np.c_[uv[:, 0], 1.0 - uv[:, 1]].astype(np.float32)

    # Write RMSH v1: 'RMSH' u32 nv u32 ni, f32 vtx[nv*8] (px,py,pz,nx,ny,nz,u,v), u16 idx[ni]
    vb = np.ascontiguousarray(np.concatenate([pos_m, nrm_m, uv_gl], axis=1), dtype='<f4')
    ib = np.ascontiguousarray(idx.ravel(), dtype='<u2')
    out_data = b'RMSH' + struct.pack('<II', len(pos_m), len(ib)) + vb.tobytes() + ib.tobytes()
    out_fp = os.path.join(OUT, out_name)
    open(out_fp, 'wb').write(out_data)
    mn, mx = pos_m.min(axis=0), pos_m.max(axis=0)
    print(f'OK {out_name:24} nv={len(pos_m):5} nt={len(idx):5} sz={len(out_data):7}  '
          f'x=[{mn[0]:+.4f},{mx[0]:+.4f}] y=[{mn[1]:+.4f},{mx[1]:+.4f}] z=[{mn[2]:+.4f},{mx[2]:+.4f}]')

models = [
    (r'belt\vrBelt_dash_model.ogex',            'belt_dash.rmsh'),
    (r'belt\vrBelt_dash_icon_model.ogex',       'belt_icon.rmsh'),
    (r'belt\vrBelt_dash_infoPanel_model.ogex',  'belt_info.rmsh'),
    (r'belt\vrBelt_dash_flyoutPanel_model.ogex','belt_flyout.rmsh'),
    (r'belt\vrBelt_dash_strip.ogex',            'belt_strip.rmsh'),
    (r'belt\vrBelt_dash_soundButton_model.ogex','belt_sound.rmsh'),
    (r'keyboard\keyboardTray.ogex',             'kb_tray.rmsh'),
    (r'keyboard\keyButton.ogex',                'kb_key.rmsh'),
    (r'keyboard\keyboardCloseButton.ogex',      'kb_close.rmsh'),
    (r'ui\vrPanel.ogex',                        'vr_panel.rmsh'),
    (r'ui\vrButton.ogex',                       'vr_button.rmsh'),
]
for src, dst in models:
    convert_ogex(src, dst)
