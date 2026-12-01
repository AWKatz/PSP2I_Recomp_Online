/* Rewards: the server's rate multipliers (experience, meseta, type points, drops, rares) applied where
 * the game awards them; the game's drop tables (enemies, area lists, breakable objects) sent to the server
 * and its versions used; the item spawner. Logs: PSP2I_REWARD_TRACE=1. */
#ifndef PSP2I_REWARDS_H
#define PSP2I_REWARDS_H

void rewards_init(const char *base_dir);
/* Once a frame, on the game's thread (the area manager's update): drop tables loaded, sent and applied. */
void rewards_frame(void);

#endif
