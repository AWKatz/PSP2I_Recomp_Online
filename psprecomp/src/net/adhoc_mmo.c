/* psprecomp — the ad hoc / PSN libraries in the MMO build (ENABLE_MMO_NET).
 *
 * Replaces offline.c's stubs (registered after it; re-registering replaces):
 *   - every stub is traced: its name and first arguments go to the network
 *     log, so the calls the game makes on its way into multiplayer are visible;
 *     its result stays what offline.c answered, unless implemented here;
 *   - sceNetAdhocctlInit, the game's entry into multiplayer, brings the
 *     installed transport up, joins the configured server and sends
 *     MSG_C2S_HANDSHAKE.
 *   - sceNetAdhocctlAddHandler / DelHandler / GetState, and the network
 *     dialog's ad hoc actions: the game's Form Party connects to its group
 *     and its handler gets the CONNECT event (delivered between frames).
 * The rest of ad hoc (Matching, PDP/PTP, scanning for other groups) follows. */

#include "adhoc_internal.h"

#include "psprecomp/hle.h"
#include "psprecomp/net.h"
#include "psprecomp/net_proto.h"
#include "psprecomp/net_transport.h"

#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#  include <time.h>
#endif

static char g_server[128] = "127.0.0.1:29001";
/* An older server refuses the handshake that carries our own address: then we connect again
 * at once with the older handshake, and keep using it with this server. */
static int g_hs_legacy, g_hs_retry;
static char g_name[PSP_MMO_NAME_LEN] = "PSP2i";
static char g_version[PSP_MMO_VERSION_LEN] = "psp2i-mmo";
static int  g_joined;
static uint64_t g_session;

void psp_net_mmo_configure(const psp_net_mmo_config *cfg) {
    if (!cfg) return;
    if (cfg->server)      snprintf(g_server, sizeof g_server, "%s", cfg->server);
    if (cfg->player_name) snprintf(g_name, sizeof g_name, "%s", cfg->player_name);
    mmo_np_set_name(g_name);
    if (cfg->version)     snprintf(g_version, sizeof g_version, "%s", cfg->version);
}

/* ---- tracing the stubs ----------------------------------------------------------------- */

#define MAX_TRACED 160
static struct { uint32_t nid; int succeeds; } g_traced[MAX_TRACED];
static int g_ntraced;

static void hle_traced(void) {
    const uint32_t nid = psp_hle_current_nid();
    int ok = 0;
    for (int i = 0; i < g_ntraced; i++) if (g_traced[i].nid == nid) { ok = g_traced[i].succeeds; break; }
    const char *name = psp_hle_name_of(nid);
    psp_net_log("mmo: %s%s0x%08X(0x%08X, 0x%08X, 0x%08X) -> %s", name ? name : "", name ? " " : "NID ", nid,
                psp_arg(0), psp_arg(1), psp_arg(2), ok ? "0" : "0x80020001 (not implemented)");
    psp_ret(ok ? 0 : SCE_KERNEL_ERROR_ERROR);
}

/* ---- the handshake ---------------------------------------------------------------------------- */

static int g_adhocctl;                       /* sceNetAdhocctlInit seen: the game is in Multi Mode */
static int g_party_role, g_party_members, g_party_max, g_party_open;
static uint8_t g_party_leader[6];
static void party_send(void);

/* ---- the server's texts (Terms of Use, Notices) --------------------------------------------- */

typedef struct { int state; uint8_t parts, got; uint32_t len; char data[PSP_MMO_TEXT_MAX]; } server_text;   /* state: 0 not arrived, 1 none, 2 have */
static server_text g_text[2];

static void texts_reset(void) { for (int k = 0; k < 2; k++) { g_text[k].state = 0; g_text[k].parts = g_text[k].got = 0; g_text[k].len = 0; } }

static void on_server_text(const uint8_t *m, uint32_t len) {
    if (len < PSP_MMO_TEXT_HDR_LEN) return;
    const int kind = m[8], part = m[9], parts = m[10];
    const uint32_t size = psp_mmo_get_u16(m + 12);
    if ((kind != PSP_MMO_TEXT_TERMS && kind != PSP_MMO_TEXT_NOTICES) || PSP_MMO_TEXT_HDR_LEN + size > len) return;
    server_text *t = &g_text[kind - 1];
    if (parts == 0) { t->state = 1; psp_net_log("mmo: the server has no %s text", kind == 1 ? "terms" : "notices"); return; }
    if (part == 0) { t->len = 0; t->got = 0; t->parts = (uint8_t)parts; t->state = 0; }
    if (part != t->got || t->len + size > sizeof t->data) return;          /* out of order: ignored */
    memcpy(t->data + t->len, m + PSP_MMO_TEXT_HDR_LEN, size);
    t->len += size;
    if (++t->got == t->parts) {
        t->state = 2;
        psp_net_log("mmo: the server's %s text: %u bytes", kind == 1 ? "terms" : "notices", (unsigned)t->len);
    }
}

int psp_net_mmo_server_text(int kind, const char **text, uint32_t *len) {
    if (kind != PSP_MMO_TEXT_TERMS && kind != PSP_MMO_TEXT_NOTICES) return -1;
    const server_text *t = &g_text[kind - 1];
    if (t->state == 2) { if (text) *text = t->data; if (len) *len = t->len; }
    return t->state - 1;
}

static void sleep_ms(unsigned ms) {
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec ts = { 0, (long)ms * 1000000L };
    nanosleep(&ts, NULL);
#endif
}

static void poll_server(void);
void psp_net_mmo_wait_texts(unsigned timeout_ms) {
    if (!psp_net_mmo_connected() && psp_net_mmo_connect() != 0) return;
    for (unsigned waited = 0; waited < timeout_ms; waited += 10) {
        poll_server();
        if (g_text[0].state && g_text[1].state) return;
        if (!psp_net_mmo_connected()) return;
        sleep_ms(10);
    }
    psp_net_log("mmo: the server sent no texts within %u ms (an older server?)", timeout_ms);
}

static int mmo_connect(void) {
    texts_reset();
    const psp_net_transport *t = psp_net_get_transport();
    if (t == psp_net_null_transport()) { psp_net_log("mmo: no transport installed"); return -1; }
    uint8_t mac[6];
    psp_net_ether_addr(mac);
    if (t->initialize(t->ctx, mac) != PSP_NET_OK) { psp_net_log("mmo: transport %s failed to start", t->name); return -1; }
    psp_net_log("mmo: WLAN/PSN checks bypassed; joining %s over %s", g_server, t->name);
    if (t->join_session(t->ctx, g_server, "PSP2I") != PSP_NET_OK) { psp_net_log("mmo: could not reach %s", g_server); return -1; }

    uint8_t m[PSP_MMO_HANDSHAKE_LAN_LEN];
    const uint32_t mlen = g_hs_legacy ? PSP_MMO_HANDSHAKE_LEN : PSP_MMO_HANDSHAKE_LAN_LEN;
    psp_mmo_put_hdr(m, MSG_C2S_HANDSHAKE);
    memcpy(m + PSP_MMO_HDR_LEN, mac, 6);
    psp_mmo_put_str(m + PSP_MMO_HDR_LEN + 6, g_name, PSP_MMO_NAME_LEN);
    psp_mmo_put_str(m + PSP_MMO_HDR_LEN + 6 + PSP_MMO_NAME_LEN, g_version, PSP_MMO_VERSION_LEN);
    {   /* our own address on this network: for players behind the same router as us */
        psp_net_host h;
        const uint32_t ip = psp_net_host_info(&h) ? h.ipv4 : 0;        /* host order */
        uint8_t *a = m + PSP_MMO_HANDSHAKE_LEN;
        a[0] = (uint8_t)(ip >> 24); a[1] = (uint8_t)(ip >> 16); a[2] = (uint8_t)(ip >> 8); a[3] = (uint8_t)ip;
    }
    psp_net_peer server = { { 0 }, 1 };   /* the host: id 1 */
    const int rc = t->send_packet(t->ctx, &server, PSP_NET_CH_RELIABLE, PSP_MMO_CTRL_PORT, m, mlen);
    psp_net_log("mmo: sent MSG_C2S_HANDSHAKE to %s (%u bytes, mac %02X:%02X:%02X:%02X:%02X:%02X, name '%s') -> %d",
                g_server, (unsigned)mlen, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], g_name, rc);
    g_joined = rc == PSP_NET_OK;
    if (g_joined && g_party_role) party_send();
    return g_joined ? 0 : -1;
}

int psp_net_mmo_connect(void) { return g_joined ? 0 : mmo_connect(); }
int psp_net_mmo_connected(void) { return g_joined; }

/* ---- the party directory ------------------------------------------------------------------ */

void mmo_ctrl_send(const uint8_t *m, uint32_t len) {
    if (!g_joined) return;
    const psp_net_transport *t = psp_net_get_transport();
    psp_net_peer server = { { 0 }, 1 };
    t->send_packet(t->ctx, &server, PSP_NET_CH_RELIABLE, PSP_MMO_CTRL_PORT, m, len);
}

static void party_send(void) {
    uint8_t m[PSP_MMO_PARTY_STATE_LEN];
    psp_mmo_put_hdr(m, MSG_C2S_PARTY_STATE);
    m[8] = (uint8_t)g_party_role; m[9] = (uint8_t)g_party_members; m[10] = (uint8_t)g_party_max; m[11] = (uint8_t)g_party_open;
    memcpy(m + 12, g_party_leader, 6);
    mmo_ctrl_send(m, sizeof m);
}

void mmo_party_report(int role, int members, int max, int open, const uint8_t leader_mac[6]) {
    uint8_t lm[6] = { 0 };
    if (leader_mac) memcpy(lm, leader_mac, 6);
    if (role == g_party_role && members == g_party_members && max == g_party_max && open == g_party_open && !memcmp(lm, g_party_leader, 6))
        return;
    if (role != g_party_role)
        psp_net_log("mmo: party role %s", role == PSP_MMO_PARTY_LEADER ? "leader" : role == PSP_MMO_PARTY_MEMBER ? "member" : "none");
    g_party_role = role; g_party_members = members; g_party_max = max; g_party_open = open;
    memcpy(g_party_leader, lm, 6);
    if (role != PSP_MMO_PARTY_NONE) psp_net_mmo_set_join_target(NULL);   /* in a party: steering is done */
    party_send();
}

void mmo_party_keep(void) {
    if (!g_adhocctl || g_party_role == PSP_MMO_PARTY_NONE) { mmo_party_report(0, 0, 0, 0, NULL); return; }
    uint8_t lm[6];
    memcpy(lm, g_party_leader, 6);
    mmo_party_report(g_party_role, g_party_members, g_party_max, 0, g_party_role == PSP_MMO_PARTY_MEMBER ? lm : NULL);
}

int psp_net_mmo_party_role(void) { return g_party_role; }

void psp_net_mmo_get_status(psp_net_mmo_status *o) {
    memset(o, 0, sizeof *o);
    o->adhocctl = g_adhocctl;
    mmo_matching_status(&o->matching_mode, &o->matching_running, &o->established, &o->target_seen);
}

static psp_net_mmo_party g_parties[PSP_MMO_PARTY_LIST_MAX];
static int g_nparties, g_players_online;
static unsigned g_parties_gen;

void psp_net_mmo_request_parties(void) {
    uint8_t m[PSP_MMO_PARTY_LIST_REQ_LEN];
    psp_mmo_put_hdr(m, MSG_C2S_PARTY_LIST_REQ);
    mmo_ctrl_send(m, sizeof m);
}

int psp_net_mmo_parties(psp_net_mmo_party *out, int max, int *players, unsigned *generation) {
    const int n = g_nparties < max ? g_nparties : max;
    if (out && n > 0) memcpy(out, g_parties, (size_t)n * sizeof *out);
    if (players) *players = g_players_online;
    if (generation) *generation = g_parties_gen;
    return n;
}

static psp_net_mmo_warp g_warp_in;
static int g_warp_have;

void psp_net_mmo_party_warp(const psp_net_mmo_warp *w) {
    uint8_t m[PSP_MMO_PARTY_WARP_LEN];
    memset(m, 0, sizeof m);
    psp_mmo_put_hdr(m, MSG_C2S_PARTY_WARP);
    psp_mmo_put_u32(m + 8, (uint32_t)w->dest);
    psp_mmo_put_u16(m + 12, (uint16_t)w->area_index);
    psp_mmo_put_u16(m + 14, (uint16_t)w->zone);
    psp_mmo_put_u16(m + 16, (uint16_t)w->entry);
    psp_mmo_put_u16(m + 18, w->flags);
    mmo_ctrl_send(m, sizeof m);
}

/* The server's reward multipliers (MSG_S2C_RATES), in thousandths; 1.0 each until it sends them. */
static uint32_t g_rates[PSP_NET_MMO_RATE_COUNT] = { PSP_MMO_RATE_ONE, PSP_MMO_RATE_ONE, PSP_MMO_RATE_ONE, PSP_MMO_RATE_ONE, PSP_MMO_RATE_ONE };
double psp_net_mmo_rate(int which) {
    return which >= 0 && which < PSP_NET_MMO_RATE_COUNT ? (double)g_rates[which] / PSP_MMO_RATE_ONE : 1.0;
}

/* ---- drop tables ---------------------------------------------------------------------------- */

void psp_net_mmo_send_drop_table(const char *key, const uint8_t *enemies, int n_e, const uint8_t *list, int n_l,
                                 const char (*names)[24]) {
    if (n_e > PSP_MMO_DROP_MAX_RECORDS) n_e = PSP_MMO_DROP_MAX_RECORDS;
    if (n_l > PSP_MMO_DROP_MAX_RECORDS) n_l = PSP_MMO_DROP_MAX_RECORDS;
    static const int ORDER[3] = { PSP_MMO_DROP_PART_NAMES, PSP_MMO_DROP_PART_ENEMIES, PSP_MMO_DROP_PART_LIST };   /* the names first */
    for (int o = names ? 0 : 1; o < 3; o++) {
        const int part = ORDER[o];
        const int total = part == PSP_MMO_DROP_PART_LIST ? n_l : n_e;
        const int rec = part == PSP_MMO_DROP_PART_LIST ? PSP_MMO_DROP_LIST_LEN : part == PSP_MMO_DROP_PART_NAMES ? PSP_MMO_DROP_NAME_LEN : PSP_MMO_DROP_ENEMY_LEN;
        const int per = part == PSP_MMO_DROP_PART_LIST ? PSP_MMO_DROP_LIST_PER_MSG : part == PSP_MMO_DROP_PART_NAMES ? PSP_MMO_DROP_NAMES_PER_MSG : PSP_MMO_DROP_ENEMIES_PER_MSG;
        const uint8_t *src = part == PSP_MMO_DROP_PART_LIST ? list : part == PSP_MMO_DROP_PART_NAMES ? (const uint8_t *)names : enemies;
        for (int first = 0; first < total || (first == 0 && total == 0); first += per) {
            uint8_t m[PSP_MMO_DROP_HDR_LEN + PSP_MMO_DROP_LIST_PER_MSG * PSP_MMO_DROP_LIST_LEN];
            const int n = total - first < per ? total - first : per;
            memset(m, 0, PSP_MMO_DROP_HDR_LEN);
            psp_mmo_put_hdr(m, MSG_C2S_DROP_TABLE);
            strncpy((char *)m + 8, key, PSP_MMO_DROP_KEY_LEN - 1);
            m[40] = (uint8_t)part;
            psp_mmo_put_u16(m + 42, (uint16_t)total);
            psp_mmo_put_u16(m + 44, (uint16_t)first);
            psp_mmo_put_u16(m + 46, (uint16_t)n);
            if (n > 0) memcpy(m + PSP_MMO_DROP_HDR_LEN, src + (size_t)first * (size_t)rec, (size_t)n * (size_t)rec);
            mmo_ctrl_send(m, (uint32_t)(PSP_MMO_DROP_HDR_LEN + n * rec));
            if (total == 0) break;
        }
    }
}

void psp_net_mmo_send_drop_objects(const char *key, const uint8_t *rows, int n) {
    if (n < 0) n = 0;
    if (n > PSP_MMO_DROP_MAX_RECORDS) n = PSP_MMO_DROP_MAX_RECORDS;
    for (int first = 0; first < n; first += PSP_MMO_DROP_OBJECTS_PER_MSG) {
        uint8_t m[PSP_MMO_DROP_HDR_LEN + PSP_MMO_DROP_OBJECTS_PER_MSG * PSP_MMO_DROP_OBJECT_LEN];
        const int k = n - first < PSP_MMO_DROP_OBJECTS_PER_MSG ? n - first : PSP_MMO_DROP_OBJECTS_PER_MSG;
        memset(m, 0, PSP_MMO_DROP_HDR_LEN);
        psp_mmo_put_hdr(m, MSG_C2S_DROP_TABLE);
        strncpy((char *)m + 8, key, PSP_MMO_DROP_KEY_LEN - 1);
        m[40] = PSP_MMO_DROP_PART_OBJECTS;
        psp_mmo_put_u16(m + 42, (uint16_t)n);
        psp_mmo_put_u16(m + 44, (uint16_t)first);
        psp_mmo_put_u16(m + 46, (uint16_t)k);
        memcpy(m + PSP_MMO_DROP_HDR_LEN, rows + (size_t)first * PSP_MMO_DROP_OBJECT_LEN, (size_t)k * PSP_MMO_DROP_OBJECT_LEN);
        mmo_ctrl_send(m, (uint32_t)(PSP_MMO_DROP_HDR_LEN + k * PSP_MMO_DROP_OBJECT_LEN));
    }
}

void psp_net_mmo_send_drop_present(const char *key, const uint8_t *ids, int n) {
    uint8_t m[PSP_MMO_DROP_HDR_LEN + 256];
    if (n < 0) n = 0;
    if (n > 255) n = 255;
    memset(m, 0, PSP_MMO_DROP_HDR_LEN);
    psp_mmo_put_hdr(m, MSG_C2S_DROP_TABLE);
    strncpy((char *)m + 8, key, PSP_MMO_DROP_KEY_LEN - 1);
    m[40] = PSP_MMO_DROP_PART_PRESENT;
    psp_mmo_put_u16(m + 42, (uint16_t)n);
    psp_mmo_put_u16(m + 46, (uint16_t)n);
    if (n) memcpy(m + PSP_MMO_DROP_HDR_LEN, ids, (size_t)n);
    mmo_ctrl_send(m, (uint32_t)(PSP_MMO_DROP_HDR_LEN + n));
}

/* ---- the item spawner: requests from the server ---- */
static struct { uint8_t code[4]; int count; uint32_t request; } g_spawn[8];
static int g_nspawn;
int psp_net_mmo_take_spawn(uint8_t code[4], int *count, uint32_t *request) {
    if (!g_nspawn) return 0;
    memcpy(code, g_spawn[0].code, 4);
    *count = g_spawn[0].count;
    *request = g_spawn[0].request;
    memmove(g_spawn, g_spawn + 1, sizeof g_spawn[0] * (size_t)(--g_nspawn));
    return 1;
}
void psp_net_mmo_spawn_result(uint32_t request, int dropped, int status) {
    uint8_t m[PSP_MMO_SPAWN_RESULT_LEN];
    memset(m, 0, sizeof m);
    psp_mmo_put_hdr(m, MSG_C2S_SPAWN_RESULT);
    psp_mmo_put_u32(m + 8, request);
    m[12] = (uint8_t)dropped;
    m[13] = (uint8_t)status;
    mmo_ctrl_send(m, sizeof m);
}

/* The server's tables, by area key. */
#define DROP_AREAS 64
static struct {
    char key[PSP_MMO_DROP_KEY_LEN];
    int n_e, n_l, n_o;
    uint8_t e[PSP_MMO_DROP_MAX_RECORDS * PSP_MMO_DROP_ENEMY_LEN];
    uint8_t l[PSP_MMO_DROP_MAX_RECORDS * PSP_MMO_DROP_LIST_LEN];
    uint8_t o[PSP_MMO_DROP_MAX_RECORDS * PSP_MMO_DROP_OBJECT_LEN];
} g_drop[DROP_AREAS];
static int g_ndrop;
static unsigned g_drop_gen;

static void on_drop_table(const uint8_t *d, uint32_t len) {
    if (len < PSP_MMO_DROP_HDR_LEN) return;
    const int part = d[40];
    if (part == PSP_MMO_DROP_PART_RESET) { g_ndrop = 0; g_drop_gen++; return; }
    if (part != PSP_MMO_DROP_PART_ENEMIES && part != PSP_MMO_DROP_PART_LIST && part != PSP_MMO_DROP_PART_OBJECTS) return;
    char key[PSP_MMO_DROP_KEY_LEN];
    memcpy(key, d + 8, sizeof key);
    key[sizeof key - 1] = '\0';
    const int total = psp_mmo_get_u16(d + 42), first = psp_mmo_get_u16(d + 44), n = psp_mmo_get_u16(d + 46);
    const int rec = part == PSP_MMO_DROP_PART_OBJECTS ? PSP_MMO_DROP_OBJECT_LEN : part ? PSP_MMO_DROP_LIST_LEN : PSP_MMO_DROP_ENEMY_LEN;
    if (total > PSP_MMO_DROP_MAX_RECORDS || first + n > total || len < (uint32_t)(PSP_MMO_DROP_HDR_LEN + n * rec)) return;
    int i = 0;
    while (i < g_ndrop && strcmp(g_drop[i].key, key)) i++;
    if (i == g_ndrop) {
        if (g_ndrop == DROP_AREAS) return;
        memset(&g_drop[i], 0, sizeof g_drop[i]);
        snprintf(g_drop[i].key, sizeof g_drop[i].key, "%s", key);
        g_ndrop++;
    }
    if (part == PSP_MMO_DROP_PART_OBJECTS) { g_drop[i].n_o = total; memcpy(g_drop[i].o + (size_t)first * (size_t)rec, d + PSP_MMO_DROP_HDR_LEN, (size_t)n * (size_t)rec); }
    else if (part) { g_drop[i].n_l = total; memcpy(g_drop[i].l + (size_t)first * (size_t)rec, d + PSP_MMO_DROP_HDR_LEN, (size_t)n * (size_t)rec); }
    else      { g_drop[i].n_e = total; memcpy(g_drop[i].e + (size_t)first * (size_t)rec, d + PSP_MMO_DROP_HDR_LEN, (size_t)n * (size_t)rec); }
    g_drop_gen++;
}

int psp_net_mmo_drop_table(const char *key, const uint8_t **enemies, int *n_e, const uint8_t **list, int *n_l) {
    for (int i = 0; i < g_ndrop; i++)
        if (!strcmp(g_drop[i].key, key)) {
            *enemies = g_drop[i].e; *n_e = g_drop[i].n_e; *list = g_drop[i].l; *n_l = g_drop[i].n_l;
            return 1;
        }
    return 0;
}
int psp_net_mmo_drop_objects(const char *key, const uint8_t **rows, int *n) {
    for (int i = 0; i < g_ndrop; i++)
        if (!strcmp(g_drop[i].key, key) && g_drop[i].n_o > 0) { *rows = g_drop[i].o; *n = g_drop[i].n_o; return 1; }
    return 0;
}
unsigned psp_net_mmo_drop_gen(void) { return g_drop_gen; }

int psp_net_mmo_take_warp(psp_net_mmo_warp *out) {
    if (!g_warp_have) return 0;
    g_warp_have = 0;
    *out = g_warp_in;
    return 1;
}

static void on_party_list(const uint8_t *d, uint32_t len) {
    if (len < PSP_MMO_PARTY_LIST_HDR_LEN) return;
    int n = psp_mmo_get_u16(d + 10);
    if (n > PSP_MMO_PARTY_LIST_MAX) n = PSP_MMO_PARTY_LIST_MAX;
    if (len < (uint32_t)(PSP_MMO_PARTY_LIST_HDR_LEN + n * PSP_MMO_PARTY_ENTRY_LEN)) return;
    g_players_online = psp_mmo_get_u16(d + 8);
    for (int i = 0; i < n; i++) {
        const uint8_t *e = d + PSP_MMO_PARTY_LIST_HDR_LEN + i * PSP_MMO_PARTY_ENTRY_LEN;
        psp_net_mmo_party *p = &g_parties[i];
        memcpy(p->leader_mac, e, 6);
        p->members = e[6]; p->max = e[7]; p->open = e[8];
        memcpy(p->leader_name, e + 10, 32); p->leader_name[32] = 0;
    }
    g_nparties = n;
    if (!++g_parties_gen) g_parties_gen = 1;
}

static int g_has_target;
static uint8_t g_target[6];

void psp_net_mmo_set_join_target(const uint8_t mac[6]) {
    g_has_target = mac != NULL;
    if (mac) {
        memcpy(g_target, mac, 6);
        psp_net_log("mmo: Join Party steered to %02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }
}
int psp_net_mmo_join_target(uint8_t mac[6]) { if (g_has_target && mac) memcpy(mac, g_target, 6); return g_has_target; }
int mmo_join_target_allows(const uint8_t mac[6]) { return !g_has_target || !memcmp(mac, g_target, 6); }

/* sceNetAdhocctlInit(stacksize, priority, product) */
static void hle_AdhocctlInit(void) {
    char product[10] = { 0 };
    if (psp_arg(2)) psp_mem_read_block(product, psp_arg(2) + 4, 9);
    psp_net_log("mmo: sceNetAdhocctlInit(stack 0x%X, prio %u, product '%s')", psp_arg(0), psp_arg(1), product);
    if (!g_joined) mmo_connect();
    g_adhocctl = 1;
    psp_ret(0);   /* the library starts either way, as it would on a PSP */
}

/* sceNetAdhocctlTerm(): the game left Multi Mode */
static void hle_AdhocctlTerm(void) {
    g_adhocctl = 0;
    psp_net_log("mmo: sceNetAdhocctlTerm");
    psp_ret(0);
}

/* ---- Adhocctl event handlers ------------------------------------------------------------------- */

/* The game's handlers: handler(event, error, arg), called on Adhocctl events. */
#define MAX_HANDLERS 4
static struct { uint32_t func, arg; } g_handlers[MAX_HANDLERS];

/* sceNetAdhocctlAddHandler(handler, arg) -> handler id */
static void hle_AdhocctlAddHandler(void) {
    const uint32_t fn = psp_arg(0), arg = psp_arg(1);
    for (int i = 0; i < MAX_HANDLERS; i++) {
        if (g_handlers[i].func) continue;
        g_handlers[i].func = fn;
        g_handlers[i].arg = arg;
        psp_net_log("mmo: sceNetAdhocctlAddHandler(0x%08X, 0x%08X) -> %d", fn, arg, i);
        psp_ret((uint32_t)i);
        return;
    }
    psp_net_log("mmo: sceNetAdhocctlAddHandler: no free slot");
    psp_ret(0x80410B12u);                         /* SCE_NET_ADHOCCTL_ERROR_TOO_MANY_HANDLERS */
}

/* sceNetAdhocctlDelHandler(id) */
static void hle_AdhocctlDelHandler(void) {
    const uint32_t id = psp_arg(0);
    if (id < MAX_HANDLERS && g_handlers[id].func) { g_handlers[id].func = 0; psp_ret(0); }
    else psp_ret(0x80410B07u);                    /* SCE_NET_ADHOCCTL_ERROR_INVALID_ARG */
    psp_net_log("mmo: sceNetAdhocctlDelHandler(%u)", id);
}

/* ---- Adhocctl state and events --------------------------------------------------------------------- */

enum { ADHOCCTL_STATE_DISCONNECTED = 0, ADHOCCTL_STATE_CONNECTED = 1, ADHOCCTL_STATE_SCANNING = 2, ADHOCCTL_STATE_GAMEMODE = 3 };
enum { ADHOCCTL_EVENT_ERROR = 0, ADHOCCTL_EVENT_CONNECT = 1, ADHOCCTL_EVENT_DISCONNECT = 2, ADHOCCTL_EVENT_SCAN = 3, ADHOCCTL_EVENT_GAME = 4 };
static int  g_ctl_state;
static char g_group[9];
static struct { int event; uint32_t error; } g_events[16];
static int g_nevents;

static void queue_event(int ev, uint32_t err) {
    if (g_nevents < 16) { g_events[g_nevents].event = ev; g_events[g_nevents].error = err; g_nevents++; }
}

/* The game's handlers run between frames, as the firmware's Adhocctl thread would call them. */
static void deliver_events(void) {
    for (int k = 0; k < g_nevents; k++)
        for (int i = 0; i < MAX_HANDLERS; i++)
            if (g_handlers[i].func) {
                psp_net_log("mmo: Adhocctl event %d (error 0x%08X) -> handler 0x%08X", g_events[k].event, g_events[k].error, g_handlers[i].func);
                psp_call_guest(g_handlers[i].func, (uint32_t)g_events[k].event, g_events[k].error, g_handlers[i].arg);
            }
    g_nevents = 0;
}

/* The network dialog's ad hoc actions: join (or create) the group named in
 * its ad hoc parameters (pspUtilityNetconfData.adhocparam: group name[8], timeout). */
static int adhoc_dialog(int action, uint32_t param) {
    const uint32_t ap = param ? psp_read32(param + 0x34) : 0;
    memset(g_group, 0, sizeof g_group);
    if (ap) psp_mem_read_block(g_group, ap, 8);
    for (int i = 0; i < 8; i++) if (g_group[i] && (g_group[i] < 0x20 || g_group[i] > 0x7E)) g_group[i] = '?';
    if (!g_joined) {
        psp_net_log("mmo: network dialog (action %d): not connected to a server -- failed", action);
        return (int)0x80410B05u;                              /* SCE_NET_ADHOCCTL_ERROR_TIMEOUT: the game shows its network error */
    }
    g_ctl_state = ADHOCCTL_STATE_CONNECTED;
    queue_event(ADHOCCTL_EVENT_CONNECT, 0);
    psp_net_log("mmo: network dialog (action %d): connected to group '%s'", action, g_group);
    return 0;
}

static void connect_group(const char *how, uint32_t name_addr) {
    memset(g_group, 0, sizeof g_group);
    if (name_addr) psp_mem_read_block(g_group, name_addr, 8);
    for (int i = 0; i < 8; i++) if (g_group[i] && (g_group[i] < 0x20 || g_group[i] > 0x7E)) g_group[i] = '?';
    g_ctl_state = ADHOCCTL_STATE_CONNECTED;
    queue_event(ADHOCCTL_EVENT_CONNECT, 0);
    psp_net_log("mmo: %s: connected to group '%s'", how, g_group);
}

/* sceNetAdhocctlConnect(group name*) / Create(group name*) */
static void hle_AdhocctlConnect(void) { connect_group("sceNetAdhocctlConnect", psp_arg(0)); psp_ret(0); }
static void hle_AdhocctlCreate(void) { connect_group("sceNetAdhocctlCreate", psp_arg(0)); psp_ret(0); }
/* sceNetAdhocctlJoin(SceNetAdhocctlScanInfo*): next(4), channel(4), group name(8), ... */
static void hle_AdhocctlJoin(void) { connect_group("sceNetAdhocctlJoin", psp_arg(0) ? psp_arg(0) + 8 : 0); psp_ret(0); }

/* sceNetAdhocctlDisconnect() */
static void hle_AdhocctlDisconnect(void) {
    if (g_ctl_state != ADHOCCTL_STATE_DISCONNECTED) {
        g_ctl_state = ADHOCCTL_STATE_DISCONNECTED;
        queue_event(ADHOCCTL_EVENT_DISCONNECT, 0);
    }
    psp_net_log("mmo: sceNetAdhocctlDisconnect (group '%s')", g_group);
    psp_ret(0);
}

/* sceNetAdhocctlGetParameter(SceNetAdhocctlParameter*): channel s32, group name[8], bssid[6], nickname[128] */
static void hle_AdhocctlGetParameter(void) {
    const uint32_t p = psp_arg(0);
    if (p) {
        uint8_t mac[6];
        psp_net_ether_addr(mac);
        psp_write32(p, 1);
        psp_mem_write_block(p + 4, g_group, 8);
        psp_mem_write_block(p + 12, mac, 6);
        char nick[128] = { 0 };
        snprintf(nick, sizeof nick, "%s", g_name);
        psp_mem_write_block(p + 18, nick, 128);
    }
    psp_ret(0);
}

/* sceNetAdhocctlGetState(int *state) */
static void hle_AdhocctlGetState(void) {
    if (psp_arg(0)) psp_write32(psp_arg(0), (uint32_t)g_ctl_state);
    psp_ret(0);
}

int mmo_net_ready(void) { return g_joined; }

static void on_packet(const psp_net_packet *p, void *user) {
    (void)user;
    if (p->port != PSP_MMO_CTRL_PORT) {
        if ((int)p->port == mmo_matching_port()) mmo_matching_on_packet(p);
        else mmo_sockets_on_packet(p);            /* PDP / PTP */
        return;
    }
    const uint16_t type = psp_mmo_type(p->data, p->len);
    if (type == MSG_S2C_HANDSHAKE_ACK && p->len >= PSP_MMO_HANDSHAKE_ACK_LEN) {
        const uint8_t *d = p->data + PSP_MMO_HDR_LEN;
        const uint32_t status = (uint32_t)d[0] | ((uint32_t)d[1] << 8) | ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24);
        uint64_t sid = 0; for (int i = 7; i >= 0; i--) sid = (sid << 8) | d[4 + i];
        g_session = sid;
        psp_net_log("mmo: MSG_S2C_HANDSHAKE_ACK status %u, session %llu", status, (unsigned long long)sid);
        if (status == PSP_MMO_ERR_VERSION && !g_hs_legacy) {
            g_hs_legacy = g_hs_retry = 1;
            psp_net_log("mmo: the server refused the newer handshake: it's an older server; connecting again with the older one "
                        "(players behind the same router may not reach each other until the server is updated)");
        }
    } else if (type == MSG_S2C_RATES && p->len >= PSP_MMO_RATES_LEN) {
        for (int i = 0; i < PSP_NET_MMO_RATE_COUNT; i++) g_rates[i] = psp_mmo_get_u32(p->data + 8 + 4 * i);
        psp_net_log("mmo: the server's rates: experience %.2f, drops %.2f, rare drops %.2f, meseta %.2f, type points %.2f",
                    psp_net_mmo_rate(PSP_NET_MMO_RATE_EXP), psp_net_mmo_rate(PSP_NET_MMO_RATE_DROP), psp_net_mmo_rate(PSP_NET_MMO_RATE_RARE),
                    psp_net_mmo_rate(PSP_NET_MMO_RATE_MESETA), psp_net_mmo_rate(PSP_NET_MMO_RATE_TYPE_POINTS));
    } else if (type == MSG_S2C_SPAWN_ITEM && p->len >= PSP_MMO_SPAWN_ITEM_LEN) {
        if (g_nspawn < 8) {
            memcpy(g_spawn[g_nspawn].code, p->data + 8, 4);
            g_spawn[g_nspawn].count = p->data[12] ? p->data[12] : 1;
            g_spawn[g_nspawn].request = psp_mmo_get_u32(p->data + 16);
            psp_net_log("mmo: the server asks to drop %d x item %02X%02X%02X%02X (request %u)", g_spawn[g_nspawn].count, p->data[8],
                        p->data[9], p->data[10], p->data[11], g_spawn[g_nspawn].request);
            g_nspawn++;
        }
    } else if (type == MSG_S2C_DROP_TABLE) {
        on_drop_table(p->data, p->len);
    } else if (type == MSG_S2C_SERVER_TEXT) {
        on_server_text(p->data, p->len);
    } else if (type >= MSG_S2C_NP2_REPLY && type <= MSG_S2C_NP2_ROOM_MSG) {
        mmo_matching2_on_packet(p->data, p->len);
    } else if (type == MSG_S2C_PARTY_LIST) {
        on_party_list(p->data, p->len);
    } else if (type == MSG_S2C_PARTY_WARP && p->len >= PSP_MMO_PARTY_WARP_LEN) {
        const uint8_t *d = p->data;
        g_warp_in.dest = (int32_t)psp_mmo_get_u32(d + 8);
        g_warp_in.area_index = (int16_t)psp_mmo_get_u16(d + 12);
        g_warp_in.zone = (int16_t)psp_mmo_get_u16(d + 14);
        g_warp_in.entry = (int16_t)psp_mmo_get_u16(d + 16);
        g_warp_in.flags = psp_mmo_get_u16(d + 18);
        g_warp_have = 1;
        psp_net_log("mmo: party warp to destination %d, area index %d, zone %d, entry %d, flags 0x%X", g_warp_in.dest, g_warp_in.area_index,
                    g_warp_in.zone, g_warp_in.entry, g_warp_in.flags);
    } else {
        psp_net_log("mmo: control message 0x%04X (%u bytes) ignored", type, p->len);
    }
}

/* The transport lost the server: forget the session, so the game's next way in
 * (sceNpMatching2CreateContext, sceNetAdhocctlInit) connects and handshakes again. */
static void poll_server(void) {
    const psp_net_transport *t = psp_net_get_transport();
    const int rc = t->poll_packets(t->ctx, on_packet, NULL);
    if (rc == PSP_NET_ERR_NO_PEER || rc == PSP_NET_ERR_NOT_INIT) {
        psp_net_log("mmo: connection to %s lost; the next connect starts a new session", g_server);
        g_joined = 0;
        g_session = 0;
        mmo_matching2_reset();
        if (g_hs_retry) { g_hs_retry = 0; mmo_connect(); }
    }
}

void mmo_net_poll(void) {
    if (g_joined) poll_server();
}

void psp_net_mmo_pump(void) {
    if (g_nevents) deliver_events();
    if (g_joined) poll_server();
    mmo_matching_pump();
    mmo_np_pump();
    mmo_matching2_pump();
}

/* ---- the PSN sign-in dialog (Internet Multi Mode) ------------------------------------------ */
/* No PSN: the dialog "runs" for a few frames and finishes signed in (result 0),
 * the way the network dialog does in net.c. 0 none, 1 init, 2 running, 3 finished, 4 shutdown. */
static int g_psn_status, g_psn_polls;
static uint32_t g_psn_param;

static void hle_PsnInitStart(void) {
    g_psn_param = psp_arg(0); g_psn_status = 1; g_psn_polls = 0;
    psp_net_log("mmo: PSN sign-in dialog started (param 0x%08X): signing in offline", g_psn_param);
    psp_ret(0);
}
static void hle_PsnUpdate(void) {
    if (g_psn_status == 2 && ++g_psn_polls >= 3) {
        if (g_psn_param) psp_write32(g_psn_param + 0x1C, 0);   /* common.result */
        g_psn_status = 3;
        psp_net_log("mmo: PSN sign-in dialog finished: signed in");
    }
    psp_ret(0);
}
static void hle_PsnGetStatus(void) {
    const int s = g_psn_status;
    if (s == 1) g_psn_status = 2;
    else if (s == 4) g_psn_status = 0;
    psp_ret((uint32_t)s);
}
static void hle_PsnShutdownStart(void) { g_psn_status = 4; psp_ret(0); }

void psp_net_mmo_register(void) {
    uint32_t nid; const char *lib, *name; int ok;
    for (int i = 0; psp_offline_stub(i, &nid, &lib, &name, &ok) && g_ntraced < MAX_TRACED; i++) {
        g_traced[g_ntraced].nid = nid; g_traced[g_ntraced].succeeds = ok; g_ntraced++;
        psp_hle_register(nid, lib, name, hle_traced);
    }
    mmo_np_register();
    mmo_matching2_register();
    mmo_np_set_name(g_name);
    psp_hle_register(0xA7BB7C67, "sceUtility", "sceUtilityPsnInitStart", hle_PsnInitStart);
    psp_hle_register(0x0940A1B9, "sceUtility", "sceUtilityPsnUpdate", hle_PsnUpdate);
    psp_hle_register(0x094198B8, "sceUtility", "sceUtilityPsnGetStatus", hle_PsnGetStatus);
    psp_hle_register(0xC130D441, "sceUtility", "sceUtilityPsnShutdownStart", hle_PsnShutdownStart);
    psp_hle_register(0xE26F226E, "sceNetAdhocctl", "sceNetAdhocctlInit", hle_AdhocctlInit);
    psp_hle_register(0x9D689E13, "sceNetAdhocctl", "sceNetAdhocctlTerm", hle_AdhocctlTerm);
    psp_hle_register(0x20B317A0, "sceNetAdhocctl", "sceNetAdhocctlAddHandler", hle_AdhocctlAddHandler);
    psp_hle_register(0x6402490B, "sceNetAdhocctl", "sceNetAdhocctlDelHandler", hle_AdhocctlDelHandler);
    psp_hle_register(0x75ECD386, "sceNetAdhocctl", "sceNetAdhocctlGetState", hle_AdhocctlGetState);
    psp_hle_register(0x34401D65, "sceNetAdhocctl", "sceNetAdhocctlDisconnect", hle_AdhocctlDisconnect);
    psp_hle_register(0x0AD043ED, "sceNetAdhocctl", "sceNetAdhocctlConnect", hle_AdhocctlConnect);
    psp_hle_register(0xEC0635C1, "sceNetAdhocctl", "sceNetAdhocctlCreate", hle_AdhocctlCreate);
    psp_hle_register(0x5E7F79C9, "sceNetAdhocctl", "sceNetAdhocctlJoin", hle_AdhocctlJoin);
    psp_hle_register(0xDED9D28E, "sceNetAdhocctl", "sceNetAdhocctlGetParameter", hle_AdhocctlGetParameter);
    psp_net_set_adhoc_dialog(adhoc_dialog);
    mmo_matching_register();
    mmo_sockets_register();
}
