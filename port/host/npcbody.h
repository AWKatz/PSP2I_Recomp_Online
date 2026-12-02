/* NPC bodies: the local character drawn as a hub NPC (Clad 6's shop staff, Naia, ...) or as a
 * converted enemy (Data/body: the Evil Shark, ...), in place of the character's body. See npcbody.c. */
#ifndef PSP2I_NPCBODY_H
#define PSP2I_NPCBODY_H

void npcbody_init(const char *base_dir);
/* The NPC to wear: its model's name ("np_xxx_039_wh"); NULL or "" = the character's own body.
 * Kept: whenever that NPC's model is loaded (its hub), the character wears it. */
void npcbody_set(const char *model);
/* The wearable bodies (the F2 menu's CHARACTER tab): the hub NPCs, then the converted bodies in
 * <base>/Data/body (tools/body_convert.py; worn anywhere). Name ("Naia", "Evil Shark"), the
 * area an NPC is loaded in ("Clad 6"; "" for a converted body), what it is ("Clad 6 NPC"; a converted
 * body's category from Data/body/bodies.tsv: "NPC", "Human", "Creature", "Beast", "Large"; else "Enemy"),
 * model name; the one chosen, or -1. The choice is kept across restarts. npcbody_rescan: Data/body
 * read again (the menu opening). */
int npcbody_count(void);
const char *npcbody_name(int i);
const char *npcbody_area(int i);
const char *npcbody_kind(int i);
const char *npcbody_model(int i);
int npcbody_current(void);
void npcbody_rescan(void);
/* Every frame (the host's vblank): the swap off at an area change, found again after it. Also for
 * scripts: logs/npc_swap holding a model name (np_xxx_039_wh) or "off" picks one. */
void npcbody_frame(void);

#endif
