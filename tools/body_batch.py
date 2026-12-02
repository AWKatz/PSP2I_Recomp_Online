#!/usr/bin/env python3
"""Every wearable body at once: the enemies and NPCs built like a person, converted for F2 > CHARACTER.

    python3 tools/body_batch.py --game build/PSP2i_macOS            (then --sheet to look them over)

Needs the models as GLB (Data/creature, Data/npc: psp2i --convert-models Data/unpacked) and the
unpacked files (Data/unpacked: tools/fpb_unpack.py), whose .una holds each model's joint names.
A model is wearable when its names are the player's skeleton (NPCs, human enemies: "same") or the
enemies' biped one (Pelvis .. R_Foot: "biped"); body_convert.py maps it by those names.

Writes Data/body/<model>_w.glb / _m.glb / .uvr (body_convert.py), and Data/body/bodies.tsv, read by
the game for the list: model, name, category, kind. Categories: NPC (np_), Human (enemies on the
player's skeleton), Creature, Beast (deeper than tall: four-legged builds), Large (much bigger than
the player). Bodies much bigger or smaller than the player are brought to its size. Names: the
enemy's own (its package's MotTbl<Name>.unr, words split: "Evil Shark"), NPCs' from docs/npc_bodies.tsv.
Bodies already converted are kept (--force: again). --only PREFIX converts some (en_xxx_1u).

--sheet: Data/body/sheets/*.png, every body's men's version drawn front and side, 24 a page.
"""
import argparse, os, re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import body_convert as BC

HERE = os.path.dirname(os.path.abspath(__file__))

def camel_words(s):
    s = re.sub(r'(?<=[a-z])(?=[A-Z0-9])|(?<=[A-Z])(?=[A-Z][a-z])|(?<=[0-9])(?=[A-Za-z])', ' ', s)
    return s.strip()

def enemy_names(index_path):
    """{model stem: the enemy's own name}: its package's MotTbl<Name>.unr (else ActData / Param)."""
    out = {}
    if not os.path.exists(index_path): return out
    for line in open(index_path, encoding='latin1'):
        parts = line.rstrip('\n').split('\t')
        if len(parts) < 3: continue
        files = parts[2].split(' ')
        name = None
        for pre in ('MotTbl', 'ActData', 'Param'):
            for f in files:
                m = re.fullmatch(pre + r'(\w+)\.unr', f)
                if m: name = m.group(1); break
            if name: break
        if not name: continue
        for f in files:
            if f.endswith('.unj') and (f.startswith('en_') or f.startswith('np_')):
                out.setdefault(f[:-4], camel_words(name))
    return out

def npc_names(path):
    out = {}
    if os.path.exists(path):
        for line in open(path, encoding='utf-8'):
            if line.startswith('#') or line.startswith('model\t'): continue
            p = line.rstrip('\n').split('\t')
            if len(p) >= 2 and p[1]: out[p[0]] = p[1]
    return out

def plan(game):
    """[(model, glb, una, kind, category, name, extra body_convert args)] for every wearable model."""
    data = os.path.join(game, 'Data')
    P = BC.joint_positions(BC.glb_read(os.path.join(data, 'player', 'pl_mua_la_000.glb'))[0])[1]
    names = enemy_names(os.path.join(data, 'unpacked', 'index.tsv'))
    npcs = npc_names(os.path.join(HERE, '..', 'docs', 'npc_bodies.tsv'))
    rows, skipped = [], {}
    for grp, pre in (('creature', 'en_'), ('npc', 'np_')):
        d = os.path.join(data, grp)
        if not os.path.isdir(d): continue
        for f in sorted(os.listdir(d)):
            if not f.endswith('.glb') or not f.startswith(pre): continue
            stem = f[:-4]
            una = os.path.join(data, 'unpacked', stem + '.una')
            glb = os.path.join(d, f)
            if not os.path.exists(una): skipped[stem] = 'no .una'; continue
            try:
                j = BC.glb_read(glb)[0]
                if not j.get('skins'): skipped[stem] = 'not skinned'; continue
                spec, kind = BC.auto_spec(BC.una_names(una), BC.glb_parents(j))
            except Exception as ex:
                skipped[stem] = str(ex); continue
            if not spec: skipped[stem] = kind; continue
            S = BC.joint_positions(j)[1]
            head = [i for i, nm in enumerate(spec['names']) if nm.lower() == 'head']
            hy = S[head[0]][1] if head else max(p[1] for p in S)
            args = ['--exact']
            if kind == 'same':
                args += ['--arm-spread', '0']
                cat = 'NPC' if pre == 'np_' else 'Human'
            else:
                args += ['--arm-spread', '10']
                # its size: the head's height, or most of its height or depth (bulky and four-legged ones)
                v = [q for mm in j['meshes'] for pr in mm['primitives'] for q in BC.accessor(j, BC.glb_read(glb)[1], pr['attributes']['POSITION'])]
                H = max(q[1] for q in v); D = max(q[2] for q in v) - min(q[2] for q in v)
                size = max(hy, 0.75 * H, 0.9 * D)
                r = P[13][1] / size if size > 1e-3 else 1.0
                cat = 'NPC' if pre == 'np_' else 'Beast' if D > 1.2 * H else 'Large' if r < 0.6 else 'Creature'
                if r < 0.8 or r > 1.25:                     # much bigger or smaller: brought to the player's size
                    args += ['--scale', f'{r:.4f}', '--girth', '1']
            if pre == 'np_': name = npcs.get(stem) or 'NPC ' + stem[7:]
            else: name = names.get(stem) or stem[7:]
            rows.append((stem, glb, una, kind, cat, name, args))
    return rows, skipped

def convert_one(game, row, force):
    stem, glb, una, kind, cat, name, args = row
    out = os.path.join(game, 'Data', 'body')
    if not force and os.path.exists(os.path.join(out, stem + '_m.glb')): return stem, 'kept', ''
    cmd = [sys.executable, os.path.join(HERE, 'body_convert.py'), glb, '--player-dir', os.path.join(game, 'Data', 'player'),
           '--out', out, '--una', una, '--auto'] + args
    p = subprocess.run(cmd, capture_output=True, text=True)
    for f in (stem + '.from_model.png',):
        try: os.remove(os.path.join(out, f))
        except OSError: pass
    return stem, 'ok' if p.returncode == 0 else 'failed', (p.stderr or p.stdout).strip().splitlines()[-1:] if p.returncode else ''

def sheet(game, rows):
    import io
    from PIL import Image, ImageDraw
    out = os.path.join(game, 'Data', 'body', 'sheets')
    os.makedirs(out, exist_ok=True)
    W, H, per = 240, 260, 24
    for pg in range(0, len(rows), per):
        page = rows[pg:pg + per]
        img = Image.new('RGB', (W * 6, H * ((len(page) + 5) // 6)), (36, 38, 48))
        d = ImageDraw.Draw(img)
        for k, (stem, name, cat) in enumerate(page):
            path = os.path.join(game, 'Data', 'body', stem + '_m.glb')
            ox, oy = (k % 6) * W, (k // 6) * H
            d.text((ox + 4, oy + 2), f'{name} [{cat}]', fill=(255, 255, 255))
            d.text((ox + 4, oy + 13), stem, fill=(150, 150, 160))
            if not os.path.exists(path): d.text((ox + 4, oy + 30), 'not converted', fill=(255, 90, 90)); continue
            j, b = BC.glb_read(path)
            tex = None
            if j.get('images'):
                bv = j['bufferViews'][j['images'][0]['bufferView']]; o = bv.get('byteOffset', 0)
                tex = Image.open(io.BytesIO(b[o:o + bv['byteLength']])).convert('RGB')
            tris = []
            for m in j['meshes']:
                for pr in m['primitives']:
                    Pp = BC.accessor(j, b, pr['attributes']['POSITION'])
                    U = BC.accessor(j, b, pr['attributes']['TEXCOORD_0']) if 'TEXCOORD_0' in pr['attributes'] else None
                    I = [i[0] for i in BC.accessor(j, b, pr['indices'])]
                    for q in range(0, len(I) - 2, 3):
                        t = I[q:q + 3]; col = (160, 160, 160)
                        if tex and U:
                            u = sum(U[x][0] for x in t) / 3 % 1; v = sum(U[x][1] for x in t) / 3 % 1
                            col = tex.getpixel((int(u * (tex.width - 1)), int(v * (tex.height - 1))))
                        tris.append(([Pp[x] for x in t], col))
            sc = 11.0                                       # the same scale for all: sizes compare
            cell = Image.new('RGB', (W, H - 26), (36, 38, 48))
            cd = ImageDraw.Draw(cell)
            for view, cx in ((0, W * 0.3), (2, W * 0.75)):
                a = 2 if view == 0 else 0
                for tri, col in sorted(tris, key=lambda tc: sum(p[a] for p in tc[0]) * (1 if view == 0 else -1)):
                    cd.polygon([(cx + (p[0] if view == 0 else p[2]) * sc, H - 36 - p[1] * sc) for p in tri], fill=col)
            img.paste(cell, (ox, oy + 26))
        p = os.path.join(out, f'bodies_{pg // per + 1:02d}.png')
        img.save(p)
        print(p)

def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--game', default='.', help='the game folder (its Data/ has creature, npc, player, unpacked)')
    ap.add_argument('--only', default='', help='only models starting with this')
    ap.add_argument('--force', action='store_true', help='convert again those already converted')
    ap.add_argument('--sheet', action='store_true', help='draw Data/body/sheets/*.png of the bodies')
    ap.add_argument('--jobs', type=int, default=os.cpu_count() or 4)
    a = ap.parse_args()
    rows, skipped = plan(a.game)
    rows = [r for r in rows if r[0].startswith(a.only)]
    print(f'{len(rows)} wearable models; {len(skipped)} not built like a person')
    os.makedirs(os.path.join(a.game, 'Data', 'body'), exist_ok=True)
    # bodies.tsv: every body planned (and those converted by hand before, kept)
    tsv = os.path.join(a.game, 'Data', 'body', 'bodies.tsv')
    old = {}
    if os.path.exists(tsv):
        for line in open(tsv, encoding='utf-8'):
            p = line.rstrip('\n').split('\t')
            if len(p) >= 3 and p[0] != 'model': old[p[0]] = p
    for stem, _, _, kind, cat, name, _ in rows: old[stem] = [stem, name, cat, kind]
    with open(tsv, 'w', encoding='utf-8') as f:
        f.write('model\tname\tcategory\tkind\n')
        for k in sorted(old): f.write('\t'.join(old[k][:4]) + '\n')
    if not a.sheet:
        done = {'ok': 0, 'kept': 0, 'failed': 0}
        with ThreadPoolExecutor(a.jobs) as ex:
            for stem, st, msg in ex.map(lambda r: convert_one(a.game, r, a.force), rows):
                done[st] += 1
                if st == 'failed': print(f'  {stem}: {msg}')
        print(f"converted {done['ok']}, kept {done['kept']}, failed {done['failed']} -> {os.path.join(a.game, 'Data', 'body')}")
    else:
        sheet(a.game, [(r[0], r[5], r[4]) for r in rows])

if __name__ == '__main__':
    main()
