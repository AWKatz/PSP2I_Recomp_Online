#!/usr/bin/env python3
"""Unpacker: the game's own files, straight from the disc image (game.iso).

    python3 tools/fpb_unpack.py --iso build/PSP2i_macOS/game.iso --out build/PSP2i_macOS/Data/unpacked --only en_,np_,pl_

The disc holds two archives: PSP_GAME/INSDIR/MEDIA.FPB (characters, NPCs, enemies, weapons) and
PSP_GAME/USRDIR/file.fpb (maps, objects, effects, quests). Both are runs of packages (NBL): a
header "NMLL" with a table of files, their data, a pointer table, then a texture part "TMLL".

    header    +4 version (2; 0x1002 = flag 0x10: not read here yet), +8 header size, +0xC files,
              +0x10 unpacked size, +0x14 packed size (0: stored), +0x18 pointer-table size, +0x1C key
    files     from +0x30 (TMLL: +0x20), 0x60 bytes each: a tag, then at +0x10 the name (32 bytes)
              and {offset, size, pointer-table offset, pointer-table size} (16), both encrypted
    data      at the header size rounded up to 0x800: encrypted, then PRS-compressed (or a gzip file)
    pointers  the offsets of the pointers in each file, and the pointers, from the start of the
              package's data: the game adds that address when it loads one. Written here from
              the file's own start, as <name>.ptr (u32 list) next to it
    TMLL      the same layout, its data PRS-compressed but not encrypted (textures: .uvr)

The cipher is Blowfish with two changes: the key's bytes go into the P-array little-endian, and the
round function takes the S-box bytes from the low end. Its tables are read from EBOOT.BIN (the
decrypted one the port runs: --eboot, default next to the .iso), so none of the game is in here.

Packages sit at 0x40 boundaries (inside the archives' pack files). Writes each file once (the same
file in several packages: the first), <name>.ptr where it has pointers, and index.tsv: each
package's files, which also names each enemy (its package holds Param<Name>.unr).
"""
import argparse, gzip, mmap, os, struct, sys

# ---- the disc image (ISO 9660)
def iso_find(m, path):
    """(byte offset, size) of a file in the image, by its path ('PSP_GAME/INSDIR/MEDIA.FPB')."""
    pvd = 16 * 2048
    lba, size = struct.unpack_from('<I', m, pvd + 156 + 2)[0], struct.unpack_from('<I', m, pvd + 156 + 10)[0]
    for part in path.split('/'):
        d = m[lba * 2048:lba * 2048 + size]
        i, found = 0, None
        while i < len(d):
            n = d[i]
            if n == 0: i = (i // 2048 + 1) * 2048; continue
            name = d[i + 33:i + 33 + d[i + 32]].decode('latin1').split(';')[0]
            if name.upper() == part.upper():
                found = (struct.unpack_from('<I', d, i + 2)[0], struct.unpack_from('<I', d, i + 10)[0]); break
            i += n
        if not found: return None
        lba, size = found
    return lba * 2048, size

# ---- the cipher
M32 = 0xFFFFFFFF
class Cipher:
    def __init__(self, tables, key):
        P = list(tables[:18]); S = [list(tables[18 + 256 * i:18 + 256 * (i + 1)]) for i in range(4)]
        n = len(key)
        for i in range(18):
            P[i] ^= key[(i * 4) % n] | key[(i * 4 + 1) % n] << 8 | key[(i * 4 + 2) % n] << 16 | key[(i * 4 + 3) % n] << 24
        self.P, self.S = P, S
        L = R = 0
        for i in range(0, 18, 2): L, R = self._enc(L, R); P[i], P[i + 1] = L, R
        for s in S:
            for i in range(0, 256, 2): L, R = self._enc(L, R); s[i], s[i + 1] = L, R
    def _enc(self, L, R):
        P, (S0, S1, S2, S3) = self.P, self.S
        for i in range(16):
            L ^= P[i]
            R ^= ((((S0[L & 255] + S1[(L >> 8) & 255]) & M32) ^ S2[(L >> 16) & 255]) + S3[L >> 24]) & M32
            L, R = R, L
        return R ^ P[17], L ^ P[16]
    def decrypt(self, data):
        P, (S0, S1, S2, S3) = self.P, self.S
        n = len(data) // 8
        w = list(struct.unpack_from('<%dI' % (2 * n), data))
        for k in range(0, 2 * n, 2):
            L, R = w[k], w[k + 1]
            for i in range(17, 1, -1):
                L ^= P[i]
                R ^= ((((S0[L & 255] + S1[(L >> 8) & 255]) & M32) ^ S2[(L >> 16) & 255]) + S3[L >> 24]) & M32
                L, R = R, L
            w[k], w[k + 1] = R ^ P[0], L ^ P[1]
        return struct.pack('<%dI' % (2 * n), *w) + bytes(data[8 * n:])

def eboot_tables(path):
    b = open(path, 'rb').read()
    i = b.find(struct.pack('<3I', 0x243F6A88, 0x85A308D3, 0x13198A2E))
    if i < 0 or b[:4] != b'\x7fELF':
        sys.exit(f'{path}: no cipher tables (the decrypted EBOOT.BIN the port runs is needed)')
    return struct.unpack_from('<%dI' % (18 + 1024), b, i)

# ---- PRS (as the game's 0x08D5DEE8)
def prs(src, size):
    out = bytearray(); i = 0; bits = 0; nb = 0; n = len(src)
    while len(out) < size and i < n:
        if nb == 0: bits = src[i]; i += 1; nb = 8
        b = bits & 1; bits >>= 1; nb -= 1
        if b: out.append(src[i]); i += 1; continue
        if nb == 0: bits = src[i]; i += 1; nb = 8
        b = bits & 1; bits >>= 1; nb -= 1
        if b:
            v = src[i] | src[i + 1] << 8; i += 2
            if v == 0: break
            off = (v >> 3) - 0x2000; c = v & 7
            if c == 0: c = src[i] + 1; i += 1
            else: c += 2
        else:
            c = 0
            for _ in range(2):
                if nb == 0: bits = src[i]; i += 1; nb = 8
                c = c << 1 | (bits & 1); bits >>= 1; nb -= 1
            c += 2; off = src[i] - 0x100; i += 1
        s = len(out) + off
        if s < 0: raise ValueError('PRS: back reference before the start')
        if off + c <= 0: out += out[s:s + c]
        else:
            for k in range(c): out.append(out[s + k])
    return bytes(out[:size])

# ---- packages
def section(m, a, tables, key, toc_at, align):
    """(files [(name, data, pointer offsets)], end) of the NMLL/TMLL section at byte a."""
    magic, ver, _, hsize, count, unpacked, packed, ptsize, own_key = struct.unpack_from('<4sHHIIIIII', m, a)
    enc = key != b'\0\0\0\0'
    c = Cipher(tables, key) if enc else None
    rd = (lambda q, n: c.decrypt(bytes(m[q:q + n]))) if enc else (lambda q, n: bytes(m[q:q + n]))
    toc = []
    for e in range(count):
        q = a + toc_at + e * 0x60
        name = rd(q + 0x10, 0x20).split(b'\0')[0].decode('latin1')
        toc.append((name,) + struct.unpack('<4I', rd(q + 0x30, 0x10)))
    ds = (hsize + align - 1) & ~(align - 1)
    stored = packed == 0
    n = unpacked if stored else packed
    raw = bytes(m[a + ds:a + ds + n])                  # (whole 8-byte blocks are encrypted; the tail is plain)
    if magic == b'NMLL' and enc: raw = c.decrypt(raw)
    if raw[:2] == b'\x1f\x8b': data = gzip.decompress(raw)
    elif stored: data = raw[:unpacked]
    else: data = prs(raw, unpacked)
    pe = (ds + n + align - 1) & ~(align - 1)
    ptab = bytes(m[a + pe:a + pe + ptsize])
    files = []
    for name, off, size, po, ps in toc:
        # the pointer table and the pointers count from the start of the package's data: made the
        # file's own (offsets from its start, as the game has them once it adds the file's address)
        body = bytearray(data[off:off + size])
        own = []
        if ps and po + ps <= len(ptab):
            for (q,) in struct.iter_unpack('<I', ptab[po:po + ps]):
                q -= off
                if 0 <= q <= size - 4:
                    struct.pack_into('<I', body, q, (struct.unpack_from('<I', body, q)[0] - off) & 0xFFFFFFFF)
                    own.append(q)
        files.append((name, bytes(body), struct.pack('<%dI' % len(own), *own)))
    return files, (pe + ptsize + align - 1) & ~(align - 1), ver

def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--iso', required=True, help='the disc image (game.iso)')
    ap.add_argument('--eboot', help='the decrypted EBOOT.BIN (default: next to the .iso)')
    ap.add_argument('--out', required=True, help='the folder to write to')
    ap.add_argument('--archive', choices=('media', 'file', 'all'), default='media',
                    help='MEDIA.FPB (characters, enemies, weapons: default), file.fpb (maps, objects), or both')
    ap.add_argument('--only', default='', help='only packages with a file starting with one of these (comma-separated: en_,np_,pl_)')
    ap.add_argument('--list', action='store_true', help='write index.tsv only, no files')
    a = ap.parse_args()
    tables = eboot_tables(a.eboot or os.path.join(os.path.dirname(os.path.abspath(a.iso)), 'EBOOT.BIN'))
    only = tuple(p for p in a.only.split(',') if p)
    f = open(a.iso, 'rb'); m = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
    archives = {'media': ['PSP_GAME/INSDIR/MEDIA.FPB'], 'file': ['PSP_GAME/USRDIR/file.fpb']}
    archives['all'] = archives['media'] + archives['file']
    os.makedirs(a.out, exist_ok=True)
    index = open(os.path.join(a.out, 'index.tsv'), 'w')
    index.write('archive\tpackage offset\tfiles\n')
    written = seen = skipped_ver = failed = 0
    done = set()
    for arc in archives[a.archive]:
        loc = iso_find(m, arc)
        if not loc: print(f'{arc}: not in the image'); continue
        base, size = loc
        arcname = arc.rsplit('/', 1)[-1]
        p = m.find(b'NMLL', base, base + size)
        while p >= 0:
            if (p - base) % 0x40: p = m.find(b'NMLL', p + 4, base + size); continue
            key = bytes(m[p + 0x1C:p + 0x20])
            try:
                ver = struct.unpack_from('<H', m, p + 4)[0]
                if ver != 2:
                    skipped_ver += 1
                    p = m.find(b'NMLL', p + 4, base + size); continue
                # the names first (cheap): is this package wanted?
                count = struct.unpack_from('<I', m, p + 12)[0]
                c = Cipher(tables, key) if key != b'\0\0\0\0' else None
                names = []
                for e in range(count):
                    q = p + 0x30 + e * 0x60
                    nm = bytes(m[q + 0x10:q + 0x30])
                    names.append((c.decrypt(nm) if c else nm).split(b'\0')[0].decode('latin1'))
                seen += 1
                index.write(f'{arcname}\t{p - base:X}\t{" ".join(names)}\n')
                want = not only or any(n.startswith(only) for n in names)
                if want and not a.list and not all(n in done for n in names):
                    files, end, _ = section(m, p, tables, key, 0x30, 0x800)
                    t = p + end
                    if m[t:t + 4] == b'TMLL':
                        tfiles, _, _ = section(m, t, tables, key, 0x20, 0x800)
                        files += tfiles
                    for name, data, ptrs in files:
                        if not name or name in done or '/' in name or '\\' in name: continue
                        done.add(name)
                        open(os.path.join(a.out, name), 'wb').write(data)
                        if ptrs: open(os.path.join(a.out, name + '.ptr'), 'wb').write(ptrs)
                        written += 1
                    if written and written % 200 < len(files): print(f'  {written} files...', flush=True)
            except Exception as ex:
                failed += 1
                print(f'{arcname} +{p - base:X}: {ex}')
            p = m.find(b'NMLL', p + 4, base + size)
    index.close()
    print(f'{seen} packages read, {written} files written to {a.out}; {skipped_ver} packages in a format not read yet (0x1002: weapons); {failed} failed')

if __name__ == '__main__':
    main()
