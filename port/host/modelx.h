#ifndef PSP2I_MODELX_H
#define PSP2I_MODELX_H
#include <stddef.h>
/* Model extraction (modelx.c): the package-loader hook that records file
 * names (at start), and the engine menu's EXTRACT MODELS: every loaded model
 * to <base_dir>/Data/<group>/<name>.glb, existing files kept. Returns the
 * number written; `summary` gets a short line for the menu. */
void modelx_init(void);
int  modelx_extract(const char *base_dir, char *summary, size_t cap);
/* CONVERT MODELS (psp2i --convert-models DIR): every model unpacked from the disc into DIR
 * (tools/fpb_unpack.py: .unj, .unt, .uvr and their .ptr pointer lists) to
 * <base_dir>/Data/<group>/<name>.glb, as EXTRACT MODELS writes them; existing files kept unless
 * `force`. Needs only guest memory (no game running). Returns the number written. */
int  modelx_convert_dir(const char *src, const char *base_dir, int force);
#include <stdint.h>
/* LOAD MODELS: models in <base_dir>/Data replace the game's as they load
 * (when `load`); textures named after the game's replace those in the
 * renderer (modelx_texture for gl_ge_set_texture_source). */
void modelx_start(const char *base_dir, int load);
void modelx_set_load(int on);
void modelx_vblank(void);
const uint8_t *modelx_texture(uint32_t addr, int *w, int *h);
unsigned modelx_texture_gen(void);
/* For npcbody.c: a loaded model's object by file name ("np_xxx_039_wh.unj"; 0 when not loaded) and its
 * resource; whether an object belongs to a loaded file; a small block of host memory (above the game's). */
uint32_t modelx_object(const char *file, uint32_t *res);
int      modelx_is_file_object(uint32_t obj);
uint32_t modelx_alloc(uint32_t n);
/* A body from a GLB (Data/body, tools/body_convert.py) built on `tmpl`'s skeleton and materials,
 * in host memory: the new object, 0 if it failed; *moved = the GLB's joints not where tmpl has them
 * (0: made for this skeleton). The object shares tmpl's nodes and materials. A character is drawn
 * in parts, each animating some joints: masks[0..nmasks) are the parts' joints (bit = node), and
 * part `self` gets the triangles whose joints the first such part animates (masks NULL: all);
 * *tris = the triangles it got. */
uint32_t modelx_build_body(const char *path, uint32_t tmpl, const uint64_t *masks, int nmasks, int self, int *moved, int *tris);
#endif
