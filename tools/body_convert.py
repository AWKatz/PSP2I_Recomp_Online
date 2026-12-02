#!/usr/bin/env python3
"""Body converter: an extracted enemy model (.glb from EXTRACT MODELS) re-rigged onto the player
skeleton, so the character can wear it and move with the player's own animations (NPC bodies,
host/npcbody.c).

    python3 body_convert.py ENEMY.glb --player-dir Data/player --texture TEX.uvr --out Data/body

Writes, for each player skeleton (pl_wua_la_000 = women's, pl_mua_la_000 = men's):
    <out>/<enemy>_w.glb, <out>/<enemy>_m.glb   the body on that skeleton (joints named node0..27)
    <out>/<enemy>.uvr                          its texture, as the game's own texture file
    <out>/<enemy>.png                          the same texture, to look at

How: each enemy joint is mapped to a player joint by name (MAPS below; the game names every
joint). A vertex follows its joints: around the enemy joint it is turned so the enemy's bone
points along the player's bone, scaled along the bone to the player's bone length (its girth by
the square root of that), and placed at the player joint; weights blend those. Leaf joints (head,
hands, feet) keep their shape; feet are scaled to stand on the ground. Every mesh uses the body's
material 0: the game side gives the body a texture list holding only this texture.

Meshes without weights (rigid, in model space: 1mgob's head, blades and feet) follow the skinned
joint nearest their centre. A model on the player's own skeleton (SAME: 067_mn) keeps every joint
in place, scaled to the player's height.

The texture: the one saved in the model (several are packed into one, their UVs moved), or --texture: the game's .uvr (as is), or a .png (up to 256
colours: written as an 8-bit .uvr with a 32-bit palette, swizzled, as the game's own).
"""
import argparse, json, math, os, struct, sys, zlib

# ---- enemy skeletons: joint names (as the game names them) and the player joint each one follows
# Player: 0 Root 1 Navel 2 Pelvis 3 L_thigh 4 L_calf 5 L_foot 6 R_thigh 7 R_calf 8 R_foot 9 Spine
# 10 Spine1 11 Neck_root 12 Neck 13 Head 14 L_clavicle 15 L_upperarm 16 L_forearm 17 L_hand
# 18 L_weapon 19 R_clavicle 20 R_upperarm 21 R_forearm 22 R_hand 23 R_weapon 24 L_breast
# 25 R_breast 26 Belly 27 Body
# The character's body is drawn as three parts, each animating only some joints (torso: 1 9 10 12 13
# 14 15 19 20 24 25 26; legs: 1 3-9 26; arms: 10 14-17 19-22); 0 Root, 2 Pelvis, 11 Neck_root, 18/23
# the weapons and 27 Body animate in none, so maps use their neighbours (Navel, Neck) instead.
PLAYER_BONES = {  # bone: (joint, the joint its direction points to)
    'pelvis': (2, 9), 'spine': (9, 10), 'spine1': (10, 11), 'neck': (11, 13),
    'l_clav': (14, 15), 'l_upper': (15, 16), 'l_fore': (16, 17),
    'r_clav': (19, 20), 'r_upper': (20, 21), 'r_fore': (21, 22),
    'l_thigh': (3, 4), 'l_calf': (4, 5), 'r_thigh': (6, 7), 'r_calf': (7, 8),
}
SHARK = {   # Evil Shark (en_xxx_1uevi), Pal Shark (en_xxx_2upal): 23 joints
    'names': ['(root)', 'Pelvis', 'Waist', 'Chest', 'Neck', 'Head', 'Jaw', 'L_Clavicle', 'L_UpperArm',
              'L_Forearm', 'L_Hand', 'R_Clavicle', 'R_UpperArm', 'R_Forearm', 'R_Hand', 'L_Thigh',
              'L_Calf', 'L_Foot', 'R_Thigh', 'R_Calf', 'R_Foot', 'aaa_mdl', '(gel)'],
    # enemy joint: (player joint, how: a bone name above (turned onto the player's bone and fitted to
    # its length), 'turn:<bone>' (turned, its own length kept), 'keep', 'foot', or 'as:<joint>')
    'map': {0: (1, 'keep'), 1: (1, 'keep'), 2: (9, 'turn:spine'), 3: (10, 'turn:spine1'), 4: (12, 'turn:neck'),
            5: (13, 'keep'), 6: (13, 'keep'),
            7: (14, 'l_clav'), 8: (15, 'l_upper'), 9: (16, 'l_fore'), 10: (17, 'as:9'),
            11: (19, 'r_clav'), 12: (20, 'r_upper'), 13: (21, 'r_fore'), 14: (22, 'as:13'),
            15: (3, 'l_thigh'), 16: (4, 'l_calf'), 17: (5, 'foot'),
            18: (6, 'r_thigh'), 19: (7, 'r_calf'), 20: (8, 'foot'),
            21: (1, 'keep'), 22: (1, 'keep')},
    'bones': {  # enemy bone: (joint, the joint it points to), matching PLAYER_BONES
        'spine': (2, 3), 'spine1': (3, 4), 'neck': (4, 5),
        'l_clav': (7, 8), 'l_upper': (8, 9), 'l_fore': (9, 10),
        'r_clav': (11, 12), 'r_upper': (12, 13), 'r_fore': (13, 14),
        'l_thigh': (15, 16), 'l_calf': (16, 17), 'r_thigh': (18, 19), 'r_calf': (19, 20)},
}
# en_xxx_1pgob (Vahra): the shark's layout with one more head joint (names not read from the game yet)
PGOB = {
    'names': ['(root)', 'Pelvis', 'Waist', 'Chest', 'Neck', 'Head', 'Head2', 'Jaw', 'L_Clavicle', 'L_UpperArm',
              'L_Forearm', 'L_Hand', 'R_Clavicle', 'R_UpperArm', 'R_Forearm', 'R_Hand', 'L_Thigh', 'L_Calf',
              'L_Foot', 'R_Thigh', 'R_Calf', 'R_Foot', '(extra)'],
    'map': {0: (1, 'keep'), 1: (1, 'keep'), 2: (9, 'turn:spine'), 3: (10, 'turn:spine1'), 4: (12, 'turn:neck'),
            5: (13, 'keep'), 6: (13, 'keep'), 7: (13, 'keep'),
            8: (14, 'l_clav'), 9: (15, 'l_upper'), 10: (16, 'l_fore'), 11: (17, 'as:10'),
            12: (19, 'r_clav'), 13: (20, 'r_upper'), 14: (21, 'r_fore'), 15: (22, 'as:14'),
            16: (3, 'l_thigh'), 17: (4, 'l_calf'), 18: (5, 'foot'),
            19: (6, 'r_thigh'), 20: (7, 'r_calf'), 21: (8, 'foot'), 22: (1, 'keep')},
    'bones': {'spine': (2, 3), 'spine1': (3, 4), 'neck': (4, 5),
              'l_clav': (8, 9), 'l_upper': (9, 10), 'l_fore': (10, 11),
              'r_clav': (12, 13), 'r_upper': (13, 14), 'r_fore': (14, 15),
              'l_thigh': (16, 17), 'l_calf': (17, 18), 'r_thigh': (19, 20), 'r_calf': (20, 21)},
}
# en_xxx_1mgob: the shark's layout without the last (unweighted) joint
MGOB = {'names': SHARK['names'][:22], 'map': {e: v for e, v in SHARK['map'].items() if e < 22}, 'bones': SHARK['bones']}
# A model on the player's own skeleton (en_xxx_067_mn: the same 28 joints, taller): every joint stays
# where the player's is, the geometry scaled to the player's height ('at:<joint>': placed at that player
# joint, moving with the mapped one). Joints no body part animates move with a neighbour.
SAME_MOVES = {0: 1, 2: 1, 11: 10, 18: 17, 23: 22, 27: 1}
SAME = {'names': [f'node{i}' for i in range(28)], 'same': True,
        'map': {e: (SAME_MOVES.get(e, e), f'at:{e}') for e in range(28)}, 'bones': {}}
# ---- maps made from the game's own joint names (the model's .una, unpacked from the disc next to it)
def una_names(path):
    """{node index: name} from a .una (NUNN: {node, name} pairs; its .ptr lists the name pointers)."""
    d = open(path, 'rb').read()
    p = open(path + '.ptr', 'rb').read() if os.path.exists(path + '.ptr') else b''
    out = {}
    for (q,) in struct.iter_unpack('<I', p):
        if q < 4 or q + 4 > len(d): continue
        v = struct.unpack_from('<I', d, q)[0]
        if v >= len(d): continue
        nm = d[v:d.find(b'\0', v)]
        if nm and all(32 <= c < 127 for c in nm): out[struct.unpack_from('<I', d, q - 4)[0]] = nm.decode()
    return out

PLAYER_NAMES = ['navel', 'pelvis', 'l_thigh', 'l_calf', 'l_foot', 'r_thigh', 'r_calf', 'r_foot', 'spine', 'spine1',
                'neck_root', 'neck', 'head', 'l_clavicle', 'l_upperarm', 'l_forearm', 'l_hand', 'l_weapon',
                'r_clavicle', 'r_upperarm', 'r_forearm', 'r_hand', 'r_weapon', 'l_breast', 'r_breast', 'belly']   # joints 1..26

def auto_spec(names, parents):
    """A joint map from the joint names: (spec, kind) -- kind 'same' (the player's skeleton: NPCs, human
    enemies) or 'biped' (the enemies' Pelvis / Waist / Chest / Neck / Head / L_Clavicle .. R_Foot) -- or
    (None, why). Joints with other names (tails, fingers, weapons) move with their nearest mapped parent."""
    n = len(parents)
    low = [names.get(i, '').lower() for i in range(n)]
    def alias_rest(m):
        alias = {}
        for e in range(n):
            if e in m: continue
            a = parents[e]
            while a >= 0 and a not in m: a = parents[a]
            if a < 0: m[e] = (1, 'keep')
            else: alias[e] = a
        return alias
    if n >= 27 and low[1:27] == PLAYER_NAMES:
        m = {e: (SAME_MOVES.get(e, e), f'at:{e}') for e in range(28) if e < n}
        return {'names': [names.get(i, f'node{i}') for i in range(n)], 'same': True, 'map': m, 'bones': {},
                'alias': alias_rest(m)}, 'same'
    idx = {}
    for i, nm in enumerate(low):
        idx.setdefault(nm, i)
    for a_, b_ in (('neck', 'neck01'), ('neck', 'neck1'), ('waist', 'spine'), ('chest', 'spine1')):
        if a_ not in idx and b_ in idx: idx[a_] = idx[b_]   # other spellings
    J = lambda k: idx.get(k)
    need = ['l_thigh', 'l_calf', 'r_thigh', 'r_calf', 'l_upperarm', 'l_forearm', 'r_upperarm', 'r_forearm', 'head']
    miss = [k for k in need if J(k) is None]
    if miss: return None, 'no ' + ', '.join(miss)
    m, bones = {0: (1, 'keep')}, {}
    if J('pelvis') is not None: m[J('pelvis')] = (1, 'keep')
    spine = [J(k) for k in ('waist', 'chest') if J(k) is not None]
    top = J('neck') if J('neck') is not None else J('head')
    if len(spine) == 2:
        m[spine[0]] = (9, 'turn:spine'); bones['spine'] = (spine[0], spine[1])
        m[spine[1]] = (10, 'turn:spine1'); bones['spine1'] = (spine[1], top)
    elif spine:
        m[spine[0]] = (10, 'turn:spine1'); bones['spine1'] = (spine[0], top)
    if J('neck') is not None:
        m[J('neck')] = (12, 'turn:neck'); bones['neck'] = (J('neck'), J('head'))
    m[J('head')] = (13, 'keep')
    if J('jaw') is not None: m[J('jaw')] = (13, 'keep')
    for side, (clav, up, fore, hand, th, ca, ft) in (('l', (14, 15, 16, 17, 3, 4, 5)), ('r', (19, 20, 21, 22, 6, 7, 8))):
        c, u, f, h = J(side + '_clavicle'), J(side + '_upperarm'), J(side + '_forearm'), J(side + '_hand')
        if c is not None: m[c] = (clav, side + '_clav'); bones[side + '_clav'] = (c, u)
        m[u] = (up, side + '_upper'); bones[side + '_upper'] = (u, f)
        end = h
        if end is None:                                   # no hand: the forearm's first child, else itself
            kids = [k for k in range(n) if parents[k] == f]
            end = kids[0] if kids else None
        if end is not None:
            m[f] = (fore, side + '_fore'); bones[side + '_fore'] = (f, end)
            if h is not None: m[h] = (hand, f'as:{f}')
        else:
            m[f] = (fore, f'turn:{side}_upper')
        t, cv, fo = J(side + '_thigh'), J(side + '_calf'), J(side + '_foot')
        m[t] = (th, side + '_thigh'); bones[side + '_thigh'] = (t, cv)
        if fo is not None:
            m[cv] = (ca, side + '_calf'); bones[side + '_calf'] = (cv, fo)
            m[fo] = (ft, 'foot')
        else:
            m[cv] = (ca, 'keep')
    return {'names': [names.get(i, f'node{i}') for i in range(n)], 'map': m, 'bones': bones,
            'alias': alias_rest(m)}, 'biped'

def glb_parents(j):
    joints = j['skins'][0]['joints']
    par = {}
    for i, nd in enumerate(j['nodes']):
        for c in nd.get('children', []): par[c] = i
    return [joints.index(par[n]) if par.get(n) in joints else -1 for n in joints]

MAPS = {'en_xxx_1uevi': SHARK, 'en_xxx_2upal': SHARK, 'en_xxx_1pgob': PGOB, 'en_xxx_1nsha': SHARK,
        'en_xxx_4mudel': SHARK, 'en_xxx_1mgob': MGOB, 'en_xxx_067_mn': SAME}

# ---- GLB in / out
def glb_read(path):
    b = open(path, 'rb').read()
    if b[:4] != b'glTF': sys.exit(f'{path}: not a GLB file')
    jn = struct.unpack_from('<I', b, 12)[0]
    j = json.loads(b[20:20 + jn])
    bin_ = b[20 + jn + 8:] if len(b) > 20 + jn else b''
    return j, bin_

FMT = {5126: ('f', 4), 5125: ('I', 4), 5123: ('H', 2), 5121: ('B', 1), 5122: ('h', 2), 5120: ('b', 1)}
NC = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4, 'MAT4': 16}

def accessor(j, bin_, i):
    a = j['accessors'][i]; bv = j['bufferViews'][a['bufferView']]
    f, sz = FMT[a['componentType']]; n = NC[a['type']]
    off = bv.get('byteOffset', 0) + a.get('byteOffset', 0); stride = bv.get('byteStride', sz * n)
    out = [struct.unpack_from('<%d%s' % (n, f), bin_, off + k * stride) for k in range(a['count'])]
    if a.get('normalized'):
        m = {5121: 255.0, 5123: 65535.0}[a['componentType']]
        out = [tuple(x / m for x in v) for v in out]
    return out

class Writer:
    def __init__(self): self.bin = bytearray(); self.views = []; self.accs = []
    def add(self, data, ctype, typ, target=None, minmax=False):
        f, sz = FMT[ctype]; n = NC[typ]
        while len(self.bin) % 4: self.bin.append(0)
        off = len(self.bin)
        for v in data: self.bin += struct.pack('<%d%s' % (n, f), *v)
        view = {'buffer': 0, 'byteOffset': off, 'byteLength': len(self.bin) - off}
        if target: view['target'] = target
        self.views.append(view)
        acc = {'bufferView': len(self.views) - 1, 'componentType': ctype, 'count': len(data), 'type': typ}
        if minmax:
            acc['min'] = [min(v[k] for v in data) for k in range(n)]; acc['max'] = [max(v[k] for v in data) for k in range(n)]
        self.accs.append(acc)
        return len(self.accs) - 1
    def image(self, png):
        while len(self.bin) % 4: self.bin.append(0)
        off = len(self.bin); self.bin += png
        self.views.append({'buffer': 0, 'byteOffset': off, 'byteLength': len(png)})
        return len(self.views) - 1

def glb_write(path, j, bin_):
    while len(bin_) % 4: bin_.append(0)
    js = json.dumps(j, separators=(',', ':')).encode()
    js += b' ' * (-len(js) % 4)
    total = 12 + 8 + len(js) + 8 + len(bin_)
    with open(path, 'wb') as f:
        f.write(struct.pack('<III', 0x46546C67, 2, total))
        f.write(struct.pack('<II', len(js), 0x4E4F534A)); f.write(js)
        f.write(struct.pack('<II', len(bin_), 0x004E4942)); f.write(bin_)

# ---- small vector maths
def sub(a, b): return [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
def add(a, b): return [a[0] + b[0], a[1] + b[1], a[2] + b[2]]
def mulv(a, k): return [a[0] * k, a[1] * k, a[2] * k]
def dot(a, b): return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
def cross(a, b): return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
def norm(a):
    l = math.sqrt(dot(a, a)); return [a[0] / l, a[1] / l, a[2] / l] if l > 1e-9 else [0.0, 0.0, 0.0]
def length(a): return math.sqrt(dot(a, a))
def rot_between(a, b):   # 3x3 (rows) turning direction a onto direction b
    a, b = norm(a), norm(b); v = cross(a, b); c = dot(a, b)
    if c < -0.9999:      # opposite: half a turn about any axis at right angles
        ax = norm(cross(a, [1, 0, 0] if abs(a[0]) < 0.9 else [0, 1, 0]))
        return [[2 * ax[i] * ax[k] - (i == k) for k in range(3)] for i in range(3)]
    k = 1 / (1 + c)
    return [[v[0] * v[0] * k + c, v[0] * v[1] * k - v[2], v[0] * v[2] * k + v[1]],
            [v[1] * v[0] * k + v[2], v[1] * v[1] * k + c, v[1] * v[2] * k - v[0]],
            [v[2] * v[0] * k - v[1], v[2] * v[1] * k + v[0], v[2] * v[2] * k + c]]
def mat3v(m, v): return [dot(m[0], v), dot(m[1], v), dot(m[2], v)]
IDENT3 = [[1, 0, 0], [0, 1, 0], [0, 0, 1]]

def node_local(nd):
    if 'matrix' in nd: return nd['matrix']
    t = nd.get('translation', [0, 0, 0]); r = nd.get('rotation', [0, 0, 0, 1]); s = nd.get('scale', [1, 1, 1])
    x, y, z, w = r
    m = [1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0, 2 * (x * y - z * w), 1 - 2 * (x * x + z * z),
         2 * (y * z + x * w), 0, 2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0, t[0], t[1], t[2], 1]
    for c in range(3):
        for k in range(3): m[c * 4 + k] *= s[c]
    return m
def mul4(a, b): return [sum(a[k * 4 + r] * b[c * 4 + k] for k in range(4)) for c in range(4) for r in range(4)]

def joint_positions(j):
    sk = j['skins'][0]; joints = sk['joints']
    parent = {}
    for i, nd in enumerate(j['nodes']):
        for c in nd.get('children', []): parent[c] = i
    world = {}
    def w(i):
        if i not in world: world[i] = mul4(w(parent[i]), node_local(j['nodes'][i])) if i in parent else node_local(j['nodes'][i])
        return world[i]
    return joints, [w(n)[12:15] for n in joints]

# ---- textures: .uvr <-> RGBA, PNG
def uvr_read(path):
    b = open(path, 'rb').read()
    u = b.find(b'UVRT')
    if u < 0: sys.exit(f'{path}: no UVRT header')
    f0, f1 = b[u + 8], b[u + 9]; w, h = struct.unpack_from('<HH', b, u + 12)
    if f0 != 3 or (f1 & 0x7F) != 12: sys.exit(f'{path}: only 8-bit textures with a 32-bit palette are handled ({f0}, {f1 & 0x7F})')
    pal = [tuple(b[u + 16 + 4 * i:u + 20 + 4 * i]) for i in range(256)]
    px = b[u + 16 + 1024:u + 16 + 1024 + w * h]
    lin = bytearray(w * h)
    i = 0
    for by in range(h // 8):
        for bx in range(w // 16):
            for r in range(8):
                lin[(by * 8 + r) * w + bx * 16:(by * 8 + r) * w + bx * 16 + 16] = px[i:i + 16]; i += 16
    return b, w, h, [pal[v] for v in lin]

def uvr_write(w, h, rgba):
    if w & (w - 1) or h & (h - 1) or w < 16 or h < 8: sys.exit('texture: width and height must be powers of two (16+ x 8+)')
    pal = sorted(set(rgba))
    if len(pal) > 256: sys.exit(f'texture: {len(pal)} colours; reduce it to 256 first (e.g. an indexed PNG)')
    pal += [(0, 0, 0, 0)] * (256 - len(pal))
    idx = {c: i for i, c in enumerate(pal)}
    lin = bytes(idx[c] for c in rgba)
    px = bytearray()
    for by in range(h // 8):
        for bx in range(w // 16):
            for r in range(8): px += lin[(by * 8 + r) * w + bx * 16:(by * 8 + r) * w + bx * 16 + 16]
    hdr = b'GBIX' + struct.pack('<I', 8) + b'\0' * 8 + b'UVRT' + struct.pack('<I', 8 + 1024 + len(px)) + bytes([3, 0x8C, 0, 0]) + struct.pack('<HH', w, h)
    return hdr + b''.join(bytes(c) for c in pal) + bytes(px)

def png_rgba(rgba, w, h):
    raw = b''.join(b'\0' + bytes(v for c in rgba[y * w:(y + 1) * w] for v in c) for y in range(h))
    def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xFFFFFFFF)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b'')

def atlas(j, pngs, out_path):
    """The model's textures packed into one power-of-two image (rows, tallest first), reduced to 256
    colours if they have more, written to out_path. Returns {material: (u offset, v offset, u scale,
    v scale)} for the texture each material uses (its UVs must stay inside 0..1)."""
    import io
    from PIL import Image
    ims = [Image.open(io.BytesIO(p)).convert('RGBA') for p in pngs]
    order = sorted(range(len(ims)), key=lambda i: (-ims[i].height, -ims[i].width))
    best = None
    for W in (16, 32, 64, 128, 256, 512):
        if max(im.width for im in ims) > W: continue
        x = y = row = 0; place = {}
        for i in order:
            w, h = ims[i].size
            if x + w > W: x, y, row = 0, y + row, 0
            place[i] = (x, y); x += w; row = max(row, h)
        H = 8
        while H < y + row: H *= 2
        if H <= 512 and (best is None or W * H < best[0] * best[1]): best = (W, H, place)
    if not best: sys.exit('textures: too large to pack into 512x512')
    W, H, place = best
    out = Image.new('RGBA', (W, H))
    for i, (x, y) in place.items(): out.paste(ims[i], (x, y))
    if len(set(out.getdata())) > 256: out = out.quantize(256, method=Image.Quantize.FASTOCTREE).convert('RGBA')
    out.save(out_path)
    print(f'atlas {W}x{H}: ' + ', '.join(f'{j["images"][i].get("name", i)} at {place[i]}' for i in sorted(place)))
    uvmap = {}
    for m, mat in enumerate(j.get('materials', [])):
        t = mat.get('pbrMetallicRoughness', {}).get('baseColorTexture')
        if t is None: continue
        i = j['textures'][t['index']]['source']; (x, y), (w, h) = place[i], ims[i].size
        uvmap[m] = (x / W, y / H, w / W, h / H)
    return uvmap

def png_read(path):
    try:
        from PIL import Image
    except ImportError:
        sys.exit('reading a PNG needs Pillow (pip install pillow)')
    im = Image.open(path).convert('RGBA')
    return im.width, im.height, [tuple(p) for p in im.getdata()]

# ---- the conversion
ARM_L, ARM_R = {15, 16, 17}, {20, 21, 22}   # upper arm, forearm, hand
TORSO = {1, 2, 9, 10, 11, 26, 27}   # player joints of the torso (Navel .. Neck_root, Belly, Body): the head keeps its width

ARM_BONES = {'l_clav', 'l_upper', 'l_fore', 'r_clav', 'r_upper', 'r_fore'}

def convert(enemy_path, player_path, spec, out_path, uvr_png, girth_pow, scale, chest, spread, forearm, own_arms, log, uvmap=None):
    ej, eb = glb_read(enemy_path)
    pj, pb = glb_read(player_path)
    _, S = joint_positions(ej)
    pjoints, P = joint_positions(pj)
    if spec.get('same'): scale *= P[13][1] / S[13][1]      # the player's skeleton: fitted to its height
    alias = spec.get('alias', {})                          # joints that move with another (tails, fingers)
    nE = len(ej['skins'][0]['joints'])
    if nE != len(spec['names']): sys.exit(f'{enemy_path}: {nE} joints, the map has {len(spec["names"])}')
    for e in range(nE):
        if e not in spec['map'] and e not in spec.get('alias', {}): sys.exit(f'{enemy_path}: joint {e} ({spec["names"][e]}) has no place in the map')
    groundE = min(0.0, min(p[1] for p in S))     # the ground: y 0 (or a joint below it)
    # each enemy joint: rotation, scale along the bone (axis in player space), girth
    xf = {}
    for e, (p, how) in spec['map'].items():
        R, axis, k, g = IDENT3, None, 1.0, 1.0
        if own_arms and how in ARM_BONES: how = 'turn:' + how      # the enemy's own arm length
        if own_arms and how.startswith('turn:') and how[5:] not in ARM_BONES: how = 'keep'   # exact: its own spine angle
        if how.startswith('turn:'):
            ea, eb_ = spec['bones'][how[5:]]; pa, pb_ = PLAYER_BONES[how[5:]]
            R = rot_between(sub(S[eb_], S[ea]), sub(P[pb_], P[pa]))
        elif how in PLAYER_BONES:
            ea, eb_ = spec['bones'][how]; pa, pb_ = PLAYER_BONES[how]
            de, dp = sub(S[eb_], S[ea]), sub(P[pb_], P[pa])
            R = rot_between(de, dp); axis = norm(dp)
            k = length(dp) / length(de) if length(de) > 1e-6 else 1.0
            g = k ** girth_pow
        elif how == 'foot':
            k = P[p][1] / ((S[e][1] - groundE) * scale) if S[e][1] - groundE > 1e-6 else 1.0   # the sole on the ground
            axis = [0.0, 1.0, 0.0]; g = 1.0
        xf[e] = [R, axis, k, g, p, how]
    for e, v in xf.items():            # 'as:<joint>': the parent's turn and girth (hands)
        if v[5].startswith('as:'):
            src = xf[int(v[5][3:])]; v[0], v[3] = src[0], src[3]; v[1], v[2] = None, 1.0
    # where each joint's geometry hangs: at its player joint; with the enemy's own arms, the arm chain
    # where its parent carries the enemy's joint (the shoulders keep their width), parents first
    anchor = {e: P[int(xf[e][5][3:]) if xf[e][5].startswith('at:') else xf[e][4]] for e in xf}
    epar = {}
    for i, nd in enumerate(ej['nodes']):
        for c in nd.get('children', []): epar[c] = i
    ejoints = ej['skins'][0]['joints']
    def eparent(e):
        n = epar.get(ejoints[e]); pe = ejoints.index(n) if n in ejoints else -1
        while pe in alias: pe = alias[pe]                  # a joint that moves with another: that one
        return pe
    def place(e, v):
        R, axis, k, g, p, _ = xf[e]
        d = mat3v(R, sub(v, S[e]))
        if xf[e][5] not in PLAYER_BONES: d = mulv(d, scale)      # fitted bones take the player's length instead
        if axis is not None:
            along = dot(d, axis); d = add(mulv(sub(d, mulv(axis, along)), g), mulv(axis, along * k))
        else:
            d = mulv(d, g)
        return add(anchor[e], d)
    if own_arms:
        # the arm chain and the spine (its own shape: hunched), each where its parent carries it
        arm = [] if spec.get('same') else [e for e in sorted(xf) if spec['map'][e][1] in ARM_BONES or spec['map'][e][1].startswith('as:') or
               (spec['map'][e][1].startswith('turn:') and spec['map'][e][1][5:] not in ARM_BONES) or spec['map'][e][0] == 13]
        for e in arm:                                  # (sorted: the enemy's parents come first)
            pe = eparent(e)
            if pe >= 0: anchor[e] = place(pe, S[e])
    for e in sorted(xf):
        R, axis, k, g, p, how = xf[e]
        log(f'  {spec["names"][e]:<12} -> player joint {p:>2} ({how}{f", length x{k:.2f}, girth x{g:.2f}" if axis else ""})')

    # joints the skinned geometry uses: a mesh without weights (rigid: 1mgob's head, blades and feet,
    # in model space) follows the one of these nearest its centre
    used = set()
    for mesh in ej['meshes']:
        for pr in mesh['primitives']:
            if 'JOINTS_0' in pr['attributes']:
                for jn, wt in zip(accessor(ej, eb, pr['attributes']['JOINTS_0']), accessor(ej, eb, pr['attributes']['WEIGHTS_0'])):
                    used.update(spec.get('alias', {}).get(j, j) for j, w in zip(jn, wt) if w > 0)
    W = Writer()
    out = {'asset': {'version': '2.0', 'generator': 'PSP2i body_convert.py'}, 'scene': 0}
    nodes = [dict(n) for n in pj['nodes'][:len(pjoints)]]   # the player's skeleton, as extracted (node0..)
    ibm = accessor(pj, pb, pj['skins'][0]['inverseBindMatrices'])
    ibm_acc = W.add(ibm, 5126, 'MAT4')
    meshes = []
    for mi, mesh in enumerate(ej['meshes']):
        prims = []
        for pr in mesh['primitives']:
            at = pr['attributes']
            pos = accessor(ej, eb, at['POSITION'])
            nrm = accessor(ej, eb, at['NORMAL']) if 'NORMAL' in at else None
            uv = accessor(ej, eb, at['TEXCOORD_0']) if 'TEXCOORD_0' in at else None
            if uv and uvmap and pr.get('material') in uvmap:       # its texture's place in the atlas
                ox, oy, sx, sy = uvmap[pr['material']]
                uv = [(ox + u * sx, oy + v * sy) for u, v in uv]
            if 'JOINTS_0' in at:
                jn = accessor(ej, eb, at['JOINTS_0']); wt = accessor(ej, eb, at['WEIGHTS_0'])
                if alias: jn = [tuple(alias.get(x, x) for x in v) for v in jn]
            else:
                c = mulv([sum(v[k] for v in pos) for k in range(3)], 1 / max(len(pos), 1))
                near = min(used or xf, key=lambda e: length(sub(S[e], c)))
                log(f'  mesh {mi} (rigid, {len(pos)} vertices) -> {spec["names"][near]}')
                jn = [(near, 0, 0, 0)] * len(pos); wt = [(1.0, 0.0, 0.0, 0.0)] * len(pos)
            idx = [i[0] for i in accessor(ej, eb, pr['indices'])] if 'indices' in pr else list(range(len(pos)))
            npos, nnrm, njn, nwt = [], [], [], []
            for vi in range(len(pos)):
                acc, an, merged = [0.0, 0.0, 0.0], [0.0, 0.0, 0.0], {}
                for jj, ww in zip(jn[vi], wt[vi]):
                    if ww <= 0: continue
                    acc = add(acc, mulv(place(jj, pos[vi]), ww))
                    if nrm: an = add(an, mulv(mat3v(xf[jj][0], nrm[vi]), ww))
                    pj_ = xf[jj][4]; merged[pj_] = merged.get(pj_, 0) + ww
                tw = sum(merged.values()) or 1.0
                # the torso and head narrowed sideways: the player's arms hang from narrow shoulders
                wt_torso = sum(w for p, w in merged.items() if p in TORSO) / tw
                acc = [acc[0] * (1 - (1 - chest) * wt_torso), acc[1], acc[2]]
                # the arms held out a little (their geometry turned outward about the shoulder), the
                # forearms (the blades) a little smaller about the elbow: hanging arms clear the body
                for side, (sh, el, arm, sign) in enumerate(((15, 16, ARM_L, 1), (20, 21, ARM_R, -1))):
                    wa = sum(w for p, w in merged.items() if p in arm) / tw
                    if wa <= 0: continue
                    wf = sum(w for p, w in merged.items() if p in arm and p != sh) / tw
                    v = acc
                    if wf > 0 and forearm != 1:
                        f = 1 - (1 - forearm) * wf
                        v = add(P[el], mulv(sub(v, P[el]), f))
                    a = math.radians(spread) * sign * wa
                    d = sub(v, P[sh])
                    v = [P[sh][0] + d[0] * math.cos(a) - d[1] * math.sin(a), P[sh][1] + d[0] * math.sin(a) + d[1] * math.cos(a), v[2]]
                    acc = v
                pairs = sorted(merged.items(), key=lambda kv: -kv[1])[:4]
                pairs += [(0, 0.0)] * (4 - len(pairs))
                npos.append(mulv(acc, 1 / tw)); nnrm.append(norm(an) if nrm else None)
                njn.append(tuple(p for p, _ in pairs)); nwt.append(tuple(w / tw for _, w in pairs))
            a = {'POSITION': W.add(npos, 5126, 'VEC3', 34962, True)}
            if nrm: a['NORMAL'] = W.add(nnrm, 5126, 'VEC3', 34962)
            if uv: a['TEXCOORD_0'] = W.add(uv, 5126, 'VEC2', 34962)
            a['JOINTS_0'] = W.add(njn, 5123, 'VEC4', 34962)
            a['WEIGHTS_0'] = W.add(nwt, 5126, 'VEC4', 34962)
            prims.append({'attributes': a, 'indices': W.add([(i,) for i in idx], 5125, 'SCALAR', 34963), 'material': 0})
        meshes.append({'primitives': prims})
        nodes.append({'name': f'mesh{mi}', 'mesh': mi, 'skin': 0})
    out['nodes'] = nodes
    out['scenes'] = [{'nodes': [0] + list(range(len(pjoints), len(nodes)))}]
    out['skins'] = [{'inverseBindMatrices': ibm_acc, 'joints': list(range(len(pjoints)))}]
    out['meshes'] = meshes
    mat = {'name': 'body', 'pbrMetallicRoughness': {'metallicFactor': 0, 'roughnessFactor': 1}, 'doubleSided': True, 'extras': {'psp_material': 0}}
    if uvr_png:
        name, png = uvr_png
        out['images'] = [{'name': name, 'mimeType': 'image/png', 'bufferView': W.image(png)}]
        out['textures'] = [{'source': 0}]
        mat['pbrMetallicRoughness']['baseColorTexture'] = {'index': 0}
    out['materials'] = [mat]
    out['accessors'] = W.accs; out['bufferViews'] = W.views; out['buffers'] = [{'byteLength': len(W.bin)}]
    glb_write(out_path, out, W.bin)

def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('enemy', help='the enemy model, as EXTRACT MODELS wrote it (Data/creature/en_xxx_....glb)')
    ap.add_argument('--player-dir', required=True, help='where pl_wua_la_000.glb and pl_mua_la_000.glb are (Data/player)')
    ap.add_argument('--texture', help='its texture: the game\'s .uvr, or a .png (256 colours at most); default: the model\'s own')
    ap.add_argument('--out', required=True, help='the folder to write to (the game reads Data/body)')
    ap.add_argument('--scale', type=float, default=1.0, help='the enemy\'s size on the player (parts not fitted to a player bone; 1)')
    ap.add_argument('--chest', type=float, default=0.85, help='the torso\'s width, so the player\'s arms clear it (0.85)')
    ap.add_argument('--arm-spread', type=float, default=25, help='degrees the arms are held out from the body (25)')
    ap.add_argument('--forearm', type=float, default=1.0, help='the forearms\' size (the shark\'s blades; 1)')
    ap.add_argument('--arm-length', choices=('player', 'own'), default='player',
                    help='the arms fitted to the player\'s length, or the enemy\'s own (player)')
    ap.add_argument('--exact', action='store_true',
                    help='the enemy\'s own shape: --chest 1 --forearm 1 --arm-length own (its size unless --scale says), arms held out 10 degrees unless --arm-spread says')
    ap.add_argument('--girth', type=float, default=0.0, help='how girth follows a bone\'s length change (0 none: the enemy\'s own thickness, 1 the same; 0)')
    ap.add_argument('--una', help="the model's joint names (.una from tools/fpb_unpack.py); default: Data/unpacked/<name>.una "
                    "next to the model's Data folder. Used when the model has no hand-made map (or with --auto)")
    ap.add_argument('--auto', action='store_true', help='map by the joint names even when a hand-made map exists')
    a = ap.parse_args()
    if a.exact:
        a.chest, a.forearm, a.arm_length = 1.0, 1.0, 'own'          # (--scale / --girth given: kept)
        if a.arm_spread == ap.get_default('arm_spread'): a.arm_spread = 10.0
    stem = os.path.splitext(os.path.basename(a.enemy))[0]
    spec = None if a.auto else MAPS.get(stem)
    if not spec:
        una = a.una or os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(a.enemy))), 'unpacked', stem + '.una')
        if not os.path.exists(una): sys.exit(f'{stem}: no joint map and no {una} (tools/fpb_unpack.py writes it)')
        ej, _ = glb_read(a.enemy)
        spec, kind = auto_spec(una_names(una), glb_parents(ej))
        if not spec: sys.exit(f'{stem}: not built like a person ({kind})')
        print(f'{stem}: mapped by joint names ({kind})')
    os.makedirs(a.out, exist_ok=True)
    tex, uvmap = None, None
    if not a.texture:                  # the texture saved in the model (EXTRACT MODELS), if any
        j, b = glb_read(a.enemy)
        if j.get('images'):
            pngs = []
            for im in j['images']:
                bv = j['bufferViews'][im['bufferView']]
                pngs.append(b[bv.get('byteOffset', 0):bv.get('byteOffset', 0) + bv['byteLength']])
            a.texture = os.path.join(a.out, stem + '.from_model.png')
            if len(pngs) == 1:
                open(a.texture, 'wb').write(pngs[0])
            else:                      # several: packed into one (the body has one texture)
                uvmap = atlas(j, pngs, a.texture)
    if a.texture:
        if a.texture.lower().endswith('.png'):
            w, h, rgba = png_read(a.texture); uvr = uvr_write(w, h, rgba)
        else:
            uvr, w, h, rgba = uvr_read(a.texture)
        open(os.path.join(a.out, stem + '.uvr'), 'wb').write(uvr)
        png = png_rgba(rgba, w, h)
        open(os.path.join(a.out, stem + '.png'), 'wb').write(png)
        tex = (stem + '.uvr', png)
        print(f'{stem}.uvr: {w}x{h}')
    for sex, pl in (('w', 'pl_wua_la_000'), ('m', 'pl_mua_la_000')):
        path = os.path.join(a.player_dir, pl + '.glb')
        if not os.path.exists(path): print(f'{path}: missing, skipped'); continue
        out = os.path.join(a.out, f'{stem}_{sex}.glb')
        print(f'{out}: on {pl}')
        convert(a.enemy, path, spec, out, tex, a.girth, a.scale, a.chest, a.arm_spread, a.forearm, a.arm_length == 'own', print, uvmap)

if __name__ == '__main__':
    main()
