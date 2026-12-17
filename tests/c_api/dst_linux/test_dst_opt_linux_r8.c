/*
** Standalone host C unit tests for StarveJIT Linux Server Engine Optimizations
** Round 8 (Opts 33-36):
**   - Opt 33: Heavy-frame adaptive OnEntityWake deferral (`sj_wake_fifo_on_wake_ex`)
**             & WallUpdate drain frame-cap with no-starvation guarantee
**             (`sj_wake_drain_should_stop`)
**   - Opt 34A: ReplicaManager OrderedList O(N) memmove/compaction/merge-dedup/bsearch
**              kernels (`sj_ol_remove_at_index_raw`, `sj_ol_compact_keep_mask`,
**              `sj_ol_merge_sorted_dedup`, `sj_ol_find_ptr`)
**   - Opt 34C: Fast `net_ushortarray:set` memcmp equality kernel (`sj_ushort_vec_diff`)
**   - Opt 35:  Exact Klei `AnimState::SetAddColour` / `SetMultColour` RGBA packing
**              kernel (`sj_anim_pack_rgba`) including negative, >1, NaN, +-Inf, -0.0
*/

#define _GNU_SOURCE
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sj_dst_opt_linux.h"

static uint32_t g_rng = 0x8b4e29d1u;

static uint32_t xorshift32(void)
{
  uint32_t x = g_rng;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  g_rng = x;
  return x;
}

/* =========================================================================
** Test 1: Opt 33 — Heavy-Frame Adaptive OnEntityWake Deferral & Drain Cap
** ========================================================================= */
static void test_opt33_wake_heavy_defer(void)
{
  SjWakeFifo q;
  int sim_dummy = 0;
  uint32_t g, popped;
  const uint64_t heavy_ns = (uint64_t)SJ_WAKE_HEAVY_MS_DEFAULT * 1000000ULL;
  const uint64_t drain_cap = 3000000ULL;
  const uint64_t frame_cap = (uint64_t)SJ_WAKE_DRAIN_CAP_MS_DEFAULT * 1000000ULL;

  assert(SJ_WAKE_HEAVY_MS_DEFAULT == 12);
  assert(SJ_WAKE_DRAIN_CAP_MS_DEFAULT == 20);

  sj_wake_fifo_init(&q, SJ_WAKE_BUDGET_DEFAULT);
  sj_wake_fifo_on_frame_begin(&q, &sim_dummy);

  /* 1. Light frame (< 12ms): first 40 wake synchronously (rc == 0), 41..50 deferred (rc == 1). */
  for (g = 1; g <= 40; g++) {
    int rc = sj_wake_fifo_on_wake_ex(&q, &sim_dummy, g, 1, 0,
                                     5000000ULL, heavy_ns);
    assert(rc == 0);
    assert(!sj_wake_fifo_contains(&q, g));
  }
  assert(q.wakes_this_frame == 40);
  for (g = 41; g <= 50; g++) {
    int rc = sj_wake_fifo_on_wake_ex(&q, &sim_dummy, g, 1, 0,
                                     5000000ULL, heavy_ns);
    assert(rc == 1);
    assert(sj_wake_fifo_contains(&q, g));
  }

  /* 2. Heavy frame (>= 12ms, e.g., SpawnPrefab Frame 0 at 52ms):
     even with wakes_this_frame == 0, ALL non-exempt entities defer immediately (rc == 1)! */
  sj_wake_fifo_clear(&q);
  sj_wake_fifo_on_frame_begin(&q, &sim_dummy);
  assert(q.wakes_this_frame == 0);
  for (g = 100; g < 160; g++) {
    int rc = sj_wake_fifo_on_wake_ex(&q, &sim_dummy, g, 1, 0,
                                     52000000ULL, heavy_ns);
    assert(rc == 1);
    assert(sj_wake_fifo_contains(&q, g));
  }
  assert(q.wakes_this_frame == 0);

  /* Boundary check: exact threshold (12,000,000 ns) defers (1); 11,999,999 ns wakes (0). */
  assert(sj_wake_fifo_on_wake_ex(&q, &sim_dummy, 200, 1, 0,
                                 heavy_ns, heavy_ns) == 1);
  assert(sj_wake_fifo_contains(&q, 200));
  assert(sj_wake_fifo_on_wake_ex(&q, &sim_dummy, 201, 1, 0,
                                 heavy_ns - 1ULL, heavy_ns) == 0);
  assert(!sj_wake_fifo_contains(&q, 201));

  /* 3. Exempt entity (player / world / FX) STILL wakes immediately (rc == 0) on heavy frame,
     AND cancels any stale queued entry for the same GUID. */
  assert(sj_wake_fifo_contains(&q, 105));
  assert(sj_wake_fifo_on_wake_ex(&q, &sim_dummy, 105, 1, 1,
                                 80000000ULL, heavy_ns) == 0);
  assert(!sj_wake_fifo_contains(&q, 105));

  /* 4. Non-playing sim (load/save/shutdown) wakes immediately (rc == 0) even on heavy frame. */
  assert(sj_wake_fifo_contains(&q, 106));
  assert(sj_wake_fifo_on_wake_ex(&q, &sim_dummy, 106, 0, 0,
                                 80000000ULL, heavy_ns) == 0);
  assert(!sj_wake_fifo_contains(&q, 106));

  /* 5. heavy_defer_ns == 0 disables heavy deferral (falls back to normal budget, rc == 0). */
  sj_wake_fifo_clear(&q);
  sj_wake_fifo_on_frame_begin(&q, &sim_dummy);
  assert(sj_wake_fifo_on_wake_ex(&q, &sim_dummy, 300, 1, 0,
                                 99000000ULL, 0ULL) == 0);
  assert(q.wakes_this_frame == 1);

  /* 6. Verify FIFO ordering of heavy-deferred wakes after drain. */
  sj_wake_fifo_clear(&q);
  sj_wake_fifo_on_frame_begin(&q, &sim_dummy);
  for (g = 1; g <= 10; g++)
    assert(sj_wake_fifo_on_wake_ex(&q, &sim_dummy, g, 1, 0,
                                   25000000ULL, heavy_ns) == 1);
  for (g = 1; g <= 10; g++) {
    assert(sj_wake_fifo_pop(&q, &popped) == 1);
    assert(popped == g);
  }
  assert(sj_wake_fifo_pop(&q, &popped) == 0);

  /* 7. Drain frame-cap & anti-starvation guarantee (`sj_wake_drain_should_stop`). */
  /* drained == 0: MUST NEVER stop, even when both caps are hugely exceeded! */
  assert(sj_wake_drain_should_stop(0, 50000000ULL, drain_cap,
                                   100000000ULL, frame_cap) == 0);
  assert(sj_wake_drain_should_stop(0, drain_cap, drain_cap,
                                   frame_cap, frame_cap) == 0);

  /* drained >= 1: stops when drain_elapsed_ns >= drain_cap OR frame_elapsed_ns >= frame_cap. */
  assert(sj_wake_drain_should_stop(1, drain_cap - 1ULL, drain_cap,
                                   frame_cap - 1ULL, frame_cap) == 0);
  assert(sj_wake_drain_should_stop(1, drain_cap, drain_cap,
                                   5000000ULL, frame_cap) == 1);
  assert(sj_wake_drain_should_stop(1, 500000ULL, drain_cap,
                                   frame_cap, frame_cap) == 1);
  assert(sj_wake_drain_should_stop(10, 500000ULL, drain_cap,
                                   frame_cap + 1000ULL, frame_cap) == 1);
  /* frame_cap_ns == 0 disables frame cap (only drain_cap applies). */
  assert(sj_wake_drain_should_stop(1, 500000ULL, drain_cap,
                                   90000000ULL, 0ULL) == 0);
  assert(sj_wake_drain_should_stop(1, drain_cap, drain_cap,
                                   90000000ULL, 0ULL) == 1);

  sj_wake_fifo_free(&q);
  printf("  [PASS] Opt 33: heavy-frame adaptive OnEntityWake deferral & drain cap\n");
}

/* =========================================================================
** Test 2: Opt 34A — ReplicaManager OrderedList O(N) Bulk Kernels
** ========================================================================= */
static int cmp_uintptr(const void *a, const void *b)
{
  uintptr_t pa = (uintptr_t)*(void *const *)a;
  uintptr_t pb = (uintptr_t)*(void *const *)b;
  if (pa < pb) return -1;
  if (pa > pb) return 1;
  return 0;
}

static void test_opt34a_ordered_list_kernels(void)
{
  /* 1. sj_ol_remove_at_index_raw: front, middle, back, single, empty, stress. */
  {
    SjOrderedPair arr[64];
    SjOrderedPair ref[64];
    uint32_t sz = 0, ref_sz = 0;
    uint32_t i, step;

    /* Empty / OOB safety */
    sj_ol_remove_at_index_raw(arr, &sz, 0);
    assert(sz == 0);

    /* Single element */
    arr[0].key = (void *)(uintptr_t)0x1000;
    arr[0].val = (void *)(uintptr_t)0x1000;
    sz = 1;
    sj_ol_remove_at_index_raw(arr, &sz, 0);
    assert(sz == 0);

    /* Randomized 64-element removals vs scalar shift reference */
    sz = ref_sz = 64;
    for (i = 0; i < 64; i++) {
      void *p = (void *)(uintptr_t)(0x10000 + i * 0x310);
      arr[i].key = ref[i].key = p;
      arr[i].val = ref[i].val = p;
    }
    for (step = 0; step < 64; step++) {
      uint32_t idx;
      if (step == 0) idx = 0;
      else if (step == 1) idx = sz - 1;
      else idx = xorshift32() % sz;

      sj_ol_remove_at_index_raw(arr, &sz, idx);
      for (i = idx; i + 1 < ref_sz; i++) ref[i] = ref[i + 1];
      ref_sz--;
      assert(sz == ref_sz);
      for (i = 0; i < sz; i++) {
        assert(arr[i].key == ref[i].key);
        assert(arr[i].val == ref[i].val);
      }
    }
    assert(sz == 0);
  }

  /* 2. sj_ol_compact_keep_mask: keep all, remove all, alternating, 2000 burst. */
  {
    enum { N = 2000 };
    SjOrderedPair arr[N];
    uint8_t flags[N];
    uint32_t i, kept;

    /* Keep all */
    for (i = 0; i < N; i++) {
      arr[i].key = arr[i].val = (void *)(uintptr_t)(0x20000 + i * 16);
      flags[i] = 0;
    }
    kept = sj_ol_compact_keep_mask(arr, N, flags);
    assert(kept == N);
    for (i = 0; i < N; i++)
      assert(arr[i].key == (void *)(uintptr_t)(0x20000 + i * 16));

    /* Remove all */
    memset(flags, 1, N);
    kept = sj_ol_compact_keep_mask(arr, N, flags);
    assert(kept == 0);

    /* Remove first 1640 (exact SpawnPrefab burst pattern!), keep tail 360 */
    for (i = 0; i < N; i++) {
      arr[i].key = arr[i].val = (void *)(uintptr_t)(0x20000 + i * 16);
      flags[i] = (i < 1640) ? 1 : 0;
    }
    kept = sj_ol_compact_keep_mask(arr, N, flags);
    assert(kept == 360);
    for (i = 0; i < 360; i++)
      assert(arr[i].key == (void *)(uintptr_t)(0x20000 + (1640 + i) * 16));

    /* Alternating even removed, odd kept */
    for (i = 0; i < N; i++) {
      arr[i].key = arr[i].val = (void *)(uintptr_t)(0x20000 + i * 16);
      flags[i] = (uint8_t)((i & 1u) == 0u);
    }
    kept = sj_ol_compact_keep_mask(arr, N, flags);
    assert(kept == N / 2);
    for (i = 0; i < kept; i++)
      assert(arr[i].key == (void *)(uintptr_t)(0x20000 + (2 * i + 1) * 16));
  }

  /* 3. sj_ol_merge_sorted_dedup + sj_ol_find_ptr: empty, overlap, dupes, 2000+2000. */
  {
    enum { NA = 2000, NB = 2500 };
    SjOrderedPair a[NA];
    void *b[NB];
    SjOrderedPair out[NA + NB];
    uint32_t i, n_out;

    /* Empty + empty */
    assert(sj_ol_merge_sorted_dedup(a, 0, b, 0, out) == 0);
    assert(sj_ol_find_ptr(out, 0, (void *)(uintptr_t)0x100) == 0);

    /* Build sorted A (even multiples of 16) and B (random mix with duplicates
       and overlapping elements from A) */
    for (i = 0; i < NA; i++) {
      void *p = (void *)(uintptr_t)(0x100000 + (uintptr_t)(i * 2) * 16);
      a[i].key = a[i].val = p;
    }
    for (i = 0; i < NB; i++) {
      uint32_t idx = xorshift32() % (NA * 2 + 500);
      b[i] = (void *)(uintptr_t)(0x100000 + (uintptr_t)idx * 16);
    }
    qsort(b, NB, sizeof(void *), cmp_uintptr);

    /* Empty A + non-empty B with duplicates */
    n_out = sj_ol_merge_sorted_dedup(a, 0, b, NB, out);
    assert(n_out > 0 && n_out <= NB);
    for (i = 1; i < n_out; i++)
      assert((uintptr_t)out[i - 1].key < (uintptr_t)out[i].key);

    /* Full merge A + B */
    n_out = sj_ol_merge_sorted_dedup(a, NA, b, NB, out);
    assert(n_out >= NA && n_out <= NA + NB);
    /* Strictly ascending & key == val */
    for (i = 0; i < n_out; i++) {
      assert(out[i].key == out[i].val);
      if (i > 0)
        assert((uintptr_t)out[i - 1].key < (uintptr_t)out[i].key);
    }
    /* Every element from A and B must be found via sj_ol_find_ptr */
    for (i = 0; i < NA; i++)
      assert(sj_ol_find_ptr(out, n_out, a[i].key) == 1);
    for (i = 0; i < NB; i++)
      assert(sj_ol_find_ptr(out, n_out, b[i]) == 1);
    /* Missing pointers (below min, between elements, above max) */
    assert(sj_ol_find_ptr(out, n_out, (void *)(uintptr_t)0x100) == 0);
    assert(sj_ol_find_ptr(out, n_out, (void *)(uintptr_t)0x100008) == 0);
    assert(sj_ol_find_ptr(out, n_out, (void *)(uintptr_t)0x99999990) == 0);
  }

  printf("  [PASS] Opt 34A: OrderedList O(N) remove/compact/merge-dedup/find\n");
}

/* =========================================================================
** Test 3: Opt 34C — Fast `net_ushortarray:set` memcmp Diff Kernel
** ========================================================================= */
static void test_opt34c_ushort_vec_diff(void)
{
  uint16_t a[64];
  uint16_t b[64];
  size_t i;

  /* Empty vs empty -> unchanged */
  assert(sj_ushort_vec_diff(NULL, 0, NULL, 0) == 0);
  assert(sj_ushort_vec_diff(a, 0, b, 0) == 0);

  /* Empty vs non-empty -> changed */
  a[0] = 42;
  assert(sj_ushort_vec_diff(NULL, 0, a, 1) == 1);
  assert(sj_ushort_vec_diff(a, 1, NULL, 0) == 1);

  /* Identical 64-element dense array */
  for (i = 0; i < 64; i++) {
    a[i] = (uint16_t)(i * 17 + 3);
    b[i] = a[i];
  }
  assert(sj_ushort_vec_diff(a, 64, b, 64) == 0);
  assert(sj_ushort_vec_diff(a, 63, b, 64) == 1);
  assert(sj_ushort_vec_diff(a, 64, b, 63) == 1);

  /* Single-element mutation at first, middle, and last positions */
  b[0] ^= 1u;
  assert(sj_ushort_vec_diff(a, 64, b, 64) == 1);
  b[0] = a[0];

  b[31] ^= 0x0100u; /* high byte only */
  assert(sj_ushort_vec_diff(a, 64, b, 64) == 1);
  b[31] = a[31];

  b[63] ^= 1u;
  assert(sj_ushort_vec_diff(a, 64, b, 64) == 1);
  b[63] = a[63];
  assert(sj_ushort_vec_diff(a, 64, b, 64) == 0);

  printf("  [PASS] Opt 34C: net_ushortarray memcmp diff kernel\n");
}

/* =========================================================================
** Test 4: Opt 35 — Exact Klei AnimState RGBA Packing Kernel
** ========================================================================= */
static uint8_t ref_klei_chan(double x)
{
  /* Exact semantics of 0xd8c49..0xd8d74 in Build 765779:
     float f = (float)x * 255.0f + 0.5f;   // xmm2@0x4400c0=255.0f, xmm3@0x43f4d8=0.5f
     if (!(255.0f > f)) return 0xff;       // comiss xmm2, xmm0; ja ... (NaN -> 0xff)
     if (f > 0.0f) return (uint8_t)(int)f; // comiss xmm0, 0.0f@0x442054; ja cvttss2si
     return 0; */
  float f = (float)x * 255.0f + 0.5f;
  if (!(255.0f > f)) return 0xffu;
  if (f > 0.0f) return (uint8_t)(int)f;
  return 0u;
}

static uint32_t ref_klei_pack(double r, double g, double b, double a)
{
  return (uint32_t)ref_klei_chan(r)
       | ((uint32_t)ref_klei_chan(g) << 8)
       | ((uint32_t)ref_klei_chan(b) << 16)
       | ((uint32_t)ref_klei_chan(a) << 24);
}

static void test_opt35_anim_pack_rgba(void)
{
  /* Concrete exact checks */
  assert(sj_anim_pack_rgba(0.0, 0.0, 0.0, 0.0) == 0x00000000u);
  assert(sj_anim_pack_rgba(1.0, 1.0, 1.0, 1.0) == 0xffffffffu);
  assert(sj_anim_pack_rgba(-0.0, -0.5, -1e9, -INFINITY) == 0x00000000u);
  assert(sj_anim_pack_rgba(1.5, 255.0, INFINITY, NAN) == 0xffffffffu);

  /* Snowball Freezable:UpdateTint() common values: (0.2, 0.2, 0.5, 0) & (0, 0, 0, 0) */
  assert(sj_anim_pack_rgba(0.2, 0.2, 0.5, 0.0) == ref_klei_pack(0.2, 0.2, 0.5, 0.0));
  assert(sj_anim_pack_rgba(0.2, 0.2, 0.5, 0.0) == (51u | (51u << 8) | (128u << 16)));
  assert(sj_anim_pack_rgba(0.5, 0.25, 0.75, 1.0) == ref_klei_pack(0.5, 0.25, 0.75, 1.0));

  /* Sweep across [-0.25, 1.25] + edge floats */
  {
    static const double edges[] = {
      -INFINITY, -100.0, -1.0, -1e-7, -0.0, 0.0, 1e-7,
      1.0 / 255.0, 0.1, 0.2, 0.25, 0.3333333, 0.5, 0.75, 0.99999,
      1.0, 1.00001, 2.0, 1e9, INFINITY, NAN
    };
    size_t n = sizeof(edges) / sizeof(edges[0]);
    size_t i, j;
    for (i = 0; i < n; i++) {
      for (j = 0; j < n; j++) {
        double r = edges[i];
        double g = edges[j];
        double b = edges[(i + j) % n];
        double a = edges[(i * 3 + j) % n];
        assert(sj_anim_pack_rgba(r, g, b, a) == ref_klei_pack(r, g, b, a));
      }
    }
  }

  printf("  [PASS] Opt 35: AnimState RGBA packing bit-identical to Klei\n");
}

int main(void)
{
  printf("Running StarveJIT Linux DST Engine Opts Round 8 unit tests...\n");
  test_opt33_wake_heavy_defer();
  test_opt34a_ordered_list_kernels();
  test_opt34c_ushort_vec_diff();
  test_opt35_anim_pack_rgba();
  printf("ALL ROUND 8 UNIT TESTS PASSED!\n");
  return 0;
}
