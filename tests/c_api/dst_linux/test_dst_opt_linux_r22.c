#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STARVEJIT_OPT_UNIT_TEST 1
#include "sj_dst_opt_linux.h"

static int g_fails = 0;

#define CHECK(cond, msg) do { \
  if (!(cond)) { \
    fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
    g_fails++; \
  } \
} while (0)

/* 1. Opt 64A-Fix: Exhaustive 16-entry truth table for sj_phys_sleep_skip_mode_decide */
static void test_phys_sleep_skip_mode(void)
{
  int b, d, f, e;
  int total = 0;
  for (b = 0; b <= 1; b++) {
    for (d = 0; d <= 1; d++) {
      for (f = 0; f <= 1; f++) {
        for (e = 0; e <= 1; e++) {
          int got = sj_phys_sleep_skip_mode_decide(b, d, f, e);
          int exp;
          if (!b && !d)
            exp = 0;
          else if (e)
            exp = 1;
          else if (f)
            exp = 2;
          else
            exp = 3;
          CHECK(got == exp, "sj_phys_sleep_skip_mode_decide truth-table mismatch");
          total++;
        }
      }
    }
  }
  CHECK(total == 16, "expected 16 truth-table cases");
}

/* 2. Opt 65A-1: Self-verifying O(1) cAnimManager::FindBuild index cache */
static void test_anim_find_build_lookup(void)
{
  enum { N_BUILDS = 200 };
  uint8_t vec[N_BUILDS * 24];
  SjBuildIdxCache cache;
  int found = 0;
  uint32_t i;

  memset(&cache, 0, sizeof(cache));
  memset(vec, 0, sizeof(vec));

  /* Empty / NULL checks */
  CHECK(sj_anim_find_build_lookup(NULL, NULL, 123u, &cache, &found) == NULL && !found,
        "NULL build vector must return not-found");
  CHECK(sj_anim_find_build_lookup(vec, vec, 123u, &cache, &found) == NULL && !found,
        "empty build vector must return not-found");

  /* Populate sorted 24B entries: +0x00 hash, +0x10 build_ptr */
  for (i = 0; i < N_BUILDS; i++) {
    uint32_t h = (i + 1u) * 10007u;
    void *ptr = (void *)(uintptr_t)(0x100000UL + (uintptr_t)i * 64UL);
    memcpy(vec + i * 24u + 0u, &h, sizeof(h));
    memcpy(vec + i * 24u + 16u, &ptr, sizeof(ptr));
  }

  /* Pass 1: cold cache (binary search populates cache), Pass 2: hot O(1) cache hits */
  for (int pass = 0; pass < 2; pass++) {
    for (i = 0; i < N_BUILDS; i++) {
      uint32_t h = (i + 1u) * 10007u;
      void *exp = (void *)(uintptr_t)(0x100000UL + (uintptr_t)i * 64UL);
      void *got = sj_anim_find_build_lookup(vec, vec + sizeof(vec), h, &cache, &found);
      CHECK(found == 1 && got == exp, "FindBuild hit mismatch");
    }
    /* Missing keys: below min, between entries, above max */
    CHECK(sj_anim_find_build_lookup(vec, vec + sizeof(vec), 1u, &cache, &found) == NULL && !found,
          "FindBuild below-min miss");
    CHECK(sj_anim_find_build_lookup(vec, vec + sizeof(vec), 10008u, &cache, &found) == NULL && !found,
          "FindBuild between-keys miss");
    CHECK(sj_anim_find_build_lookup(vec, vec + sizeof(vec), 0xffffffffu, &cache, &found) == NULL && !found,
          "FindBuild above-max miss");
  }

  /* Live mutation safety (mod reload / in-place pointer update / vector shrink):
     Update entry 42's build pointer in-place WITHOUT clearing cache! */
  {
    void *new_ptr = (void *)(uintptr_t)0xdeadbeef00UL;
    uint32_t h42 = 43u * 10007u;
    memcpy(vec + 42u * 24u + 16u, &new_ptr, sizeof(new_ptr));
    void *got = sj_anim_find_build_lookup(vec, vec + sizeof(vec), h42, &cache, &found);
    CHECK(found == 1 && got == new_ptr, "FindBuild must return live updated pointer");
  }
  /* Shrink vector so cached index 150 is now out of bounds! */
  {
    uint32_t h150 = 151u * 10007u;
    void *got = sj_anim_find_build_lookup(vec, vec + 100u * 24u, h150, &cache, &found);
    CHECK(found == 0 && got == NULL, "FindBuild shrunk vector must not read OOB");
  }
  /* Shift entries (insert new smallest key at index 0) -> stale cached index must self-heal! */
  {
    uint8_t vec2[(N_BUILDS + 1) * 24];
    uint32_t h0 = 7u;
    void *p0 = (void *)(uintptr_t)0x555500UL;
    memset(vec2, 0, sizeof(vec2));
    memcpy(vec2 + 0u, &h0, sizeof(h0));
    memcpy(vec2 + 16u, &p0, sizeof(p0));
    memcpy(vec2 + 24u, vec, sizeof(vec));
    uint32_t h10 = 11u * 10007u;
    void *exp10 = (void *)(uintptr_t)(0x100000UL + 10UL * 64UL);
    void *got = sj_anim_find_build_lookup(vec2, vec2 + sizeof(vec2), h10, &cache, &found);
    CHECK(found == 1 && got == exp10, "FindBuild shifted vector must self-heal");
  }
}

/* 3. Opt 65A-2: Self-verifying O(1) cAnimManager::FindAnim index cache & all 9 facings */
static void test_anim_find_anim_lookup(void)
{
  static const uint8_t k_exp_off[9] = {
    0x30u, 0x18u, 0x10u, 0x38u, 0x28u, 0x20u, 0x48u, 0x40u, 0x30u
  };
  enum { N_BANKS = 32, N_ANIMS = 16 };
  uint8_t banks[N_BANKS * 40];
  uint8_t anims[N_BANKS][N_ANIMS * 80];
  SjAnimIdxCache cache;
  int found = 0;
  uint32_t b, a, f;

  memset(&cache, 0, sizeof(cache));
  memset(banks, 0, sizeof(banks));
  memset(anims, 0, sizeof(anims));

  for (b = 0; b < N_BANKS; b++) {
    uint32_t bh = (b + 1u) * 5003u;
    uint8_t *ab = anims[b];
    uint8_t *ae = anims[b] + sizeof(anims[b]);
    memcpy(banks + b * 40u + 0x00u, &bh, sizeof(bh));
    memcpy(banks + b * 40u + 0x10u, &ab, sizeof(ab));
    memcpy(banks + b * 40u + 0x18u, &ae, sizeof(ae));
    for (a = 0; a < N_ANIMS; a++) {
      uint32_t ah = (a + 1u) * 997u;
      memcpy(anims[b] + a * 80u + 0x00u, &ah, sizeof(ah));
      for (f = 0; f < 9u; f++) {
        void *p = (void *)(uintptr_t)(0x200000UL + ((uintptr_t)b << 12) +
                                      ((uintptr_t)a << 6) + (uintptr_t)k_exp_off[f]);
        memcpy(anims[b] + a * 80u + k_exp_off[f], &p, sizeof(p));
      }
    }
  }

  /* Verify all 9 facings on both cold and hot cache passes */
  for (int pass = 0; pass < 2; pass++) {
    for (b = 0; b < N_BANKS; b++) {
      uint32_t bh = (b + 1u) * 5003u;
      for (a = 0; a < N_ANIMS; a++) {
        uint32_t ah = (a + 1u) * 997u;
        for (f = 0; f < 9u; f++) {
          void *exp = (void *)(uintptr_t)(0x200000UL + ((uintptr_t)b << 12) +
                                          ((uintptr_t)a << 6) + (uintptr_t)k_exp_off[f]);
          void *got = sj_anim_find_anim_lookup(banks, banks + sizeof(banks),
                                               bh, ah, f, &cache, &found);
          CHECK(found == 1 && got == exp, "FindAnim facing pointer mismatch");
        }
      }
    }
  }

  /* Out-of-range facing (>= 9) must return found=0 (clean stock fallback) */
  CHECK(sj_anim_find_anim_lookup(banks, banks + sizeof(banks),
                                 5003u, 997u, 9u, &cache, &found) == NULL && !found,
        "FindAnim facing==9 must return not-found");

  /* Missing bank / missing anim must return found=0 */
  CHECK(sj_anim_find_anim_lookup(banks, banks + sizeof(banks),
                                 999999u, 997u, 0u, &cache, &found) == NULL && !found,
        "FindAnim missing bank must return not-found");
  CHECK(sj_anim_find_anim_lookup(banks, banks + sizeof(banks),
                                 5003u, 888888u, 0u, &cache, &found) == NULL && !found,
        "FindAnim missing anim must return not-found");

  /* Found anim whose facing slot is NULL must still report found=1, ptr=NULL */
  {
    void *nullp = NULL;
    memcpy(anims[3] + 5u * 80u + 0x18u, &nullp, sizeof(nullp)); /* facing=1 */
    void *got = sj_anim_find_anim_lookup(banks, banks + sizeof(banks),
                                         4u * 5003u, 6u * 997u, 1u, &cache, &found);
    CHECK(found == 1 && got == NULL, "FindAnim NULL facing ptr must keep found==1");
  }

  /* Shrunk banks vector must never read OOB */
  {
    void *got = sj_anim_find_anim_lookup(banks, banks + 5u * 40u,
                                         20u * 5003u, 6u * 997u, 0u, &cache, &found);
    CHECK(found == 0 && got == NULL, "FindAnim shrunk banks must return not-found");
  }
}

/* 4. Opt 65C: Exact FindEntities_Registered reg_tag_id double -> uint16 coercion */
static void test_find_ent_reg_id(void)
{
  CHECK(sj_find_ent_reg_id_from_double(-1.0) == 0xffffu, "neg -> 0xffff");
  CHECK(sj_find_ent_reg_id_from_double(-0.0001) == 0xffffu, "tiny neg -> 0xffff");
  CHECK(sj_find_ent_reg_id_from_double(0.0) == 0u, "0.0 -> 0");
  CHECK(sj_find_ent_reg_id_from_double(1.9) == 1u, "1.9 -> 1");
  CHECK(sj_find_ent_reg_id_from_double(42.0) == 42u, "42.0 -> 42");
  CHECK(sj_find_ent_reg_id_from_double(65534.0) == 65534u, "65534.0 -> 65534");
  CHECK(sj_find_ent_reg_id_from_double(65534.9) == 65534u, "65534.9 -> 65534");
  CHECK(sj_find_ent_reg_id_from_double(65535.0) == 0xffffu, "65535.0 -> 0xffff");
  CHECK(sj_find_ent_reg_id_from_double(1e9) == 0xffffu, "1e9 -> 0xffff");
  CHECK(sj_find_ent_reg_id_from_double(NAN) == 0xffffu, "NaN -> 0xffff");
  CHECK(sj_find_ent_reg_id_from_double(INFINITY) == 0xffffu, "+Inf -> 0xffff");
  CHECK(sj_find_ent_reg_id_from_double(-INFINITY) == 0xffffu, "-Inf -> 0xffff");
}

/* 5. Opt 65D: Exact Pathfinder:IsClear option StringHash -> flags[0..5] mapping */
/* A definite negative may avoid the host only when even the host's
** timestamp writes would leave memory unchanged. */
static void test_registered_query_empty(void)
{
  uint8_t entities[3][0x200] = {{0}};
  void *a[] = {entities[0], entities[1]};
  void *b[] = {entities[2]};
  SjSpatialCell c[] = {
    {-2,-1,b,b+1,b+1}, {-1,-2,b,b+1,b+1}, {-1,-1,a,a+2,a+2},
    {-1,2,b,b+1,b+1},  {0,-3,b,b+1,b+1},  {0,0,b,b+1,b+1},
    {2,0,b,b+1,b+1}
  };
  float pos[] = {-1.0f, 0.0f, -1.0f};
  uint16_t key = 0x8017;
  uint8_t old[sizeof entities];
  unsigned i;
#define EMPTY_QUERY(r) sj_registered_query_empty(c, c+7, 10.0f, pos, r, 23, 17)
  memset(entities[0] + 0x100, 0xff, 16);
  memset(entities[1] + 0x100, 0xff, 16);
  memcpy(entities[0] + 0x10e, &key, 2);
  memcpy(entities[1] + 0x100, &key, 2);
  entities[0][0x11f] = entities[1][0x111] = 17;
  for (i = 0; i < 2; ++i)
    memcpy(entities[i] + 0x1e8, pos, sizeof pos);
  memcpy(old, entities, sizeof entities);
  CHECK(EMPTY_QUERY(0.0f), "zero-radius current negatives, first and last slot");
  CHECK(!EMPTY_QUERY(2.0f), "uncached next column triggers host");
  CHECK(EMPTY_QUERY(1.0f), "uncached outside sphere");
  entities[2][0x1f4] = 1;
  CHECK(EMPTY_QUERY(2.0f), "retired uncached entry ignored");
  entities[2][0x1f4] = 0;
  entities[0][0x11e] = 1;
  CHECK(!EMPTY_QUERY(0.0f), "positive answer goes to stock sort");
  entities[0][0x11e] = 0;
  entities[1][0x111] = 16;
  CHECK(!EMPTY_QUERY(0.0f), "timestamp refresh required");
  entities[1][0x111] = 17;
  CHECK(!memcmp(old, entities, sizeof entities), "probe is read only");
  memcpy(entities[0] + 0x100, &key, 2);
  entities[0][0x110] = 1;
  entities[0][0x111] = 17;
  CHECK(!EMPTY_QUERY(0.0f), "earliest duplicate ID wins");
  CHECK(!EMPTY_QUERY(INFINITY) && !EMPTY_QUERY(NAN) && !EMPTY_QUERY(-1),
        "invalid query goes to host");
  CHECK(!sj_registered_query_empty(c, c+7, 10.0f, pos, 0, 0x7fff, 0),
        "sentinel ID cannot match an empty slot");
#undef EMPTY_QUERY
}

static void test_pathfinder_opt_slots(void)
{
  CHECK(sj_pathfinder_opt_hash_to_slot(sj_string_hash_fast("ignorecreep")) == 0,
        "ignorecreep -> slot 0");
  CHECK(sj_pathfinder_opt_hash_to_slot(sj_string_hash_fast("ignorewalls")) == 1,
        "ignorewalls -> slot 1");
  CHECK(sj_pathfinder_opt_hash_to_slot(sj_string_hash_fast("allowocean")) == 2,
        "allowocean -> slot 2");
  CHECK(sj_pathfinder_opt_hash_to_slot(0x9390a778u) == 3, "0x9390a778 -> slot 3");
  CHECK(sj_pathfinder_opt_hash_to_slot(sj_string_hash_fast("ignoreland")) == 4,
        "ignoreland -> slot 4");
  CHECK(sj_pathfinder_opt_hash_to_slot(0x5784f61fu) == 5, "0x5784f61f -> slot 5");
  CHECK(sj_pathfinder_opt_hash_to_slot(0u) == -1, "0 -> -1");
  CHECK(sj_pathfinder_opt_hash_to_slot(0xffffffffu) == -1, "0xffffffff -> -1");
  CHECK(sj_pathfinder_opt_hash_to_slot(sj_string_hash_fast("unknown_opt")) == -1,
        "unknown_opt -> -1");
}

int main(void)
{
  test_phys_sleep_skip_mode();
  test_anim_find_build_lookup();
  test_anim_find_anim_lookup();
  test_find_ent_reg_id();
  test_registered_query_empty();
  test_pathfinder_opt_slots();

  if (g_fails == 0) {
    printf("PASS: test_dst_opt_linux_r22 (Opt 64A-Fix + Opts 65A-65D: all assertions passed)\n");
    return 0;
  }
  fprintf(stderr, "FAIL: test_dst_opt_linux_r22 (%d failures)\n", g_fails);
  return 1;
}
