/* NPC bodies: the local character drawn as a hub NPC.
 *
 * What the game has (found 2026-11-29, Clad 6):
 *   - The character's body is a few model objects built in memory from its parts (no file holds
 *     them), on the player skeleton (28 nodes: parents -1,0,1,2,3,4,2,6,7,1,9,...). Each is drawn
 *     through a draw instance {object, 1, 0, motion} (in 0x50-byte list nodes): the body parts,
 *     the head and the hair all with the character's motion. The "1" is not a visibility switch.
 *   - Hub NPCs (np_xxx_NNN_<sex><race>.unj) are whole models on the same skeleton (all of Clad 6's
 *     but Sayo the Mystic's), drawn the same way with their own motion.
 *   - Textures: before each draw item the game sets the current texture list, 0x08D94D34(list);
 *     a list is {count, entries at +8}, an entry the GE commands binding one texture. The body's
 *     list is the first of the four in the character's model structure {4, ?, list x4, parts...}.
 *   - The game caches drawing data per instance for the object it holds (swapping objects only
 *     around its draw and pose calls drew the NPC's mesh with the character's data: stretched),
 *     so the instances hold the NPC's objects for as long as it's worn.
 *
 * What this does: the body instance holds the NPC's object, every other instance an empty copy of
 * its own header (the same node count: the pose fills a matrix per node into buffers sized for
 * that part -- a 28-node stand-in on a 1-node head overran them, which corrupted the heap; no mesh
 * sets: draws nothing). An NPC with more nodes than the character's body is refused for the same
 * reason. The body's texture list is swapped for the NPC's as the game sets it. Twice a second:
 * the NPC's model unloaded -> the character's own objects back; an instance that no longer holds
 * the character's motion and our (or its own) object -> forgotten without writing to it (an area
 * load or rebuild may have reused its memory); the swap is then looked for again, and comes back
 * wherever the NPC's model is loaded. Taking it off puts the character's objects back. */
#include "npcbody.h"
#include "modelx.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/mem.h>

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#else
#include <dirent.h>
#endif

#define FN_SET_TEXLIST  0x08D94D34u   /* set the current texture list */
#define GAME_MODE       0x08ED2958u   /* *: the game mode; +536 the destination of a move under way, else -1 */
#define RAM_LO 0x08800000u
#define RAM_N  0x01800000u
#define MEM_HI 0x0C000000u            /* the end of PSP RAM, the host's part included (bodies' textures) */
#define MAXI 8

static const int16_t SKEL[24] = { -1, 0, 1, 2, 3, 4, 2, 6, 7, 1, 9, 10, 11, 12, 11, 14, 15, 16, 17, 11, 19, 20, 21, 22 };

static char g_base[700] = ".";
static char g_want[48];              /* the NPC to wear; "" = none */

/* The wearable NPCs, for the F2 menu (docs/npc_bodies.tsv: Sayo the Mystic's skeleton differs). */
static const struct { const char *model, *name, *area; } NPCS[] = {
    { "np_xxx_039_wh", "Naia", "Clad 6" },
    { "np_xxx_008_wc", "Ilias", "Clad 6" },
    { "np_xxx_009_mm", "Pit", "Clad 6" },
    { "np_xxx_010_mh", "Laurette", "Clad 6" },
    { "np_xxx_014_mc", "Vanque", "Clad 6" },
    { "np_xxx_037_wc", "Fit", "Clad 6" },
    { "np_xxx_038_mh", "Grande", "Clad 6" },
    { "np_xxx_040_mc", "Ravence", "Clad 6" },
    { "np_xxx_605_mc", "Curtz", "Clad 6" },
    { "np_xxx_019_wm", "Weapon Shop Employee", "Clad 6" },
    { "np_xxx_020_mn", "Shield Shop Employee", "Clad 6" },
    { "np_xxx_021_mh", "Item Shop Employee", "Clad 6" },
    { "np_xxx_022_wh", "Type Counter Employee", "Clad 6" },
    { "np_xxx_023_wh", "Costume Shop Employee", "Clad 6" },
    { "np_xxx_024_wn", "Salon Employee", "Clad 6" },
    { "np_xxx_025_mm", "Design Shop Employee", "Clad 6" },
    { "np_xxx_027_wm", "Cafe Employee", "Clad 6" },
};
#define NNPCS ((int)(sizeof NPCS / sizeof NPCS[0]))

/* Converted bodies (Data/body, tools/body_convert.py): listed after the NPCs, by name. */
static const struct { const char *model, *name; } BODY_NAMES[] = {
    { "en_xxx_1uevi", "Evil Shark" },
    { "en_xxx_2upal", "Pal Shark" },
    { "en_xxx_1pgob", "Vahra" },
    { "en_xxx_1nsha", "Zeulmon" },
    { "en_xxx_4mudel", "Delsaban" },
    { "en_xxx_1mgob", "Vanda" },
    { "en_xxx_067_mn", "Armed Servant (Basta)" },
};
#define MAXBODIES 1024
static char g_bodies[MAXBODIES][48];
static int g_nbodies;
/* Data/body/bodies.tsv (tools/body_batch.py): model, name, category (NPC, Human, Creature, Beast,
 * Large), kind. Names in BODY_NAMES above win (the names seen in game). */
static struct { char model[48], name[48], cat[16]; } g_meta[MAXBODIES];
static int g_nmeta;
/* the hub NPCs listed (those with a converted body are listed as that: worn anywhere) */
static int g_live[NNPCS > 0 ? NNPCS : 1], g_nlive = NNPCS;
static void read_meta(void) {
    char path[800], line[300];
    snprintf(path, sizeof path, "%s/Data/body/bodies.tsv", g_base);
    g_nmeta = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return;
    while (fgets(line, sizeof line, f) && g_nmeta < MAXBODIES) {
        line[strcspn(line, "\r\n")] = 0;
        char *a = line, *b = strchr(a, '\t'), *c = b ? strchr(b + 1, '\t') : NULL;
        if (!b || !c || !strcmp(a, "model")) continue;
        *b++ = 0; *c++ = 0;
        char *d = strchr(c, '\t');
        if (d) *d = 0;
        snprintf(g_meta[g_nmeta].model, sizeof g_meta[0].model, "%s", a);
        snprintf(g_meta[g_nmeta].name, sizeof g_meta[0].name, "%s", b);
        snprintf(g_meta[g_nmeta].cat, sizeof g_meta[0].cat, "%s", c);
        g_nmeta++;
    }
    fclose(f);
}
static int meta_of(const char *model) {
    for (int i = 0; i < g_nmeta; i++) if (!strcmp(g_meta[i].model, model)) return i;
    return -1;
}
static void add_body(const char *file) {           /* "<stem>_w.glb" / "<stem>_m.glb" -> stem, once */
    const size_t n = strlen(file);
    if (n < 7 || n - 6 >= sizeof g_bodies[0] || file[n - 6] != '_' || (file[n - 5] != 'w' && file[n - 5] != 'm') || strcmp(file + n - 4, ".glb")) return;
    char stem[48];
    memcpy(stem, file, n - 6);
    stem[n - 6] = 0;
    for (int i = 0; i < g_nbodies; i++) if (!strcmp(g_bodies[i], stem)) return;
    if (g_nbodies < MAXBODIES) snprintf(g_bodies[g_nbodies++], sizeof g_bodies[0], "%s", stem);
}
void npcbody_rescan(void) {
    char dir[760];
    snprintf(dir, sizeof dir, "%s/Data/body", g_base);
    g_nbodies = 0;
#ifdef _WIN32
    char pat[800];
    snprintf(pat, sizeof pat, "%s/*.glb", dir);
    struct _finddata_t fd;
    const intptr_t h = _findfirst(pat, &fd);
    if (h != -1) { do add_body(fd.name); while (_findnext(h, &fd) == 0); _findclose(h); }
#else
    DIR *d = opendir(dir);
    if (d) { const struct dirent *e; while ((e = readdir(d))) add_body(e->d_name); closedir(d); }
#endif
    /* sorted by name, as listed */
    for (int i = 1; i < g_nbodies; i++)
        for (int k = i; k > 0 && strcmp(g_bodies[k - 1], g_bodies[k]) > 0; k--) {
            char t[48];
            memcpy(t, g_bodies[k], sizeof t); memcpy(g_bodies[k], g_bodies[k - 1], sizeof t); memcpy(g_bodies[k - 1], t, sizeof t);
        }
    read_meta();
    g_nlive = 0;
    for (int i = 0; i < NNPCS; i++) {
        int conv = 0;
        for (int k = 0; k < g_nbodies && !conv; k++) conv = !strcmp(g_bodies[k], NPCS[i].model);
        if (!conv) g_live[g_nlive++] = i;
    }
}

/* the list: the hub NPCs worn where they are loaded (g_live), then the converted bodies */
int npcbody_count(void) { return g_nlive + g_nbodies; }
const char *npcbody_model(int i) { return i >= 0 && i < g_nlive ? NPCS[g_live[i]].model : i >= g_nlive && i < g_nlive + g_nbodies ? g_bodies[i - g_nlive] : ""; }
const char *npcbody_name(int i) {
    if (i >= 0 && i < g_nlive) return NPCS[g_live[i]].name;
    const char *m = npcbody_model(i);
    for (size_t k = 0; k < sizeof BODY_NAMES / sizeof BODY_NAMES[0]; k++) if (!strcmp(m, BODY_NAMES[k].model)) return BODY_NAMES[k].name;
    for (int k = 0; k < NNPCS; k++) if (!strcmp(m, NPCS[k].model)) return NPCS[k].name;   /* a hub NPC, converted */
    const int t = meta_of(m);
    return t >= 0 && g_meta[t].name[0] ? g_meta[t].name : m;
}
const char *npcbody_area(int i) { return i >= 0 && i < g_nlive ? NPCS[g_live[i]].area : ""; }
const char *npcbody_kind(int i) {
    if (i >= 0 && i < g_nlive) return "Clad 6 NPC";
    if (i < g_nlive || i >= g_nlive + g_nbodies) return "";
    const int t = meta_of(g_bodies[i - g_nlive]);
    return t >= 0 && g_meta[t].cat[0] ? g_meta[t].cat : "Enemy";
}
int npcbody_current(void) {
    for (int i = 0; i < npcbody_count(); i++) if (g_want[0] && !strcmp(g_want, npcbody_model(i))) return i;
    return -1;
}
static struct {
    int active;
    uint32_t npc, npc_res;           /* the NPC's object and its resource */
    uint32_t inst[MAXI], orig[MAXI], put[MAXI], empty[MAXI], motion;   /* empty: each part's own header, no meshes */
    int n, body;                     /* instances; which one draws the body */
    uint32_t body_list, npc_list;    /* texture lists: the character's body's, the NPC's */
    uint32_t built[MAXI];            /* a converted body: each part's object (0: that part shows nothing) */
    uint32_t lists[4];               /* a converted body: the character's texture lists, all swapped */
} g;

static int player_skeleton(uint32_t obj) {
    if (!psp_mem_ptr(obj, 0x40)) return 0;
    const uint32_t nn = psp_read32(obj + 0x28), nodes = psp_read32(obj + 0x30), nmat = psp_read32(obj + 0x10), nvl = psp_read32(obj + 0x18);
    if (nn < 24 || nn > 60 || nmat > 256 || !nvl || nvl > 1024 || !psp_mem_ptr(nodes, nn * 0x90u)) return 0;
    for (int k = 0; k < 24; k++) if ((int16_t)psp_read16(nodes + 0x90u * (uint32_t)k + 6) != SKEL[k]) return 0;
    return 1;
}

/* A texture list as the game makes them: {count 1..8, entries at +8}, an entry 0x68 bytes with, from
 * +8: format 0x500x, size (w | h << 16), bytes, pixels, palette. Pixels: *pix = the entry's (k). */
#define TEX_ENTRY 0x68u
static int texlist_ok(uint32_t l) {
    if (!psp_mem_ptr(l, 8)) return 0;
    const uint32_t n = psp_read32(l);
    if (n < 1 || n > 8 || psp_read32(l + 4) != l + 8 || !psp_mem_ptr(l, 8 + n * TEX_ENTRY)) return 0;
    for (uint32_t k = 0; k < n; k++) {
        const uint32_t e = l + 8 + k * TEX_ENTRY, fmt = psp_read32(e + 8), px = psp_read32(e + 20);
        if ((fmt & 0xFFFFFFF8u) != 0x5000u || px < 0x08400000u || px >= MEM_HI) return 0;
    }
    return 1;
}

/* ---- converted bodies (tools/body_convert.py): Data/body/<name>_w.glb / _m.glb (the women's and
 * men's skeletons) and <name>.uvr, its texture. Built on the character's own body object, in host
 * memory; the texture list is ours too. The built object shares the character's nodes and materials,
 * so it's built again when the character is (an area change). */
static int g_isbody;                 /* g_want is a converted body */
static void body_path(char *out, size_t cap, const char *suffix) { snprintf(out, cap, "%s/Data/body/%s%s", g_base, g_want, suffix); }
static int file_exists(const char *p) { FILE *f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }
static long long file_stamp(const char *p) { struct stat st; return stat(p, &st) ? 0 : (long long)st.st_mtime * 1000000000LL + (long long)st.st_size; }
/* The body's files changed (converted again): a stamp of both. */
static long long body_stamp(void) {
    char a[800], b[800];
    body_path(a, sizeof a, "_w.glb");
    body_path(b, sizeof b, "_m.glb");
    return file_stamp(a) ^ (file_stamp(b) << 1);
}
static int is_body(void) {
    char p[800];
    body_path(p, sizeof p, "_w.glb");
    if (file_exists(p)) return 1;
    body_path(p, sizeof p, "_m.glb");
    return file_exists(p);
}
/* A part's joints: the nodes it animates (a matrix slot each). */
static uint64_t part_mask(uint32_t obj) {
    uint64_t m = 0;
    const uint32_t n = psp_read32(obj + 0x28), nodes = psp_read32(obj + 0x30);
    for (uint32_t k = 0; k < n && k < 64; k++) if ((int16_t)psp_read16(nodes + 0x90u * k + 4) >= 0) m |= 1ull << k;
    return m;
}
/* The body built on the character's parts (the player-skeleton ones, in instance order): each part
 * gets the triangles it animates. Kept while the parts are the same. 1 built. */
static int body_build(void) {
    static struct { uint32_t tmpl[MAXI], nodes[MAXI], obj[MAXI]; char name[48]; int n; long long stamp; } c;
    const long long stamp = body_stamp();
    int same = c.n == g.n && !strcmp(c.name, g_want) && c.stamp == stamp;
    for (int i = 0; i < g.n && same; i++) same = c.tmpl[i] == g.orig[i] && c.nodes[i] == psp_read32(g.orig[i] + 0x30);
    if (same) { memcpy(g.built, c.obj, sizeof g.built); return 1; }
    uint64_t masks[MAXI];
    int idx[MAXI], np = 0;
    for (int i = 0; i < g.n; i++) if (player_skeleton(g.orig[i])) { idx[np] = i; masks[np++] = part_mask(g.orig[i]); }
    if (!np) return 0;
    /* the file made for this skeleton: the women's or the men's (no joint matched by position) */
    static const char *const SEX[2] = { "_w.glb", "_m.glb" };
    /* (the version found is kept for this body, its files and this skeleton: no trial builds) */
    static char path[800], path_for[48];
    static long long path_stamp;
    static uint32_t path_nodes;
    const uint32_t nodes0 = psp_read32(g.orig[idx[0]] + 0x30);
    if (strcmp(path_for, g_want) || path_stamp != stamp || path_nodes != nodes0) path[0] = 0;
    static uint32_t refused_nodes;                     /* a skeleton no version fits: not tried again */
    static long long refused_stamp;
    if (!path[0] && refused_nodes == nodes0 && refused_stamp == stamp) return 0;
    int best = path[0] ? 0 : 1 << 30;
    for (int k = 0; k < 2 && best; k++) {
        char p[800];
        body_path(p, sizeof p, SEX[k]);
        if (!file_exists(p)) continue;
        int moved = 0, tris = 0;
        modelx_build_body(p, g.orig[idx[0]], masks, np, 0, &moved, &tris);   /* (a trial: its memory stays) */
        if (moved < best) { best = moved; snprintf(path, sizeof path, "%s", p); }
    }
    if (!path[0]) return 0;
    if (best > 28) {   /* (joints keep their names: any player build fits, the closest version chosen) */
        fprintf(stderr, "npcbody: %s: no version fits this skeleton (%d joints off)\n", g_want, best);
        path[0] = 0;
        refused_nodes = nodes0; refused_stamp = stamp;
        return 0;
    }
    snprintf(path_for, sizeof path_for, "%s", g_want);
    path_stamp = stamp;
    path_nodes = nodes0;
    memset(g.built, 0, sizeof g.built);
    int any = 0;
    for (int q = 0; q < np; q++) {
        int moved = 0, tris = 0;
        const uint32_t o = modelx_build_body(path, g.orig[idx[q]], masks, np, q, &moved, &tris);
        fprintf(stderr, "npcbody: %s: part %d (instance %08X, joints %llx): %d triangles -> %08X\n", path, q, g.inst[idx[q]],
                (unsigned long long)masks[q], tris, o);
        if (o && tris) { g.built[idx[q]] = o; any = 1; }
    }
    if (!any) return 0;
    c.n = g.n;
    for (int i = 0; i < g.n; i++) { c.tmpl[i] = g.orig[i]; c.nodes[i] = psp_read32(g.orig[i] + 0x30); }
    memcpy(c.obj, g.built, sizeof c.obj);
    snprintf(c.name, sizeof c.name, "%s", g_want);
    c.stamp = stamp;
    return 1;
}
/* Its texture (8 bits, a 32-bit palette, as the converter writes) in every slot of a list like the
 * body's: n entries as the game makes them for such a file; the GE commands the game caches in an
 * entry (+36..) are left for it to fill. Kept: the file once per body, the list per count. */
static uint32_t body_texlist(uint32_t n) {
    static char name[48];
    static uint32_t file, list, list_n, w, h;
    if (strcmp(name, g_want)) {
        name[0] = 0; file = list = list_n = 0;
        char p[800];
        body_path(p, sizeof p, ".uvr");
        FILE *f = fopen(p, "rb");
        if (!f) return 0;
        uint8_t hdr[32];
        const size_t got = fread(hdr, 1, sizeof hdr, f);
        w = got == 32 ? (uint32_t)(hdr[28] | hdr[29] << 8) : 0;
        h = got == 32 ? (uint32_t)(hdr[30] | hdr[31] << 8) : 0;
        if (memcmp(hdr + 16, "UVRT", 4) || hdr[24] != 3 || (hdr[25] & 0x7F) != 12 || !w || !h || w > 512 || h > 512) {
            fprintf(stderr, "npcbody: %s: not an 8-bit texture with a 32-bit palette\n", p);
            fclose(f);
            return 0;
        }
        const uint32_t size = 32 + 1024 + w * h;
        file = modelx_alloc(size);
        uint8_t *dst = file ? (uint8_t *)psp_mem_ptr(file, size) : NULL;
        fseek(f, 0, SEEK_SET);
        const int ok = dst && fread(dst, 1, size, f) == size;
        fclose(f);
        if (!ok) { file = 0; return 0; }
        snprintf(name, sizeof name, "%s", g_want);
    }
    if (n < 1) n = 1;
    if (n > 8) n = 8;
    if (list && list_n == n) return list;
    list = modelx_alloc(8 + n * TEX_ENTRY);
    if (!list) return 0;
    list_n = n;
    psp_write32(list, n);
    psp_write32(list + 4, list + 8);
    for (uint32_t k = 0; k < n; k++) {
        const uint32_t e = list + 8 + k * TEX_ENTRY, pal = file + 32;
        psp_write32(e + 8, 0x5005);                   /* 8-bit indices */
        psp_write32(e + 12, w | h << 16);
        psp_write32(e + 16, w * h);
        psp_write32(e + 20, pal + 1024);              /* pixels */
        psp_write32(e + 24, pal);                     /* palette */
        psp_write32(e + 28, 0x08050320);              /* 8 bits, format 5, palette 8888, 32 palette blocks */
        psp_write32(e + 32, 0x01000000 | w);          /* buffer width */
        psp_write32(e + 84, file);                    /* the file */
        psp_write32(e + 100, 0x01040001);
    }
    return list;
}

/* The NPC's model still loaded where it was (a converted body: ours, always). */
static int npc_loaded(void) { return g_isbody ? 1 : psp_read32(g.npc_res + 0x10) == g.npc && player_skeleton(g.npc); }
/* Instance i still the character's: its motion, and the object we put there or its own. */
static int inst_ours(int i) {
    const uint32_t v = psp_read32(g.inst[i]);
    return psp_read32(g.inst[i] + 12) == g.motion && (v == g.put[i] || v == g.orig[i]);
}

static void put_in(void);

/* Find the character and the NPC: 1 found (the swap is on), 0 not (yet). */
static int find(void) {
    memset(&g, 0, sizeof g);
    const uint8_t *ram = (const uint8_t *)psp_mem_ptr(RAM_LO, RAM_N);
    if (!ram) return 0;
    g_isbody = is_body();
    uint32_t res = 0, npc = 0;
    if (!g_isbody) {
        char file[80];
        snprintf(file, sizeof file, "%s.unj", g_want);
        npc = modelx_object(file, &res);
        if (!npc || !player_skeleton(npc)) return 0;
        /* the NPC really here: its own draw instance {npc, ?, 0, its motion} (a file record can outlive
         * its area by a moment; its object's memory is then being reused) */
        int live = 0;
        for (uint32_t off = 0; off + 16 < RAM_N && !live; off += 4) {
            uint32_t w[4];
            memcpy(w, ram + off, 16);
            live = w[0] == npc && w[2] == 0 && w[3] >= RAM_LO && w[3] < RAM_LO + RAM_N && psp_mem_ptr(w[3], 4);
        }
        if (!live) return 0;
    }
    /* the character: its model structure {4, ?, 4 texture lists, its parts (0 between)}, the first
     * three parts on the player skeleton and no file's (an NPC's are files). Several characters (a
     * mission's partners): the one worn last, else the first */
    static uint32_t last_body;
    uint32_t parts[MAXI], st = 0;
    int np = 0;
    for (uint32_t off = 0; off + 0x40 < RAM_N; off += 4) {
        uint32_t w[9];
        memcpy(w, ram + off, sizeof w);
        if (w[0] != 4 || !player_skeleton(w[6]) || !player_skeleton(w[7]) || !player_skeleton(w[8])) continue;
        int lists_ok = 1;
        for (int k = 2; k < 6 && lists_ok; k++) lists_ok = psp_mem_ptr(w[k], 8) && psp_read32(w[k] + 4) == w[k] + 8;
        if (!lists_ok || modelx_is_file_object(w[6])) continue;
        if (!st || w[6] == last_body) st = RAM_LO + off;
        if (w[6] == last_body) break;
    }
    if (!st) return 0;
    for (uint32_t k = 0; k < 8 && np < MAXI; k++) {          /* its parts: body parts, then head, hair, ... */
        const uint32_t o = psp_read32(st + 24 + 4 * k);
        if (o >= RAM_LO && o < RAM_LO + RAM_N && psp_mem_ptr(o, 0x40)) parts[np++] = o;
    }
    g.body_list = psp_read32(st + 8);
    for (int k = 0; k < 4; k++) g.lists[k] = psp_read32(st + 8 + 4u * (uint32_t)k);
    /* its motion: the one the first part's instance {part, ?, 0, motion} has */
    uint32_t motion = 0;
    for (uint32_t off = 0; off + 16 < RAM_N && !motion; off += 4) {
        uint32_t w[4];
        memcpy(w, ram + off, 16);
        if (w[0] == parts[0] && w[2] == 0 && w[3] >= RAM_LO && w[3] < RAM_LO + RAM_N) motion = w[3];
    }
    if (!motion) return 0;
    /* the instances drawing its parts (with that motion): body parts, head, hair */
    for (uint32_t off = 0; off + 16 < RAM_N && g.n < MAXI; off += 4) {
        uint32_t w[4];
        memcpy(w, ram + off, 16);
        if (w[2] != 0 || w[3] != motion) continue;
        int mine = 0;
        for (int k = 0; k < np && !mine; k++) mine = w[0] == parts[k];
        if (!mine) continue;
        if (w[0] == parts[0]) g.body = g.n;
        g.inst[g.n] = RAM_LO + off;
        g.orig[g.n] = w[0];
        g.n++;
    }
    if (!g.n) return 0;
    last_body = parts[0];
    char tname[80];
    snprintf(tname, sizeof tname, "%s_body.uvr", g_isbody ? "" : g_want);
    const size_t tl = strlen(tname) + 1;
    uint32_t tex = 0;
    for (uint32_t off = 0; !g_isbody && off + 48 < RAM_N && !tex; off += 4) {
        if (memcmp(ram + off, tname, tl)) continue;
        uint32_t data, toff;
        memcpy(&data, ram + off + 32, 4);
        memcpy(&toff, ram + off + 36, 4);
        if (data >= 0x08400000u && data < RAM_LO + RAM_N && toff < 0x400000u) tex = data + toff;   /* some sit below 0x08800000 */
    }
    for (uint32_t off = 0; tex && off + 8 < RAM_N && !g.npc_list; off += 4) {   /* a true list with an entry on those pixels */
        uint32_t w[2];
        memcpy(w, ram + off, 8);
        if (w[0] < 1 || w[0] > 8 || w[1] != RAM_LO + off + 8 || !texlist_ok(RAM_LO + off)) continue;
        for (uint32_t k = 0; k < w[0]; k++) {
            const uint32_t px = psp_read32(RAM_LO + off + 8 + k * TEX_ENTRY + 20);
            if (px >= tex && px < tex + 0x1000u) { g.npc_list = RAM_LO + off; break; }
        }
    }
    /* each hidden part draws an empty copy of its own header (same nodes: drawing fills a matrix per
     * node into buffers sized for that part), no mesh sets; blocks allocated once, rewritten */
    static uint32_t blocks[MAXI];
    for (int i = 0; i < g.n; i++) {
        if (!blocks[i] && !(blocks[i] = modelx_alloc(0x48))) return 0;
        g.empty[i] = blocks[i];
        for (uint32_t k = 0; k < 0x48; k += 4) psp_write32(g.empty[i] + k, psp_read32(g.orig[i] + k));
        psp_write32(g.empty[i] + 0x38, 0);
    }
    if (g_isbody) {   /* a converted body: built on the character's body, with its own texture list */
        if (!body_build()) { fprintf(stderr, "npcbody: %s: no body built\n", g_want); return 0; }
        npc = g.built[g.body] ? g.built[g.body] : g.empty[g.body];
        /* (the character's own list holds textures built in memory: format word 4 / 5, not 0x500x) */
        const uint32_t bl = g.body_list, bn = bl && psp_mem_ptr(bl, 8) ? psp_read32(bl) : 0;
        g.npc_list = bn >= 1 && bn <= 8 && psp_read32(bl + 4) == bl + 8 ? body_texlist(8) : 0;   /* (8: any slot a material names) */
        if (!g.npc_list) fprintf(stderr, "npcbody: %s: no texture list (the body's %08X, %u entries)\n", g_want, bl, bn);
    }
    /* the NPC's body: no more nodes than the character's body (the same buffers) */
    if (psp_read32(npc + 0x28) > psp_read32(g.orig[g.body] + 0x28)) {
        fprintf(stderr, "npcbody: %s has %u nodes, the character's body %u: not worn\n", g_want, psp_read32(npc + 0x28), psp_read32(g.orig[g.body] + 0x28));
        return 0;
    }
    g.npc = npc; g.npc_res = res; g.motion = motion;
    g.active = 1;
    put_in();
    for (int i = 0; i < g.n; i++)
        fprintf(stderr, "npcbody:   instance %08X: object %08X (%u nodes, %u materials)%s\n", g.inst[i], g.orig[i], psp_read32(g.orig[i] + 0x28),
                psp_read32(g.orig[i] + 0x10), i == g.body ? " body" : "");
    fprintf(stderr, "npcbody: wearing %s (%08X): %d instances (body %08X), texture lists %08X -> %08X\n", g_want, npc, g.n,
            g.inst[g.body], g.body_list, g.npc_list);
    return 1;
}

/* The NPC in; the character's own back (only where an instance still holds what was put there). */
static void put_in(void) {
    for (int i = 0; i < g.n; i++) {
        g.put[i] = g_isbody ? (g.built[i] ? g.built[i] : g.empty[i]) : i == g.body ? g.npc : g.empty[i];
        psp_write32(g.inst[i], g.put[i]);
    }
}
static void take_out(void) {
    for (int i = 0; i < g.n; i++)
        if (g.put[i] && psp_read32(g.inst[i]) == g.put[i] && psp_read32(g.inst[i] + 12) == g.motion) psp_write32(g.inst[i], g.orig[i]);
}

/* The body's texture list -> the NPC's, as the game sets it. */
static void hook_set_texlist(void (*original)(void)) {
    /* the body's list -> the NPC's, while the swap is on and both still look like lists */
    const uint32_t l = psp_cpu.r[4];
    if (g.active && g.npc_list && l && (l == g.body_list || l == g.lists[0] || l == g.lists[1] || l == g.lists[2] || l == g.lists[3]) &&
        texlist_ok(g.npc_list)) psp_cpu.r[4] = g.npc_list;
    original();
}
static void trigger(void) {
    char path[760], line[96];
    snprintf(path, sizeof path, "%s/logs/npc_swap", g_base);
    FILE *t = fopen(path, "rb");
    if (!t) return;
    while (fgets(line, sizeof line, t)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0]) npcbody_set(strcmp(line, "off") ? line : NULL);
    }
    fclose(t);
    remove(path);
}

/* The choice is kept in <base>/npc_body.txt (a model name), so it lasts across restarts. */
static void keep(void) {
    char path[760];
    snprintf(path, sizeof path, "%s/npc_body.txt", g_base);
    if (!g_want[0]) { remove(path); return; }
    FILE *f = fopen(path, "wb");
    if (f) { fprintf(f, "%s\n", g_want); fclose(f); }
}

static void wear(const char *model) {
    if (g.active) take_out();
    memset(&g, 0, sizeof g);
    snprintf(g_want, sizeof g_want, "%s", model ? model : "");
    fprintf(stderr, "npcbody: %s\n", g_want[0] ? g_want : "own body");
}

void npcbody_set(const char *model) {
    wear(model);
    keep();
}

/* Twice a second: the NPC's model gone -> the character's own back; an instance no longer the
 * character's (an area load, a rebuild) -> forgotten without writing (its memory may be reused);
 * an instance holding its own object again -> the NPC's put back. Not active: looked for. */
void npcbody_frame(void) {
    trigger();
    if (!g_want[0]) return;
    /* a move to another area: the character's own back at once, before the area unloads (its NPCs
     * with it); looked for again a second after the move is done */
    static int settle;
    const uint32_t mode = psp_read32(GAME_MODE);
    if (mode && psp_mem_ptr(mode + 536, 4) && (int32_t)psp_read32(mode + 536) != -1) {
        if (g.active) {
            take_out();
            g.active = 0;
            fprintf(stderr, "npcbody: %s: area change; own body\n", g_want);
        }
        settle = 60;
        return;
    }
    if (settle > 0) { settle--; return; }
    static unsigned tick;
    if (++tick % 30) return;
    if (g.active) {
        if (!npc_loaded()) {
            take_out();
            g.active = 0;
            fprintf(stderr, "npcbody: %s: its model is gone; own body\n", g_want);
            return;
        }
        int ok = 1;
        for (int i = 0; i < g.n && ok; i++) ok = inst_ours(i);
        if (ok) {
            for (int i = 0; i < g.n; i++) if (psp_read32(g.inst[i]) == g.orig[i]) psp_write32(g.inst[i], g.put[i]);
            return;
        }
        g.active = 0;
        fprintf(stderr, "npcbody: %s: the character changed; looked for again\n", g_want);
    }
    find();   /* after an area load: when the NPC's model is loaded there */
}

void npcbody_init(const char *base_dir) {
    snprintf(g_base, sizeof g_base, "%s", base_dir);
    npcbody_rescan();
    char path[760], line[64];
    snprintf(path, sizeof path, "%s/npc_body.txt", g_base);
    FILE *f = fopen(path, "rb");
    if (f) {
        if (fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; if (line[0]) wear(line); }
        fclose(f);
    }
    psp_hook_set(FN_SET_TEXLIST, hook_set_texlist);
}
