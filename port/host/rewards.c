/* Rewards: the server's rate multipliers (psp_net_mmo_rate, sent by the server in
 * MSG_S2C_RATES) applied where the game awards them. See rewards.h.
 *
 * Experience. The session server keeps every member's record (the party host's game runs
 * it in Multi Mode): 0x0882F86C(session player, gain, source) adds a kill's experience to
 * the record (+240, capped), sends the member the gain (status kind 7) and the new total
 * (kind 16, through 0x0882FF54), which the member's game stores (0x08A34558) and shows as
 * "+N EXP". The gain is scaled here, so the whole party gets the rate of the server.
 *
 * Meseta. The record keeps it at +244; 0x0882F550(session player, delta, cap) changes it
 * (0x08821EB8 does the sum) and sends the total (kind 13), for pickups, shops and ~20 other
 * things. A pickup is the session server's item pickup (0x08D0DA04 / 0x08D0D8C4): a meseta
 * item's amount (0x088203FC) goes to 0x0882F550 from 0x08D0DAC8 / 0x08D0D964. Only those
 * gains are scaled: shop prices, sales and the rest are left as they are.
 *
 * Research (PSP2I_REWARD_TRACE=1) also: every guest write that changes the character data
 * (the save's character, [0x08ED5010]+0x420: level +0xE8, experience +0xF0, meseta +0xF4),
 * with the old and new value and the return address. Run without PSP2I_GAMELOG (its packet
 * write trace takes the same hook). */
#include "rewards.h"
#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/mem.h>
#include <psprecomp/net.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#define FN_ADD_EXP      0x0882F86Cu   /* session: (player, gain, source) add experience */
#define FN_MESETA       0x0882F550u   /* session: (player, delta, cap) change meseta */
#define FN_MESETA_SUM   0x08821EB8u   /* record: (record, delta, cap) +244 += delta */

static int g_trace;

/* A positive amount times the rate, rounded; at least 1 while the rate is above 0. */
static uint32_t scaled(uint32_t amount, double rate) {
    if ((int32_t)amount <= 0 || rate == 1.0) return amount;
    const double v = floor((double)amount * rate + 0.5);
    if (v < 1.0) return rate > 0.0 ? 1u : 0u;
    return v > 2000000000.0 ? 2000000000u : (uint32_t)v;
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

static const uint32_t RA_MESETA_PICKUP[] = { 0x08D0DAD0u, 0x08D0D96Cu };

static void hook_meseta(void (*original)(void)) {
    const uint32_t player = psp_cpu.r[4], delta = psp_cpu.r[5], cap = psp_cpu.r[6], ra = psp_cpu.r[31];
    int pickup = 0;
    for (size_t i = 0; i < sizeof RA_MESETA_PICKUP / sizeof RA_MESETA_PICKUP[0]; i++) pickup |= ra == RA_MESETA_PICKUP[i];
    const double rate = psp_net_mmo_rate(PSP_NET_MMO_RATE_MESETA);
    if (pickup) psp_cpu.r[5] = scaled(delta, rate);
    original();
    if (g_trace || psp_cpu.r[5] != delta)
        psp_net_log("rewards: meseta %+d -> %+d (%s; rate %.2f; cap %d; session player %08X, from %08X) -> %d", (int32_t)delta,
                    (int32_t)(pickup ? scaled(delta, rate) : delta), pickup ? "a pickup" : "not a pickup: unchanged", rate,
                    (int32_t)cap, player, ra, (int32_t)psp_cpu.r[2]);
}

static void hook_meseta_sum(void (*original)(void)) {
    const uint32_t rec = psp_cpu.r[4], delta = psp_cpu.r[5], ra = psp_cpu.r[31];
    original();
    psp_net_log("rewards: meseta record %08X %+d -> %d (from %08X)", rec, (int32_t)delta, (int32_t)psp_cpu.r[2], ra);
}

#define SAVE_OBJ    0x08ED5010u   /* *: the save; its character data at +0x420 */
#define CHARDATA    0x420u
#define CHARDATA_SZ 0x800u

static uint32_t g_trace_n;
static void trace_write(uint32_t addr, uint32_t width, uint32_t value) {
    const uint32_t save = psp_read32(SAVE_OBJ);
    if (!save) return;
    const uint32_t cd = save + CHARDATA;
    if (addr < cd || addr >= cd + CHARDATA_SZ) return;
    const uint32_t old = width == 1 ? psp_read8(addr) : width == 2 ? psp_read16(addr) : psp_read32(addr);
    if (old == value || g_trace_n >= 4000) return;
    g_trace_n++;
    psp_net_log("rewards: write%u char+0x%03X: %u -> %u (0x%X -> 0x%X)  ra %08X  a0 %08X a1 %08X a2 %08X a3 %08X  v0 %08X s0 %08X s1 %08X",
                width * 8, addr - cd, old, value, old, value, psp_cpu.r[31], psp_cpu.r[4], psp_cpu.r[5], psp_cpu.r[6],
                psp_cpu.r[7], psp_cpu.r[2], psp_cpu.r[16], psp_cpu.r[17]);
}

void rewards_init(void) {
    psp_hook_set(FN_ADD_EXP, hook_add_exp);
    psp_hook_set(FN_MESETA, hook_meseta);
    if (getenv("PSP2I_REWARD_TRACE")) {
        g_trace = 1;
        psp_hook_set(FN_MESETA_SUM, hook_meseta_sum);
        psp_mem_trace_writes(trace_write);
        psp_net_log("rewards: tracing experience, meseta and writes to the character data");
    }
}
