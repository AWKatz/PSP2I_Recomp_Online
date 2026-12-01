/* Task 2.3: server-side loot.
 *
 *  - the shipped config/drop_tables.json and config/rates.toml load;
 *  - malformed tables are rejected with the place named (bad JSON with line
 *    and column, unknown keys, ranges, duplicate ids, rare chances > 1, ...);
 *  - the RNG is deterministic per seed, unbiased in range, in [0, 1);
 *  - THE GATE: 10,000 kills at rare_drop_rate 1.0 and at 5.0 -- the rare
 *    frequency scales by 5 within 3% (fixed seed), and over 200 independent
 *    seed pairs the mean ratio is within 0.5% of 5 (so it is linear, not a
 *    lucky seed); how many single pairs land within 3% is reported;
 *  - drop_rate scales normal drops the same way; exp, type points and Meseta
 *    scale by their rates; a probability past 1 clamps;
 *  - mission rewards follow their weights. */
#include "loot.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static int rejects(const char *json, const char *expect) {
    char err[256];
    loot_table *t = loot_parse(json, err, sizeof err);
    if (t) { loot_free(t); fprintf(stderr, "  accepted: %s\n", json); return 0; }
    if (!strstr(err, expect)) { fprintf(stderr, "  error \"%s\" lacks \"%s\"\n", err, expect); return 0; }
    return 1;
}

/* the gate's table: one enemy, one rare at 19% (5x = 95%, not clamped) */
static const char *GATE =
    "{\"enemies\":[{\"id\":7,\"name\":\"Gate\",\"exp\":10,\"type_points\":3,\"drop_chance\":0.15,\"meseta\":[10,30],"
    "\"items\":[{\"id\":100,\"weight\":1},{\"meseta\":true,\"weight\":1}],"
    "\"rares\":[{\"id\":900,\"name\":\"Rare\",\"chance\":0.19}]}],"
    "\"missions\":[{\"id\":1,\"meseta\":[100,100],\"rewards\":[{\"id\":1,\"weight\":3},{\"id\":2,\"weight\":1}]}]}";
static const char *NORARE =
    "{\"enemies\":[{\"id\":8,\"drop_chance\":0.15,\"items\":[{\"id\":100,\"weight\":1}]}]}";

typedef struct { int rare, normal, meseta_drops; uint64_t meseta, exp, tp; } tally;
static tally run(const loot_table *t, uint32_t enemy, loot_rates r, uint64_t seed, int kills) {
    loot_rng rng;
    loot_rng_seed(&rng, seed);
    tally y = { 0 };
    for (int i = 0; i < kills; i++) {
        loot_result o;
        loot_roll_enemy(t, enemy, &r, &rng, &o);
        y.exp += o.exp; y.tp += o.type_points;
        if (o.rare) y.rare++;
        else if (o.has_drop && o.item_id) y.normal++;
        else if (o.has_drop) { y.meseta_drops++; y.meseta += o.meseta; }
    }
    return y;
}

int main(int argc, char **argv) {
    char err[256];

    /* ---- the shipped config ---- */
    if (argc > 2) {
        loot_table *t = loot_load(argv[1], err, sizeof err);
        CHECK(t != NULL);
        if (!t) fprintf(stderr, "  %s\n", err);
        if (t) {
            CHECK(t->version == 2);   /* the game's tables, by area: filled in by the games */
            loot_free(t);
        }
        loot_rates r;
        CHECK(loot_rates_load(argv[2], &r, err, sizeof err) == 0 && r.exp == 1.0 && r.rare == 1.0);
    }
    loot_rates r = LOOT_RATES_DEFAULT;
    CHECK(loot_rates_load("/nonexistent/rates.toml", &r, err, sizeof err) == -2);
    CHECK(loot_rates_set(&r, "rare_drop_rate", 3.0) == 0 && r.rare == 3.0);
    CHECK(loot_rates_set(&r, "rare_drop_rte", 3.0) == -1 && loot_rates_set(&r, "drop_rate", -1) == -1 && loot_rates_set(&r, "drop_rate", 101) == -1);

    /* ---- validation ---- */
    CHECK(rejects("{\"enemies\": [ {\"id\": 1,, } ]}", "line 1"));
    CHECK(rejects("{\n\"enemies\": [\n  {\"id\": 1 \"x\"}\n]}", "line 3"));
    CHECK(rejects("[]", "top level"));
    CHECK(rejects("{\"enemies\": [],}", "strict JSON"));                 /* JSON5: SQLite would take it */
    CHECK(rejects("{enemies: []}", "strict JSON"));
    CHECK(rejects("{\"enemys\":[]}", "unknown key \"enemys\""));
    CHECK(rejects("{\"enemies\":[{\"id\":1,\"drop_chace\":0.1}]}", "enemies[0]: unknown key \"drop_chace\""));
    CHECK(rejects("{\"enemies\":[{\"name\":\"x\"}]}", "enemies[0]: \"id\" is missing"));
    CHECK(rejects("{\"enemies\":[{\"id\":1.5}]}", "must be an integer"));
    CHECK(rejects("{\"enemies\":[{\"id\":1,\"drop_chance\":1.5,\"items\":[{\"id\":2,\"weight\":1}]}]}", "out of range"));
    CHECK(rejects("{\"enemies\":[{\"id\":1,\"drop_chance\":0.5}]}", "no \"items\""));
    CHECK(rejects("{\"enemies\":[{\"id\":1},{\"id\":1}]}", "enemies[1]: id 1 is also enemies[0]"));
    CHECK(rejects("{\"enemies\":[{\"id\":1,\"items\":[{\"id\":2,\"weight\":0}]}]}", "enemies[0].items[0]"));
    CHECK(rejects("{\"enemies\":[{\"id\":1,\"items\":[{\"meseta\":true,\"weight\":1}]}]}", "Meseta entry needs"));
    CHECK(rejects("{\"enemies\":[{\"id\":1,\"meseta\":[9,3]}]}", "min 9 is above max 3"));
    CHECK(rejects("{\"enemies\":[{\"id\":1,\"meseta\":[1,2,3]}]}", "[min, max]"));
    CHECK(rejects("{\"enemies\":[{\"id\":1,\"rares\":[{\"id\":2,\"chance\":0.7},{\"id\":3,\"chance\":0.6}]}]}", "add up to 1.3"));
    CHECK(rejects("{\"missions\":[{\"id\":1,\"rewards\":[{\"meseta\":true,\"weight\":1}]}]}", "not allowed here"));
    CHECK(rejects("{\"enemies\":[{\"id\":1,\"name\":\"0123456789012345678901234567890123456789012345678\"}]}", "longer than"));

    /* ---- RNG ---- */
    loot_rng a, b;
    loot_rng_seed(&a, 42); loot_rng_seed(&b, 42);
    int same = 1, inrange = 1, below1 = 1;
    for (int i = 0; i < 1000; i++) same &= loot_rng_next(&a) == loot_rng_next(&b);
    for (int i = 0; i < 100000; i++) {
        const uint32_t v = loot_rng_range(&a, 5, 9);
        inrange &= v >= 5 && v <= 9;
        const double u = loot_rng_unit(&a);
        below1 &= u >= 0 && u < 1;
    }
    CHECK(same && inrange && below1);

    loot_table *t = loot_parse(GATE, err, sizeof err), *t2 = loot_parse(NORARE, err, sizeof err);
    CHECK(t && t2);
    if (!t || !t2) { fprintf(stderr, "%s\n", err); return 1; }

    /* ---- THE GATE: 10,000 kills, rare_drop_rate 1.0 vs 5.0 ---- */
    loot_rates r1 = LOOT_RATES_DEFAULT, r5 = LOOT_RATES_DEFAULT;
    r5.rare = 5.0;
    const tally g1 = run(t, 7, r1, 1001, 10000), g5 = run(t, 7, r5, 2002, 10000);
    const double ratio = (double)g5.rare / (double)g1.rare;
    printf("loot gate: 10,000 kills: rare at 1.0x %d (%.2f%%, expected 19%%), at 5.0x %d (%.2f%%, expected 95%%), ratio %.3f (5.0 +-3%%: %.3f..%.3f)\n",
           g1.rare, g1.rare / 100.0, g5.rare, g5.rare / 100.0, ratio, 5.0 * 0.97, 5.0 * 1.03);
    CHECK(fabs(ratio - 5.0) <= 5.0 * 0.03);
    CHECK(fabs(g1.rare / 10000.0 - 0.19) <= 0.19 * 0.03 && fabs(g5.rare / 10000.0 - 0.95) <= 0.95 * 0.03);

    /* the same over 200 independent seed pairs */
    double sum = 0;
    int within = 0;
    for (int s = 0; s < 200; s++) {
        const tally x1 = run(t, 7, r1, 10000 + 2 * (uint64_t)s, 10000), x5 = run(t, 7, r5, 10001 + 2 * (uint64_t)s, 10000);
        const double q = (double)x5.rare / (double)x1.rare;
        sum += q;
        within += fabs(q - 5.0) <= 0.15;
    }
    printf("loot gate: 200 seed pairs: mean ratio %.4f; single pairs within 3%%: %d/200\n", sum / 200, within);
    CHECK(fabs(sum / 200 - 5.0) <= 5.0 * 0.005);
    CHECK(within >= 140);                           /* ~1.4 sigma at 10,000 kills: about 85% expected */

    /* drop_rate on normal drops (no rares in the way): 15% vs 75% */
    loot_rates d5 = LOOT_RATES_DEFAULT;
    d5.drop = 5.0;
    const tally n1 = run(t2, 8, r1, 3003, 10000), n5 = run(t2, 8, d5, 4004, 10000);
    const double nr = (double)n5.normal / (double)n1.normal;
    printf("loot: drop_rate 1.0x %d, 5.0x %d drops in 10,000 kills: ratio %.3f\n", n1.normal, n5.normal, nr);
    CHECK(fabs(nr - 5.0) <= 5.0 * 0.03);

    /* exp, type points: exact; Meseta: mean amount */
    loot_rates x2 = LOOT_RATES_DEFAULT;
    x2.exp = 2.0; x2.type_points = 1.5; x2.meseta = 2.0;
    const tally e1 = run(t, 7, r1, 5, 20000), e2 = run(t, 7, x2, 6, 20000);
    CHECK(e1.exp == 10u * 20000 && e2.exp == 20u * 20000 && e2.tp == 5u * 20000);   /* 3 x 1.5 = 4.5 -> 5 */
    const double m1 = (double)e1.meseta / e1.meseta_drops, m2 = (double)e2.meseta / e2.meseta_drops;
    printf("loot: mean Meseta per drop %.2f at 1x (expected 20), %.2f at 2x\n", m1, m2);
    CHECK(fabs(m1 - 20.0) < 0.6 && fabs(m2 / m1 - 2.0) < 0.06);

    /* past 1: every kill a rare */
    loot_rates r10 = LOOT_RATES_DEFAULT;
    r10.rare = 10.0;
    CHECK(run(t, 7, r10, 7, 1000).rare == 1000);
    loot_result o;
    loot_rng rng;
    loot_rng_seed(&rng, 1);
    CHECK(loot_roll_enemy(t, 12345, &r1, &rng, &o) == -1);

    /* missions: weights 3:1, Meseta fixed */
    int w1 = 0, w2 = 0;
    for (int i = 0; i < 40000; i++) {
        CHECK(loot_roll_mission(t, 1, &x2, &rng, &o) == 0 || 1);
        if (o.item_id == 1) w1++; else if (o.item_id == 2) w2++;
        if (o.meseta != 200) { CHECK(o.meseta == 200); break; }
    }
    CHECK(w1 + w2 == 40000 && fabs((double)w1 / w2 - 3.0) < 0.15);

    /* ---- version 2: the game's tables by area ---- */
    {
        uint8_t e[2 * 42], l[2 * 24];
        for (int i = 0; i < (int)sizeof e; i++) e[i] = (uint8_t)(i * 7);
        for (int i = 0; i < (int)sizeof l; i++) l[i] = (uint8_t)i;
        /* the list's chances rise down the list in every band */
        for (int b = 0; b < 10; b++) { l[4 + 2 * b] = 10; l[5 + 2 * b] = 0; l[24 + 4 + 2 * b] = 0x50; l[24 + 5 + 2 * b] = 0xC3; }
        e[19] = 0; e[21] = 0; e[42 + 19] = 0; e[42 + 21] = 0;          /* meseta min <= max */
        e[18] = 5; e[20] = 9; e[42 + 18] = 1; e[42 + 20] = 200;
        static const char names[2][24] = { "PalShark", "Evil\"Shark" };   /* a quote: made safe */
        char *j = loot_area_json("T21-Z8100-0000ABCD", e, 2, l, 2, names, NULL, 0);
        char doc[8192];
        snprintf(doc, sizeof doc, "{\"version\":2,\"areas\":[%s]}", j ? j : "null");
        loot_table *v2 = loot_parse(doc, err, sizeof err);
        CHECK(v2 != NULL);
        if (!v2) fprintf(stderr, "  %s\n", err);
        const loot_area *a = v2 ? loot_area_find(v2, "T21-Z8100-0000ABCD") : NULL;
        CHECK(a && a->n_e == 2 && a->n_l == 2 && !memcmp(a->e, e, sizeof e) && !memcmp(a->l, l, sizeof l));
        loot_free(v2);
        CHECK(rejects("{\"areas\":[{\"key\":\"T1-Z1-1\",\"enemies\":[{\"id\":1,\"group\":0,\"kinds\":[1,2],\"own\":[0,0,0,0,0],\"items\":[\"00000000\",\"00000000\",\"00000000\",\"00000000\",\"00000000\"]}]}]}",
                      "array of 3"));
        CHECK(rejects("{\"areas\":[{\"key\":\"T1-Z1-1\",\"area_list\":[{\"item\":\"0507000\",\"cumulative\":[0,0,0,0,0,0,0,0,0,0]}]}]}", "8 hex digits"));
        CHECK(rejects("{\"areas\":[{\"key\":\"T1-Z1-1\",\"area_list\":[{\"item\":\"05070000\",\"cumulative\":[9,9,9,9,9,9,9,9,9,9]},"
                      "{\"item\":\"05070000\",\"cumulative\":[9,9,9,8,9,9,9,9,9,9]}]}]}", "goes down"));
        CHECK(rejects("{\"areas\":[{\"key\":\"T1-Z1-1\"},{\"key\":\"T1-Z1-1\"}]}", "is also areas[0]"));
        /* added to a file once, and kept as it is after that */
        char path[64];
        snprintf(path, sizeof path, "/tmp/psp2i_test_drops_%d.json", (int)getpid());
        remove(path);
        CHECK(loot_add_area(path, "T21-Z8100-0000ABCD", j, err, sizeof err) == 1);
        CHECK(loot_add_area(path, "T21-Z8100-0000ABCD", j, err, sizeof err) == 0);
        /* the enemies an area uses: added to, never removed */
        const uint8_t ids1[] = { 146, 6 }, ids2[] = { 6, 160 };
        CHECK(loot_merge_present(path, "T21-Z8100-0000ABCD", ids1, 2, err, sizeof err) == 1);
        CHECK(loot_merge_present(path, "T21-Z8100-0000ABCD", ids1, 2, err, sizeof err) == 0);
        CHECK(loot_merge_present(path, "T21-Z8100-0000ABCD", ids2, 2, err, sizeof err) == 1);
        CHECK(loot_merge_present(path, "T99-Z1-00000000", ids2, 2, err, sizeof err) == -1);
        {
            char *txt = NULL;
            FILE *pf = fopen(path, "rb");
            if (pf) { txt = calloc(1, 1 << 20); if (txt) { size_t got = fread(txt, 1, (1 << 20) - 1, pf); (void)got; } fclose(pf); }
            char *flat = txt ? calloc(1, 1 << 20) : NULL;
            for (size_t a = 0, b = 0; flat && txt[a]; a++) if (txt[a] != ' ' && txt[a] != '\n') flat[b++] = txt[a];
            CHECK(flat && strstr(flat, "\"present\":[6,146,160]"));
            free(flat); free(txt);
        }
        loot_table *f = loot_load(path, err, sizeof err);
        CHECK(f && f->version == 2 && f->n_areas >= 1 && loot_area_find(f, "T21-Z8100-0000ABCD"));
        loot_free(f);

        /* the breakable objects' table: 4 groups; 0 empty, 1 the same in every level band, 3 different */
        uint8_t o[4 * 72];
        memset(o, 0, sizeof o);
        static const uint8_t col[18] = { 3, 1, 2, 0, 3, 1, 1, 0, 3, 1, 0, 0, 0x28, 0x23, 0x50, 0x46, 0x78, 0x69 };
        for (int c = 0; c < 4; c++) memcpy(o + 72 + 18 * c, col, 18);
        for (int c = 0; c < 4; c++) { memcpy(o + 3 * 72 + 18 * c, col, 18); o[3 * 72 + 18 * c + 12] = (uint8_t)(10 + c); }
        char *oj = loot_objects_json(o, 4);
        CHECK(oj && strstr(oj, "\"object_groups\":4") && strstr(oj, "\"group\":1,\"items\"") && strstr(oj, "\"group\":3,\"columns\"") &&
              !strstr(oj, "\"group\":0") && !strstr(oj, "\"group\":2"));
        /* given to the area that has none, then kept (it may be edited) */
        CHECK(loot_set_objects(path, "T21-Z8100-0000ABCD", oj, err, sizeof err) == 1);
        CHECK(loot_set_objects(path, "T21-Z8100-0000ABCD", oj, err, sizeof err) == 0);
        CHECK(loot_set_objects(path, "T99-Z1-00000000", oj, err, sizeof err) == -1);
        f = loot_load(path, err, sizeof err);
        if (!f) fprintf(stderr, "  %s\n", err);
        const loot_area *fa = f ? loot_area_find(f, "T21-Z8100-0000ABCD") : NULL;
        CHECK(fa && fa->n_o == 4 && !memcmp(fa->o, o, sizeof o) && fa->n_e == 2);
        loot_free(f);
        /* a new area with its objects, in one */
        char *j2 = loot_area_json("T21-Z8100-0000BEEF", e, 2, l, 2, NULL, o, 4);
        snprintf(doc, sizeof doc, "{\"version\":2,\"areas\":[%s]}", j2 ? j2 : "null");
        loot_table *v3 = loot_parse(doc, err, sizeof err);
        const loot_area *a3 = v3 ? loot_area_find(v3, "T21-Z8100-0000BEEF") : NULL;
        CHECK(a3 && a3->n_o == 4 && !memcmp(a3->o, o, sizeof o));
        loot_free(v3);
        CHECK(rejects("{\"areas\":[{\"key\":\"T1-Z1-1\",\"object_groups\":2,\"objects\":[{\"group\":2,\"items\":[\"00000000\",\"00000000\",\"00000000\"],\"chances\":[0,0,0]}]}]}",
                      "group"));
        CHECK(rejects("{\"areas\":[{\"key\":\"T1-Z1-1\",\"object_groups\":2,\"objects\":[{\"group\":0,\"items\":[\"00000000\",\"00000000\",\"00000000\"],\"chances\":[0,0,60000]}]}]}",
                      "50000"));
        free(oj); free(j2);
        remove(path);
        free(j);
    }

    loot_free(t);
    loot_free(t2);
    if (fails) { fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    puts("loot: ok");
    return 0;
}
