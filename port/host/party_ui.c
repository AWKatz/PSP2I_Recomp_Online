/* The party finder: see party_ui.h. Counted in vblanks (about 60 a second). */
#include "party_ui.h"

#include "charswap.h"
#ifdef PSP2I_NPCBODY
#include "npcbody.h"
#endif
#ifdef PSP2I_ENEMYHP
#include "enemyhp.h"
#endif
#include "lobby.h"

#include <psprecomp/net.h>
#include <psprecomp/net_proto.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define P_DOWN   0x0040u
#define P_CIRCLE 0x2000u

#define SEC(s) ((int)((s) * 60))

/* The menu window's PARTY tab (ST_PARTY, and the party finder's list, ST_LIST, a page of it)
 * and CHARACTER tab (ST_CHARS). The SETTINGS tab is menu.c's: moving to it is handed to the
 * caller (party_ui_take_tab). */
enum { ST_HIDDEN, ST_PARTY, ST_CHARS, ST_LIST };

/* The lobby menu: warps to the Multi Mode lobby's rooms (destination 2010000,
 * area index 0, zone 2000, by entry point; docs/area_research.md), then the
 * options. */
static const struct { const char *name; int entry; } ROOMS[] = {
    { "Central Plaza", 4 }, { "Shop Plaza", 3 }, { "Bridge (mission terminal)", 0 }, { "Counter Room", 5 },
    { "Cafe", 2 }, { "Observation Deck", 1 }, { "Battle Shop", 9 }, { "Style Shop", 11 }, { "Style Shop: Salon", 15 },
    { "Little Wing", 17 },
};
#define NROOMS ((int)(sizeof ROOMS / sizeof ROOMS[0]))
#define LOBBY_DEST 2010000
#define LOBBY_ZONE 2000
enum { A_NONE, A_FORM, A_JOIN };
/* automation steps */
enum { S_SETTLE, S_PRESS_JOIN, S_WAIT_MATCHING, S_WAIT_TARGET, S_PICK, S_CONFIRM, S_WAIT_DONE };

#define MAX_ROWS 10
#define CHAR_ROWS 15             /* the CHARACTER tab: rows shown at once */
/* the PARTY tab's rows: PARTY FINDER, the rooms, weapons in the lobby, CLOSE */
#define L_FINDER  0
#define L_ROOM0   1
#define L_WEAPONS (L_ROOM0 + NROOMS)
#ifdef PSP2I_ENEMYHP
#define L_HPBARS  (L_WEAPONS + 1)   /* enemy health bars: your own setting (host/enemyhp.c) */
#define L_CLOSE   (L_HPBARS + 1)
#else
#define L_CLOSE   (L_WEAPONS + 1)
#endif
#define L_ROWS    (L_CLOSE + 1)

static struct {
    int auto_open, state, sel, top;
    int from_menu;               /* the finder was opened from the PARTY tab: Cross goes back to it */
    int lsel, rsel, rtop;        /* the PARTY tab's row; the CHARACTER tab's row and scroll */
    int tab_req;                 /* the SETTINGS tab asked for (party_ui_take_tab), else -1 */
    int fresh;                   /* opened since the last update: what is held came from before (the
                                    caller's L / R, F2) and is not a press here */
    int nchars, cur_char;        /* characters: records found, the one worn (-1: your own) */
    char cat[20];                /* the CHARACTER tab's category shown ("" = All) */
    int drop, dsel;              /* its dropdown: open, the category under the cursor */
    int hold;                    /* vblanks Up/Down has been held, for auto-repeat */
    psp_net_mmo_party parties[PSP_MMO_PARTY_LIST_MAX];
    int nparties, players;
    unsigned gen;
    int since_request;
    uint32_t prev_held;
    int was_adhocctl;
    int since_init;              /* vblanks since the game entered Multi Mode */
    /* automation */
    int act, step, wait, timeout, presses;
    psp_net_mmo_party target;
    /* the button being pressed: held for a few vblanks, then released */
    uint32_t press_btn;
    int press_left, gap_left;
    /* a notice at the top of the picture */
    char notice[96];
    int notice_left;
} U;

static int in_lobby(void) { return lobby_here(); }
/* The leader's lobby options, sent with every warp so the party matches. */
static uint16_t lobby_flags(void) {
    return PSP_MMO_WARP_OPTIONS | (lobby_weapons() ? PSP_MMO_WARP_WEAPONS : 0);
}

void party_ui_init(int auto_open) {
    memset(&U, 0, sizeof U);
    U.auto_open = auto_open;
    U.tab_req = -1;
}

int party_ui_open(void) { return U.state != ST_HIDDEN; }
void party_ui_close(void) { U.state = ST_HIDDEN; }
int party_ui_take_tab(void) { const int t = U.tab_req; U.tab_req = -1; return t; }

static void notice(const char *s, int secs) {
    snprintf(U.notice, sizeof U.notice, "%s", s);
    U.notice_left = SEC(secs);
    psp_net_log("party finder: %s", s);
}

static void press(uint32_t btn) {
    U.press_btn = btn;
    U.press_left = 6;          /* 100 ms: a 30 fps game sees it too */
    U.gap_left = 12;           /* then 200 ms released before the next press */
}
static int pressing(void) { return U.press_left > 0 || U.gap_left > 0; }

/* rows: the parties, then START A PARTY and CHOOSE MYSELF */
static int nrows(void) { return U.nparties + 2; }
static int row_start(void) { return U.nparties; }
static int row_close(void) { return U.nparties + 1; }

/* Why the party finder can't open now, or NULL if it can. */
static const char *finder_closed(const psp_net_mmo_status *st, int role) {
    if (!st->adhocctl) return "The party finder opens in Multi Mode (Matching Counter).";
    if (role != PSP_MMO_PARTY_NONE) return "You are already in a party.";
    return NULL;
}

/* NPC bodies (host/npcbody.c): builds with them list the hub NPCs after the partners */
#ifdef PSP2I_NPCBODY
static int npc_rows(void) { return npcbody_count(); }
static int npc_worn(void) { return npcbody_current(); }
#else
static int npc_rows(void) { return 0; }
static int npc_worn(void) { return -1; }
#endif
/* MY OWN CHARACTER, the partners, then the NPCs */
static int char_rows(void) { return U.nchars + 1 + npc_rows(); }
static int npc_row(int row) { return row > U.nchars ? row - U.nchars - 1 : -1; }   /* an NPC's index, else -1 */
/* the row worn: an NPC's, a partner's, or MY OWN CHARACTER */
static int worn_row(void) { return npc_worn() >= 0 ? U.nchars + 1 + npc_worn() : U.cur_char + 1; }
static const char *row_kind(int row) {
#ifdef PSP2I_NPCBODY
    if (npc_row(row) >= 0) return npcbody_kind(npc_row(row));
#endif
    return "";
}

/* The CHARACTER tab's categories: All, Characters (yours and the partners), then the bodies' kinds
 * (NPC, Human, Creature, ...: host/npcbody.c), in this order, then any other. The list shows the
 * category's rows under a "Show:" row (display row 0) that opens the dropdown. MY OWN CHARACTER is
 * in every category (taking a body off). */
#define MAXCAT 16
static char g_cats[MAXCAT][20];
static int g_ncat, g_catn[MAXCAT];
static int *g_vis, g_nvis, g_capvis;           /* the rows shown (full row indices) */
static int cat_index(void) {
    for (int i = 0; i < g_ncat; i++) if (!strcmp(g_cats[i], U.cat[0] ? U.cat : "All")) return i;
    return 0;
}
static int in_cat(int row, int c) {
    if (row == 0 || c == 0) return 1;
    if (!strcmp(g_cats[c], "Characters")) return npc_row(row) < 0;
    return npc_row(row) >= 0 && !strcmp(row_kind(row), g_cats[c]);
}
static void build_cats(void) {
    static const char *const ORDER[] = { "Characters", "NPC", "Clad 6 NPC", "Human", "Creature", "Beast", "Large", "Enemy" };
    const int n = char_rows();
    g_ncat = 0;
    snprintf(g_cats[g_ncat++], sizeof g_cats[0], "All");
    for (size_t o = 0; o < sizeof ORDER / sizeof ORDER[0] && g_ncat < MAXCAT; o++) {
        int any = !strcmp(ORDER[o], "Characters");
        for (int r = 1; r < n && !any; r++) any = npc_row(r) >= 0 && !strcmp(row_kind(r), ORDER[o]);
        if (any) snprintf(g_cats[g_ncat++], sizeof g_cats[0], "%s", ORDER[o]);
    }
    for (int r = 1; r < n && g_ncat < MAXCAT; r++) {          /* kinds not in the order above */
        const char *k = row_kind(r);
        int known = !k[0];
        for (int c = 0; c < g_ncat && !known; c++) known = !strcmp(g_cats[c], k);
        if (!known) snprintf(g_cats[g_ncat++], sizeof g_cats[0], "%s", k);
    }
    for (int c = 0; c < g_ncat; c++) {
        g_catn[c] = 0;
        for (int r = 1; r < n; r++) g_catn[c] += in_cat(r, c);
    }
}
static void build_vis(void) {
    const int n = char_rows(), c = cat_index();
    if (g_capvis < n) {
        int *p = (int *)realloc(g_vis, sizeof *p * (size_t)(n + 16));
        if (!p) { g_nvis = 0; return; }
        g_vis = p; g_capvis = n + 16;
    }
    g_nvis = 0;
    for (int r = 0; r < n; r++) if (in_cat(r, c)) g_vis[g_nvis++] = r;
}
static int disp_rows(void) { return 1 + g_nvis; }                 /* the Show: row, then the rows */
static int disp_full(int d) { return d >= 1 && d <= g_nvis ? g_vis[d - 1] : -1; }
static int disp_of(int full) {
    for (int i = 0; i < g_nvis; i++) if (g_vis[i] == full) return i + 1;
    return 1;
}
/* Show: stays at the top; the rows under it scroll: rtop = the first shown (display row 1..) */
#define LIST_ROWS (CHAR_ROWS - 1)
static void char_scroll(void) {   /* the chosen row in view, the list's end at the bottom */
    const int n = disp_rows();
    if (U.rsel >= n) U.rsel = n - 1;
    if (U.rsel >= 1 && U.rsel < U.rtop) U.rtop = U.rsel;
    if (U.rsel >= U.rtop + LIST_ROWS) U.rtop = U.rsel - LIST_ROWS + 1;
    if (U.rtop > n - LIST_ROWS) U.rtop = n - LIST_ROWS;
    if (U.rtop < 1) U.rtop = 1;
}
static void set_cat(int c) {
    snprintf(U.cat, sizeof U.cat, "%s", c > 0 && c < g_ncat ? g_cats[c] : "");
    build_vis();
    U.rsel = 0; U.rtop = 1;
    const int w = worn_row();                       /* the look worn, if it is in this category */
    for (int i = 0; i < g_nvis; i++) if (g_vis[i] == w && w != 0) { U.rsel = i + 1; break; }
    U.rtop = U.rsel - LIST_ROWS / 2;
    char_scroll();
}

static void open_panel(void);

/* A tab of the menu window. PARTY's cursor starts where it is most useful: the rooms in the
 * Multi Mode lobby, lobby weapons in Internet Multi Mode's, else the party finder.
 * CHARACTER's starts on the look worn. */
void party_ui_open_tab(int tab) {
    U.fresh = 1;
#ifdef PSP2I_NPCBODY
    npcbody_rescan();                  /* bodies converted since */
#endif
    U.nchars = charswap_count();
    U.cur_char = U.nchars ? charswap_current() : -1;
    U.drop = 0;
    build_cats();
    build_vis();
    U.rsel = disp_of(worn_row());
    U.rtop = U.rsel - LIST_ROWS / 2;
    char_scroll();
    if (tab == TAB_CHARACTER) { U.state = ST_CHARS; return; }
    U.state = ST_PARTY;
    U.lsel = lobby_internet_lobby() ? L_WEAPONS : in_lobby() ? L_ROOM0 : L_FINDER;
}

/* L / R: the next tab (SETTINGS, PARTY, CHARACTER, wrapping); SETTINGS is handed to the caller. */
static int tab_step(uint32_t pressed) {
    if (!(pressed & (MI_TAB_PREV | MI_TAB_NEXT)) || U.state == ST_HIDDEN) return 0;
    const int cur = U.state == ST_CHARS ? TAB_CHARACTER : TAB_PARTY;
    const int to = (cur + ((pressed & MI_TAB_NEXT) ? 1 : TAB_N - 1)) % TAB_N;
    if (to == TAB_SETTINGS) { U.state = ST_HIDDEN; U.tab_req = TAB_SETTINGS; }
    else party_ui_open_tab(to);
    return 1;
}

static void choose_char(int row) {
    char m[96];
    int ok;
#ifdef PSP2I_NPCBODY
    if (npc_row(row) >= 0) {   /* worn at once wherever that NPC is loaded; no area reload */
        const int n = npc_row(row);
        npcbody_set(npcbody_model(n));
        if (npcbody_area(n)[0]) snprintf(m, sizeof m, "Now %s (%s only)", npcbody_name(n), npcbody_area(n));
        else snprintf(m, sizeof m, "Now %s", npcbody_name(n));
        notice(m, 3);
        U.state = ST_HIDDEN;
        return;
    }
    if (row == 0 && npc_worn() >= 0 && U.cur_char < 0) {   /* only a body worn: off at once, no area reload */
        npcbody_set(NULL);
        notice("Your own body", 3);
        U.state = ST_HIDDEN;
        return;
    }
    npcbody_set(NULL);         /* your own character or a partner: the NPC body off */
#endif
    if (row == 0) ok = charswap_restore(m, sizeof m) == 0;
    else if (!U.nchars) { snprintf(m, sizeof m, "The partner characters aren't loaded here: try in the lobby."); ok = 0; }
    else ok = charswap_apply(row - 1, m, sizeof m) == 0;
    /* The look shows when the area loads again: in a lobby, enter it again now. Elsewhere (a
     * mission would start over) the notice says when it will show. */
    if (ok && lobby_reenter() == 0)
        snprintf(m, sizeof m, "%s%s: entering the area again to show it.", row ? "Now " : "Your own look",
                 row ? charswap_name(row - 1) : "");
    notice(m, 6);
    U.state = ST_HIDDEN;
}

static void choose_left(int row, const psp_net_mmo_status *st, int role) {
    if (row == L_FINDER) {
        const char *why = finder_closed(st, role);
        if (why) { notice(why, 4); return; }
        open_panel();
        U.from_menu = 1;
        return;
    }
    if (row == L_CLOSE) { U.state = ST_HIDDEN; return; }
#ifdef PSP2I_ENEMYHP
    if (row == L_HPBARS) {
        enemyhp_set(!enemyhp_enabled());
        notice(enemyhp_enabled() ? "Enemy health bars: on" : "Enemy health bars: off", 3);
        return;
    }
#endif
    if (row == L_WEAPONS && lobby_internet_lobby()) {
        /* Internet Multi Mode: each player's own setting (no party warp there); applied by
         * entering the area again, without the character data going out again */
        lobby_set_weapons(!lobby_weapons());
        char m[96];
        snprintf(m, sizeof m, "Weapons in the lobby: %s%s", lobby_weapons() ? "on" : "off",
                 lobby_reenter_quiet() == 0 ? " (entering the area again)" : " (from the next area)");
        notice(m, 4);
        U.state = ST_HIDDEN;
        return;
    }
    if (!in_lobby()) { notice("Warps and lobby options work in the Multi Mode lobby.", 4); return; }
    if (row < L_WEAPONS) {
        if (role != PSP_MMO_PARTY_LEADER) { notice("Only the party leader can warp the party.", 4); return; }
        const psp_net_mmo_warp w = { LOBBY_DEST, 0, LOBBY_ZONE, (int16_t)ROOMS[row - L_ROOM0].entry, lobby_flags() };
        psp_net_mmo_party_warp(&w);
        char m[96];
        snprintf(m, sizeof m, "Warping the party to the %s...", ROOMS[row - L_ROOM0].name);
        notice(m, 4);
        U.state = ST_HIDDEN;
        return;
    }
    /* weapons in the lobby: the leader's choice for the party; the room is re-entered so it shows at once */
    if (role != PSP_MMO_PARTY_LEADER) { notice("Only the party leader can change this.", 4); return; }
    lobby_set_weapons(!lobby_weapons());
    const psp_net_mmo_warp w = { LOBBY_DEST, 0, LOBBY_ZONE, (int16_t)lobby_entry(), lobby_flags() };
    psp_net_mmo_party_warp(&w);
    notice(lobby_weapons() ? "Weapons in the lobby: on" : "Weapons in the lobby: off", 4);
    U.state = ST_HIDDEN;
}

static void open_panel(void) {
    U.state = ST_LIST;
    U.from_menu = 0;
    U.sel = 0;
    U.top = 0;
    U.since_request = 1 << 20;   /* ask now */
    U.gen = 0;
}

static void stop_auto(const char *why) {
    if (U.act == A_JOIN) psp_net_mmo_set_join_target(NULL);
    U.act = A_NONE;
    if (why) notice(why, 6);
}

static void choose(int row) {
    if (row == row_close()) { U.state = U.from_menu ? ST_PARTY : ST_HIDDEN; return; }
    if (row == row_start()) {
        U.state = ST_HIDDEN;
        U.act = A_FORM; U.step = S_SETTLE; U.wait = SEC(0.5); U.timeout = 0;
        notice("Starting a party...", 4);
        return;
    }
    if (row < 0 || row >= U.nparties || !U.parties[row].open) return;   /* full: not selectable */
    U.target = U.parties[row];
    U.state = ST_HIDDEN;
    psp_net_mmo_set_join_target(U.target.leader_mac);
    U.act = A_JOIN; U.step = S_SETTLE; U.wait = SEC(0.5); U.timeout = 0; U.presses = 0;
    char m[96];
    snprintf(m, sizeof m, "Joining %s's party...", U.target.leader_name);
    notice(m, 6);
}

/* One step of the automation, once the previous button press is over. */
static void auto_step(const psp_net_mmo_status *st) {
    if (U.act == A_NONE || pressing()) return;
    if (U.wait > 0) { U.wait--; return; }
    /* the Matching Counter's menu takes a few seconds to take input after
     * the game enters Multi Mode (a press before that is lost) */
    if (U.step == S_SETTLE && U.since_init < SEC(5)) return;
    if (!st->adhocctl) { stop_auto("Party finder stopped: left Multi Mode."); return; }
    if (U.timeout > 0 && --U.timeout == 0) {
        stop_auto(U.act == A_FORM ? "Couldn't start the party: please use Form Party."
                                  : "Couldn't join that party: please use Join Party.");
        return;
    }
    if (U.act == A_FORM) {
        switch (U.step) {
        case S_SETTLE:                                   /* the cursor starts on Form Party */
            press(P_CIRCLE);
            U.step = S_WAIT_DONE; U.timeout = SEC(10);
            break;
        case S_WAIT_DONE:
            if (st->matching_mode == 1 && st->matching_running) {
                U.act = A_NONE;
                notice("Party started: others can join it now.", 5);
            }
            break;
        }
        return;
    }
    switch (U.step) {                                    /* A_JOIN */
    case S_SETTLE:
        press(P_DOWN);                                   /* Form Party -> Join Party */
        U.step = S_PRESS_JOIN;
        U.wait = SEC(1.0);                               /* the cursor's move: a confirm during it is lost */
        break;
    case S_PRESS_JOIN:
        press(P_CIRCLE);
        U.step = S_WAIT_MATCHING; U.timeout = SEC(10);
        break;
    case S_WAIT_MATCHING:
        if (st->matching_mode == 2 && st->matching_running) { U.step = S_WAIT_TARGET; U.timeout = SEC(15); }
        break;
    case S_WAIT_TARGET:                                   /* only this leader's party is in the list */
        if (st->target_seen) { U.step = S_PICK; U.wait = SEC(0.75); }
        break;
    case S_PICK:
        press(P_CIRCLE);
        U.step = S_CONFIRM; U.wait = SEC(1.0); U.timeout = SEC(20); U.presses = 0;
        break;
    case S_CONFIRM:                                       /* "join this party?" until the leader accepts */
        if (st->established > 0) {
            U.act = A_NONE;
            char m[96];
            snprintf(m, sizeof m, "Joined %s's party.", U.target.leader_name);
            notice(m, 5);
            break;
        }
        if (U.presses < 2) { press(P_CIRCLE); U.presses++; U.wait = SEC(1.5); }
        break;
    }
}

int party_ui_update(uint32_t held, uint32_t latched, uint32_t *inject) {
    *inject = 0;
    if (U.notice_left > 0) U.notice_left--;
    psp_net_mmo_status st;
    psp_net_mmo_get_status(&st);
    const int role = psp_net_mmo_party_role();

    /* opens by itself at the Matching Counter, when the player has no party */
    if (st.adhocctl && !U.was_adhocctl && U.auto_open && role == PSP_MMO_PARTY_NONE && U.act == A_NONE)
        open_panel();
    U.was_adhocctl = st.adhocctl;
    if (!st.adhocctl) U.since_init = 0;
    else if (U.since_init < SEC(60)) U.since_init++;

    uint32_t pressed = (held & ~U.prev_held) | latched;
    U.prev_held = held;
    if (U.fresh) { U.fresh = 0; pressed &= MI_TOGGLE; }
    if (pressed & MI_TOGGLE) {
        if (U.state != ST_HIDDEN) U.state = ST_HIDDEN;
        else if (U.act != A_NONE) stop_auto("Party finder stopped.");
        else party_ui_open_tab(TAB_PARTY);
    }

    /* Up / Down held: repeated after a third of a second, then 10 a second */
    uint32_t nav = pressed;
    if (held & (MI_UP | MI_DOWN)) {
        if (++U.hold > 20 && (U.hold - 20) % 6 == 0) nav |= held & (MI_UP | MI_DOWN);
    } else U.hold = 0;

    const int switched = tab_step(pressed);               /* L / R: nothing else this frame */

    if (!switched && U.state == ST_PARTY) {
        if (nav & MI_UP) U.lsel = (U.lsel + L_ROWS - 1) % L_ROWS;
        if (nav & MI_DOWN) U.lsel = (U.lsel + 1) % L_ROWS;
        if (pressed & MI_BACK) U.state = ST_HIDDEN;
        else if (pressed & MI_CONFIRM) choose_left(U.lsel, &st, role);
    }
    else if (!switched && U.state == ST_CHARS && U.drop) {      /* the category dropdown */
        if (nav & MI_UP) U.dsel = (U.dsel + g_ncat - 1) % g_ncat;
        if (nav & MI_DOWN) U.dsel = (U.dsel + 1) % g_ncat;
        if (pressed & MI_BACK) U.drop = 0;
        else if (pressed & MI_CONFIRM) { set_cat(U.dsel); U.drop = 0; }
    }
    else if (!switched && U.state == ST_CHARS) {
        const int n = disp_rows();
        if (nav & MI_UP) U.rsel = (U.rsel + n - 1) % n;
        if (nav & MI_DOWN) U.rsel = (U.rsel + 1) % n;
        if (U.rsel == 0 && (pressed & (MI_LEFT | MI_RIGHT)))        /* on Show: the category */
            set_cat((cat_index() + ((pressed & MI_RIGHT) ? 1 : g_ncat - 1)) % g_ncat), U.rsel = 0, U.rtop = 1;
        else {
            if (pressed & MI_LEFT) U.rsel = U.rsel > LIST_ROWS + 1 ? U.rsel - LIST_ROWS : 1;          /* a page */
            if (pressed & MI_RIGHT) U.rsel = U.rsel + LIST_ROWS < n ? U.rsel + LIST_ROWS : n - 1;
        }
        char_scroll();
        if (pressed & MI_BACK) U.state = ST_HIDDEN;
        else if (pressed & MI_CONFIRM) {
            if (U.rsel == 0) { U.drop = 1; U.dsel = cat_index(); }
            else choose_char(disp_full(U.rsel));
        }
    }

    if (!switched && U.state == ST_LIST) {
        if (++U.since_request >= SEC(2)) { U.since_request = 0; psp_net_mmo_request_parties(); }
        unsigned g;
        int players;
        const int n = psp_net_mmo_parties(U.parties, PSP_MMO_PARTY_LIST_MAX, &players, &g);
        if (g != U.gen) {
            U.gen = g;
            if (n != U.nparties) {
                char m[64];
                snprintf(m, sizeof m, "party finder: %d %s listed", n, n == 1 ? "party" : "parties");
                psp_net_log("%s", m);
            }
            U.nparties = n;
            U.players = players;
            if (U.sel >= nrows()) U.sel = nrows() - 1;
        }
        if (nav & MI_UP) U.sel = (U.sel + nrows() - 1) % nrows();
        if (nav & MI_DOWN) U.sel = (U.sel + 1) % nrows();
        if (pressed & MI_BACK) U.state = U.from_menu ? ST_PARTY : ST_HIDDEN;
        else if (pressed & MI_CONFIRM) choose(U.sel);
        if (U.sel < U.top) U.top = U.sel;
        if (U.sel >= U.top + MAX_ROWS) U.top = U.sel - MAX_ROWS + 1;
    }

    auto_step(&st);
    if (U.press_left > 0) { *inject = U.press_btn; U.press_left--; }
    else if (U.gap_left > 0) U.gap_left--;
    return U.state != ST_HIDDEN;
}

/* ---- drawing ---------------------------------------------------------------------- */

#define W_   480
#define H_   272
#define WHITE  MENU_C_TEXT
#define GREY   MENU_C_DIM
#define YELLOW MENU_C_PICK
#define CYAN   MENU_C_TITLE

#define C_ENEMY_ROW 0xFF2E141Cu      /* the CHARACTER tab's enemy bodies: dark red on the navy panel */
static void fill(menu_image *img, int x, int y, int w, int h, uint32_t argb) {
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++)
            if (i >= 0 && j >= 0 && i < img->w && j < img->h) img->px[j * img->w + i] = argb;
}

/* The window's layout in the 480x272 picture, shared by drawing and taps: the same size and
 * look as the SETTINGS tab (menu.c's panel and tab bar). */
static void tab_geom(int *x, int *y, int *w, int *h) {
    *w = MENU_W; *h = MENU_ROWS_Y + CHAR_ROWS * 12 + 20; *x = (W_ - *w) / 2; *y = (H_ - *h) / 2;
}
static int party_row_y(int y, int i) {   /* the PARTY tab's rows, in groups */
    return y + MENU_ROWS_Y + i * 12 + (i >= L_ROOM0 ? 4 : 0) + (i >= L_WEAPONS ? 4 : 0) + (i >= L_CLOSE ? 4 : 0);
}
static int char_row_y(int y, int r) { return y + MENU_ROWS_Y + r * 12; }
#define DROP_W 170                                          /* the category dropdown, under Show: */
static int drop_row_y(int y, int c) { return char_row_y(y, 1) + 2 + c * 12; }
static int list_rows(void) { return nrows() < MAX_ROWS ? nrows() : MAX_ROWS; }
static void list_geom(int *x, int *y, int *w, int *h) {
    *w = MENU_W; *h = MENU_ROWS_Y + 14 + list_rows() * 12 + 20; *x = (W_ - *w) / 2; *y = (H_ - *h) / 2;
}
static int list_row_y(int y, int r) { return y + MENU_ROWS_Y + 14 + r * 12; }
static int on_row(int ty, int ly) { return ty >= ly - 2 && ty < ly + 10; }   /* a row's highlight, and a little below */

int party_ui_touch(int tx, int ty) {
    int x, y, w, h;
    if (U.state == ST_HIDDEN) return 0;
    if (U.state == ST_LIST) list_geom(&x, &y, &w, &h);
    else tab_geom(&x, &y, &w, &h);
    if (tx < x || ty < y || tx >= x + w || ty >= y + h) return 0;
    {   /* a tab */
        const int t = menu_tab_at(x, y, tx, ty);
        if (t >= 0) {
            if (t == TAB_SETTINGS) { U.state = ST_HIDDEN; U.tab_req = TAB_SETTINGS; }
            else if (t != (U.state == ST_CHARS ? TAB_CHARACTER : TAB_PARTY)) party_ui_open_tab(t);
            return 1;
        }
    }
    if (U.state == ST_PARTY) {
        psp_net_mmo_status st;
        psp_net_mmo_get_status(&st);
        const int role = psp_net_mmo_party_role();
        for (int i = 0; i < L_ROWS; i++) {
            if (!on_row(ty, party_row_y(y, i))) continue;
            if (U.lsel == i) choose_left(i, &st, role);
            else U.lsel = i;
            break;
        }
    } else if (U.state == ST_CHARS && U.drop) {
        for (int c = 0; c < g_ncat; c++)
            if (on_row(ty, drop_row_y(y, c)) && tx >= x + 12 && tx < x + 12 + DROP_W) { set_cat(c); break; }
        U.drop = 0;
    } else if (U.state == ST_CHARS) {
        for (int r = 0; r < CHAR_ROWS; r++) {
            const int i = r == 0 ? 0 : U.rtop + r - 1;
            if (i >= disp_rows()) break;
            if (!on_row(ty, char_row_y(y, r))) continue;
            if (i == 0) { U.rsel = 0; U.drop = 1; U.dsel = cat_index(); }
            else if (U.rsel == i) choose_char(disp_full(i));
            else U.rsel = i;
            break;
        }
    } else {
        for (int r = 0; r < list_rows(); r++) {
            const int i = U.top + r;
            if (!on_row(ty, list_row_y(y, r))) continue;
            if (U.sel == i) choose(i);
            else U.sel = i;
            break;
        }
    }
    return 1;
}

#define HINT "Circle: choose   Cross: close   L / R: tab   F2 / L3: menu"

int party_ui_draw(menu_image *img, int *bx, int *by, int *bw, int *bh) {
    char line[96];
    if (U.state == ST_PARTY) {
        psp_net_mmo_status st;
        psp_net_mmo_get_status(&st);
        const int role = psp_net_mmo_party_role();
        const int finder = !finder_closed(&st, role), lobby = in_lobby(), leader = role == PSP_MMO_PARTY_LEADER;
        int x, y, w, h;
        tab_geom(&x, &y, &w, &h);
        menu_panel(img, x, y, w, h);
        menu_tabs_draw(img, x, y, w, TAB_PARTY, "");
        for (int i = 0; i < L_ROWS; i++) {
            const int ly = party_row_y(y, i);
            uint32_t col = WHITE;
            const char *why = "";
            if (i == L_FINDER) { snprintf(line, sizeof line, "Party finder"); if (!finder) { col = GREY; why = "at the Multi Mode Matching Counter"; } }
            else if (i < L_WEAPONS) {
                snprintf(line, sizeof line, "Warp the party: %s", ROOMS[i - L_ROOM0].name);
                if (!lobby || !leader) { col = GREY; why = lobby ? "the party leader only" : "in the Multi Mode lobby"; }
            } else if (i == L_WEAPONS) {
                snprintf(line, sizeof line, "Lobby weapons: %s", lobby_weapons() ? "ON" : "OFF");
                if (lobby_internet_lobby()) why = "your own setting";
                else if (!lobby || !leader) { col = GREY; why = lobby ? "the party leader only" : "in a lobby"; }
            }
#ifdef PSP2I_ENEMYHP
            else if (i == L_HPBARS) {
                snprintf(line, sizeof line, "Enemy health bars: %s", enemyhp_enabled() ? "ON" : "OFF");
                why = "your own setting";
            }
#endif
            else snprintf(line, sizeof line, "Close");
            if (i == U.lsel) { fill(img, x + 6, ly - 2, w - 12, 11, MENU_C_BAR); if (col == WHITE) col = YELLOW; }
            menu_text(img, x + 12, ly, line, col);
            if (*why && i == U.lsel) menu_text(img, x + w - 12 - menu_text_width(why), ly, why, GREY);   /* the chosen row's */
        }
        menu_text(img, x + 10, y + h - 12, HINT, GREY);
        *bx = x; *by = y; *bw = w; *bh = h;
        return 1;
    }
    if (U.state == ST_CHARS) {
        int x, y, w, h;
        tab_geom(&x, &y, &w, &h);
        menu_panel(img, x, y, w, h);
        if (U.rsel > 0) snprintf(line, sizeof line, "%d / %d", U.rsel, g_nvis);
        else snprintf(line, sizeof line, "%d", g_nvis);
        menu_tabs_draw(img, x, y, w, TAB_CHARACTER, line);
        const int n = disp_rows();
        for (int r = 0; r < CHAR_ROWS; r++) {
            const int d = r == 0 ? 0 : U.rtop + r - 1, ly = char_row_y(y, r);
            if (d >= n) break;
            if (d == 0) {                                       /* Show: the category */
                const int c = cat_index();
                snprintf(line, sizeof line, "Show: %s (%d)  %s", g_cats[c], g_catn[c], U.drop ? "^" : "v");
                fill(img, x + 6, ly - 2, w - 12, 11, U.rsel == 0 ? MENU_C_BAR : MENU_C_BAR_DIM);
                menu_text(img, x + 12, ly, line, U.rsel == 0 ? YELLOW : CYAN);
                menu_text(img, x + w - 12 - menu_text_width("Left / Right: category"), ly, "Left / Right: category", GREY);
                continue;
            }
            const int i = disp_full(d);
            const int worn = i == worn_row(), npc = npc_row(i);
            uint32_t col = WHITE;
            char kind[48] = "";
            if (i == 0) snprintf(line, sizeof line, "%sMy own character", worn ? "* " : "  ");
#ifdef PSP2I_NPCBODY
            else if (npc >= 0) {
                snprintf(line, sizeof line, "%s%s", worn ? "* " : "  ", npcbody_name(npc));
                snprintf(kind, sizeof kind, "%s", npcbody_kind(npc));
            }
#endif
            else { snprintf(line, sizeof line, "%s%s", worn ? "* " : "  ", charswap_name(i - 1)); snprintf(kind, sizeof kind, "%s", charswap_kind(i - 1)); }
            (void)npc;
            if (d == U.rsel) { fill(img, x + 6, ly - 2, w - 12, 11, MENU_C_BAR); col = YELLOW; }
            else if (npc >= 0 && strcmp(kind, "NPC") && strcmp(kind, "Clad 6 NPC"))
                fill(img, x + 6, ly - 2, w - 12, 11, C_ENEMY_ROW);   /* enemies: a red tint */
            menu_text(img, x + 12, ly, line, col);
            if (kind[0]) menu_text(img, x + w - 12 - menu_text_width(kind), ly, kind, GREY);
        }
        if (!U.nchars && !npc_rows()) {
            menu_text(img, x + 12, char_row_y(y, 2), "The partner characters load in the lobby and in missions.", GREY);
        }
        if (U.drop) {                                         /* the dropdown, over the list */
            const int dy = drop_row_y(y, 0) - 3;
            fill(img, x + 10, dy - 1, DROP_W + 4, g_ncat * 12 + 4, MENU_C_EDGE);
            fill(img, x + 11, dy, DROP_W + 2, g_ncat * 12 + 2, MENU_C_PANEL);
            for (int c = 0; c < g_ncat; c++) {
                const int ly = drop_row_y(y, c);
                if (c == U.dsel) fill(img, x + 12, ly - 2, DROP_W, 11, MENU_C_BAR);
                snprintf(line, sizeof line, "%s%s", c == cat_index() ? "* " : "  ", g_cats[c]);
                menu_text(img, x + 14, ly, line, c == U.dsel ? YELLOW : WHITE);
                snprintf(line, sizeof line, "%d", g_catn[c]);
                menu_text(img, x + 12 + DROP_W - 4 - menu_text_width(line), ly, line, GREY);
            }
            menu_text(img, x + 10, y + h - 12, "Circle: show   Cross: back   Up / Down: category", GREY);
        } else
            menu_text(img, x + 10, y + h - 12, "Circle: wear   Cross: close   Left / Right: page   L / R: tab", GREY);
        *bx = x; *by = y; *bw = w; *bh = h;
        return 1;
    }
    if (U.state == ST_LIST) {
        const int rows = list_rows();
        int x, y, w, h;
        list_geom(&x, &y, &w, &h);
        menu_panel(img, x, y, w, h);
        menu_tabs_draw(img, x, y, w, TAB_PARTY, "PARTY FINDER");
        snprintf(line, sizeof line, "%s   %d online, %d %s", U.nparties ? "Pick a party to join:" : "No parties yet: start one, or wait.",
                 U.players, U.nparties, U.nparties == 1 ? "party" : "parties");
        menu_text(img, x + 10, y + MENU_ROWS_Y, line, GREY);
        for (int r = 0; r < rows; r++) {
            const int i = U.top + r, ly = list_row_y(y, r);
            uint32_t col = WHITE;
            if (i < U.nparties) {
                const psp_net_mmo_party *p = &U.parties[i];
                if (p->max) snprintf(line, sizeof line, "%-24.24s %d/%d%s", p->leader_name, p->members, p->max, p->open ? "" : "  FULL");
                else snprintf(line, sizeof line, "%-24.24s %d", p->leader_name, p->members);
                if (!p->open) col = GREY;
            } else if (i == row_start()) snprintf(line, sizeof line, "START A PARTY");
            else snprintf(line, sizeof line, "CHOOSE MYSELF (close)");
            if (i == U.sel) { fill(img, x + 6, ly - 2, w - 12, 11, MENU_C_BAR); col = i < U.nparties && !U.parties[i].open ? GREY : YELLOW; }
            menu_text(img, x + 12, ly, line, col);
        }
        menu_text(img, x + 10, y + h - 12, HINT, GREY);
        *bx = x; *by = y; *bw = w; *bh = h;
        return 1;
    }
    if (U.notice_left > 0 && U.notice[0]) {
        const int w = menu_text_width(U.notice) + 20, h = 17, x = (W_ - w) / 2, y = 6;
        menu_panel(img, x, y, w, h);
        menu_text(img, x + 10, y + 5, U.notice, WHITE);
        *bx = x; *by = y; *bw = w; *bh = h;
        return 1;
    }
    return 0;
}
