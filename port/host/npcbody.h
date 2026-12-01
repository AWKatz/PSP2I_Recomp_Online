/* NPC bodies: the local character drawn as a hub NPC (Clad 6's shop staff, Naia, ...), by drawing
 * that NPC's model and textures in place of the character's body. See npcbody.c. */
#ifndef PSP2I_NPCBODY_H
#define PSP2I_NPCBODY_H

void npcbody_init(const char *base_dir);
/* The NPC to wear: its model's name ("np_xxx_039_wh"); NULL or "" = the character's own body.
 * Kept: whenever that NPC's model is loaded (its hub), the character wears it. */
void npcbody_set(const char *model);
/* Every frame (the host's vblank): the swap off at an area change, found again after it. Until the
 * F2 menu offers NPC bodies: logs/npc_swap holding a model name (np_xxx_039_wh) or "off" picks one. */
void npcbody_frame(void);

#endif
