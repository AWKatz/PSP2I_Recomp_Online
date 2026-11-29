/* Rewards: the server's rate multipliers (experience, meseta, type points, drops, rares)
 * applied where the game awards them. Research so far: PSP2I_REWARD_TRACE=1. */
#ifndef PSP2I_REWARDS_H
#define PSP2I_REWARDS_H

void rewards_init(const char *base_dir);
/* Once a frame, on the game's thread (the area manager's update): drop tables loaded, sent and applied. */
void rewards_frame(void);

#endif
