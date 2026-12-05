/* Enemy health bars: the targeted enemy's HP under its name (F2 > PARTY). See enemyhp.c. */
#ifndef PSP2I_ENEMYHP_H
#define PSP2I_ENEMYHP_H

#include <stdint.h>

void enemyhp_init(const char *base_dir);      /* the setting, from <base>/enemy_hp_bars.txt */
int  enemyhp_enabled(void);
void enemyhp_set(int on);                      /* kept in <base>/enemy_hp_bars.txt */
void enemyhp_frame(void);                      /* every vblank: the enemies looked for now and then */

/* The targeted enemy's HP and max HP: 1 when an enemy is targeted (and alive) and the bars are on. */
int  enemyhp_target(uint32_t *hp, uint32_t *max);
/* The strip's pixels (0xAARRGGBB, ENEMYHP_W x ENEMYHP_H): the HP numbers on top, the bar under them,
 * both from the left, on a dark plate ENEMYHP_PAD pixels at the sides and ENEMYHP_VPAD above and below (overlays are drawn opaque). */
void enemyhp_draw(uint32_t *px, uint32_t hp, uint32_t max);
/* Where it goes on the 480x272 picture: under the target's name card (top left; "Badira LV1" spans x
 * 5..101, 2026-12-05), from its left edge and narrower than it, below the card's status row (the
 * card grows one with a status effect). The numbers drop their "HP" rather than grow (a boss's
 * 12345/12345). */
#define ENEMYHP_PAD 2                            /* left and right */
#define ENEMYHP_VPAD 1                           /* top and bottom, kept low to clear the status row */
#define ENEMYHP_BAR_W 76
#define ENEMYHP_BAR_H 4
#define ENEMYHP_W (ENEMYHP_BAR_W + 2 * ENEMYHP_PAD)
#define ENEMYHP_H (7 + 1 + ENEMYHP_BAR_H + 2 * ENEMYHP_VPAD)  /* text, a gap, the bar */
#define ENEMYHP_X 6
#define ENEMYHP_Y 40

#endif
