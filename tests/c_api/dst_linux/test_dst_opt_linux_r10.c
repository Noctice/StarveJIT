/*
** Standalone host C unit tests for StarveJIT Linux Server Engine Optimizations
** Round 10 (Opts 42-45):
**   - Opt 42:  Persistent multi-threaded Bullet worker pool (`SjBtPool` create,
**              parallel dispatch, 1 vs 4 thread determinism, futex sleep/wake,
**              clean shutdown), LPT island partitioner (`sj_bt_partition_islands_lpt`),
**              and deterministic narrowphase staged/serial merge
**              (`sj_bt_merge_staged_and_serial_order`)
**   - Opt 43:  Class(Brain) shallow-copy & StateGraphInstance metatable
**              verification (`sj_ev_verify_class_method_decide`)
**   - Opt 44:  Zero-copy SpatialHash::QueryTwoCircles geometry & column-walk
**              (`sj_spatial_lower_bound`, `sj_spatial_cell_in_two_circles`) +
**              single-client unchanged sleep-state push skip
**              (`sj_sleep_unchanged_skip_decide`)
**   - Opt 45:  AutoConstructByQuery O(N log N) bulk OrderedList merge
**              (`sj_conn_ol_bulk_merge`)
*/

#define _GNU_SOURCE
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "sj_dst_opt_linux.h"

static uint32_t g_rng = 0x9e3779b9u;

static uint32_t xorshift32(void)
{
  uint32_t x = g_rng;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  g_rng = x;
  return x;
}

static float randf(float lo, float hi)
{
  return lo + (hi - lo) * ((float)(xorshift32() & 0x00ffffffu) / (float)0x01000000u);
}

/* =========================================================================
** Test 1: Opt 42 — Persistent Worker Pool, Determinism, Futex Sleep/Wake,
**                  LPT Island Partitioning, & Staged/Serial Index Merge
** ========================================================================= */

typedef struct TestCapsulePair {
  float c0[3], u0[3], h0, r0;
  float c1[3], u1[3], h1, r1;
} TestCapsulePair;

typedef struct TestContactOut {
  float normalOnB[3];
  float pointOnB[3];
  float depth;
} TestContactOut;

typedef struct TestNarrowCtx {
  const TestCapsulePair *pairs;
  TestContactOut *out;
  size_t n;
  int seen_by_tid[SJ_BT_POOL_MAX_THREADS];
} TestNarrowCtx;

static void test_narrow_job(int tid, int nthreads, void *vctx)
{
  TestNarrowCtx *ctx = (TestNarrowCtx *)vctx;
  size_t start = (ctx->n * (size_t)tid) / (size_t)nthreads;
  size_t end   = (ctx->n * (size_t)(tid + 1)) / (size_t)nthreads;
  size_t i;

  ctx->seen_by_tid[tid] += (int)(end - start);
  for (i = start; i < end; i++) {
    const TestCapsulePair *p = &ctx->pairs[i];
    sj_bt_capsule_capsule_contact(p->c0, p->u0, p->h0, p->r0,
                                  p->c1, p->u1, p->h1, p->r1,
                                  ctx->out[i].normalOnB,
                                  ctx->out[i].pointOnB,
                                  &ctx->out[i].depth);
  }
}

static void test_opt42_worker_pool_and_determinism(void)
{
  enum { N_PAIRS = 512 };
  TestCapsulePair pairs[N_PAIRS];
  TestContactOut out_1t[N_PAIRS];
  TestContactOut out_4t[N_PAIRS];
  SjBtPool *pool1, *pool4, *pool_clamp;
  TestNarrowCtx ctx;
  int i, iter;

  for (i = 0; i < N_PAIRS; i++) {
    pairs[i].c0[0] = randf(-20.0f, 20.0f);
    pairs[i].c0[1] = randf(0.0f, 3.0f);
    pairs[i].c0[2] = randf(-20.0f, 20.0f);
    pairs[i].u0[0] = 0.0f; pairs[i].u0[1] = 1.0f; pairs[i].u0[2] = 0.0f;
    pairs[i].h0 = randf(0.0f, 1.5f);
    pairs[i].r0 = randf(0.2f, 1.2f);

    pairs[i].c1[0] = pairs[i].c0[0] + randf(-2.0f, 2.0f);
    pairs[i].c1[1] = pairs[i].c0[1] + randf(-1.0f, 1.0f);
    pairs[i].c1[2] = pairs[i].c0[2] + randf(-2.0f, 2.0f);
    pairs[i].u1[0] = 0.0f; pairs[i].u1[1] = 1.0f; pairs[i].u1[2] = 0.0f;
    pairs[i].h1 = randf(0.0f, 1.5f);
    pairs[i].r1 = randf(0.2f, 1.2f);
  }

  /* Verify thread count clamping. */
  pool_clamp = sj_bt_pool_create(0);
  assert(pool_clamp != NULL);
  assert(sj_bt_pool_num_threads(pool_clamp) == 1);
  sj_bt_pool_destroy(pool_clamp);

  pool_clamp = sj_bt_pool_create(99);
  assert(pool_clamp != NULL);
  assert(sj_bt_pool_num_threads(pool_clamp) == SJ_BT_POOL_MAX_THREADS);
  sj_bt_pool_destroy(pool_clamp);

  /* 1-thread baseline run. */
  pool1 = sj_bt_pool_create(1);
  assert(pool1 != NULL && sj_bt_pool_num_threads(pool1) == 1);
  memset(&ctx, 0, sizeof(ctx));
  ctx.pairs = pairs;
  ctx.out = out_1t;
  ctx.n = N_PAIRS;
  sj_bt_pool_run(pool1, test_narrow_job, &ctx);
  assert(ctx.seen_by_tid[0] == N_PAIRS);
  sj_bt_pool_destroy(pool1);

  /* 4-thread persistent pool: 200 rapid dispatches + futex sleep/wake cycles. */
  pool4 = sj_bt_pool_create(4);
  assert(pool4 != NULL && sj_bt_pool_num_threads(pool4) == 4);

  memset(&ctx, 0, sizeof(ctx));
  ctx.pairs = pairs;
  ctx.out = out_4t;
  ctx.n = N_PAIRS;

  for (iter = 0; iter < 200; iter++) {
    memset(out_4t, 0, sizeof(out_4t));
    sj_bt_pool_run(pool4, test_narrow_job, &ctx);
    /* Bit-identical output vs 1-thread run! */
    assert(memcmp(out_1t, out_4t, sizeof(out_1t)) == 0);
    /* Periodically sleep 2ms (> 40us spin window) to force FUTEX_WAIT + FUTEX_WAKE! */
    if (iter == 50 || iter == 120 || iter == 180) {
      struct timespec ts = { 0, 2000000L }; /* 2ms */
      nanosleep(&ts, NULL);
    }
  }

  /* Verify every worker ran exactly 128 * 200 = 25600 items. */
  for (i = 0; i < 4; i++)
    assert(ctx.seen_by_tid[i] == (N_PAIRS / 4) * 200);

  /* Let workers enter futex sleep before destroy to test clean futex-wake shutdown. */
  {
    struct timespec ts = { 0, 2000000L };
    nanosleep(&ts, NULL);
  }
  sj_bt_pool_destroy(pool4);

  /* Test deterministic LPT island partitioning. */
  {
    const int mans[10] = { 1, 20, 5, 15, 2, 18, 12, 8, 3, 16 };
    int w_a[10], w_b[10];
    int loads[4] = { 0, 0, 0, 0 };
    sj_bt_partition_islands_lpt(mans, 10, 4, w_a);
    sj_bt_partition_islands_lpt(mans, 10, 4, w_b);
    assert(memcmp(w_a, w_b, sizeof(w_a)) == 0);
    for (i = 0; i < 10; i++) {
      assert(w_a[i] >= 0 && w_a[i] < 4);
      loads[w_a[i]] += mans[i];
    }
    /* Total = 100 across 4 workers -> well-balanced (each within [20, 30]). */
    for (i = 0; i < 4; i++)
      assert(loads[i] >= 20 && loads[i] <= 30);
  }

  /* Test deterministic ascending pair_idx 2-way merge. */
  {
    const uint32_t staged[5] = { 2, 7, 15, 20, 100 };
    const uint32_t serial[4] = { 0, 5, 16, 99 };
    uint32_t out_idx[9];
    uint8_t out_ser[9];
    size_t n = sj_bt_merge_staged_and_serial_order(staged, 5, serial, 4,
                                                   out_idx, out_ser);
    const uint32_t exp_idx[9] = { 0, 2, 5, 7, 15, 16, 20, 99, 100 };
    const uint8_t  exp_ser[9] = { 1, 0, 1, 0,  0,  1,  0,  1,   0 };
    assert(n == 9);
    assert(memcmp(out_idx, exp_idx, sizeof(exp_idx)) == 0);
    assert(memcmp(out_ser, exp_ser, sizeof(exp_ser)) == 0);
  }

  printf("  [PASS] Opt 42: 4-thread worker pool (determinism + futex wake/shutdown + LPT + merge)\n");
}

/* =========================================================================
** Test 2: Opt 43 — Class(Brain) Shallow-Copy & StateGraphInstance Check
** ========================================================================= */

static void test_opt43_brain_and_sg_class_check(void)
{
  int raw_nil, raw_stk, mt_tbl, mt_self, mt_stk, ev_plain;

  /* Exhaustive 64-entry truth table. */
  for (raw_nil = 0; raw_nil <= 1; raw_nil++) {
    for (raw_stk = 0; raw_stk <= 1; raw_stk++) {
      for (mt_tbl = 0; mt_tbl <= 1; mt_tbl++) {
        for (mt_self = 0; mt_self <= 1; mt_self++) {
          for (mt_stk = 0; mt_stk <= 1; mt_stk++) {
            for (ev_plain = 0; ev_plain <= 1; ev_plain++) {
              int expected = 0;
              if (ev_plain) {
                if (raw_stk)
                  expected = 1;
                else if (raw_nil && mt_tbl && mt_self && mt_stk)
                  expected = 1;
              }
              int got = sj_ev_verify_class_method_decide(
                  raw_nil, raw_stk, mt_tbl, mt_self, mt_stk, ev_plain);
              assert(got == expected);
            }
          }
        }
      }
    }
  }

  /* Realistic DST Class(Brain, ...) scenarios:
     1. Stock Class(Brain, ctor) subclass (PigBrain/SpiderBrain):
        rawget(br, "PushEvent") == nil, mt = PigBrain, PigBrain.__index == PigBrain,
        rawget(PigBrain, "PushEvent") == Brain.PushEvent, plain br.events -> ACCEPT (1). */
  assert(sj_ev_verify_class_method_decide(1, 0, 1, 1, 1, 1) == 1);

  /* 2. Modded Brain subclass overriding PushEvent:
        rawget(ModBrain, "PushEvent") != Brain.PushEvent -> REJECT (0). */
  assert(sj_ev_verify_class_method_decide(1, 0, 1, 1, 0, 1) == 0);

  /* 3. Per-instance custom override br.PushEvent = custom_fn -> REJECT (0). */
  assert(sj_ev_verify_class_method_decide(0, 0, 1, 1, 1, 1) == 0);

  /* 4. Per-instance direct copy of stock Brain.PushEvent -> ACCEPT (1). */
  assert(sj_ev_verify_class_method_decide(0, 1, 0, 0, 0, 1) == 1);

  /* 5. Class with props (__index is a function, not self) -> REJECT (0). */
  assert(sj_ev_verify_class_method_decide(1, 0, 1, 0, 1, 1) == 0);

  /* 6. brain.events has a metatable (custom __index) -> REJECT (0). */
  assert(sj_ev_verify_class_method_decide(1, 0, 1, 1, 1, 0) == 0);

  /* 7. Stock StateGraphInstance & Class(StateGraphInstance) -> ACCEPT (1). */
  assert(sj_ev_verify_class_method_decide(1, 0, 1, 1, 1, 1) == 1);

  /* 8. Modded StateGraphInstance overriding IsListeningForEvent -> REJECT (0). */
  assert(sj_ev_verify_class_method_decide(1, 0, 1, 1, 0, 1) == 0);

  printf("  [PASS] Opt 43: Class(Brain) shallow-copy & StateGraphInstance verification\n");
}

/* =========================================================================
** Test 3: Opt 44 — Zero-Copy QueryTwoCircles & CheckSleepers Skip Kernel
** ========================================================================= */

static int cmp_spatial_cell(const void *pa, const void *pb)
{
  const SjSpatialCell *a = (const SjSpatialCell *)pa;
  const SjSpatialCell *b = (const SjSpatialCell *)pb;
  if (a->cx != b->cx) return (a->cx < b->cx) ? -1 : 1;
  if (a->cz != b->cz) return (a->cz < b->cz) ? -1 : 1;
  return 0;
}

static void test_opt44_checksleepers_spatial(void)
{
  const float cs = 16.0f;
  const float r1 = 64.0f, r2 = 76.8f, pad = 4.0f;
  int trial;

  /* 1. Stationary player at (0, 0):
        Cell (0, 0) -> [0..16]x[0..16], farthest corner dist = sqrt(512) = 22.6 < r1-pad=60 -> SKIP!
        Cell (4, 0) -> [64..80]x[0..16], on annulus [60..80.8] -> INCLUDE!
        Cell (10, 0) -> [160..176]x[0..16], far outside r2+pad=80.8 -> SKIP! */
  assert(sj_spatial_cell_in_two_circles(0, 0, cs, 0.0f, 0.0f, 0.0f, 0.0f, r1, r2, pad) == 0);
  assert(sj_spatial_cell_in_two_circles(4, 0, cs, 0.0f, 0.0f, 0.0f, 0.0f, r1, r2, pad) == 1);
  assert(sj_spatial_cell_in_two_circles(10, 0, cs, 0.0f, 0.0f, 0.0f, 0.0f, r1, r2, pad) == 0);

  /* 2. Differential check: column-wise lower_bound + linear walk vs brute-force scan
        over 100 random sparse spatial grids and moving/stationary player circles. */
  for (trial = 0; trial < 100; trial++) {
    SjSpatialCell cells[128];
    int ncells = 0;
    int visited_col[128], visited_ref[128];
    int i, j;
    float c1x = randf(-100.0f, 100.0f), c1z = randf(-100.0f, 100.0f);
    float c2x = (trial & 1) ? c1x : (c1x + randf(-30.0f, 30.0f));
    float c2z = (trial & 1) ? c1z : (c1z + randf(-30.0f, 30.0f));
    float r1_out = r1 + pad, r2_out = r2 + pad;
    int32_t x1_lo = (int32_t)floorf((c1x - r1_out) / cs);
    int32_t x1_hi = (int32_t)floorf((c1x + r1_out) / cs);
    int32_t z1_lo = (int32_t)floorf((c1z - r1_out) / cs);
    int32_t z1_hi = (int32_t)floorf((c1z + r1_out) / cs);
    int32_t x2_lo = (int32_t)floorf((c2x - r2_out) / cs);
    int32_t x2_hi = (int32_t)floorf((c2x + r2_out) / cs);
    int32_t z2_lo = (int32_t)floorf((c2z - r2_out) / cs);
    int32_t z2_hi = (int32_t)floorf((c2z + r2_out) / cs);
    int32_t min_x = x1_lo < x2_lo ? x1_lo : x2_lo;
    int32_t max_x = x1_hi > x2_hi ? x1_hi : x2_hi;
    int32_t min_z = z1_lo < z2_lo ? z1_lo : z2_lo;
    int32_t max_z = z1_hi > z2_hi ? z1_hi : z2_hi;
    int32_t cx;

    /* Populate unique sorted cells. */
    for (i = 0; i < 128; i++) {
      int32_t rx = (int32_t)(xorshift32() % 25u) - 12;
      int32_t rz = (int32_t)(xorshift32() % 25u) - 12;
      int dup = 0;
      for (j = 0; j < ncells; j++) {
        if (cells[j].cx == rx && cells[j].cz == rz) { dup = 1; break; }
      }
      if (!dup) {
        cells[ncells].cx = rx;
        cells[ncells].cz = rz;
        cells[ncells].begin = (void **)(uintptr_t)0x1000;
        cells[ncells].end = (void **)(uintptr_t)0x1008;
        cells[ncells].cap = (void **)(uintptr_t)0x1008;
        ncells++;
      }
    }
    qsort(cells, (size_t)ncells, sizeof(SjSpatialCell), cmp_spatial_cell);

    memset(visited_col, 0, sizeof(visited_col));
    memset(visited_ref, 0, sizeof(visited_ref));

    /* Reference scan over all cells in grid. */
    for (i = 0; i < ncells; i++) {
      if (sj_spatial_cell_in_two_circles(cells[i].cx, cells[i].cz, cs,
                                         c1x, c1z, c2x, c2z, r1, r2, pad))
        visited_ref[i] = 1;
    }

    /* Opt 44A column-wise lower_bound + linear scan. */
    for (cx = min_x; cx <= max_x; cx++) {
      int in_x1 = (cx >= x1_lo && cx <= x1_hi);
      int in_x2 = (cx >= x2_lo && cx <= x2_hi);
      int32_t col_z_lo, col_z_hi;
      const SjSpatialCell *cell;
      if (!in_x1 && !in_x2) continue;
      if (in_x1 && in_x2) { col_z_lo = min_z; col_z_hi = max_z; }
      else if (in_x1)     { col_z_lo = z1_lo; col_z_hi = z1_hi; }
      else                { col_z_lo = z2_lo; col_z_hi = z2_hi; }

      cell = sj_spatial_lower_bound(cells, cells + ncells, cx, col_z_lo);
      for (; cell < cells + ncells && cell->cx == cx && cell->cz <= col_z_hi; cell++) {
        if (sj_spatial_cell_in_two_circles(cell->cx, cell->cz, cs,
                                           c1x, c1z, c2x, c2z, r1, r2, pad))
          visited_col[cell - cells] += 1;
      }
    }

    /* Every cell visited identically and AT MOST ONCE. */
    for (i = 0; i < ncells; i++)
      assert(visited_col[i] == visited_ref[i]);
  }

  /* 3. Unchanged-state skip decision kernel truth table. */
  {
    int nc, prev, fin, cur;
    for (nc = 0; nc <= 3; nc++) {
      for (prev = 0; prev <= 2; prev++) {
        for (fin = 1; fin <= 4; fin++) {
          for (cur = 0; cur <= 1; cur++) {
            int want_slp = (fin == 1 || fin == 4) ? 1 : 0;
            int exp_skip = (nc == 1 && prev == 0 && want_slp == cur) ? 1 : 0;
            assert(sj_sleep_unchanged_skip_decide(nc, prev, fin, cur) == exp_skip);
          }
        }
      }
    }
  }

  printf("  [PASS] Opt 44: zero-copy QueryTwoCircles column-walk & unchanged-state skip\n");
}

/* =========================================================================
** Test 4: Opt 45 — AutoConstructByQuery Bulk Merge
** ========================================================================= */

typedef struct MockReplica {
  uint32_t key;
  uint32_t tag;
} MockReplica;

static uint32_t mock_rep_get_key(const void *r)
{
  return ((const MockReplica *)r)->key;
}

/* Exact reference model of stock 0x30ed70 per-item OrderedList::Insert. */
static uint32_t ref_ol_insert_one(SjMockLsr **arr, uint32_t n, SjMockLsr *item)
{
  uint32_t key = mock_rep_get_key(item->replica);
  uint32_t lo = 0, hi = n;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    uint32_t mk = mock_rep_get_key(arr[mid]->replica);
    if (mk < key) lo = mid + 1;
    else hi = mid;
  }
  if (lo < n && mock_rep_get_key(arr[lo]->replica) == key)
    return n; /* duplicate ignored */
  if (lo < n)
    memmove(&arr[lo + 1], &arr[lo], (size_t)(n - lo) * sizeof(SjMockLsr *));
  arr[lo] = item;
  return n + 1;
}

static void test_opt45_autoconstruct_bulk_merge(void)
{
  int trial;

  /* 1. Differential fuzz test: 200 random scenarios (including empty, overlaps,
        duplicate keys in new_arr, reverse-sorted, and large >512 heap path). */
  for (trial = 0; trial < 200; trial++) {
    uint32_t n_old = (trial == 0) ? 0u : (trial == 199 ? 600u : (xorshift32() % 120u));
    uint32_t n_new = (trial == 1) ? 0u : (trial == 199 ? 700u : (xorshift32() % 150u));
    uint32_t key_mod = (trial % 5 == 0) ? 40u : 500u; /* force frequent dups every 5th */
    uint32_t max_tot = n_old + n_new + 1u;
    MockReplica *reps = (MockReplica *)calloc(max_tot, sizeof(MockReplica));
    SjMockLsr   *lsrs = (SjMockLsr *)calloc(max_tot, sizeof(SjMockLsr));
    SjMockLsr  **ref_arr = (SjMockLsr **)calloc(max_tot, sizeof(SjMockLsr *));
    SjMockLsr  **old_arr = (SjMockLsr **)calloc(max_tot, sizeof(SjMockLsr *));
    SjMockLsr  **new_arr = (SjMockLsr **)calloc(max_tot, sizeof(SjMockLsr *));
    SjMockLsr  **out_arr = (SjMockLsr **)calloc(max_tot, sizeof(SjMockLsr *));
    uint32_t ref_n = 0, old_n = 0, out_n, i;

    assert(reps && lsrs && ref_arr && old_arr && new_arr && out_arr);

    /* Build sorted unique old_arr using reference insert. */
    for (i = 0; i < n_old; i++) {
      reps[i].key = xorshift32() % key_mod;
      reps[i].tag = i;
      lsrs[i].replica = &reps[i];
      old_n = ref_ol_insert_one(old_arr, old_n, &lsrs[i]);
    }
    memcpy(ref_arr, old_arr, (size_t)old_n * sizeof(SjMockLsr *));
    ref_n = old_n;

    /* Build unsorted new_arr (may have duplicates internally & with old_arr). */
    for (i = 0; i < n_new; i++) {
      uint32_t idx = n_old + i;
      reps[idx].key = (trial == 2) ? (n_new - i) : (xorshift32() % key_mod);
      reps[idx].tag = idx;
      lsrs[idx].replica = &reps[idx];
      new_arr[i] = &lsrs[idx];
      ref_n = ref_ol_insert_one(ref_arr, ref_n, &lsrs[idx]);
    }

    out_n = sj_conn_ol_bulk_merge(old_arr, old_n, new_arr, n_new,
                                  out_arr, mock_rep_get_key);

    assert(out_n == ref_n);
    for (i = 0; i < out_n; i++) {
      /* Exact pointer identity verifies both key order AND first-seen/existing-wins! */
      assert(out_arr[i] == ref_arr[i]);
      if (i > 0)
        assert(mock_rep_get_key(out_arr[i - 1]->replica) <
               mock_rep_get_key(out_arr[i]->replica));
    }

    free(reps);
    free(lsrs);
    free(ref_arr);
    free(old_arr);
    free(new_arr);
    free(out_arr);
  }

  printf("  [PASS] Opt 45: AutoConstructByQuery bulk merge (200 fuzz trials)\n");
}

int main(void)
{
  printf("Running StarveJIT Linux Server Engine Opts Round 10 tests (Opts 42-45)...\n");
  test_opt42_worker_pool_and_determinism();
  test_opt43_brain_and_sg_class_check();
  test_opt44_checksleepers_spatial();
  test_opt45_autoconstruct_bulk_merge();
  printf("ALL ROUND 10 ENGINE OPT TESTS PASSED!\n");
  return 0;
}
