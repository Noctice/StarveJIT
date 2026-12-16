/*
** Unit & exhaustive truth-table tests for StarveJIT Round 21B Linux DST Server
** C++ Engine Optimizations (Opts 64A-64D):
**   - Opt 64A: Mandatory Direct-Bridge leaf-C zero-Lua-reentry guards:
**              * sj_dir_setpos_is_leaf_safe (640 truth-table cases covering
**                0x1bb060 OnEntityMoved + 0x129610 CheckActive -> OnPhysicsSleep)
**              * sj_phys_vel_is_leaf_safe_decide (0x1440e0 PhysicsWaker)
**   - Opt 64B: sj_tagset_match_multi (EntityProxy::HasAnyTag / HasAllTags,
**              including exact nq==0 -> 0 semantics & SSE2 boundary lengths)
**   - Opt 64D: 32K slab pool stress test (matching 12,760+ Spawn netvar burst)
**
** Build & run under ASan+UBSan+LSan:
**   gcc -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
**     -fno-omit-frame-pointer -DSTARVEJIT=1 -DSTARVEJIT_OPT_UNIT_TEST=1 \
**     -Ivm/src -Idst dst/sj_dst_opt_linux.c tests/c_api/test_dst_opt_linux_r21.c \
**     -lm -lpthread -o /tmp/test_dst_opt_linux_r21 && /tmp/test_dst_opt_linux_r21
*/

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sj_dst_opt_linux.h"

static void test_opt64a_setpos_leaf_safe_truth_table(void)
{
  const struct {
    float dx, dy, dz;
    int within_one;
  } deltas[] = {
    { 0.0f, 0.0f, 0.0f, 1 },
    { 0.5f, 0.5f, 0.5f, 1 },   /* 0.75 <= 1.0 */
    { 1.0f, 0.0f, 0.0f, 1 },   /* exact boundary 1.0 <= 1.0 (0x1bb152: jbe) */
    { 1.01f, 0.0f, 0.0f, 0 },  /* > 1.0 -> could reach 0x1b3280 */
    { NAN, 0.0f, 0.0f, 0 },    /* NaN -> conservative reject */
  };
  int count = 0;
  size_t di;

  for (di = 0; di < sizeof(deltas) / sizeof(deltas[0]); di++) {
    int reg, slp, par, hph, inb, wnt, flg;
    for (reg = 0; reg <= 1; reg++) {
      for (slp = 0; slp <= 1; slp++) {
        for (par = 0; par <= 1; par++) {
          for (hph = 0; hph <= 1; hph++) {
            for (inb = 0; inb <= 1; inb++) {
              for (wnt = 0; wnt <= 1; wnt++) {
                for (flg = 0; flg <= 1; flg++) {
                  int moved_may_lua = (reg && slp && (par || !deltas[di].within_one));
                  int phys_may_lua  = (hph && inb && !wnt && flg);
                  int expect = (!moved_may_lua && !phys_may_lua) ? 1 : 0;
                  int got = sj_dir_setpos_is_leaf_safe(
                      reg, slp, par, deltas[di].dx, deltas[di].dy, deltas[di].dz,
                      hph, inb, wnt, flg);
                  assert(got == expect);
                  count++;
                }
              }
            }
          }
        }
      }
    }
  }
  assert(count == 640);

  /* Key real-world scenarios: */
  /* 1. Brand-new Spawn entity (reg=0, in_bullet=0) teleporting to (500, 0, -300): SAFE! */
  assert(sj_dir_setpos_is_leaf_safe(0, 1, 0, 500.0f, 0.0f, -300.0f, 1, 0, 1, 1) == 1);
  /* 2. Active moving mob (reg=1, slp=1, d=0.2, in_bullet=1, want=1, flg=1): SAFE! */
  assert(sj_dir_setpos_is_leaf_safe(1, 1, 0, 0.2f, 0.0f, 0.1f, 1, 1, 1, 1) == 1);
  /* 3. Flushed entity teleporting 50 units (reg=1, slp=1, d=50): UNSAFE -> fallback! */
  assert(sj_dir_setpos_is_leaf_safe(1, 1, 0, 50.0f, 0.0f, 0.0f, 1, 1, 1, 1) == 0);
  /* 4. Sleeping physics body in Bullet transitioning to inactive (!want && flg): UNSAFE -> fallback! */
  assert(sj_dir_setpos_is_leaf_safe(1, 1, 0, 0.0f, 0.0f, 0.0f, 1, 1, 0, 1) == 0);
  /* 5. Parented entity (world pos != local pos) while registered & sleep-on: UNSAFE -> fallback! */
  assert(sj_dir_setpos_is_leaf_safe(1, 1, 1, 0.0f, 0.0f, 0.0f, 0, 0, 0, 0) == 0);

  /* PhysicsWaker velocity/damping leaf-C guard (0x1440e4): */
  assert(sj_phys_vel_is_leaf_safe_decide(0, 0) == 1);
  assert(sj_phys_vel_is_leaf_safe_decide(0, 1) == 1);
  assert(sj_phys_vel_is_leaf_safe_decide(1, 0) == 1);
  assert(sj_phys_vel_is_leaf_safe_decide(1, 1) == 0);
}

static void test_opt64b_multitag_match(void)
{
  static const uint32_t sizes[] = { 1u, 3u, 4u, 7u, 8u, 15u, 16u, 17u, 33u };
  uint32_t tags[64];
  uint32_t q[4];
  size_t si;

  /* Empty tagset & empty query exact semantics (0x1afbd2: nq==0 -> false for BOTH!) */
  q[0] = 100u;
  assert(sj_tagset_match_multi(NULL, NULL, q, 1u, 0) == 0);
  assert(sj_tagset_match_multi(NULL, NULL, q, 1u, 1) == 0);
  tags[0] = 100u;
  assert(sj_tagset_match_multi(tags, tags + 1, q, 0u, 0) == 0);
  assert(sj_tagset_match_multi(tags, tags + 1, q, 0u, 1) == 0);
  assert(sj_tagset_match_multi(tags, tags + 1, NULL, 1u, 0) == 0);
  assert(sj_tagset_match_multi(tags, tags + 1, NULL, 1u, 1) == 0);

  for (si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
    uint32_t n = sizes[si], i;
    for (i = 0; i < n; i++)
      tags[i] = 1000u + i * 17u; /* strictly sorted ascending */

    /* HasAnyTag: first, middle, last, none */
    q[0] = 999u; q[1] = tags[0]; q[2] = 777777u;
    assert(sj_tagset_match_multi(tags, tags + n, q, 3u, 0) == 1);
    q[0] = 999u; q[1] = 888u; q[2] = tags[n - 1u];
    assert(sj_tagset_match_multi(tags, tags + n, q, 3u, 0) == 1);
    q[0] = 1u; q[1] = tags[n / 2u];
    assert(sj_tagset_match_multi(tags, tags + n, q, 2u, 0) == 1);
    q[0] = 999u; q[1] = 1001u; q[2] = 999999u;
    assert(sj_tagset_match_multi(tags, tags + n, q, 3u, 0) == 0);

    /* HasAllTags: all present, first miss, middle miss, last miss */
    q[0] = tags[0]; q[1] = tags[n / 2u]; q[2] = tags[n - 1u];
    assert(sj_tagset_match_multi(tags, tags + n, q, 3u, 1) == 1);
    q[0] = 999u; q[1] = tags[0]; q[2] = tags[n - 1u];
    assert(sj_tagset_match_multi(tags, tags + n, q, 3u, 1) == 0);
    q[0] = tags[0]; q[1] = 1001u; q[2] = tags[n - 1u];
    assert(sj_tagset_match_multi(tags, tags + n, q, 3u, 1) == 0);
    q[0] = tags[0]; q[1] = tags[n / 2u]; q[2] = 999999u;
    assert(sj_tagset_match_multi(tags, tags + n, q, 3u, 1) == 0);
  }
}

static void test_opt64d_32k_slab_burst(void)
{
  SjSlabPool pool;
  const uint32_t cap = 32768u;
  void **ptrs = (void **)calloc(cap, sizeof(void *));
  uint32_t i;

  assert(ptrs != NULL);
  sj_slab_init(&pool, 0x40u, cap);
  for (i = 0; i < cap; i++) {
    ptrs[i] = sj_slab_alloc(&pool);
    assert(ptrs[i] != NULL);
    assert(sj_slab_owns(&pool, ptrs[i]) == 1);
    memset(ptrs[i], (int)(i & 0xffu), 0x40u);
  }
  /* All 32,768 netvars fit inside a SINGLE contiguous chunk (nchunks == 1)! */
  assert(pool.nchunks == 1u);

  /* Free in scrambled order and re-allocate 12,760-netvar Spawn burst */
  for (i = 0; i < cap; i++) {
    uint32_t idx = (i * 2654435761u) & (cap - 1u);
    assert(sj_slab_free(&pool, ptrs[idx]) == 1);
    ptrs[idx] = NULL;
  }
  for (i = 0; i < 12760u; i++) {
    ptrs[i] = sj_slab_alloc(&pool);
    assert(ptrs[i] != NULL);
  }
  assert(pool.nchunks == 1u);
  for (i = 0; i < 12760u; i++) {
    assert(sj_slab_free(&pool, ptrs[i]) == 1);
  }
  sj_slab_free_all(&pool);
  free(ptrs);
}

int main(void)
{
  test_opt64a_setpos_leaf_safe_truth_table();
  printf("  [PASS] test_opt64a_setpos_leaf_safe_truth_table (640 + 4 cases)\n");
  test_opt64b_multitag_match();
  printf("  [PASS] test_opt64b_multitag_match\n");
  test_opt64d_32k_slab_burst();
  printf("  [PASS] test_opt64d_32k_slab_burst (32,768 slots + 12,760 burst)\n");
  printf("ALL Round 21B Linux DST opt tests PASSED!\n");
  return 0;
}
