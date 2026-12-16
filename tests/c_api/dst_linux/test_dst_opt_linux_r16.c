/*
** Standalone ASan/UBSan unit tests for Track 16B (Round 16, Opts 59A-59E)
** Linux Server C++ engine precision optimizations in dst/sj_dst_opt_linux.c.
*/

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STARVEJIT_OPT_UNIT_TEST 1
#include "sj_dst_opt_linux.h"

/* ------------------------------------------------------------------------- */
/* 1. Opt 59A + 59D-4: SjEmwuEvCache (64-slot O(1) HT) & sj_fastmod_u32      */
/* ------------------------------------------------------------------------- */
static void test_emwu_ev_cache(void)
{
  SjEmwuEvCache cache;
  char keys[70][32];
  uintptr_t vals[70];
  int i;

  memset(&cache, 0, sizeof(cache));
  assert(sj_emwu_ev_cache_lookup(&cache, "actioncomponentsdirty", 21u) == NULL);
  assert(sj_emwu_ev_cache_lookup(NULL, "abc", 3u) == NULL);
  assert(sj_emwu_ev_cache_insert(NULL, "abc", 3u, (const void *)0x1000) == 0);
  assert(sj_emwu_ev_cache_insert(&cache, "abc", 3u, NULL) == 0);

  for (i = 0; i < (int)SJ_EMWU_EV_CACHE_SIZE; i++) {
    snprintf(keys[i], sizeof(keys[i]), "ev_name_%02d_dirty", i);
    vals[i] = (uintptr_t)(0x10000 + i * 0x40);
    assert(sj_emwu_ev_cache_insert(&cache, keys[i], (uint32_t)strlen(keys[i]),
                                   (const void *)vals[i]) == 1);
  }
  assert(cache.cnt == SJ_EMWU_EV_CACHE_SIZE);

  /* Lookup by same pointer AND by distinct buffer with identical bytes. */
  for (i = 0; i < (int)SJ_EMWU_EV_CACHE_SIZE; i++) {
    char copy[32];
    memcpy(copy, keys[i], sizeof(copy));
    assert(sj_emwu_ev_cache_lookup(&cache, keys[i], (uint32_t)strlen(keys[i])) ==
           (const void *)vals[i]);
    assert(sj_emwu_ev_cache_lookup(&cache, copy, (uint32_t)strlen(copy)) ==
           (const void *)vals[i]);
  }
  assert(sj_emwu_ev_cache_lookup(&cache, "ev_name_99_dirty", 16u) == NULL);
  assert(sj_emwu_ev_cache_lookup(&cache, "ev_name_00_dirt", 15u) == NULL);

  /* 65th distinct key must cleanly fail (return 0) when full. */
  assert(sj_emwu_ev_cache_insert(&cache, "overflow_event", 14u,
                                 (const void *)0x99999) == 0);
  assert(cache.cnt == SJ_EMWU_EV_CACHE_SIZE);

  /* Duplicate insert updates value without incrementing cnt when not full. */
  memset(&cache, 0, sizeof(cache));
  assert(sj_emwu_ev_cache_insert(&cache, "actioncomponentsdirty", 21u,
                                 (const void *)0x2000) == 1);
  assert(sj_emwu_ev_cache_insert(&cache, "actioncomponentsdirty", 21u,
                                 (const void *)0x3000) == 1);
  assert(cache.cnt == 1u);
  assert(sj_emwu_ev_cache_lookup(&cache, "actioncomponentsdirty", 21u) ==
         (const void *)0x3000);
}

static void test_fastmod_u32(void)
{
  static const uint32_t divisors[] = {
    1u, 2u, 3u, 5u, 7u, 15u, 31u, 63u, 127u, 255u, 1023u, 4095u,
    16383u, 32767u, 65535u, 131071u, 1000003u, 0x7fffffffu, 0xffffffffu
  };
  static const uint32_t edge_ns[] = {
    0u, 1u, 2u, 3u, 6u, 7u, 8u, 14u, 15u, 16u, 1022u, 1023u, 1024u,
    16382u, 16383u, 16384u, 32766u, 32767u, 32768u, 65534u, 65535u, 65536u,
    0x7ffffffeu, 0x7fffffffu, 0x80000000u, 0xfffffffeu, 0xffffffffu
  };
  size_t di, ni;
  uint32_t rng = 0x12345678u;

  for (di = 0; di < sizeof(divisors) / sizeof(divisors[0]); di++) {
    uint32_t d = divisors[di];
    uint64_t inv = sj_fastmod_u32_compute_inv(d);
    for (ni = 0; ni < sizeof(edge_ns) / sizeof(edge_ns[0]); ni++) {
      uint32_t n = edge_ns[ni];
      assert(sj_fastmod_u32(n, inv, d) == (n % d));
    }
    for (ni = 0; ni < 500; ni++) {
      rng = rng * 1664525u + 1013904223u;
      assert(sj_fastmod_u32(rng, inv, d) == (rng % d));
    }
  }
}

/* ------------------------------------------------------------------------- */
/* 2. Opt 59B-2 & 59B-3: Wake skip clear pending & (mgr, vtbl) awake cache   */
/* ------------------------------------------------------------------------- */
static void test_wake_skip_and_comp_vtbl_cache(void)
{
  int s, m, a, e, c;
  for (s = 0; s <= 1; s++)
    for (m = 0; m <= 1; m++)
      for (a = 0; a <= 1; a++)
        for (e = 0; e <= 1; e++)
          for (c = 0; c <= 1; c++) {
            int expect = (s && m && !a && !e && c) ? 1 : 0;
            assert(sj_wake_skip_clear_pending_decide(s, m, a, e, c) == expect);
          }

  SjCompVtblAwakeSlot slots[SJ_COMP_VTBL_CACHE_SIZE];
  memset(slots, 0, sizeof(slots));

  void *mgr1 = (void *)0x100000;
  void *mgr2 = (void *)0x200000;
  void *vt1  = (void *)0x518408;
  void *vt2  = (void *)0x518508;
  void *vec1 = (void *)0x700100;
  void *vec2 = (void *)0x700200;
  SjAwakeIndex ai1, ai2;
  memset(&ai1, 0, sizeof(ai1));
  memset(&ai2, 0, sizeof(ai2));

  assert(sj_comp_vtbl_awake_lookup(slots, mgr1, vt1) == NULL);
  sj_comp_vtbl_awake_insert(slots, mgr1, vt1, vec1, &ai1);
  sj_comp_vtbl_awake_insert(slots, mgr2, vt1, vec2, &ai2);

  {
    const SjCompVtblAwakeSlot *r1 = sj_comp_vtbl_awake_lookup(slots, mgr1, vt1);
    const SjCompVtblAwakeSlot *r2 = sj_comp_vtbl_awake_lookup(slots, mgr2, vt1);
    assert(r1 != NULL && r1->vec == vec1 && r1->ai == &ai1);
    assert(r2 != NULL && r2->vec == vec2 && r2->ai == &ai2);
    assert(sj_comp_vtbl_awake_lookup(slots, mgr1, vt2) == NULL);
  }
  assert(sj_comp_vtbl_awake_lookup(NULL, mgr1, vt1) == NULL);
  assert(sj_comp_vtbl_awake_lookup(slots, NULL, vt1) == NULL);
}

/* ------------------------------------------------------------------------- */
/* 3. Opt 59C-1/2/3: AABB merge, counting sort, giant island v2 gate         */
/* ------------------------------------------------------------------------- */
static void test_bullet_59c_kernels(void)
{
  /* AABB SSE2 merge */
  float mn[4]  = { -1.0f,  2.5f, 10.0f, 0.0f };
  float mx[4]  = {  3.0f,  5.0f, 12.0f, 0.0f };
  float mn2[4] = { -4.0f,  3.0f,  9.5f, 0.0f };
  float mx2[4] = {  2.0f,  8.5f, 11.0f, 0.0f };
  sj_bt_merge_aabb_sse2(mn, mx, mn2, mx2);
  assert(mn[0] == -4.0f && mn[1] == 2.5f && mn[2] == 9.5f);
  assert(mx[0] ==  3.0f && mx[1] == 8.5f && mx[2] == 12.0f);

  /* O(M) stable counting sort */
  {
    uintptr_t m_raw[12];
    void *mans[12];
    int32_t ids[12] = { 5, -1, 3, 5, 0, -1, 3, 10, 0, 5, 2, -1 };
    void *tmp[12];
    uint32_t counts[64];
    int i;
    for (i = 0; i < 12; i++) {
      /* Encode (id + 100) in upper bits and original index i in low bits to verify stability! */
      m_raw[i] = ((uintptr_t)(ids[i] + 100) << 16) | (uintptr_t)i;
      mans[i] = (void *)m_raw[i];
    }
    assert(sj_bt_counting_sort_manifolds(mans, 12, ids, tmp, counts, 64u) == 1);
    for (i = 1; i < 12; i++) {
      int prev_id = (int)((uintptr_t)mans[i - 1] >> 16) - 100;
      int cur_id  = (int)((uintptr_t)mans[i] >> 16) - 100;
      int prev_idx = (int)((uintptr_t)mans[i - 1] & 0xffffu);
      int cur_idx  = (int)((uintptr_t)mans[i] & 0xffffu);
      assert(prev_id <= cur_id);
      if (prev_id == cur_id)
        assert(prev_idx < cur_idx); /* strictly stable! */
    }
    /* Span overflow must return 0 without mutating mans. */
    {
      int32_t huge_ids[2] = { -1, 100000 };
      void *m2[2] = { (void *)0x111, (void *)0x222 };
      assert(sj_bt_counting_sort_manifolds(m2, 2, huge_ids, tmp, counts, 64u) == 0);
      assert(m2[0] == (void *)0x111 && m2[1] == (void *)0x222);
    }
    /* Edge cases n <= 1 */
    assert(sj_bt_counting_sort_manifolds(mans, 0, ids, tmp, counts, 64u) == 1);
    assert(sj_bt_counting_sort_manifolds(mans, 1, ids, tmp, counts, 64u) == 1);
  }

  /* Dominant-island-only giant solver v2 gate */
  assert(sj_bt_should_parallel_giant_island_v2(511, 0, 4, 511) == 0);
  assert(sj_bt_should_parallel_giant_island_v2(512, 0, 4, 1024) == 0); /* exactly 50%, not >50% */
  assert(sj_bt_should_parallel_giant_island_v2(512, 0, 4, 1023) == 1); /* >50% */
  assert(sj_bt_should_parallel_giant_island_v2(600, 1, 4, 600) == 0);  /* kinematic rejected */
  assert(sj_bt_should_parallel_giant_island_v2(600, 0, 1, 600) == 0);  /* single-thread rejected */
}

/* ------------------------------------------------------------------------- */
/* 4. Opt 59D-3: Sparse binary-search + dense tail-memmove Phase D compact   */
/* ------------------------------------------------------------------------- */
typedef struct FakeEnt {
  uint64_t vtbl;
  uint32_t guid;
  uint32_t pad;
} FakeEnt;

typedef struct FakeComp {
  uint64_t pad0[3];
  FakeEnt *ent;
} FakeComp;

static const void *fake_get_ent_self(const void *p) { return p; }
static const void *fake_get_ent_comp(const void *p) { return ((const FakeComp *)p)->ent; }

static void test_phase_d_compact_sparse_and_dense(void)
{
  /* Sparse case: N = 4096, K = 15 (k*32 = 480 < 4096) with gaps, missing IDs, duplicates */
  const size_t N = 4096;
  FakeEnt *ents = (FakeEnt *)calloc(N + 4, sizeof(FakeEnt));
  FakeComp *comps = (FakeComp *)calloc(N, sizeof(FakeComp));
  void **arr = (void **)malloc(N * sizeof(void *));
  void **removed = (void **)malloc(N * sizeof(void *));
  void *rem_sorted[20];
  size_t i, rem_cnt = 0, new_n;

  for (i = 0; i < N; i++) {
    ents[i].guid = (uint32_t)(100 + i * 2);
    comps[i].ent = &ents[i];
    arr[i] = &comps[i];
  }
  /* Add two extra entities: one with missing GUID, one sharing GUID with ents[500] */
  ents[N].guid = 555; /* odd GUID -> not in arr */
  ents[N + 1].guid = ents[500].guid; /* duplicate GUID, different ptr! */

  /* Pick 12 targets spanning start, middle, missing, duplicate-GUID, and end */
  size_t idxs[10] = { 0, 1, 42, 500, 501, 1234, 2500, 3999, 4094, 4095 };
  size_t k = 0;
  rem_sorted[k++] = &ents[idxs[0]];
  rem_sorted[k++] = &ents[idxs[1]];
  rem_sorted[k++] = &ents[idxs[2]];
  rem_sorted[k++] = &ents[N]; /* missing GUID 555 (between 42*2+100=184 and 500*2+100=1100) */
  rem_sorted[k++] = &ents[N + 1]; /* same GUID as 500, wrong pointer */
  rem_sorted[k++] = &ents[idxs[3]]; /* exact match 500 */
  rem_sorted[k++] = &ents[idxs[4]];
  rem_sorted[k++] = &ents[idxs[5]];
  rem_sorted[k++] = &ents[idxs[6]];
  rem_sorted[k++] = &ents[idxs[7]];
  rem_sorted[k++] = &ents[idxs[8]];
  rem_sorted[k++] = &ents[idxs[9]];

  new_n = sj_phase_d_compact_sorted_ptrs(arr, N, rem_sorted, k,
                                         fake_get_ent_comp, removed, &rem_cnt);
  assert(rem_cnt == 10u);
  assert(new_n == N - 10u);
  for (i = 0; i < 10; i++)
    assert(removed[i] == &comps[idxs[i]]);
  for (i = 1; i < new_n; i++) {
    uint32_t g0 = ((const FakeComp *)arr[i - 1])->ent->guid;
    uint32_t g1 = ((const FakeComp *)arr[i])->ent->guid;
    assert(g0 < g1);
  }

  /* Dense case: N = 500, K = 100 in the middle -> triggers dense path + early tail memmove! */
  {
    void *arr2[500];
    void *rem2[100];
    size_t rc2 = 0, nn2;
    for (i = 0; i < 500; i++) arr2[i] = &ents[i];
    for (i = 0; i < 100; i++) rem2[i] = &ents[50 + i];
    nn2 = sj_phase_d_compact_sorted_ptrs(arr2, 500, rem2, 100,
                                         fake_get_ent_self, removed, &rc2);
    assert(rc2 == 100u && nn2 == 400u);
    for (i = 0; i < 50; i++) assert(arr2[i] == &ents[i]);
    for (i = 50; i < 400; i++) assert(arr2[i] == &ents[i + 100]);
  }

  free(ents);
  free(comps);
  free(arr);
  free(removed);
}

/* ------------------------------------------------------------------------- */
/* 5. Opt 59D-1: Stationary motion-state SetPosition skip decision           */
/* ------------------------------------------------------------------------- */
static void test_sync_motion_can_skip_pos(void)
{
  float lpos[3] = { 12.5f, 0.0f, -7.25f };
  float wpos[3] = { 12.5f, 0.0f, -7.25f };
  float diff_wpos[3] = { 12.5f, 1.0f, -7.25f };
  int dummy = 0;

  assert(sj_bt_sync_motion_can_skip_pos(12.5f, 0.0f, -7.25f, lpos, wpos,
                                        0u, NULL, &dummy, &dummy) == 1);
  /* Unrelated dirty flags (bit 0, bit 6) do NOT affect SetPosition skip */
  assert(sj_bt_sync_motion_can_skip_pos(12.5f, 0.0f, -7.25f, lpos, wpos,
                                        0x0041u, NULL, &dummy, &dummy) == 1);
  /* Position dirty bits 0x02/0x04/0x08 prevent skip */
  assert(sj_bt_sync_motion_can_skip_pos(12.5f, 0.0f, -7.25f, lpos, wpos,
                                        0x0002u, NULL, &dummy, &dummy) == 0);
  assert(sj_bt_sync_motion_can_skip_pos(12.5f, 0.0f, -7.25f, lpos, wpos,
                                        0x0004u, NULL, &dummy, &dummy) == 0);
  assert(sj_bt_sync_motion_can_skip_pos(12.5f, 0.0f, -7.25f, lpos, wpos,
                                        0x0008u, NULL, &dummy, &dummy) == 0);
  /* Any coordinate delta prevents skip */
  assert(sj_bt_sync_motion_can_skip_pos(12.50001f, 0.0f, -7.25f, lpos, wpos,
                                        0u, NULL, &dummy, &dummy) == 0);
  /* NaN must never skip */
  assert(sj_bt_sync_motion_can_skip_pos(NAN, 0.0f, -7.25f, lpos, wpos,
                                        0u, NULL, &dummy, &dummy) == 0);
  /* Non-NULL parent or non-empty follower list or mismatched world pos prevents skip */
  assert(sj_bt_sync_motion_can_skip_pos(12.5f, 0.0f, -7.25f, lpos, wpos,
                                        0u, &dummy, &dummy, &dummy) == 0);
  assert(sj_bt_sync_motion_can_skip_pos(12.5f, 0.0f, -7.25f, lpos, wpos,
                                        0u, NULL, &dummy, &dummy + 1) == 0);
  assert(sj_bt_sync_motion_can_skip_pos(12.5f, 0.0f, -7.25f, lpos, diff_wpos,
                                        0u, NULL, &dummy, &dummy) == 0);
}

/* ------------------------------------------------------------------------- */
/* 6. Opt 59D-2: Read-only stackless btQuantizedBvh leaf-overlap query       */
/* ------------------------------------------------------------------------- */
typedef struct FakeQNode {
  uint16_t mn[3];
  uint16_t mx[3];
  int32_t  esc;
} FakeQNode;

static void quantize_helper(const float bmin[3], const float bquant[3],
                            const float p[3], uint16_t out[3], int is_max)
{
  int a;
  for (a = 0; a < 3; a++) {
    int32_t v = (int32_t)((p[a] - bmin[a]) * bquant[a] + (is_max ? 1.0f : 0.0f));
    if (v < 0) v = 0;
    if (v > 65535) v = 65535;
    out[a] = is_max ? (uint16_t)(v | 1) : (uint16_t)(v & ~1);
  }
}

static void test_quantized_bvh_has_overlap(void)
{
  uint8_t bvh[0x100];
  FakeQNode nodes[3];
  float bmin[3] = { -100.0f, -10.0f, -100.0f };
  float bmax[3] = {  100.0f,  10.0f,  100.0f };
  float bquant[3] = { 65535.0f / 200.0f, 65535.0f / 20.0f, 65535.0f / 200.0f };

  memset(bvh, 0, sizeof(bvh));
  memcpy(bvh + 0x08, bmin, sizeof(bmin));
  memcpy(bvh + 0x18, bmax, sizeof(bmax));
  memcpy(bvh + 0x28, bquant, sizeof(bquant));
  *(int32_t *)(bvh + 0x3c) = 3; /* curNodeIndex = 3 */
  bvh[0x40] = 1;                /* m_useQuantization = 1 */
  *(const void **)(bvh + 0xb8) = nodes;
  *(int32_t *)(bvh + 0xc8) = 0; /* TRAVERSAL_STACKLESS */

  /* Node 0: root internal node covering [-100..100], escape = -3 */
  quantize_helper(bmin, bquant, bmin, nodes[0].mn, 0);
  quantize_helper(bmin, bquant, bmax, nodes[0].mx, 1);
  nodes[0].esc = -3;

  /* Node 1: leaf at [-90..-80, -1..1, -90..-80] (west ocean shoreline) */
  {
    float l1_min[3] = { -90.0f, -1.0f, -90.0f };
    float l1_max[3] = { -80.0f,  1.0f, -80.0f };
    quantize_helper(bmin, bquant, l1_min, nodes[1].mn, 0);
    quantize_helper(bmin, bquant, l1_max, nodes[1].mx, 1);
    nodes[1].esc = 100; /* leaf >= 0 */
  }
  /* Node 2: leaf at [80..90, -1..1, 80..90] (east ocean shoreline) */
  {
    float l2_min[3] = { 80.0f, -1.0f, 80.0f };
    float l2_max[3] = { 90.0f,  1.0f, 90.0f };
    quantize_helper(bmin, bquant, l2_min, nodes[2].mn, 0);
    quantize_helper(bmin, bquant, l2_max, nodes[2].mx, 1);
    nodes[2].esc = 200; /* leaf >= 0 */
  }

  /* Dry land center [0..1, 0..1, 0..1]: inside root, zero leaf overlaps! */
  {
    float qmin[3] = { -1.0f, 0.0f, -1.0f }, qmax[3] = { 1.0f, 1.0f, 1.0f };
    assert(sj_bt_quantized_bvh_has_overlap(bvh, qmin, qmax) == 0);
  }
  /* Outside root bounds -> 0 */
  {
    float qmin[3] = { 110.0f, 0.0f, 110.0f }, qmax[3] = { 120.0f, 1.0f, 120.0f };
    assert(sj_bt_quantized_bvh_has_overlap(bvh, qmin, qmax) == 0);
  }
  /* Overlaps west leaf -> 1 */
  {
    float qmin[3] = { -85.0f, -0.5f, -85.0f }, qmax[3] = { -84.0f, 0.5f, -84.0f };
    assert(sj_bt_quantized_bvh_has_overlap(bvh, qmin, qmax) == 1);
  }
  /* Overlaps east leaf -> 1 */
  {
    float qmin[3] = { 89.5f, 0.0f, 89.5f }, qmax[3] = { 92.0f, 2.0f, 92.0f };
    assert(sj_bt_quantized_bvh_has_overlap(bvh, qmin, qmax) == 1);
  }
  /* Conservative fallbacks: unquantized or non-stackless -> 1 */
  {
    float qmin[3] = { 0.0f, 0.0f, 0.0f }, qmax[3] = { 1.0f, 1.0f, 1.0f };
    bvh[0x40] = 0;
    assert(sj_bt_quantized_bvh_has_overlap(bvh, qmin, qmax) == 1);
    bvh[0x40] = 1;
    *(int32_t *)(bvh + 0xc8) = 1;
    assert(sj_bt_quantized_bvh_has_overlap(bvh, qmin, qmax) == 1);
    *(int32_t *)(bvh + 0xc8) = 0;
    *(int32_t *)(bvh + 0x3c) = 0;
    assert(sj_bt_quantized_bvh_has_overlap(bvh, qmin, qmax) == 0);
  }
}

int main(void)
{
  test_emwu_ev_cache();
  test_fastmod_u32();
  test_wake_skip_and_comp_vtbl_cache();
  test_bullet_59c_kernels();
  test_phase_d_compact_sparse_and_dense();
  test_sync_motion_can_skip_pos();
  test_quantized_bvh_has_overlap();
  printf("test_dst_opt_linux_r16: ALL 7 SUITES PASSED\n");
  return 0;
}
