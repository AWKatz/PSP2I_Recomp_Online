/* Enemy health bars: the targeted enemy's HP under its name (F2 > PARTY). See enemyhp.c. */
#ifndef PSP2I_ENEMYHP_H
#define PSP2I_ENEMYHP_H

#include <stdint.h>

void enemyhp_init(const char *base_dir);      /* the setting, from <base>/enemy_hp_bars.txt */
int  enemyhp_enabled(void);
void enemyhp_set(int on);                      /* kept in <base>/enemy_hp_bars.txt */
void enemyhp_frame(void);                      /* every vblank: the enemies looked for now and then */

/* The targeted enemy's HP share (0..1): 1 when an enemy is targeted (and alive) and the bars are on. */
int  enemyhp_target(float *frac);
/* One bar's pixels (0xAARRGGBB, w x h). */
void enemyhp_draw_bar(uint32_t *px, int w, int h, float frac);
/* Where it goes on the 480x272 picture: under the target's name panel (top left), below its status
 * row (the panel grows one with a status effect), as wide as the panel of a short name. */
#define ENEMYHP_X 8
#define ENEMYHP_Y 40
#define ENEMYHP_W 76
#define ENEMYHP_H 4

#endif
