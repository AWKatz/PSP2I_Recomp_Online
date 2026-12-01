/* Server-side loot: drop tables (JSON), rate multipliers (TOML) and the RNG.
 *
 * drop_tables.json:
 *   { "version": 1,
 *     "enemies": [ { "id": 1, "name": "Booma", "exp": 12, "type_points": 2,
 *                    "drop_chance": 0.30, "meseta": [5, 20],
 *                    "items": [ { "id": 4097, "name": "Saber", "weight": 60 },
 *                               { "meseta": true, "weight": 40 } ],
 *                    "rares": [ { "id": 4200, "name": "...", "chance": 0.002 } ] } ],
 *     "missions": [ { "id": 1, "name": "...", "meseta": [100, 300],
 *                     "rewards": [ { "id": 8193, "name": "Monomate", "weight": 70 } ] } ] }
 *
 * An enemy kill: experience and type points (x exp_rate, type_points_rate);
 * then one rare roll, with probability min(1, sum of rare chances x
 * rare_drop_rate), picking a rare by its share of the chances; if no rare,
 * one normal roll with probability min(1, drop_chance x drop_rate), picking
 * an entry by weight -- an item, or Meseta (uniform in [min, max] x
 * meseta_rate). At most one drop per kill.
 *
 * Version 2 adds "areas": the game's own drop tables, as the games report them when they
 * load an area (MSG_C2S_DROP_TABLE), edited here and sent back to every game:
 *     "areas": [ { "key": "T21-Z8100-1A2B3C4D", "name": "...",
 *                  "enemies": [ { "id": 146, "name": "PalShark", "group": 126, "kinds": [5000, 5000, 13000],
 *                                 "own": [4500, 3500, 1835, 1125, 625], "meseta": [40, 80],
 *                                 "items": ["010A0000", "010A0200", "010A0400", "010A0700", "010A0900"] } ],
 *                  "area_list": [ { "item": "05070000", "cumulative": [5000, ... ten] } ],
 *                  "present": [6, 145, 146, 160] } ]   (the enemy ids the area uses; for the panel)
 * Chances are out of 50000 (the game's u16s): "kinds" an item of the enemy's group, one from
 * the area's list, meseta; "own" its five own items (the rare drops, by grade), "items" those
 * five (4-byte item codes, hex); "area_list" cumulative chances per level band (rising). An
 * area keeps its record counts: the games ignore one whose counts differ from theirs.
 *
 * The JSON is parsed with SQLite's JSON functions (an in-memory connection):
 * no other parser. */
#ifndef PSP2I_SERVER_LOOT_H
#define PSP2I_SERVER_LOOT_H

#include <stddef.h>
#include <stdint.h>

#define LOOT_NAME_LEN 48

typedef struct { double exp, drop, rare, meseta, type_points; } loot_rates;
#define LOOT_RATES_DEFAULT { 1.0, 1.0, 1.0, 1.0, 1.0 }

typedef struct { uint32_t item_id; char name[LOOT_NAME_LEN]; double weight; int is_meseta; } loot_entry;
typedef struct { uint32_t item_id; char name[LOOT_NAME_LEN]; double chance; } loot_rare;

typedef struct {
    uint32_t id;
    char     name[LOOT_NAME_LEN];
    uint32_t exp, type_points;
    double   drop_chance;
    uint32_t meseta_min, meseta_max;
    loot_entry *items; int n_items; double total_weight;
    loot_rare  *rares; int n_rares; double total_rare;
} loot_enemy;

typedef struct {
    uint32_t id;
    char     name[LOOT_NAME_LEN];
    uint32_t meseta_min, meseta_max;
    loot_entry *rewards; int n_rewards; double total_weight;
} loot_mission;

/* An area's drop tables as the game keeps them: e (n_e x 42 bytes), l (n_l x 24), and the breakable
 * objects' table o (n_o x 72: 4 level bands of 3 item codes and their 3 chances; n_o 0 = none). */
#define LOOT_AREA_KEY_LEN 32
typedef struct {
    char key[LOOT_AREA_KEY_LEN];
    char name[LOOT_NAME_LEN];
    int n_e, n_l, n_o;
    uint8_t *e, *l, *o;
} loot_area;

typedef struct loot_table {
    int version;
    loot_enemy   *enemies;  int n_enemies;
    loot_mission *missions; int n_missions;
    loot_area    *areas;    int n_areas;
} loot_table;

typedef struct {
    uint32_t exp, type_points;
    int      has_drop;
    int      rare;
    uint32_t item_id;              /* 0 when the drop is Meseta */
    uint32_t meseta;
    char     name[LOOT_NAME_LEN];
} loot_result;

/* xoshiro256**, seeded with splitmix64. */
typedef struct { uint64_t s[4]; } loot_rng;
void     loot_rng_seed(loot_rng *r, uint64_t seed);
uint64_t loot_rng_next(loot_rng *r);
double   loot_rng_unit(loot_rng *r);                      /* [0, 1) */
uint32_t loot_rng_range(loot_rng *r, uint32_t lo, uint32_t hi);   /* [lo, hi] */

/* Parse; NULL with the reason (and where) in err. */
loot_table *loot_parse(const char *json, char *err, size_t err_cap);
loot_table *loot_load(const char *path, char *err, size_t err_cap);
void        loot_free(loot_table *t);
const loot_enemy   *loot_enemy_find(const loot_table *t, uint32_t id);
const loot_mission *loot_mission_find(const loot_table *t, uint32_t id);
const loot_area    *loot_area_find(const loot_table *t, const char *key);

/* A captured area as a JSON object ("areas" element); malloc'd. */
char *loot_area_json(const char *key, const uint8_t *e, int n_e, const uint8_t *l, int n_l, const char (*names)[24],   /* names: NULL or n_e */
                     const uint8_t *o, int n_o);                                                                     /* o: NULL or n_o rows */
/* The objects' table alone, {"object_groups":N,"objects":[...]}; malloc'd. */
char *loot_objects_json(const uint8_t *o, int n_o);
/* Give an area that has none its objects' table: 1 added, 0 it has one (kept: it may be edited), -1 an error. */
int loot_set_objects(const char *path, const char *key, const char *objects_json, char *err, size_t err_cap);
/* Add an area to the drop tables file (written whole, atomically) unless one of that key is
 * there: 1 added, 0 already there, -1 an error (in err). A missing file is created. */
int loot_add_area(const char *path, const char *key, const char *area_json, char *err, size_t err_cap);
/* Add enemy ids to an area's "present" (the enemies the area uses, as the games report them;
 * the panel shows those): 1 changed, 0 nothing new, -1 an error or no such area (in err). */
int loot_merge_present(const char *path, const char *key, const uint8_t *ids, int n, char *err, size_t err_cap);

/* 0 on success; -1 if the enemy is not in the table (nothing rolled). */
int loot_roll_enemy(const loot_table *t, uint32_t enemy_id, const loot_rates *r, loot_rng *rng, loot_result *out);
/* A mission clear: one reward by weight (x drop_rate does not apply: one
 * reward always) and Meseta x meseta_rate. */
int loot_roll_mission(const loot_table *t, uint32_t mission_id, const loot_rates *r, loot_rng *rng, loot_result *out);

/* rates.toml: exp_rate, drop_rate, rare_drop_rate, meseta_rate,
 * type_points_rate (each 0..100; missing = 1.0). 0 on success, -2 if the
 * file is missing, -1 on an error (in err). */
int  loot_rates_load(const char *path, loot_rates *out, char *err, size_t err_cap);
/* By name ("exp_rate", ...): 0 on success, -1 unknown name or out of range. */
int  loot_rates_set(loot_rates *r, const char *name, double value);

#endif
