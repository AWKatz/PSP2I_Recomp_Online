/* The Multi Mode lobby: see lobby.h. The addresses are the game's (EBOOT
 * 0x08804000+); each hook is listed in port/hooks.txt. */
#include "lobby.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
#include <psprecomp/mem.h>
#include <psprecomp/net.h>
#include <psprecomp/net_proto.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AREA_MANAGER   0x08ED4DD0u   /* *: the area manager; current area (type u32, zone s16) at +40 / +44 */
#define GAME_MODE      0x08ED2958u   /* *: the game mode object */
#define FN_REQUEST_MOVE 0x0893E424u  /* game mode vfunc +0xE0: (mode, destination, area index, zone, entry) */
#define FN_AREA_UPDATE 0x089F9B00u   /* area manager, per frame (runs requests at +68) */
#define FN_IS_TOWN     0x089F98ACu   /* area record: town? (category 2) */
#define FN_IS_TOWN2    0x089F98E4u   /* area record: special town? (category 2 + zones) */
#define FN_NO_FIELD    0x0886C4DCu   /* session server: obj+36 == 0 ("no field object") */
/* Internet Multi Mode: the infra client (*0x08ED59E8, NULL elsewhere) and its "send my
 * character data" (the lobby packet, room message category 4, built from the character data
 * as it is now): 0x08A68454(member) answers a request from that member; member 0 sends it to
 * the whole room. The game sends it on entering a room and in answer to requests, which a
 * room's owner never answers. */
#define INFRA_CLIENT        0x08ED59E8u
#define FN_SEND_LOBBY_DATA  0x08A68454u

/* The scene loader's town check: its answer picks the rooms' map data (the
 * Bridge loads black when it is told "not a town"). */
#define RA_SCENE_LOADER 0x08A00408u
/* Where the session server holds back an equipment change's announcement in
 * a lobby: the handler (0x0882A288), the 0x0A01 notice to the others (room
 * vfunc +88) and the 56-byte equip message to every player (room vfunc +140). */
static const uint32_t RA_EQUIP_NOTICE[] = { 0x0882A4C0u, 0x08D1EF68u, 0x08D1F29Cu };

#define LOBBY_DEST 2010000
#define LOBBY_TYPE 2
#define LOBBY_ZONE 2000
#define INFRA_LOBBY_ZONE 2101   /* Internet Multi Mode's lobby; its party lobby is LOBBY_ZONE */

static struct { volatile int pending; int32_t dest; int16_t idx, zone, entry; } g_warp;
static volatile int g_weapons;
/* The move the game last requested (game mode +536..+548 while a move is under way;
 * the game sets them back to -1 when it is done): where this client is now. */
static struct { int have; int32_t dest; int16_t idx, zone, entry; } g_last_move;
/* After lobby_reenter: at once, the room hears this client's character data again (Internet
 * Multi Mode: every copy of the character already holds the new look, so the data the game
 * builds now has it; the server makes the others build the player again). Then, half a second
 * later, this client enters its area again, so its own view shows the new look too. */
#define REENTER_DELAY_FRAMES 30
static struct { int send, frames; } g_reenter;   /* send: the data is to go out; frames: until the warp */

int lobby_internet(void);
static void reenter_step(void) {
    if (g_reenter.send) {
        g_reenter.send = 0;
        const uint32_t m = psp_read32(AREA_MANAGER);
        const uint32_t ic = psp_read32(INFRA_CLIENT);
        if (m && psp_read32(m + 40) == LOBBY_TYPE && ic && lobby_internet()) {
            /* The sender (0x08A68548, run by the infra client's update) only sends while the
             * time at +624 (u64, network ticks) is still ahead -- the window an answer to a
             * request opens -- or when it is 0. A window from an earlier answer has long
             * closed, so it is cleared: the next update builds and sends the data. */
            psp_write32(ic + 624, 0);
            psp_write32(ic + 628, 0);
            psp_net_log("lobby: sending this player's character data to the room again (its new look)");
            psp_call_guest(FN_SEND_LOBBY_DATA, 0, 0, 0);
        }
    }
    if (g_reenter.frames > 0 && --g_reenter.frames == 0) {
        psp_net_log("lobby: entering the area again (destination %d, zone %d, entry %d)", g_last_move.dest, g_last_move.zone,
                    g_last_move.entry);
        lobby_warp(g_last_move.dest, g_last_move.idx, g_last_move.zone, g_last_move.entry);
    }
}
static int g_entry = 4;              /* the room this client is in (the plaza, where Multi Mode starts) */

int lobby_here(void) {
    const uint32_t m = psp_read32(AREA_MANAGER);
    return m && psp_read32(m + 40) == LOBBY_TYPE && (int16_t)psp_read16(m + 44) == LOBBY_ZONE;
}

/* Where "weapons in the lobby" acts: the Multi Mode lobby (also Internet Multi Mode's party
 * lobby) and Internet Multi Mode's lobby. */
static int weapons_area(void) {
    const uint32_t m = psp_read32(AREA_MANAGER);
    if (!m || psp_read32(m + 40) != LOBBY_TYPE) return 0;
    const int16_t z = (int16_t)psp_read16(m + 44);
    return z == LOBBY_ZONE || z == INFRA_LOBBY_ZONE;
}

/* Internet Multi Mode: in one of its matching rooms (the infra client object can't tell: it
 * exists in Multi Mode too once Internet Multi Mode has been visited). */
int lobby_internet(void) { return psp_net_mmo_np2_in_room(); }
int lobby_internet_lobby(void) { return lobby_internet() && weapons_area(); }

void lobby_warp(int32_t dest, int16_t area_index, int16_t zone, int16_t entry) {
    g_warp.dest = dest; g_warp.idx = area_index; g_warp.zone = zone; g_warp.entry = entry;
    g_warp.pending = 1;
}

int  lobby_entry(void) { return g_entry; }

static int reenter(int announce);
int lobby_reenter(void) { return reenter(1); }
int lobby_reenter_quiet(void) { return reenter(0); }

static int reenter(int announce) {
    const uint32_t m = psp_read32(AREA_MANAGER);
    if (!m || !g_last_move.have) return -1;
    const uint32_t type = psp_read32(m + 40);
    const int16_t zone = (int16_t)psp_read16(m + 44);
    if (type != LOBBY_TYPE || zone != g_last_move.zone) return -1;
    g_reenter.send = announce;                             /* the room hears the new look at once */
    g_reenter.frames = REENTER_DELAY_FRAMES;               /* then this client's own view */
    return 0;
}
void lobby_set_weapons(int on) { g_weapons = on ? 1 : 0; }
int  lobby_weapons(void) { return g_weapons; }

static void hook_area_update(void (*original)(void)) {
    reenter_step();
    psp_net_mmo_warp w;
    if (psp_net_mmo_take_warp(&w)) {                       /* the leader's choice, with the party's lobby options */
        if (w.flags & PSP_MMO_WARP_OPTIONS) g_weapons = (w.flags & PSP_MMO_WARP_WEAPONS) != 0;
        lobby_warp(w.dest, w.area_index, w.zone, w.entry);
    }
    {   /* the room a move into the lobby is going to (the game mode's destination +536 / entry +548) */
        const uint32_t mode = psp_read32(GAME_MODE);
        if (mode && (int32_t)psp_read32(mode + 536) == LOBBY_DEST) {
            const int32_t e = (int32_t)psp_read32(mode + 548);
            if (e >= 0 && e <= 17) g_entry = e;
        }
        if (mode && (int32_t)psp_read32(mode + 536) != -1) {   /* a move under way: remember it */
            g_last_move.have = 1;
            g_last_move.dest = (int32_t)psp_read32(mode + 536);
            g_last_move.idx = (int16_t)psp_read32(mode + 540);
            g_last_move.zone = (int16_t)psp_read32(mode + 544);
            g_last_move.entry = (int16_t)psp_read32(mode + 548);
        }
    }
    if (g_warp.pending) {
        g_warp.pending = 0;
        if (g_warp.dest == LOBBY_DEST) g_entry = g_warp.entry;
        const uint32_t mode = psp_read32(GAME_MODE);
        if (mode) {
            psp_net_log("lobby: warp to destination %d, area index %d, zone %d, entry %d", g_warp.dest, g_warp.idx, g_warp.zone, g_warp.entry);
            psp_call_guest5(FN_REQUEST_MOVE, mode, (uint32_t)g_warp.dest, (uint32_t)(int32_t)g_warp.idx, (uint32_t)(int32_t)g_warp.zone,
                            (uint32_t)(int32_t)g_warp.entry);
        }
    }
    original();
}

static void hook_is_town(void (*original)(void)) {
    const uint32_t ra = psp_cpu.r[31];
    original();
    if (g_weapons && psp_cpu.r[2] && ra != RA_SCENE_LOADER && weapons_area()) psp_cpu.r[2] = 0;
}

static void hook_no_field(void (*original)(void)) {
    const uint32_t ra = psp_cpu.r[31];
    original();
    if (!g_weapons || !psp_cpu.r[2]) return;
    for (size_t i = 0; i < sizeof RA_EQUIP_NOTICE / sizeof RA_EQUIP_NOTICE[0]; i++)
        if (ra == RA_EQUIP_NOTICE[i] && weapons_area()) { psp_cpu.r[2] = 0; return; }
}

/* The item system (*0x08ED8CEC: the item model manager *0x08ED8D00 among its parts) is started
 * on entering an area (0x08B33AF4 -> 0x08ABBC5C) and paused on leaving it (0x08B34194 ->
 * 0x08ABBCE4), both only when 0x089F9A14(area, type, zone) says the area is not a town
 * (category 2). In a lobby it is never started: the model manager stays in state 0, and
 * 0x08AC2524 then turns down every weapon model request (0x08ABFC54), so a weapon put on there
 * has its motions but no model. With "weapons in the lobby" a lobby is not a town here. */
#define FN_TOWN_TYPE   0x089F9A14u
static const uint32_t RA_TOWN_TYPE[] = { 0x08B33C0Cu /* entering: start */, 0x08B3419Cu /* leaving: pause */ };
static void hook_town_type(void (*original)(void)) {
    const uint32_t ra = psp_cpu.r[31], type = psp_cpu.r[5];
    const int16_t zone = (int16_t)psp_cpu.r[6];
    original();
    if (!g_weapons || !psp_cpu.r[2] || type != LOBBY_TYPE || (zone != LOBBY_ZONE && zone != INFRA_LOBBY_ZONE)) return;
    for (size_t i = 0; i < sizeof RA_TOWN_TYPE / sizeof RA_TOWN_TYPE[0]; i++)
        if (ra == RA_TOWN_TYPE[i]) {
            psp_cpu.r[2] = 0;
            psp_net_log("lobby: weapons in the lobby: the item system is %s in zone %d (weapon models load)", i ? "paused on leaving" : "started", zone);
            return;
        }
}

/* Research (PSP2I_WEAPON_TRACE=1): the equip path in a lobby, read-only (nothing of the game's
 * is called): the session's equipment-message gate (0x0882E6E0: flags +864 bit 1, set = the
 * message is dropped; caller $s1 = the message), the equip step (0x08ABC5E4(equip object): 1 =
 * ready to equip) and "can the player take it" (0x08A4B43C(player, item reference)). */
static int g_weapon_trace_quiet;   /* PSP2I_WEAPON_TRACE=2: the hooks set, nothing logged */
static void weapon_log(const char *what, uint32_t a0, uint32_t a1, uint32_t ra, uint32_t result, uint32_t extra) {
    if (g_weapon_trace_quiet) return;
    const uint32_t m = psp_read32(AREA_MANAGER);
    psp_net_log("weapons: %s(%08X, %08X) from %08X -> %08X [%08X]  (weapons %s, zone %d, %s)", what, a0, a1, ra, result, extra,
                g_weapons ? "on" : "off", m ? (int16_t)psp_read16(m + 44) : -1, psp_net_mmo_np2_in_room() ? "Internet" : "Multi");
}
static void hook_trace_equip_gate(void (*original)(void)) {
    const uint32_t ra = psp_cpu.r[31], session = psp_cpu.r[4], msg = psp_cpu.r[17];
    original();
    if (ra == 0x08828E34u || ra == 0x08828E04u)
        weapon_log(ra == 0x08828E34u ? "equip message gate (equip)" : "equip message gate", session, msg, ra, psp_cpu.r[2],
                   psp_read8(msg + 37) | (uint32_t)psp_read8(msg + 39) << 8);
}
static void hook_trace_equip_step(void (*original)(void)) {
    const uint32_t ra = psp_cpu.r[31], obj = psp_cpu.r[4];
    original();
    weapon_log("equip step", obj, psp_read32(obj + 40), ra, psp_cpu.r[2], psp_read8(obj + 33));
}
static void hook_trace_can_take(void (*original)(void)) {
    const uint32_t ra = psp_cpu.r[31], player = psp_cpu.r[4], ref = psp_cpu.r[5];
    original();
    weapon_log("can take", player, ref, ra, psp_cpu.r[2], 0);
}

/* Research (PSP2I_QUEST_TRACE=1): quest tables asked for by id, and the
 * client's quest-table requests. */
static void hook_quest_table(void (*original)(void)) {
    const int32_t id = (int32_t)psp_cpu.r[5];
    const uint32_t ra = psp_cpu.r[31];
    original();
    psp_net_log("lobby: quest table %d -> %s (caller 0x%08X)", id, psp_cpu.r[2] ? "loaded" : "not loaded", ra);
}
static void hook_table_request(void (*original)(void)) {
    psp_net_log("lobby: quest table request: table %d, slot %d, mode %d (caller 0x%08X)", (int32_t)psp_cpu.r[6], (int32_t)psp_cpu.r[7],
                (int32_t)psp_cpu.r[8], psp_cpu.r[31]);
    original();
}

void lobby_init(void) {
    if (getenv("PSP2I_QUEST_TRACE")) {
        psp_hook_set(0x08D25714u, hook_quest_table);
        psp_hook_set(0x0888B62Cu, hook_table_request);
    }
    psp_hook_set(FN_AREA_UPDATE, hook_area_update);
    psp_hook_set(FN_TOWN_TYPE, hook_town_type);
    if (getenv("PSP2I_WEAPON_TRACE")) {
        g_weapon_trace_quiet = !strcmp(getenv("PSP2I_WEAPON_TRACE"), "2");
        psp_hook_set(0x0882E6E0u, hook_trace_equip_gate);
        psp_hook_set(0x08ABC5E4u, hook_trace_equip_step);
        psp_hook_set(0x08A4B43Cu, hook_trace_can_take);
    }
    psp_hook_set(FN_IS_TOWN, hook_is_town);
    psp_hook_set(FN_IS_TOWN2, hook_is_town);
    psp_hook_set(FN_NO_FIELD, hook_no_field);
}
