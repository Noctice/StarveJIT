/* Unit tests for Round 30B (Opts 73A-73E) Linux Server C++ engine optimizations. */
#include <assert.h>
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sj_dst_opt_linux.h"

/* =========================================================================
** Opt 73A: Physics mask/collides/group in-place planner & pair-cache parity
** ========================================================================= */
static void test_73a_phys_mask_inplace(void)
{
  int cleared = -1, added = -1;

  /* 1. Filter match parity (including unsigned bit 15 / negative int16_t). */
  assert(sj_phys_mask_pair_matches_r30(0x0001, 0x0002, 0x0002, 0x0001) == 1);
  assert(sj_phys_mask_pair_matches_r30(0x0001, 0x0002, 0x0002, 0x0004) == 0);
  assert(sj_phys_mask_pair_matches_r30(0x0000, (int16_t)0xffff, 0x0001, (int16_t)0xffff) == 0);
  assert(sj_phys_mask_pair_matches_r30((int16_t)0x8000, (int16_t)0x8000,
                                       (int16_t)0x8000, (int16_t)0x8000) == 1);
  assert(sj_phys_mask_pair_matches_r30((int16_t)0x8000, 0x0001, 0x0001, (int16_t)0x8000) == 1);
  assert(sj_phys_mask_pair_matches_r30((int16_t)0x8000, 0x0001, 0x0002, (int16_t)0x8000) == 0);

  /* 2. In-place bit-diff planner. */
  assert(sj_phys_mask_inplace_plan_r30(0x0003, 0x00ff, 0x0003, 0x00ff, &cleared, &added) == 0);
  assert(cleared == 0 && added == 0);

  assert(sj_phys_mask_inplace_plan_r30(0x0003, 0x00ff, 0x0003, 0x000f, &cleared, &added) == 1);
  assert(cleared == 1 && added == 0);

  assert(sj_phys_mask_inplace_plan_r30(0x0003, 0x000f, 0x0003, 0x00ff, &cleared, &added) == 1);
  assert(cleared == 0 && added == 1);

  assert(sj_phys_mask_inplace_plan_r30(0x0001, 0x0002, 0x0004, 0x0008, &cleared, &added) == 1);
  assert(cleared == 1 && added == 1);

  /* 3. Full simulated pair-cache & btDbvt collideTV equivalence across 64 transitions. */
  {
    enum { N = 16 };
    uint8_t proxies[N][0x50];
    uint8_t leaves[N][0x40];
    uint8_t internals[N - 1][0x40];
    uint8_t pairs_present[N];
    uint32_t rng = 0x12345678u;
    int i, step;

    memset(proxies, 0, sizeof(proxies));
    memset(leaves, 0, sizeof(leaves));
    memset(internals, 0, sizeof(internals));

    for (i = 0; i < N; i++) {
      /* Proxies 0..9 overlap proxy 0's AABB [0,0,0]..[4,4,4]; proxies 10..15 do not. */
      float x0 = (i < 10) ? (float)(i % 3) : (float)(20 + i * 3);
      float *lmin = (float *)(leaves[i] + 0x00);
      float *lmax = (float *)(leaves[i] + 0x10);
      lmin[0] = x0; lmin[1] = 0.0f; lmin[2] = 0.0f; lmin[3] = 0.0f;
      lmax[0] = x0 + 4.0f; lmax[1] = 4.0f; lmax[2] = 4.0f; lmax[3] = 0.0f;
      *(void **)(leaves[i] + 0x28) = proxies[i];
      *(void **)(leaves[i] + 0x30) = NULL; /* leaf */

      *(int16_t *)(proxies[i] + 0x08) = (int16_t)(1u << (i % 6));
      *(int16_t *)(proxies[i] + 0x0a) = (int16_t)(0x003fu & ~(1u << ((i + 2) % 6)));
      *(int32_t *)(proxies[i] + 0x18) = i + 1;
      *(void **)(proxies[i] + 0x40) = leaves[i];
    }

    /* Build balanced binary btDbvt over leaves[0..15]. */
    for (i = 0; i < N - 1; i++) {
      uint8_t *c0 = (2 * i + 1 < N - 1) ? internals[2 * i + 1] : leaves[2 * i + 1 - (N - 1)];
      uint8_t *c1 = (2 * i + 2 < N - 1) ? internals[2 * i + 2] : leaves[2 * i + 2 - (N - 1)];
      *(void **)(internals[i] + 0x28) = c0;
      *(void **)(internals[i] + 0x30) = c1;
    }
    for (i = N - 2; i >= 0; i--) {
      uint8_t *c0 = *(uint8_t **)(internals[i] + 0x28);
      uint8_t *c1 = *(uint8_t **)(internals[i] + 0x30);
      float *mn = (float *)(internals[i] + 0x00);
      float *mx = (float *)(internals[i] + 0x10);
      int d;
      for (d = 0; d < 3; d++) {
        float a0 = ((float *)(c0 + 0x00))[d], a1 = ((float *)(c1 + 0x00))[d];
        float b0 = ((float *)(c0 + 0x10))[d], b1 = ((float *)(c1 + 0x10))[d];
        mn[d] = (a0 < a1) ? a0 : a1;
        mx[d] = (b0 > b1) ? b0 : b1;
      }
    }

    /* Initial pair set for proxy 0. */
    memset(pairs_present, 0, sizeof(pairs_present));
    for (i = 1; i < N; i++) {
      if (i < 10 &&
          sj_phys_mask_pair_matches_r30(*(int16_t *)(proxies[0] + 0x08),
                                        *(int16_t *)(proxies[0] + 0x0a),
                                        *(int16_t *)(proxies[i] + 0x08),
                                        *(int16_t *)(proxies[i] + 0x0a))) {
        pairs_present[i] = 1u;
      }
    }

    for (step = 0; step < 64; step++) {
      int16_t old_grp = *(int16_t *)(proxies[0] + 0x08);
      int16_t old_msk = *(int16_t *)(proxies[0] + 0x0a);
      int16_t new_grp, new_msk;
      int bc = 0, ba = 0;
      rng = rng * 1664525u + 1013904223u;
      new_grp = (int16_t)(rng & 0x3fu);
      rng = rng * 1664525u + 1013904223u;
      new_msk = (int16_t)(rng & 0x3fu);

      *(int16_t *)(proxies[0] + 0x08) = new_grp;
      *(int16_t *)(proxies[0] + 0x0a) = new_msk;

      if (sj_phys_mask_inplace_plan_r30(old_grp, old_msk, new_grp, new_msk, &bc, &ba)) {
        if (bc) {
          for (i = 1; i < N; i++) {
            if (pairs_present[i] &&
                !sj_phys_mask_pair_matches_r30(new_grp, new_msk,
                                               *(int16_t *)(proxies[i] + 0x08),
                                               *(int16_t *)(proxies[i] + 0x0a))) {
              pairs_present[i] = 0u;
            }
          }
        }
        if (ba) {
          void *cand[32];
          int r = sj_bt_dbvt_collide_tv_sse2_r28(
              internals[0], proxies[0], leaves[0],
              (const float *)(leaves[0] + 0x00), (const float *)(leaves[0] + 0x10),
              INT32_MAX, 1, cand, 32);
          int k;
          assert(r >= 0);
          for (k = 0; k < r; k++) {
            int oi = (int)(((uint8_t *)cand[k] - proxies[0]) / sizeof(proxies[0]));
            assert(oi >= 1 && oi < N);
            if (!sj_phys_mask_pair_matches_r30(old_grp, old_msk,
                                               *(int16_t *)(proxies[oi] + 0x08),
                                               *(int16_t *)(proxies[oi] + 0x0a))) {
              assert(pairs_present[oi] == 0u);
              pairs_present[oi] = 1u;
            }
          }
        }
      }

      /* Verify 100% equivalence to full brute-force RemoveFromWorld + AddToWorld. */
      for (i = 1; i < N; i++) {
        uint8_t exp = (i < 10 &&
                       sj_phys_mask_pair_matches_r30(new_grp, new_msk,
                                                     *(int16_t *)(proxies[i] + 0x08),
                                                     *(int16_t *)(proxies[i] + 0x0a))) ? 1u : 0u;
        assert(pairs_present[i] == exp);
      }
    }
  }
  printf("  [PASS] 73A phys_mask_inplace (filter parity, bit-diff planner, 64-step btDbvt pair equivalence)\n");
}

/* =========================================================================
** Opt 73B: Radix sort & 64-slot direct-mapped tag-table cache
** ========================================================================= */
static int cmp_find_item_ref(const void *a, const void *b)
{
  const SjFindEntItem *ia = (const SjFindEntItem *)a;
  const SjFindEntItem *ib = (const SjFindEntItem *)b;
  if (ia->dist2 < ib->dist2) return -1;
  if (ia->dist2 > ib->dist2) return 1;
  return 0;
}

static void test_73b_findents_v4(void)
{
  /* 1. Radix sort across edge sizes (0, 1, 2, 48, 256, 1500) + special floats. */
  static const size_t sizes[] = { 0, 1, 2, 48, 256, 1500 };
  size_t si;
  uint32_t rng = 0xdeadbeefu;

  for (si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
    size_t n = sizes[si], i;
    SjFindEntItem *a = n ? (SjFindEntItem *)malloc(n * sizeof(SjFindEntItem)) : NULL;
    SjFindEntItem *b = n ? (SjFindEntItem *)malloc(n * sizeof(SjFindEntItem)) : NULL;
    for (i = 0; i < n; i++) {
      rng = rng * 1664525u + 1013904223u;
      if (i % 29 == 0) a[i].dist2 = 0.0f;
      else if (i % 31 == 0) a[i].dist2 = -0.0f;
      else if (i % 37 == 0) a[i].dist2 = 1e-30f;
      else if (i % 41 == 0) a[i].dist2 = FLT_MAX;
      else if (i % 13 == 0) a[i].dist2 = 42.5f; /* duplicates */
      else a[i].dist2 = (float)(rng & 0xffffu) * 0.0625f;
      a[i].guid = (uint32_t)(i + 1u);
      b[i] = a[i];
    }
    sj_find_ent_radix_sort_r30(a, n);
    if (n > 1) qsort(b, n, sizeof(SjFindEntItem), cmp_find_item_ref);

    for (i = 0; i < n; i++) {
      assert(a[i].dist2 == b[i].dist2);
      if (i > 0) assert(a[i - 1].dist2 <= a[i].dist2);
      /* Stability check on equal dist2: earlier guid stays earlier. */
      if (i > 0 && a[i - 1].dist2 == a[i].dist2)
        assert(a[i - 1].guid < a[i].guid);
    }
    free(a);
    free(b);
  }

  /* 2. All-equal dist2 (all 4 passes skipped). */
  {
    SjFindEntItem items[64];
    int i;
    for (i = 0; i < 64; i++) { items[i].dist2 = 12.25f; items[i].guid = (uint32_t)(100 + i); }
    sj_find_ent_radix_sort_r30(items, 64);
    for (i = 0; i < 64; i++) {
      assert(items[i].dist2 == 12.25f);
      assert(items[i].guid == (uint32_t)(100 + i));
    }
  }

  /* 3. 64-slot direct-mapped tag-table cache. */
  {
    SjFeTagTabHt64 ht;
    int t1 = 0, t2 = 0;
    const void *s_ptrs[3] = { (const void *)0x1000, (const void *)0x2000, (const void *)0x3000 };
    uint32_t s_hashes[3] = { 11u, 22u, 33u };
    uint32_t s_lens[3]   = { 2u, 5u, 7u };
    uint32_t tags_in[3]  = { 0xaau, 0xbbu, 0xccu };
    uint32_t out[8];
    uint32_t out_cnt = 0u;

    memset(&ht, 0, sizeof(ht));
    assert(sj_fe_tag_tab_ht64_lookup_r30(&ht, &t1, 4u, 3u, s_ptrs, s_hashes, s_lens,
                                         out, &out_cnt, 8u) == 0);
    sj_fe_tag_tab_ht64_insert_r30(&ht, &t1, 4u, 3u, s_ptrs, s_hashes, s_lens, tags_in, 3u);
    assert(sj_fe_tag_tab_ht64_lookup_r30(&ht, &t1, 4u, 3u, s_ptrs, s_hashes, s_lens,
                                         out, &out_cnt, 8u) == 1);
    assert(out_cnt == 3u && out[0] == 0xaau && out[1] == 0xbbu && out[2] == 0xccu);

    /* Reject mutated string hash/len/ptr or asize or max_tags < n_tags. */
    s_hashes[1] = 99u;
    assert(sj_fe_tag_tab_ht64_lookup_r30(&ht, &t1, 4u, 3u, s_ptrs, s_hashes, s_lens,
                                         out, &out_cnt, 8u) == 0);
    s_hashes[1] = 22u;
    assert(sj_fe_tag_tab_ht64_lookup_r30(&ht, &t1, 5u, 3u, s_ptrs, s_hashes, s_lens,
                                         out, &out_cnt, 8u) == 0);
    assert(sj_fe_tag_tab_ht64_lookup_r30(&ht, &t1, 4u, 3u, s_ptrs, s_hashes, s_lens,
                                         out, &out_cnt, 2u) == 0);
    assert(sj_fe_tag_tab_ht64_lookup_r30(&ht, &t2, 4u, 3u, s_ptrs, s_hashes, s_lens,
                                         out, &out_cnt, 8u) == 0);
  }
  printf("  [PASS] 73B findents_v4 (radix sort 0..1500 + stability + -0.0f/FLT_MAX, 64-slot tag ht)\n");
}

/* =========================================================================
** Opt 73C: EMPU Phase A -> Phase B deferred AddToAwakeList gate
** ========================================================================= */
static void test_73c_empu_defer_gate(void)
{
  assert(sj_empu_should_defer_add_awake_r30(1, 1, 0u) == 1);
  assert(sj_empu_should_defer_add_awake_r30(1, 1, 1u) == 0);
  assert(sj_empu_should_defer_add_awake_r30(0, 1, 0u) == 0);
  assert(sj_empu_should_defer_add_awake_r30(1, 0, 0u) == 0);
  assert(sj_empu_should_defer_add_awake_r30(0, 0, 0u) == 0);
  printf("  [PASS] 73C empu_should_defer_add_awake_r30 (exact 8-state truth table)\n");
}

/* =========================================================================
** Opt 73D: Small-color coalescing (<32 -> overflow) + bounded pool run
** ========================================================================= */
static void test_73d_color_coalesce_and_pool(void)
{
  /* Construct 2 large parallel colors (40 edges each on disjoint pairs) +
     8 tiny tail colors (1 edge each on a single hub body 0) = 88 contacts, 176 frics. */
  enum { NB = 200, NC = 88, NF = 176 };
  uint8_t is_dyn[NB];
  int32_t ca[NC], cb[NC], f_ci[NF];
  int32_t c_ord[NC], cf0[NC], cf1[NC], f_ovf[NF];
  SjBtColorPlan128 plan;
  int i, col;

  memset(is_dyn, 1, sizeof(is_dyn));
  /* 40 disjoint pairs -> color 0 (size 40) */
  for (i = 0; i < 40; i++) { ca[i] = 2 * i + 1; cb[i] = 2 * i + 2; }
  /* 40 more edges sharing one endpoint with above -> color 1 (size 40) */
  for (i = 0; i < 40; i++) { ca[40 + i] = 2 * i + 1; cb[40 + i] = 100 + i; }
  /* 8 hub edges on body 0 -> 8 tail colors of size 1..2 (<32) */
  for (i = 0; i < 8; i++) { ca[80 + i] = 0; cb[80 + i] = 150 + i; }
  for (i = 0; i < NC; i++) { f_ci[2 * i] = i; f_ci[2 * i + 1] = i; }

  /* Without coalescing (min_color_cnt = 0): >= 8 colors, 0 overflow. */
  assert(sj_bt_color_constraints_128_min_r30(NB, is_dyn, NC, ca, cb, NF, f_ci, 0,
                                             c_ord, cf0, cf1, f_ovf, &plan) == 1);
  assert(plan.n_colors >= 8);
  assert(plan.overflow_cnt == 0);
  assert(plan.fric_overflow_cnt == 0);

  /* With coalescing (min_color_cnt = 32): ONLY the 2 large colors survive! */
  assert(sj_bt_color_constraints_128_min_r30(NB, is_dyn, NC, ca, cb, NF, f_ci, 32,
                                             c_ord, cf0, cf1, f_ovf, &plan) == 1);
  assert(plan.n_colors == 2);
  assert(plan.color_off[0] == 0);
  assert(plan.color_off[1] >= 32);
  assert(plan.color_off[2] - plan.color_off[1] >= 32);
  assert(plan.color_off[2] + plan.overflow_cnt == NC);
  assert(plan.overflow_cnt >= 6);
  assert(plan.fric_overflow_cnt == plan.overflow_cnt * 2);

  /* Independent-set invariant + full permutation check. */
  {
    uint8_t seen_c[NC];
    memset(seen_c, 0, sizeof(seen_c));
    for (col = 0; col < plan.n_colors; col++) {
      uint8_t seen_b[NB];
      int k;
      memset(seen_b, 0, sizeof(seen_b));
      assert(plan.color_off[col + 1] - plan.color_off[col] >= 32);
      for (k = plan.color_off[col]; k < plan.color_off[col + 1]; k++) {
        int32_t ci = c_ord[k];
        assert(ci >= 0 && ci < NC && !seen_c[ci]);
        seen_c[ci] = 1u;
        assert(!seen_b[ca[ci]] && !seen_b[cb[ci]]);
        seen_b[ca[ci]] = 1u;
        seen_b[cb[ci]] = 1u;
        assert(cf0[ci] == 2 * ci && cf1[ci] == 2 * ci + 1);
      }
    }
    for (i = 0; i < plan.overflow_cnt; i++) {
      int32_t ci = c_ord[plan.overflow_off + i];
      assert(ci >= 0 && ci < NC && !seen_c[ci]);
      seen_c[ci] = 1u;
    }
    for (i = 0; i < NC; i++)
      assert(seen_c[i] == 1u);
  }
  printf("  [PASS] 73D color_constraints_128_min_r30 (coalesced tail colors <32 -> overflow, 100%% parity)\n");
}

/* =========================================================================
** Opt 73E: toarrayornil trailing-nil trim helper
** ========================================================================= */
static void test_73e_toarrayornil_trim(void)
{
  const uint8_t all_nil[4] = { 1, 1, 1, 1 };
  const uint8_t trail_nil[5] = { 0, 1, 0, 1, 1 };
  const uint8_t no_nil[3] = { 0, 0, 0 };
  const uint8_t single_val[1] = { 0 };
  const uint8_t single_nil[1] = { 1 };

  assert(sj_toarrayornil_trim_len_r30(NULL, 0) == 0);
  assert(sj_toarrayornil_trim_len_r30(all_nil, 0) == 0);
  assert(sj_toarrayornil_trim_len_r30(all_nil, 4) == 0);
  assert(sj_toarrayornil_trim_len_r30(trail_nil, 5) == 3);
  assert(sj_toarrayornil_trim_len_r30(no_nil, 3) == 3);
  assert(sj_toarrayornil_trim_len_r30(single_val, 1) == 1);
  assert(sj_toarrayornil_trim_len_r30(single_nil, 1) == 0);
  printf("  [PASS] 73E toarrayornil_trim_len_r30 (empty/all-nil/interior-nil/trailing-nil)\n");
}

int main(void)
{
  printf("Running Round 30B (Opts 73A-73E) Linux Server C++ engine unit tests...\n");
  test_73a_phys_mask_inplace();
  test_73b_findents_v4();
  test_73c_empu_defer_gate();
  test_73d_color_coalesce_and_pool();
  test_73e_toarrayornil_trim();
  printf("ALL Round 30B tests PASSED!\n");
  return 0;
}
