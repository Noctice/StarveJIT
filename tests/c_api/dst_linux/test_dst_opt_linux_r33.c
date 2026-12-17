/* Unit tests for Round 33B (Opt 74E-1/2/3: Map NUM2 Direct-Bridge,
   Entity:Add* no-bailout rehash precheck, Idle-Frame Pre-Fault Reserve Refill). */
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sj_dst_opt_linux.h"

/* =========================================================================
** Opt 74E-1: Map:GetTileCoordsAtPoint & Map:GetTileXYAtPoint NUM2 packing
** ========================================================================= */
static void test_74e1_map_num2_pack(void)
{
  double out[2] = { -1.0, -1.0 };

  /* GetTileCoordsAtPoint float -> double packing (including negative & fractional) */
  sj_map_tile_coords_pack_r33(123.5f, -45.25f, out);
  assert(out[0] == 123.5 && out[1] == -45.25);

  sj_map_tile_coords_pack_r33(0.0f, 511.0f, out);
  assert(out[0] == 0.0 && out[1] == 511.0);

  /* GetTileXYAtPoint int32_t -> double exact integer packing (including extremes) */
  sj_map_tile_xy_pack_r33(0, 0, out);
  assert(out[0] == 0.0 && out[1] == 0.0);

  sj_map_tile_xy_pack_r33(-12, 424, out);
  assert(out[0] == -12.0 && out[1] == 424.0);

  sj_map_tile_xy_pack_r33(INT32_MIN, INT32_MAX, out);
  assert(out[0] == (double)INT32_MIN && out[1] == (double)INT32_MAX);

  printf("  [PASS] test_74e1_map_num2_pack\n");
}

/* =========================================================================
** Opt 74E-2: Entity:Add* no-bailout rehash precheck truth table
** ========================================================================= */
static void test_74e2_addcomp_precheck_rehash(void)
{
  int need_rehash = -1;

  /* 1. Fast no-rehash path: can_norehash=1 -> returns 1, need_rehash=0 */
  assert(sj_dir_addcomp_precheck_r33(1, 0, 1, 1, 1, 1, 1, &need_rehash) == 1);
  assert(need_rehash == 0);
  assert(sj_dir_addcomp_precheck_r33(1, 0, 1, 1, 0, 1, 1, &need_rehash) == 1);
  assert(need_rehash == 0);

  /* 2. Hash-full table with allow_nothrow_rehash=1 -> proceeds (1) with need_rehash=1! */
  assert(sj_dir_addcomp_precheck_r33(1, 0, 1, 0, 1, 1, 1, &need_rehash) == 1);
  assert(need_rehash == 1);

  /* 3. Hash-full table with allow_nothrow_rehash=0 (Opt 74E kill-switch) -> bails (0) */
  assert(sj_dir_addcomp_precheck_r33(1, 0, 1, 0, 0, 1, 1, &need_rehash) == 0);
  assert(need_rehash == 0);

  /* 4. Any broken invariant STILL bails cleanly even when allow_nothrow_rehash=1! */
  assert(sj_dir_addcomp_precheck_r33(0, 0, 1, 0, 1, 1, 1, &need_rehash) == 0 && need_rehash == 0);
  assert(sj_dir_addcomp_precheck_r33(1, 1, 1, 0, 1, 1, 1, &need_rehash) == 0 && need_rehash == 0);
  assert(sj_dir_addcomp_precheck_r33(1, 0, 0, 0, 1, 1, 1, &need_rehash) == 0 && need_rehash == 0);
  assert(sj_dir_addcomp_precheck_r33(1, 0, 1, 0, 1, 0, 1, &need_rehash) == 0 && need_rehash == 0);
  assert(sj_dir_addcomp_precheck_r33(1, 0, 1, 0, 1, 1, 0, &need_rehash) == 0 && need_rehash == 0);

  /* 5. NULL out_need_rehash pointer is safe */
  assert(sj_dir_addcomp_precheck_r33(1, 0, 1, 0, 1, 1, 1, NULL) == 1);

  printf("  [PASS] test_74e2_addcomp_precheck_rehash\n");
}

/* =========================================================================
** Opt 74E-3: Idle-Frame Pre-Fault Reserve Refill Gate
** ========================================================================= */
static void test_74e3_idle_prefault_gate(void)
{
  const uint64_t k_max_ns = 8000000ULL; /* 8 ms */
  const uint32_t k_cadence = 30u;

  /* 1. Kill-switch disabled -> never runs */
  assert(sj_idle_prefault_should_run_r33(0, 100000ULL, 100u, 0, k_max_ns, k_cadence) == 0);
  assert(sj_idle_prefault_should_run_r33(0, 100000ULL, 100u, 1, k_max_ns, k_cadence) == 0);

  /* 2. Heavy frame (>= 8ms) -> never runs (even on first frame or after 30 frames!) */
  assert(sj_idle_prefault_should_run_r33(1, 8000000ULL, 0u, 0, k_max_ns, k_cadence) == 0);
  assert(sj_idle_prefault_should_run_r33(1, 12000000ULL, 60u, 1, k_max_ns, k_cadence) == 0);

  /* 3. First idle frame (init_done == 0, elapsed < 8ms) -> runs immediately for warmup! */
  assert(sj_idle_prefault_should_run_r33(1, 2000000ULL, 1u, 0, k_max_ns, k_cadence) == 1);

  /* 4. Steady-state rate limiting (init_done == 1): skips frames 0..29, fires on 30+ */
  assert(sj_idle_prefault_should_run_r33(1, 1500000ULL, 0u, 1, k_max_ns, k_cadence) == 0);
  assert(sj_idle_prefault_should_run_r33(1, 1500000ULL, 29u, 1, k_max_ns, k_cadence) == 0);
  assert(sj_idle_prefault_should_run_r33(1, 7999999ULL, 30u, 1, k_max_ns, k_cadence) == 1);
  assert(sj_idle_prefault_should_run_r33(1, 500000ULL, 45u, 1, k_max_ns, k_cadence) == 1);

  printf("  [PASS] test_74e3_idle_prefault_gate\n");
}

int main(void)
{
  printf("Running Round 33B Linux Server C++ engine unit tests...\n");
  test_74e1_map_num2_pack();
  test_74e2_addcomp_precheck_rehash();
  test_74e3_idle_prefault_gate();
  printf("ALL Round 33B tests PASSED!\n");
  return 0;
}
