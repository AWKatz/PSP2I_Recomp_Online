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
#include "gamelog.h"
#include "menu.h"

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

/* An enemy object at `o`: a class pointer, its id (+0x28) and stats block (+0x40: HP +0x24, max HP
 * +0x28). Bosses pass this but keep no position at +0xC0 (the De Ragan, class 08E7A020: 2026-12-05). */
static int enemy_core(uint32_t o, uint32_t *id_out, uint32_t *st_out) {
    const uint32_t id = psp_read32(o + 0x28), st = psp_read32(o + 0x40);
    if (id < 0x400 || id >= 0x1000 || !in_ram(st) || (st & 3) || psp_read32(st - 4) != 0xA0) return 0;
    const uint32_t hp = psp_read32(st + 0x24), mx = psp_read32(st + 0x28);
    if (!mx || mx > 1000000 || hp > mx) return 0;
    if (!(psp_read32(o) >= 0x08800000u && psp_read32(o) < 0x08F00000u)) return 0;   /* a class pointer */
    *id_out = id; *st_out = st;
    return 1;
}
/* ... with a position: the world matrix's last row at +0xC0 (w 1) and a sane height scale (+0xA4). */
static int has_pos(uint32_t o) {
    const float x = psp_read_f32(o + 0xC0), y = psp_read_f32(o + 0xC4), z = psp_read_f32(o + 0xC8), w = psp_read_f32(o + 0xCC);
    if (!(fabsf(x) < 1e5f && fabsf(y) < 1e5f && fabsf(z) < 1e5f) || w != 1.0f) return 0;
    const float sy = psp_read_f32(o + 0xA4);
    return sy > 0.05f && sy < 50.0f;
}
static int enemy_at(uint32_t o, uint32_t *id_out, uint32_t *st_out) { return enemy_core(o, id_out, st_out) && has_pos(o); }

static void scan(uint32_t want_idx) {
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
        if (!enemy_at(o, &id, &st) && !(want_idx && psp_read32(o + 0x24) == want_idx && enemy_core(o, &id, &st))) continue;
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

/* Why the bar is or is not shown, counted for the log (logs/game_log.txt, "[enemy hp]"): every 5 s
 * while the name card is up, how many draws showed it and why the others did not. */
enum { W_SHOWN, W_OPENING, W_NO_ENTRY, W_NO_MATCH, W_DEAD, W_N };
enum { BY_INDEX, BY_POSITION, BY_N };
static unsigned g_by[BY_N];                            /* how targets were found (the log) */
static unsigned g_why[W_N], g_why_start;
static float g_why_near = -1.0f;                       /* the nearest enemy to the target's spot (no match) */
static unsigned g_why_frames_card;                     /* vblanks since the card was last drawn, at the last draw */
static void why(int w) {
    if (!g_why_start) g_why_start = g_frame;
    g_why[w]++;
    if (g_frame - g_why_start < 300) return;           /* 5 s */
    gamelog_note("[enemy hp] last %u vblanks: shown %u (found by index %u, by position %u), card opening %u, no target %u, "
                 "no enemy at the target %u (nearest %.1f units), dead %u; %d enemies known, card %u vblanks ago",
                 g_frame - g_why_start, g_why[W_SHOWN], g_by[BY_INDEX], g_by[BY_POSITION], g_why[W_OPENING], g_why[W_NO_ENTRY],
                 g_why[W_NO_MATCH], g_why_near < 0 ? -1.0 : sqrtf(g_why_near), g_why[W_DEAD], g_n, g_why_frames_card);
    memset(g_why, 0, sizeof g_why);
    memset(g_by, 0, sizeof g_by);
    g_why_start = g_frame;
    g_why_near = -1.0f;
}

/* A target no enemy stands at (big enemies, bosses): once per target entry, the entry's words, any
 * that point at or into a known enemy object (a pointer would beat matching by position), and the
 * nearest known enemy (its id, position and height scale). For the log only. */
static void describe_miss(float lx, float lz) {
    static uint32_t told;
    if (g_target_entry == told) return;
    told = g_target_entry;
    char words[600] = "";
    size_t k = 0;
    for (uint32_t off = 0; off < 0x60 && k + 12 < sizeof words; off += 4)
        k += (size_t)snprintf(words + k, sizeof words - k, "%s%08X", off ? " " : "", psp_read32(g_target_entry + off));
    gamelog_note("[enemy hp] no enemy at the target: entry %08X at x %.1f z %.1f; words +00..+5C: %s", g_target_entry, lx, lz, words);
    for (uint32_t off = 0; off < 0x60; off += 4) {
        const uint32_t v = psp_read32(g_target_entry + off);
        for (int i = 0; i < g_n; i++)
            if (v >= g_e[i].obj && v < g_e[i].obj + 0xB50)
                gamelog_note("[enemy hp]   entry +%02X = %08X: enemy %u's object %08X + 0x%X", off, v, g_e[i].id, g_e[i].obj, v - g_e[i].obj);
    }
    int ni = -1;
    float nd = 0;
    for (int i = 0; i < g_n; i++) {
        const float dx = psp_read_f32(g_e[i].obj + 0xC0) - lx, dz = psp_read_f32(g_e[i].obj + 0xC8) - lz;
        if (ni < 0 || dx * dx + dz * dz < nd) { ni = i; nd = dx * dx + dz * dz; }
    }
    if (ni >= 0)
        gamelog_note("[enemy hp]   nearest known: enemy %u (object %08X, class %08X) at x %.1f y %.1f z %.1f, %.1f units away, height scale %.2f",
                     g_e[ni].id, g_e[ni].obj, psp_read32(g_e[ni].obj), psp_read_f32(g_e[ni].obj + 0xC0), psp_read_f32(g_e[ni].obj + 0xC4),
                     psp_read_f32(g_e[ni].obj + 0xC8), sqrtf(nd), psp_read_f32(g_e[ni].obj + 0xA4));
    if (ni >= 0 && nd < 10.0f * 10.0f) return;
    /* None known near it (bosses): any object standing near the aimed point, whatever its layout, to
     * see how a boss differs from the enemies the scan knows: a matrix row ending in 1.0 at +0xCC with
     * the position near, a class pointer at +0, then +0x28 (the id), +0x40 (the stats) and the block
     * there, its size word and the words that could be HP and max HP. At most once every 10 s. */
    static unsigned last;
    if (last && g_frame - last < 600) return;
    last = g_frame;
    const uint8_t *ram = (const uint8_t *)psp_mem_ptr(RAM_LO, RAM_N);
    if (!ram) return;
    int found = 0;
    for (uint32_t off = 0; off + 0x100 < RAM_N && found < 12; off += 4) {
        float w, x, z;
        memcpy(&w, ram + off + 0xCC, 4);
        if (w != 1.0f) continue;
        memcpy(&x, ram + off + 0xC0, 4); memcpy(&z, ram + off + 0xC8, 4);
        if (!(fabsf(x - lx) < 25.0f && fabsf(z - lz) < 25.0f)) continue;
        uint32_t cls;
        memcpy(&cls, ram + off, 4);
        if (!(cls >= 0x08800000u && cls < 0x08F00000u)) continue;
        const uint32_t o = RAM_LO + off, id = psp_read32(o + 0x28), st = psp_read32(o + 0x40);
        char blk[200] = "-";
        if (in_ram(st)) {
            size_t k = (size_t)snprintf(blk, sizeof blk, "size word %08X:", psp_read32(st - 4));
            for (uint32_t q = 0x18; q <= 0x34 && k + 12 < sizeof blk; q += 4) k += (size_t)snprintf(blk + k, sizeof blk - k, " +%02X %u", q, psp_read32(st + q));
        }
        gamelog_note("[enemy hp]   object near the target: %08X class %08X at x %.1f y %.1f z %.1f, +28 %08X, +40 %08X (%s), scale %.2f",
                     o, cls, x, psp_read_f32(o + 0xC4), z, id, st, blk, psp_read_f32(o + 0xA4));
        found++;
    }
    if (!found) gamelog_note("[enemy hp]   no object with a position near the target in RAM");
}

/* The targeted enemy. The target entry (08A2C570's answer) is a lock-on record: +0x0C the target's
 * index -- the enemy object's +0x24 (an object serial; its +0x28 is the area's enemy id) --, +0x14
 * the kind (0x0D an enemy; 0x0A others, breakable objects), +0x18/+0x20 the point aimed at (x, z), on
 * the enemy's body: 2-3 units from an ordinary enemy's centre, 6-7 for the bigger ones (Koltova),
 * and a boss has a dozen or more such points (+0x08 numbers them) and no position where ordinary
 * enemies keep theirs (found 2026-12-05). So the enemy is the known object with that index; RAM is
 * scanned for it (position not needed) when none is known; matching by position, within a reach
 * that grows with the enemy's size, is the fallback. The enemy's index into g_e, -1 for none, -2 for
 * no target entry. */
#define KIND_ENEMY 0x0D
static int find_idx(uint32_t idx) {
    for (int i = 0; i < g_n; i++) {
        uint32_t id, st;
        if (psp_read32(g_e[i].obj + 0x24) == idx && enemy_core(g_e[i].obj, &id, &st) && id == g_e[i].id) return i;
    }
    return -1;
}
static int target_enemy(void) {
    if (!g_target_entry || g_frame - g_target_frame > 3) return -2;   /* (asked for by the card just now) */
    const uint32_t idx = psp_read32(g_target_entry + 0x0C), kind = psp_read32(g_target_entry + 0x14);
    if (kind == KIND_ENEMY && idx && idx < 0x100000) {
        int i = find_idx(idx);
        if (i < 0) {                                   /* not known yet (a boss, a new enemy): look, now and then */
            static unsigned last;
            static uint32_t last_idx;
            if (idx != last_idx || g_frame - last >= 30) {
                last = g_frame;
                last_idx = idx;
                scan(idx);
                i = find_idx(idx);
            }
        }
        if (i >= 0) { g_by[BY_INDEX]++; return i; }
    }
    const float lx = psp_read_f32(g_target_entry + 0x18), lz = psp_read_f32(g_target_entry + 0x20);
    if (!(fabsf(lx) < 1e5f && fabsf(lz) < 1e5f)) return -2;
    int best = -1;                                     /* by position: the nearest within its reach */
    float bd = -1.0f, nd = -1.0f;
    for (int i = 0; i < g_n; i++) {
        uint32_t id, st;
        if (!enemy_at(g_e[i].obj, &id, &st) || id != g_e[i].id) continue;
        const float dx = psp_read_f32(g_e[i].obj + 0xC0) - lx, dz = psp_read_f32(g_e[i].obj + 0xC8) - lz;
        const float d = dx * dx + dz * dz, reach = 2.0f + 1.5f * psp_read_f32(g_e[i].obj + 0xA4);
        if (nd < 0 || d < nd) nd = d;
        if (d < reach * reach && (bd < 0 || d < bd)) { bd = d; best = i; }
    }
    if (best >= 0) { g_by[BY_POSITION]++; return best; }
    if (nd >= 0 && (g_why_near < 0 || nd < g_why_near)) g_why_near = nd;
    describe_miss(lx, lz);
    return -1;
}

int enemyhp_target(uint32_t *hp_out, uint32_t *max_out) {
    if (!g_on || g_frame - g_card_frame > 3) return 0;              /* only with the name card */
    g_why_frames_card = g_frame - g_card_frame;
    if (g_frame - g_card_start < CARD_OPEN) { why(W_OPENING); return 0; }   /* opened */
    int i = target_enemy();
    if (i == -1 && g_n == 0) {                         /* nothing known at all (a new area): look once now */
        static unsigned last;
        if (g_frame - last >= 30) { last = g_frame; scan(0); i = target_enemy(); }
    }
    if (i == -2) { why(W_NO_ENTRY); return 0; }
    if (i < 0) { why(W_NO_MATCH); return 0; }
    uint32_t id, st;
    if (!enemy_core(g_e[i].obj, &id, &st)) { why(W_NO_MATCH); return 0; }
    const uint32_t hp = psp_read32(st + 0x24), mx = psp_read32(st + 0x28);
    if (!hp) { why(W_DEAD); return 0; }
    *hp_out = hp; *max_out = mx;
    why(W_SHOWN);
    return 1;
}

/* The strip: a dark plate, the numbers on top ("HP 230/230", or "12345/12345" when that would not
 * fit), the bar under them, both from the left -- its fill green, yellow below half, red below a
 * quarter. */
void enemyhp_draw(uint32_t *px, uint32_t hp, uint32_t max) {
    for (int i = 0; i < ENEMYHP_W * ENEMYHP_H; i++) px[i] = 0xFF101828u;
    char text[32];
    snprintf(text, sizeof text, "HP %u/%u", hp, max);
    if (menu_text_width(text) > ENEMYHP_BAR_W) snprintf(text, sizeof text, "%u/%u", hp, max);
    menu_image img = { px, ENEMYHP_W, ENEMYHP_H };
    menu_text(&img, ENEMYHP_PAD, ENEMYHP_VPAD, text, 0xE8ECF2u);
    const float frac = max ? (float)hp / (float)max : 0.0f;
    const int bx = ENEMYHP_PAD, by = ENEMYHP_VPAD + 7 + 1, bw = ENEMYHP_BAR_W, bh = ENEMYHP_BAR_H;
    const int fw = (int)((float)(bw - 2) * (frac < 0 ? 0 : frac > 1 ? 1 : frac) + 0.5f);
    const uint32_t col = frac > 0.5f ? 0xFF40D850u : frac > 0.25f ? 0xFFE8C840u : 0xFFE04040u;
    for (int y = by; y < by + bh; y++)                  /* the bar's frame, a shade lighter than the plate */
        for (int x = bx; x < bx + bw; x++) px[y * ENEMYHP_W + x] = 0xFF2A3446u;
    for (int y = by + 1; y < by + bh - 1; y++)
        for (int x = bx + 1; x <= bx + fw && x < bx + bw - 1; x++) px[y * ENEMYHP_W + x] = col;
}
