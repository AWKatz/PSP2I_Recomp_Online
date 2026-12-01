# Skeleton survey: for each extracted model (.glb), its skeleton's shape next to the player's.
# Usage: python3 tools/skel_survey.py Data/player/pl_mua_la_000.glb Data/creature/*.glb
# (which extracted enemies body_convert.py could put on the player skeleton)
# Per model: joints, height, the chains from the root (limbs), mirrored pairs, and a guess:
#   SAME     the player's hierarchy (NPC-like: wear directly)
#   PLAYER+  the player's joints, in place, plus extra ones (mapped to the player skeleton automatically)
#   HUMANOID mirrored legs reaching the ground and mirrored arms higher up (fit to the player skeleton)
#   OTHER    anything else (disguise only)
import json, struct, sys, os

def load(p):
    b = open(p, 'rb').read()
    n = struct.unpack_from('<I', b, 12)[0]
    return json.loads(b[20:20 + n])

def mat(nd):
    import math
    if 'matrix' in nd: return nd['matrix']
    t = nd.get('translation', [0, 0, 0]); r = nd.get('rotation', [0, 0, 0, 1]); s = nd.get('scale', [1, 1, 1])
    x, y, z, w = r
    R = [1-2*(y*y+z*z), 2*(x*y+z*w), 2*(x*z-y*w), 0, 2*(x*y-z*w), 1-2*(x*x+z*z), 2*(y*z+x*w), 0,
         2*(x*z+y*w), 2*(y*z-x*w), 1-2*(x*x+y*y), 0, 0, 0, 0, 1]
    for c in range(3):
        for k in range(3): R[c*4+k] *= s[c]
    R[12], R[13], R[14] = t
    return R

def mul(a, b):   # column-major a*b
    return [sum(a[k*4+r]*b[c*4+k] for k in range(4)) for c in range(4) for r in range(4)]

def skeleton(g):
    sk = (g.get('skins') or [{}])[0]
    joints = sk.get('joints') or list(range(len(g['nodes'])))
    parent = {}
    for i, nd in enumerate(g['nodes']):
        for c in nd.get('children', []): parent[c] = i
    world = {}
    def w(i):
        if i in world: return world[i]
        m = mat(g['nodes'][i])
        world[i] = mul(w(parent[i]), m) if i in parent else m
        return world[i]
    js = set(joints)
    par = [joints.index(parent[j]) if parent.get(j) in js else -1 for j in joints]
    pos = [tuple(w(j)[12:15]) for j in joints]
    return par, pos

def chains(par):
    kids = {i: [] for i in range(len(par))}
    for i, p in enumerate(par):
        if p >= 0: kids[p].append(i)
    out = []   # (start, length) of each branch from a branch point
    def walk(i, start, n):
        if len(kids[i]) != 1:
            if n: out.append((start, n))
            for c in kids[i]: walk(c, c, 1)
        else: walk(kids[i][0], start, n + 1)
    for r in [i for i, p in enumerate(par) if p < 0]: walk(r, r, 0)
    return kids, out

def mirrored(pos, a, b, tol):
    return abs(pos[a][0] + pos[b][0]) < tol and abs(pos[a][1] - pos[b][1]) < tol and abs(pos[a][2] - pos[b][2]) < tol and abs(pos[a][0]) > tol

def limbs(par, pos):
    """Branches off a joint with 2+ children: (start, depth, the deepest leaf's position)."""
    kids = {i: [] for i in range(len(par))}
    for i, p in enumerate(par):
        if p >= 0: kids[p].append(i)
    def deep(i):
        best = (0, pos[i])
        for c in kids[i]:
            d, e = deep(c)
            if d + 1 > best[0]: best = (d + 1, e)
        return best
    out = []
    for i, p in enumerate(par):
        if p >= 0 and len(kids[p]) >= 2:
            d, e = deep(i)
            if d >= 2: out.append((i, d, e))
    return out

def survey(path, ref_par, ref_pos):
    g = load(path)
    par, pos = skeleton(g)
    ys = [p[1] for p in pos] or [0]
    h = max(ys) - min(ys)
    tol = max(h * 0.05, 1e-3)
    L = limbs(par, pos)
    pairs = [(a, b) for i, a in enumerate(L) for b in L[i+1:]
             if abs(a[2][0] + b[2][0]) < tol and abs(a[2][1] - b[2][1]) < tol and abs(a[2][0]) > tol]
    legs = [pr for pr in pairs if min(pr[0][2][1], pr[1][2][1]) < min(ys) + h * 0.25]
    arms = [pr for pr in pairs if pr not in legs and pr[0][2][1] > min(ys) + h * 0.3]
    # the player's joints found in this model at the same place (scaled by height)
    rh = max(p[1] for p in ref_pos) - min(p[1] for p in ref_pos)
    k = h / rh if rh and h else 1
    rt = rh * 0.03
    hit = sum(1 for rp in ref_pos if any(abs(q[0] - rp[0]*k) < rt*k and abs(q[1] - rp[1]*k) < rt*k and abs(q[2] - rp[2]*k) < rt*k for q in pos))
    if par[:len(ref_par)] == ref_par: kind = 'SAME'
    elif hit >= len(ref_pos) - 1: kind = 'PLAYER+'      # the player's joints plus extras: mapped automatically
    elif legs and arms: kind = 'HUMANOID'
    else: kind = 'OTHER'
    print(f"{os.path.basename(path):<28} {kind:<9} joints {len(par):>3}  height {h:7.1f}  player joints {hit:>2}/{len(ref_pos)}  "
          f"leg pairs {len(legs)} arm pairs {len(arms)}  meshes {len(g.get('meshes', []))}")
    return kind

ref_par, ref_pos = skeleton(load(sys.argv[1]))
counts = {}
for p in sys.argv[2:]:
    try: k = survey(p, ref_par, ref_pos)
    except Exception as e: k = 'ERROR'; print(f"{os.path.basename(p):<28} error: {e}")
    counts[k] = counts.get(k, 0) + 1
print(counts)
