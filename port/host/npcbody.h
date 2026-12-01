/* NPC bodies: the local character drawn as a hub NPC (Clad 6's shop staff, Naia, ...), by drawing
 * that NPC's model and textures in place of the character's body. See npcbody.c. */
#ifndef PSP2I_NPCBODY_H
#define PSP2I_NPCBODY_H

void npcbody_init(const char *base_dir);
/* The NPC to wear: its model's name ("np_xxx_039_wh"); NULL or "" = the character's own body.
 * Kept: whenever that NPC's model is loaded (its hub), the character wears it. */
void npcbody_set(const char *model);
/* The wearable NPCs (the F2 menu's CHARACTER tab): name ("Naia"), the area it's loaded in
 * ("Clad 6"), model name; the one chosen, or -1. The choice is kept across restarts. */
int npcbody_count(void);
const char *npcbody_name(int i);
const char *npcbody_area(int i);
const char *npcbody_model(int i);
int npcbody_current(void);
/* Every frame (the host's vblank): the swap off at an area change, found again after it. Also for
 * scripts: logs/npc_swap holding a model name (np_xxx_039_wh) or "off" picks one. */
void npcbody_frame(void);

#endif
