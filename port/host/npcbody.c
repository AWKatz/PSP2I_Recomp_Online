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

#define FN_SET_TEXLIST  0x08D94D34u   /* set the current texture list */
#define GAME_MODE       0x08ED2958u   /* *: the game mode; +536 the destination of a move under way, else -1 */
#define RAM_LO 0x08800000u
#define RAM_N  0x01800000u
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

int npcbody_count(void) { return NNPCS; }
const char *npcbody_name(int i) { return i >= 0 && i < NNPCS ? NPCS[i].name : ""; }
const char *npcbody_area(int i) { return i >= 0 && i < NNPCS ? NPCS[i].area : ""; }
const char *npcbody_model(int i) { return i >= 0 && i < NNPCS ? NPCS[i].model : ""; }
int npcbody_current(void) {
    for (int i = 0; i < NNPCS; i++) if (g_want[0] && !strcmp(g_want, NPCS[i].model)) return i;
    return -1;
}
static struct {
    int active;
    uint32_t npc, npc_res;           /* the NPC's object and its resource */
    uint32_t inst[MAXI], orig[MAXI], put[MAXI], empty[MAXI], motion;   /* empty: each part's own header, no meshes */
    int n, body;                     /* instances; which one draws the body */
    uint32_t body_list, npc_list;    /* texture lists: the character's body's, the NPC's */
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
        if ((fmt & 0xFFFFFFF8u) != 0x5000u || px < 0x08400000u || px >= RAM_LO + RAM_N) return 0;
    }
    return 1;
}

/* The NPC's model still loaded where it was. */
static int npc_loaded(void) { return psp_read32(g.npc_res + 0x10) == g.npc && player_skeleton(g.npc); }
/* Instance i still the character's: its motion, and the object we put there or its own. */
static int inst_ours(int i) {
    const uint32_t v = psp_read32(g.inst[i]);
    return psp_read32(g.inst[i] + 12) == g.motion && (v == g.put[i] || v == g.orig[i]);
}

static void put_in(void);

/* Find the character and the NPC: 1 found (the swap is on), 0 not (yet). */
static int find(void) {
    memset(&g, 0, sizeof g);
    char file[80];
    snprintf(file, sizeof file, "%s.unj", g_want);
    uint32_t res = 0;
    const uint32_t npc = modelx_object(file, &res);
    if (!npc || !player_skeleton(npc)) return 0;
    const uint8_t *ram = (const uint8_t *)psp_mem_ptr(RAM_LO, RAM_N);
    if (!ram) return 0;
    /* the NPC really here: its own draw instance {npc, ?, 0, its motion} (a file record can outlive
     * its area by a moment; its object's memory is then being reused) */
    int live = 0;
    for (uint32_t off = 0; off + 16 < RAM_N && !live; off += 4) {
        uint32_t w[4];
        memcpy(w, ram + off, 16);
        live = w[0] == npc && w[2] == 0 && w[3] >= RAM_LO && w[3] < RAM_LO + RAM_N && psp_mem_ptr(w[3], 4);
    }
    if (!live) return 0;
    /* the character's body parts: player-skeleton objects no file holds (the NPCs' are files) */
    uint32_t parts[MAXI];
    int np = 0;
    for (uint32_t off = 0; off + 0x40 < RAM_N && np < MAXI; off += 4) {
        uint32_t nn;
        memcpy(&nn, ram + off + 0x28, 4);
        if (nn < 24 || nn > 60) continue;
        const uint32_t a = RAM_LO + off;
        if (player_skeleton(a) && !modelx_is_file_object(a)) parts[np++] = a;
    }
    if (!np) return 0;
    /* its motion: the one the first part's instance {part, ?, 0, motion} has */
    uint32_t motion = 0;
    for (uint32_t off = 0; off + 16 < RAM_N && !motion; off += 4) {
        uint32_t w[4];
        memcpy(w, ram + off, 16);
        if (w[0] == parts[0] && w[2] == 0 && w[3] >= RAM_LO && w[3] < RAM_LO + RAM_N) motion = w[3];
    }
    if (!motion) return 0;
    /* every instance with that motion and an object no file holds: body parts, head, hair */
    for (uint32_t off = 0; off + 16 < RAM_N && g.n < MAXI; off += 4) {
        uint32_t w[4];
        memcpy(w, ram + off, 16);
        if (w[2] != 0 || w[3] != motion || !psp_mem_ptr(w[0], 0x40) || modelx_is_file_object(w[0])) continue;
        if (w[0] == parts[0]) g.body = g.n;
        g.inst[g.n] = RAM_LO + off;
        g.orig[g.n] = w[0];
        g.n++;
    }
    if (!g.n) return 0;
    /* textures: the character's model structure {n, ?, 4 lists, the parts in a row} gives the
     * body's list; the NPC's list is the one holding its body texture (found by name) */
    for (uint32_t off = 0x18; np >= 3 && off + 12 < RAM_N && !g.body_list; off += 4) {
        uint32_t w[3];
        memcpy(w, ram + off, 12);
        if (w[0] == parts[0] && w[1] == parts[1] && w[2] == parts[2]) g.body_list = psp_read32(RAM_LO + off - 0x10);
    }
    char tname[80];
    snprintf(tname, sizeof tname, "%s_body.uvr", g_want);
    const size_t tl = strlen(tname) + 1;
    uint32_t tex = 0;
    for (uint32_t off = 0; off + 48 < RAM_N && !tex; off += 4) {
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
    for (int i = 0; i < g.n; i++) { g.put[i] = i == g.body ? g.npc : g.empty[i]; psp_write32(g.inst[i], g.put[i]); }
}
static void take_out(void) {
    for (int i = 0; i < g.n; i++)
        if (g.put[i] && psp_read32(g.inst[i]) == g.put[i] && psp_read32(g.inst[i] + 12) == g.motion) psp_write32(g.inst[i], g.orig[i]);
}

/* The body's texture list -> the NPC's, as the game sets it. */
static void hook_set_texlist(void (*original)(void)) {
    /* the body's list -> the NPC's, while the swap is on and both still look like lists */
    if (g.active && g.body_list && g.npc_list && psp_cpu.r[4] == g.body_list && texlist_ok(g.npc_list)) psp_cpu.r[4] = g.npc_list;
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
    char path[760], line[64];
    snprintf(path, sizeof path, "%s/npc_body.txt", g_base);
    FILE *f = fopen(path, "rb");
    if (f) {
        if (fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; if (line[0]) wear(line); }
        fclose(f);
    }
    psp_hook_set(FN_SET_TEXLIST, hook_set_texlist);
}
