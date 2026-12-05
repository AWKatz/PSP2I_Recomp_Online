/* Rewards: the server's rate multipliers (psp_net_mmo_rate, sent by the server in
 * MSG_S2C_RATES) applied where the game awards them. See rewards.h.
 *
 * Experience. The session server keeps every member's record (the party host's game runs
 * it in Multi Mode): 0x0882F86C(session player, gain, source) adds a kill's experience to
 * the record (+240, capped), sends the member the gain (status kind 7) and the new total
 * (kind 16, through 0x0882FF54), which the member's game stores (0x08A34558) and shows as
 * "+N EXP". The gain is scaled there, so the whole party gets the server's rate.
 *
 * Type points. A cleared mission gives each member's active type a fixed amount of type points
 * (not per kill; a failed mission none): 0x088303E4(session player, amount), from the clear
 * (0x08809B98), adds it to the record's character data (a type's level and points at +300 +
 * 4 x type, the points 24-bit: high byte +301, low 16 bits +302; the record's +130 is the active
 * type), works the type level out again from the thresholds at 0x08E00444 (51 u16: 0, 500, ...
 * 60000) and writes the record back; the member's save gets it at the result screen. The amount
 * is scaled there by the server's type points rate.
 *
 * Drops. An enemy's drop is rolled by the item system's drop lottery (its vtable 0x08E3D3D0,
 * method +8 = 0x08ABD6B4(lottery, out item, enemy)) from the area's drop data,
 * su_ItemAreaDrop.pac: e.unr (lottery +312; a 42-byte entry per enemy), a.unr (+316; the
 * area's item list) and o.unr (+320). The game's random number is 0x0881FA50(n): 0..n-1, here
 * n = 50000. An enemy's e.unr entry: +0 its id, +2/+4/+6 the chances (of 50000) of the three
 * kinds below, +8..+16 the chances of its own five items (by grade; its level picks which it
 * can roll), +18/+20 the meseta range, +22.. those five items.
 *   1. Its own items: "rand(50000) < chance x multiplier x level factor"; the calls return to
 *      0x08ABD7E8 / 0x08ABD87C. A hit drops that item.
 *      These are an enemy's rare drops: one weapon kind per enemy (a Booma's Daggers, ...) in
 *      five grades, the higher ones much rarer (the first test's Photon Claw).
 *   2. Else each kind in turn, "rand(50000) <= chance" (the call returns to 0x08ABD8E4, with
 *      the kind in $s1): 0 an item of the enemy's group (e.unr: Monomates, ...), 1 one from the
 *      area's list (a.unr, 0x08ABDAC8: 24-byte entries, an item and a cumulative chance per
 *      level band: the area's discs and the like), 2 meseta. None: nothing drops.
 *   3. Meseta: the amount is the lottery's result (the out item's code +4 is 0x12).
 * Breakable objects (boxes, crates) roll the lottery's method +12, 0x08ABDBD4(lottery, out item,
 * object: its drop group +0, level +4) from o.unr: a row per drop group (u32 count +0, rows +4),
 * 4 columns (level bands) of 18 bytes: 3 item codes, then their 3 chances of 50000 (u16), tried
 * in turn ("rand(50000) < chance", returning to 0x08ABDD10); none: meseta, the amount again the
 * result. (With the lottery's flag +349, a different table at +324 is used: 10 columns.)
 * The rare drop rate divides the random number of 1, the drop rate those of the kinds (a rate
 * of 2: each roll twice as likely, up to always), and those of a breakable object's items;
 * the meseta rate scales the amount (an enemy's or an object's), so the
 * drop on the ground, the pickup's "+N Meseta" and every player's total agree. Enemies the
 * game boosts (their roll's multipliers 2.0 and 11.0 instead of 1.0) keep that on top.
 *
 *
 * Drop tables. The game loads an area's tables lazily, at its first drop roll (the roll calls
 * the loader 0x08ABD5AC first). Every frame, inside the area manager's update, the loader is
 * called here too once the area's drop data is there (+328), so the tables load on entering
 * the area (the loader does nothing once they have: +348). As soon as they have (the lottery
 * is *0x08ED8CE0), its tables (e.unr's enemies, a.unr's list and o.unr's objects, as
 * the game loaded them; the objects first) go to the server, which keeps them in drop_tables.json for the admin
 * panel, under a key: "T<area type>-Z<zone>-<CRC-32 of those tables>". When the server has an
 * area of that key (edited or not), its values are written over the loaded tables before the
 * roll; when it no longer has one, the game's own come back. The records keep their count:
 * an area whose counts differ from the game's is left alone (the objects' table on its own:
 * the key leaves it out, and the server adds it to areas it saved before objects were sent).
 *
 * PSP2I_REWARD_TRACE=1 logs every award and every drop roll. */
#include "rewards.h"
#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
#include <psprecomp/mem.h>
#include <psprecomp/net.h>
#include <psprecomp/net_proto.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FN_ADD_EXP    0x0882F86Cu   /* session: (player, gain, source) add experience */
#define FN_ADD_TYPE_POINTS 0x088303E4u   /* session: (player, amount) add type points to the active type */
#define FN_RAND       0x0881FA50u   /* the game's rand(n): 0..n-1 */
#define FN_DROP_ROLL  0x08ABD6B4u   /* the drop lottery's roll: (lottery, out item, enemy) -> 1 / meseta / 0 */
#define FN_OBJECT_ROLL 0x08ABDBD4u  /* its roll for a breakable object (method +12): (lottery, out item, object) */
#define ITEM_MESETA   0x12u

static const uint32_t RA_OWN_ROLL[] = { 0x08ABD7E8u, 0x08ABD87Cu };
#define RA_KIND_ROLL  0x08ABD8E4u
#define RA_OBJECT_ROLL 0x08ABDD10u   /* a breakable object's item chances (the lottery's method +12, 0x08ABDBD4): the drop rate */

static int g_trace;

/* A positive amount times the rate, rounded; at least 1 while the rate is above 0. */
static uint32_t scaled(uint32_t amount, double rate) {
    if ((int32_t)amount <= 0 || rate == 1.0) return amount;
    const double v = floor((double)amount * rate + 0.5);
    if (v < 1.0) return rate > 0.0 ? 1u : 0u;
    return v > 2000000000.0 ? 2000000000u : (uint32_t)v;
}

/* A roll "r < chance" made rate times as likely: r / rate (a rate of 0: never). */
static uint32_t roll_scaled(uint32_t r, uint32_t n, double rate) {
    if (rate == 1.0) return r;
    if (rate <= 0.0) return n > 0xFFFFu ? n : 0xFFFFu;   /* above every weight (u16) */
    return (uint32_t)((double)r / rate);
}

static void hook_add_exp(void (*original)(void)) {
    const uint32_t gain = psp_cpu.r[5];
    const double rate = psp_net_mmo_rate(PSP_NET_MMO_RATE_EXP);
    psp_cpu.r[5] = scaled(gain, rate);
    if (g_trace || psp_cpu.r[5] != gain)
        psp_net_log("rewards: experience %u -> %u (rate %.2f; session player %08X, from %08X)", gain, psp_cpu.r[5], rate,
                    psp_cpu.r[4], psp_cpu.r[31]);
    original();
}

/* 0x088303E4(session player, amount): a mission's type points to the player's active type, the type
 * level then worked out again from the thresholds (0x08E00444) -- the amount scaled by the server's
 * type points rate. A cleared mission's points come this way (0x08809B98). */
static void hook_add_type_points(void (*original)(void)) {
    const uint32_t gain = psp_cpu.r[5];
    const double rate = psp_net_mmo_rate(PSP_NET_MMO_RATE_TYPE_POINTS);
    psp_cpu.r[5] = scaled(gain, rate);
    psp_net_log("rewards: type points %u -> %u (rate %.2f; session player %08X, from %08X)", gain, psp_cpu.r[5], rate,
                psp_cpu.r[4], psp_cpu.r[31]);
    original();
}

static void hook_rand(void (*original)(void)) {
    const uint32_t ra = psp_cpu.r[31], n = psp_cpu.r[4];
    original();
    int roll = -1;   /* 0 the enemy's own items, 1 a kind (in $s1: 0 item, 1 the area's list, 2 meseta) */
    for (size_t i = 0; i < sizeof RA_OWN_ROLL / sizeof RA_OWN_ROLL[0]; i++) if (ra == RA_OWN_ROLL[i]) roll = 0;
    if (ra == RA_KIND_ROLL || ra == RA_OBJECT_ROLL) roll = 1;
    if (roll < 0) return;
    const int rare = roll == 0;   /* the enemy's own items: its rare drops (their higher grades rarest) */
    const double rate = psp_net_mmo_rate(rare ? PSP_NET_MMO_RATE_RARE : PSP_NET_MMO_RATE_DROP);
    const uint32_t r = psp_cpu.r[2];
    psp_cpu.r[2] = roll_scaled(r, n, rate);
    if (g_trace)   /* the enemy-list loop: $s3 the slot, $s0 its level factor, $s1 its weight (u16) */
        psp_net_log("rewards: %s roll %u of %u -> %u (rate %.2f)", roll == 0 ? "own item" : ra == RA_OBJECT_ROLL ? "object item" : psp_cpu.r[17] == 0 ? "kind 0 (item)" :
                    psp_cpu.r[17] == 1 ? "kind 1 (area list)" : "kind 2 (meseta)", r, n, psp_cpu.r[2], rate);
}

/* The enemy's 42-byte entry in the area drop table (lottery +312: u16 count at +2, entries at +8). */
static uint32_t drop_entry(uint32_t lottery, uint32_t enemy) {
    const uint32_t t = psp_read32(lottery + 312);
    if (!t || !enemy) return 0;
    const uint32_t n = psp_read16(t + 2), e = psp_read32(t + 8), id = psp_read32(enemy);
    for (uint32_t i = 0; e && i < n; i++) if (psp_read8(e + 42 * i) == (id & 0xFF)) return e + 42 * i;
    return 0;
}

/* ---- drop tables: captured for the server, replaced by its version ---- */
#define AREA_MANAGER 0x08ED4DD0u   /* *: the area manager; current area (type u32 +40, zone s16 +44) */
#define ENEMY_NAMES   0x08EB9C04u   /* the enemies' internal names by id ("Rappy", ...; the game's Param%s.xnr) */
#define ENEMY_NAMES_N 214
#define REC_E 42
#define REC_L 24
#define REC_O 72   /* the breakable objects' table (o.unr, lottery +320): a row per object drop group, 4 columns of 18 bytes */
#define MAX_REC 255
static struct {
    uint32_t e_tab, a_tab, e_ptr, a_ptr, o_ptr;   /* the tables now loaded */
    int n_e, n_l, n_o;
    uint8_t orig_e[MAX_REC * REC_E], orig_l[MAX_REC * REC_L], orig_o[MAX_REC * REC_O];
    uint8_t now_e[MAX_REC * REC_E], now_l[MAX_REC * REC_L], now_o[MAX_REC * REC_O];   /* what is in the game's memory now (ours or its own) */
    char key[32];
    int patched, patched_o;
    unsigned gen;
    uint32_t stale_e, stale_a;   /* tables found changed under us (freed): ignored until others load */
} g_tab;
static char g_sent[64][32];
static int g_nsent;

static uint32_t crc32_bytes(uint32_t c, const uint8_t *b, size_t n) {
    c = ~c;
    for (size_t i = 0; i < n; i++) { c ^= b[i]; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); }
    return ~c;
}

static void put_bytes(uint32_t addr, const uint8_t *src, size_t n) {
    uint8_t *d = (uint8_t *)psp_mem_ptr(addr, (uint32_t)n);
    if (d) memcpy(d, src, n);
}

/* The loaded tables still hold what was last seen or written there (not freed and reused)? */
static int tables_intact(void) {
    const uint8_t *e = (const uint8_t *)psp_mem_ptr(g_tab.e_ptr, (uint32_t)(g_tab.n_e * REC_E));
    const uint8_t *l = g_tab.n_l ? (const uint8_t *)psp_mem_ptr(g_tab.a_ptr, (uint32_t)(g_tab.n_l * REC_L)) : NULL;
    const uint8_t *o = g_tab.n_o ? (const uint8_t *)psp_mem_ptr(g_tab.o_ptr, (uint32_t)(g_tab.n_o * REC_O)) : NULL;
    return e && !memcmp(e, g_tab.now_e, (size_t)g_tab.n_e * REC_E) && (!g_tab.n_l || (l && !memcmp(l, g_tab.now_l, (size_t)g_tab.n_l * REC_L))) &&
           (!g_tab.n_o || (o && !memcmp(o, g_tab.now_o, (size_t)g_tab.n_o * REC_O)));
}

static void drop_tables_step(uint32_t lottery) {
    {   /* the lottery's "loaded" flag (+348) coming on again: fresh tables, whatever their addresses */
        static int was_loaded;
        const int loaded = psp_read8(lottery + 348) != 0;
        if (loaded && !was_loaded) { g_tab.stale_e = g_tab.stale_a = 0; g_tab.e_tab = g_tab.a_tab = g_tab.e_ptr = g_tab.a_ptr = 0; }
        was_loaded = loaded;
        if (!loaded) return;
    }
    const uint32_t et = psp_read32(lottery + 312), at = psp_read32(lottery + 316);
    const uint32_t ep = et ? psp_read32(et + 8) : 0, ap = at ? psp_read32(at + 4) : 0;
    if (!ep) return;
    if (ep == g_tab.stale_e && ap == g_tab.stale_a) return;
    if (et != g_tab.e_tab || at != g_tab.a_tab || ep != g_tab.e_ptr || ap != g_tab.a_ptr) {   /* a new area's tables */
        g_tab.e_tab = et; g_tab.a_tab = at; g_tab.e_ptr = ep; g_tab.a_ptr = ap;
        g_tab.n_e = (int)psp_read16(et + 2);
        g_tab.n_l = ap ? (int)psp_read32(at) : 0;
        if (g_tab.n_e > MAX_REC) g_tab.n_e = MAX_REC;
        if (g_tab.n_l < 0 || g_tab.n_l > MAX_REC) g_tab.n_l = 0;
        const uint8_t *e = (const uint8_t *)psp_mem_ptr(ep, (uint32_t)(g_tab.n_e * REC_E));
        const uint8_t *l = g_tab.n_l ? (const uint8_t *)psp_mem_ptr(ap, (uint32_t)(g_tab.n_l * REC_L)) : NULL;
        if (!e) { g_tab.e_ptr = 0; return; }
        memcpy(g_tab.orig_e, e, (size_t)g_tab.n_e * REC_E);
        if (l) memcpy(g_tab.orig_l, l, (size_t)g_tab.n_l * REC_L); else g_tab.n_l = 0;
        memcpy(g_tab.now_e, g_tab.orig_e, (size_t)g_tab.n_e * REC_E);
        memcpy(g_tab.now_l, g_tab.orig_l, (size_t)g_tab.n_l * REC_L);
        /* the breakable objects' table: the usual one (+320; not the +324 kind, used with flag +349) */
        g_tab.n_o = 0; g_tab.o_ptr = 0;
        const uint32_t ot = psp_read8(lottery + 349) ? 0 : psp_read32(lottery + 320);
        if (ot) {
            const int n = (int)psp_read32(ot);
            const uint32_t op = psp_read32(ot + 4);
            const uint8_t *o = n > 0 && n <= MAX_REC && op ? (const uint8_t *)psp_mem_ptr(op, (uint32_t)(n * REC_O)) : NULL;
            if (o) { g_tab.n_o = n; g_tab.o_ptr = op; memcpy(g_tab.orig_o, o, (size_t)n * REC_O); memcpy(g_tab.now_o, o, (size_t)n * REC_O); }
        }
        g_tab.patched_o = 0;
        const uint32_t crc = crc32_bytes(crc32_bytes(0, g_tab.orig_e, (size_t)g_tab.n_e * REC_E), g_tab.orig_l, (size_t)g_tab.n_l * REC_L);
        const uint32_t m = psp_read32(AREA_MANAGER);
        snprintf(g_tab.key, sizeof g_tab.key, "T%u-Z%d-%08X", m ? psp_read32(m + 40) : 0, m ? (int16_t)psp_read16(m + 44) : -1, crc);
        g_tab.patched = 0;
        g_tab.gen = ~0u;
        int sent = 0;
        for (int i = 0; i < g_nsent; i++) sent |= !strcmp(g_sent[i], g_tab.key);
        if (!sent) {
            static char names[MAX_REC][24];
            for (int i = 0; i < g_tab.n_e; i++) {   /* the game's internal name of each enemy (its id indexes the table) */
                const uint32_t id = g_tab.orig_e[REC_E * i], str = id < ENEMY_NAMES_N ? psp_read32(ENEMY_NAMES + 4 * id) : 0;
                memset(names[i], 0, sizeof names[i]);
                for (int k = 0; str && k < 23 && (names[i][k] = (char)psp_read8(str + (uint32_t)k)); k++) {}
            }
            if (g_tab.n_o) psp_net_mmo_send_drop_objects(g_tab.key, g_tab.orig_o, g_tab.n_o);   /* before the enemies: the server saves the area when they're in */
            psp_net_mmo_send_drop_table(g_tab.key, g_tab.orig_e, g_tab.n_e, g_tab.orig_l, g_tab.n_l, (const char (*)[24])names);
            if (g_nsent < 64) snprintf(g_sent[g_nsent++], sizeof g_sent[0], "%s", g_tab.key);
            psp_net_log("rewards: drop tables of area %s (%d enemies, %d in its list, %d object groups) sent to the server", g_tab.key, g_tab.n_e,
                        g_tab.n_l, g_tab.n_o);
        }
    }
    const unsigned gen = psp_net_mmo_drop_gen();
    if (gen == g_tab.gen) return;
    if (!tables_intact()) {   /* the area's tables are gone: wait for the next ones */
        g_tab.stale_e = g_tab.e_ptr; g_tab.stale_a = g_tab.a_ptr;
        g_tab.e_tab = g_tab.a_tab = g_tab.e_ptr = g_tab.a_ptr = 0;
        return;
    }
    g_tab.gen = gen;
    const uint8_t *se, *sl;
    int sn_e, sn_l;
    if (psp_net_mmo_drop_table(g_tab.key, &se, &sn_e, &sl, &sn_l)) {
        if (sn_e != g_tab.n_e || sn_l != g_tab.n_l) {
            psp_net_log("rewards: the server's drop tables for area %s have %d enemies and %d in the list, the game's %d and %d: not used",
                        g_tab.key, sn_e, sn_l, g_tab.n_e, g_tab.n_l);
            return;
        }
        put_bytes(g_tab.e_ptr, se, (size_t)sn_e * REC_E);
        if (sn_l) put_bytes(g_tab.a_ptr, sl, (size_t)sn_l * REC_L);
        memcpy(g_tab.now_e, se, (size_t)sn_e * REC_E);
        memcpy(g_tab.now_l, sl, (size_t)sn_l * REC_L);
        g_tab.patched = 1;
        psp_net_log("rewards: area %s uses the server's drop tables", g_tab.key);
    } else if (g_tab.patched) {
        put_bytes(g_tab.e_ptr, g_tab.orig_e, (size_t)g_tab.n_e * REC_E);
        if (g_tab.n_l) put_bytes(g_tab.a_ptr, g_tab.orig_l, (size_t)g_tab.n_l * REC_L);
        memcpy(g_tab.now_e, g_tab.orig_e, (size_t)g_tab.n_e * REC_E);
        memcpy(g_tab.now_l, g_tab.orig_l, (size_t)g_tab.n_l * REC_L);
        g_tab.patched = 0;
        psp_net_log("rewards: area %s uses the game's own drop tables again", g_tab.key);
    }
    /* the breakable objects' table, on its own: the server's if it has one of the same size */
    const uint8_t *so;
    int sn_o;
    if (g_tab.n_o && psp_net_mmo_drop_objects(g_tab.key, &so, &sn_o) && sn_o == g_tab.n_o) {
        put_bytes(g_tab.o_ptr, so, (size_t)sn_o * REC_O);
        memcpy(g_tab.now_o, so, (size_t)sn_o * REC_O);
        if (!g_tab.patched_o) psp_net_log("rewards: area %s uses the server's object drop table", g_tab.key);
        g_tab.patched_o = 1;
    } else if (g_tab.patched_o) {
        put_bytes(g_tab.o_ptr, g_tab.orig_o, (size_t)g_tab.n_o * REC_O);
        memcpy(g_tab.now_o, g_tab.orig_o, (size_t)g_tab.n_o * REC_O);
        g_tab.patched_o = 0;
        psp_net_log("rewards: area %s uses the game's own object drop table again", g_tab.key);
    }
}

/* A breakable object's roll (the lottery's method +12, 0x08ABDBD4: lottery, out item, the object's
 * drop group +0 and level +4): an item from the object table's row (o.unr), or meseta when none of its
 * three chances hits -- that amount (the result) scaled by the server's meseta rate. */
static void hook_object_roll(void (*original)(void)) {
    const uint32_t lottery = psp_cpu.r[4], out = psp_cpu.r[5], obj = psp_cpu.r[6];
    drop_tables_step(lottery);
    original();
    const uint32_t result = psp_cpu.r[2];
    const uint8_t code = out ? psp_read8(out + 4) : 0;
    if (result && code == ITEM_MESETA) psp_cpu.r[2] = scaled(result, psp_net_mmo_rate(PSP_NET_MMO_RATE_MESETA));
    if (g_trace)
        psp_net_log("rewards: object roll (group %u) -> %s%u (item %02X %02X %02X %02X)", obj ? psp_read32(obj) : 0,
                    !result ? "nothing " : code == ITEM_MESETA ? "meseta " : "item ", code == ITEM_MESETA ? psp_cpu.r[2] : result,
                    code, out ? psp_read8(out + 5) : 0, out ? psp_read8(out + 6) : 0, out ? psp_read8(out + 7) : 0);
}

/* The item spawner: while set, the next drop roll's result is this item (see rewards_frame). */
static int g_force;
static uint8_t g_force_code[4];

static void hook_drop_roll(void (*original)(void)) {
    const uint32_t lottery = psp_cpu.r[4], out = psp_cpu.r[5], enemy = psp_cpu.r[6];
    drop_tables_step(lottery);
    original();
    if (g_force && out) {   /* a spawned item: the roll's result replaced */
        for (int i = 0; i < 4; i++) psp_write8(out + 4 + (uint32_t)i, g_force_code[i]);
        psp_cpu.r[2] = g_force_code[0] == ITEM_MESETA ? 1000 : 1;
        g_force = 0;
        return;
    }
    const uint32_t result = psp_cpu.r[2];
    const uint8_t code = out ? psp_read8(out + 4) : 0;
    const double rate = psp_net_mmo_rate(PSP_NET_MMO_RATE_MESETA);
    if (result && code == ITEM_MESETA) psp_cpu.r[2] = scaled(result, rate);
    if (g_trace) {
        float m8 = 0, m12 = 0;
        if (enemy) { uint32_t a = psp_read32(enemy + 8), b = psp_read32(enemy + 12); memcpy(&m8, &a, 4); memcpy(&m12, &b, 4); }
        psp_net_log("rewards: drop roll: enemy %d level %d (multipliers %.2f, %.2f) -> %s%u%s (item %02X %02X %02X %02X)",
                    enemy ? (int32_t)psp_read32(enemy) : -1, enemy ? (int32_t)psp_read32(enemy + 4) : -1, (double)m8, (double)m12,
                    !result ? "nothing " : code == ITEM_MESETA ? "meseta " : "item ", code == ITEM_MESETA ? psp_cpu.r[2] : result,
                    code == ITEM_MESETA && psp_cpu.r[2] != result ? " (scaled)" : "",
                    code, out ? psp_read8(out + 5) : 0, out ? psp_read8(out + 6) : 0, out ? psp_read8(out + 7) : 0);
    }
}

#define DROP_LOTTERY 0x08ED8CE0u   /* *: the item system's drop lottery (0x08AB9C9C makes it) */

#define FN_DROP_LOAD 0x08ABD5AC   /* the lottery: load the area's tables when its data is there */
#define ENEMY_PARAMS 0x08ED0950u  /* the enemies' parameters (Param<name>.xnr) by id, loaded for the area's enemies (0x089099D4) */

/* The enemy ids the area uses (those whose parameters are loaded), to the server for the
 * admin panel: when they change, and every 10 s (the server keeps them, adding new ones). */
static void drop_present_step(void) {
    static unsigned frames;
    static uint8_t last[256];
    static int nlast = -1;
    static char last_key[32];
    if (!g_tab.e_ptr || ++frames % 120) return;   /* every 2 s at 60 fps */
    uint8_t ids[256];
    int n = 0;
    for (uint32_t id = 0; id < ENEMY_NAMES_N && n < 255; id++) if (psp_read32(ENEMY_PARAMS + 4 * id)) ids[n++] = (uint8_t)id;
    const int changed = n != nlast || memcmp(ids, last, (size_t)n) || strcmp(last_key, g_tab.key);
    if (!changed && frames % 600) return;
    psp_net_mmo_send_drop_present(g_tab.key, ids, n);
    if (changed && g_trace) {
        char list[800] = "";
        size_t k = 0;
        for (int i = 0; i < n && k + 30 < sizeof list; i++) {
            const uint32_t str = psp_read32(ENEMY_NAMES + 4 * ids[i]);
            char nm[24] = "";
            for (int j = 0; str && j < 23 && (nm[j] = (char)psp_read8(str + (uint32_t)j)); j++) {}
            k += (size_t)snprintf(list + k, sizeof list - k, "%s%u %s", i ? ", " : "", ids[i], nm);
        }
        psp_net_log("rewards: area %s uses %d enemy kinds: %s", g_tab.key, n, list);
    }
    memcpy(last, ids, (size_t)n);
    nlast = n;
    snprintf(last_key, sizeof last_key, "%s", g_tab.key);
}

/* ---- the item spawner ----
 * The server sends a party's host (the game that runs the area's session) an item code and a
 * count. One a frame, the game's own enemy drop is made where its player stands: 0x0886C91C
 * (area session, enemy id, level, $a3 the area's zone, $t0 0, $t1 0; x, y, z in $f12..$f14, the roll's
 * multipliers 1.0 in $f15/$f16; as an enemy's death calls it, 0x088630CC) rolls an enemy's drop
 * (the lottery's method +8; its sibling 0x0886C9A0 uses +12) and drops it
 * for every player in the area (each gets their own, as with any drop); the roll's result is
 * the item (hook_drop_roll). The area's session: *(*0x08ED28A8 + 0x354), vtable 0x08E82540,
 * in a field or mission only. The player: the weapon holder table's first entry (0x08ECEDF8),
 * its position at +0xA0. */
#define FN_ENEMY_DROP   0x0886C91Cu
#define SESSION_HOLDER  0x08ED28A8u
#define SESSION_VTABLE  0x08E82540u
#define LOCAL_PLAYER    0x08ECEDF8u
#define PLAYER_VTABLE   0x08E335D0u
static struct { uint8_t code[4]; int left, done; uint32_t request; } g_spawning;

/* A real enemy drop: its area session, remembered for the spawner. */
static uint32_t g_last_session;   /* the area session of the last real enemy drop */

static void hook_enemy_drop(void (*original)(void)) {
    if (!g_force) g_last_session = psp_cpu.r[4];
    original();
}

/* The area's session object (vtable 0x08E82540): the one of the last enemy drop while it still
 * is one, else *(*0x08ED28A8 + 0x354), else the first found in memory (one per field). */
static uint32_t area_session(void) {
    if (g_last_session && psp_read32(g_last_session) == SESSION_VTABLE) return g_last_session;
    const uint32_t h = psp_read32(SESSION_HOLDER);
    const uint32_t s = h ? psp_read32(h + 0x354) : 0;
    if (s && psp_read32(s) == SESSION_VTABLE) return s;
    const uint32_t lo = 0x08C00000u, hi = 0x0A000000u;
    const uint8_t *m = (const uint8_t *)psp_mem_ptr(lo, hi - lo);
    if (!m) return 0;
    uint32_t found = 0;
    int n = 0;
    for (uint32_t off = 0; off + 4 <= hi - lo; off += 4) {
        uint32_t v;
        memcpy(&v, m + off, 4);
        if (v == SESSION_VTABLE) { if (!n++) found = lo + off; }
    }
    if (n) psp_net_log("rewards: spawn: %d session object(s) in memory; the first, %08X, used", n, found);
    return found;
}

static void spawn_step(void) {
    if (!g_spawning.left) {
        int count;
        if (!psp_net_mmo_take_spawn(g_spawning.code, &count, &g_spawning.request)) return;
        g_spawning.left = count;
        g_spawning.done = 0;
    }
    const uint32_t session = area_session(), player = psp_read32(LOCAL_PLAYER);
    if (!session || !player || psp_read32(player) != PLAYER_VTABLE) {
        psp_net_log("rewards: spawn request %u: not dropped (%s)", g_spawning.request, session ? "no player here" : "not in a field or mission here");
        psp_net_mmo_spawn_result(g_spawning.request, g_spawning.done, PSP_MMO_SPAWN_NOT_FIELD);
        g_spawning.left = 0;
        return;
    }
    uint32_t bits[3];
    for (int i = 0; i < 3; i++) bits[i] = psp_read32(player + 0xA0 + 4u * (uint32_t)i);
    const psp_cpu_state saved = psp_cpu;
    psp_cpu.r[4] = session;
    psp_cpu.r[5] = g_tab.n_e ? g_tab.orig_e[0] : 0;   /* any enemy of the area's table: its roll is replaced */
    psp_cpu.r[6] = 1;
    {   /* $a3: the area's zone, as an enemy's drop has it (the player holds it at +0x22C too) */
        const uint32_t m = psp_read32(AREA_MANAGER);
        psp_cpu.r[7] = m ? (uint32_t)(int32_t)(int16_t)psp_read16(m + 44) : 0;
    }
    psp_cpu.r[8] = 0; psp_cpu.r[9] = 0;   /* $t0, $t1: as for an ordinary enemy */
    for (int i = 0; i < 3; i++) memcpy(&psp_cpu.f[12 + i], &bits[i], 4);
    psp_cpu.f[15] = 1.0f; psp_cpu.f[16] = 1.0f;
    psp_cpu.r[31] = 0;
    psp_cpu.r[29] = (saved.r[29] - 0x100) & ~15u;
    memcpy(g_force_code, g_spawning.code, 4);
    g_force = 1;
    psp_dispatch(FN_ENEMY_DROP);
    const int rolled = !g_force;
    g_force = 0;
    psp_cpu = saved;
    g_spawning.done += rolled;
    if (!rolled && !psp_hook_entered(FN_DROP_ROLL)) {
        static int told;
        if (!told++)
            psp_net_log("rewards: spawn: the drop roll (0x%08X) has no hook in this build's game code, so the area's own drop "
                        "came out instead of the item: the game code predates port/hooks.txt; rebuild it "
                        "(on Windows: build_port.bat regen)", FN_DROP_ROLL);
    }
    if (--g_spawning.left == 0) {
        float pos[3];
        memcpy(pos, bits, sizeof pos);
        psp_net_log("rewards: spawn request %u: %d x item %02X%02X%02X%02X dropped at %.1f %.1f %.1f", g_spawning.request, g_spawning.done,
                    g_spawning.code[0], g_spawning.code[1], g_spawning.code[2], g_spawning.code[3], (double)pos[0], (double)pos[1], (double)pos[2]);
        psp_net_mmo_spawn_result(g_spawning.request, g_spawning.done, PSP_MMO_SPAWN_OK);
    }
}

/* Every frame, from the area manager's update (the game's own thread): the area's tables
 * loaded, sent to the server once, and the server's applied at once; spawned items dropped. */


void rewards_frame(void) {
    spawn_step();
    const uint32_t lottery = psp_read32(DROP_LOTTERY);
    if (!lottery || psp_read32(lottery) != 0x08E3D3D0u) return;
    if (!psp_read8(lottery + 348) && psp_read32(lottery + 328)) psp_call_guest(FN_DROP_LOAD, lottery, 0, 0);
    drop_tables_step(lottery);
    drop_present_step();
}

void rewards_init(const char *base_dir) {
    (void)base_dir;
    g_trace = getenv("PSP2I_REWARD_TRACE") != NULL;
    psp_hook_set(FN_ENEMY_DROP, hook_enemy_drop);   /* the area session, for the spawner */
    psp_hook_set(FN_ADD_EXP, hook_add_exp);
    psp_hook_set(FN_ADD_TYPE_POINTS, hook_add_type_points);
    psp_hook_set(FN_RAND, hook_rand);
    psp_hook_set(FN_DROP_ROLL, hook_drop_roll);
    psp_hook_set(FN_OBJECT_ROLL, hook_object_roll);
}
