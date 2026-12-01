/* Enemy health bars (F2 > PARTY > Enemy health bars): the targeted enemy's HP as a bar under its
 * name and level (the game's name card at the top left), shown with the card.
 *
 * What the game has (found 2026-12-01, function traces, read watchpoints and the code):
 *   - A live enemy is an object (0xB50 bytes for the sharks, class 08E18788) with its id at +0x28
 *     (0x400 up: the area's enemy ids, the ones the area's enemy list and the server's drop tables
 *     use), its stats at +0x40 and its world matrix at +0x90 (rows; the position at +0xC0/C4/C8, the
 *     scale on the diagonal, +0xA4 the height's).
 *   - Its stats: a 0xA0-byte block (the heap's size word just before it) with the HP at +0x24 and
 *     the max HP at +0x28 (both 32-bit).
 *   - The name card's update (0x089B0D10, every frame) asks 0x08A2C570(local player) for the target:
 *     an entry of the player's lock-on list (through the player's +0x83C), 0 for none; the entry
 *     holds the target's position at +0x18 (x) / +0x20 (z). With none, the card closes.
 *   - 0x089B1174 draws the card: it runs exactly while the card is shown.
 * (Not the target: the local player's +0x2C, the enemy last hit; 0x08EE1100, a ground probe.)
 *
 * The target is the enemy standing where its entry says. When it isn't among the enemies known, RAM
 * is scanned for objects of that shape (any class: the other enemy kinds' objects should share the
 * layout; the shape check keeps false matches out), at most twice a second. */
#include "enemyhp.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/mem.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

#define RAM_LO 0x08800000u
#define RAM_N  0x01800000u
#define MAXE   64
#define FN_TARGET    0x08A2C570u      /* (player): the target's lock-on entry, 0 for none */
#define FN_CARD_DRAW 0x089B1174u      /* draws the name card */
#define CARD_OPEN    6                /* vblanks the card takes to open: the bar shows after it */

static unsigned g_frame;                     /* vblanks */
static unsigned g_card_frame, g_card_start;  /* the last vblank the card was drawn in; when it began */
static uint32_t g_target_entry;              /* the target's entry, as the card last asked */
static unsigned g_target_frame;              /* when */
static void hook_target(void (*original)(void)) {
    original();
    g_target_entry = psp_cpu.r[2];
    g_target_frame = g_frame;
}
static void hook_card_draw(void (*original)(void)) {
    if (g_frame - g_card_frame > 3) g_card_start = g_frame;   /* (drawn again after a gap: opening) */
    g_card_frame = g_frame;
    original();
}

static char g_base[700] = ".";
static int g_on;
static struct { uint32_t obj, id, stats; } g_e[MAXE];
static int g_n;

static int in_ram(uint32_t a) { return a >= RAM_LO && a < RAM_LO + RAM_N - 0x100; }

/* An enemy object at `o`: its id, stats block and a finite position. */
static int enemy_at(uint32_t o, uint32_t *id_out, uint32_t *st_out) {
    const uint32_t id = psp_read32(o + 0x28), st = psp_read32(o + 0x40);
    if (id < 0x400 || id >= 0x1000 || !in_ram(st) || psp_read32(st - 4) != 0xA0) return 0;
    const uint32_t hp = psp_read32(st + 0x24), mx = psp_read32(st + 0x28);
    if (!mx || mx > 1000000 || hp > mx) return 0;
    const float x = psp_read_f32(o + 0xC0), y = psp_read_f32(o + 0xC4), z = psp_read_f32(o + 0xC8), w = psp_read_f32(o + 0xCC);
    if (!(fabsf(x) < 1e5f && fabsf(y) < 1e5f && fabsf(z) < 1e5f) || w != 1.0f) return 0;
    const float sy = psp_read_f32(o + 0xA4);
    if (!(sy > 0.05f && sy < 50.0f)) return 0;
    if (!(psp_read32(o) >= 0x08800000u && psp_read32(o) < 0x08F00000u)) return 0;   /* a class pointer */
    *id_out = id; *st_out = st;
    return 1;
}

static void scan(void) {
    const uint8_t *ram = (const uint8_t *)psp_mem_ptr(RAM_LO, RAM_N);
    if (!ram) return;
    g_n = 0;
    for (uint32_t off = 0; off + 0x100 < RAM_N && g_n < MAXE; off += 4) {
        uint32_t id, st;
        memcpy(&id, ram + off + 0x28, 4);
        if (id < 0x400 || id >= 0x1000) continue;
        memcpy(&st, ram + off + 0x40, 4);
        if (!in_ram(st)) continue;
        const uint32_t o = RAM_LO + off;
        if (!enemy_at(o, &id, &st)) continue;
        int dup = 0;
        for (int k = 0; k < g_n && !dup; k++) dup = g_e[k].id == id;   /* (one object per id) */
        if (dup) continue;
        g_e[g_n].obj = o; g_e[g_n].id = id; g_e[g_n].stats = st;
        g_n++;
    }
}

static void save(void) {
    char p[760];
    snprintf(p, sizeof p, "%s/enemy_hp_bars.txt", g_base);
    FILE *f = fopen(p, "wb");
    if (f) { fputs(g_on ? "on\n" : "off\n", f); fclose(f); }
}

void enemyhp_init(const char *base_dir) {
    snprintf(g_base, sizeof g_base, "%s", base_dir);
    char p[760], line[16] = "";
    snprintf(p, sizeof p, "%s/enemy_hp_bars.txt", g_base);
    FILE *f = fopen(p, "rb");
    if (f) { if (fgets(line, sizeof line, f)) g_on = !strncmp(line, "on", 2); fclose(f); }
    psp_hook_set(FN_TARGET, hook_target);
    psp_hook_set(FN_CARD_DRAW, hook_card_draw);
}
int  enemyhp_enabled(void) { return g_on; }
void enemyhp_set(int on) { g_on = on != 0; save(); if (!g_on) g_n = 0; }

void enemyhp_frame(void) { g_frame++; }

/* The targeted enemy: the one standing where the card's target entry (08A2C570's answer) puts its
 * target (+0x18 x, +0x20 z); -1 for none. */
static uint32_t target_id(void) {
    if (!g_target_entry || g_frame - g_target_frame > 3) return 0xFFFFFFFFu;   /* (asked for by the card just now) */
    const float lx = psp_read_f32(g_target_entry + 0x18), lz = psp_read_f32(g_target_entry + 0x20);
    if (!(fabsf(lx) < 1e5f && fabsf(lz) < 1e5f)) return 0xFFFFFFFFu;
    uint32_t best = 0xFFFFFFFFu;
    float bd = 4.0f;                                   /* (the same spot: within two units) */
    for (int i = 0; i < g_n; i++) {
        uint32_t id, st;
        if (!enemy_at(g_e[i].obj, &id, &st) || id != g_e[i].id) continue;
        const float dx = psp_read_f32(g_e[i].obj + 0xC0) - lx, dz = psp_read_f32(g_e[i].obj + 0xC8) - lz;
        if (dx * dx + dz * dz < bd) { bd = dx * dx + dz * dz; best = id; }
    }
    return best;
}

int enemyhp_target(float *frac) {
    if (!g_on || g_frame - g_card_frame > 3 || g_frame - g_card_start < CARD_OPEN) return 0;   /* only with the name card, opened */
    for (int pass = 0; pass < 2; pass++) {
        const uint32_t id = target_id();
        for (int i = 0; id != 0xFFFFFFFFu && i < g_n; i++) {
            uint32_t eid, st;
            if (g_e[i].id != id || !enemy_at(g_e[i].obj, &eid, &st) || eid != id) continue;
            const uint32_t hp = psp_read32(st + 0x24), mx = psp_read32(st + 0x28);
            if (!hp) return 0;                         /* dead */
            *frac = (float)hp / (float)mx;
            return 1;
        }
        static unsigned last;                          /* none there among those known: look again, now and then */
        if (pass || g_frame - last < 30) break;
        last = g_frame;
        scan();
    }
    return 0;
}

/* The bar: a dark frame, the fill green, yellow below half, red below a quarter. */
void enemyhp_draw_bar(uint32_t *px, int w, int h, float frac) {
    for (int i = 0; i < w * h; i++) px[i] = 0xFF101828u;
    const int fw = (int)((float)(w - 2) * (frac < 0 ? 0 : frac > 1 ? 1 : frac) + 0.5f);
    const uint32_t col = frac > 0.5f ? 0xFF40D850u : frac > 0.25f ? 0xFFE8C840u : 0xFFE04040u;
    for (int y = 1; y < h - 1; y++)
        for (int x = 1; x <= fw && x < w - 1; x++) px[y * w + x] = col;
}
