/*
** Standalone host C unit tests for StarveJIT Linux Server Engine Optimizations
** Round 11 (Opts 46-50):
**   - Opt 46: Fast FlushPendingEntities (per-component-MT cache, heavy-frame
**             pre-defer decision, fast cEntity::PostFlush skipping noop vtbl[9],
**             single-pass O(N) sorted pointer-vector compaction for Phase D)
**   - Opt 47: Zero-churn EMWU (eventless NetVar dirty-event skip, SetPristine
**             in_wall_queue=0 clear, O(1) pending-event check)
**   - Opt 48: Bullet MT v2 (1-child cache recovery decision, lowered island
**             parallelism threshold, 30 Hz & 60 Hz substep cap safety)
**   - Opt 49: Fast AddTag (2048-slot HashString intern cache + inline 12-tag
**             SBO / heap sorted insert with spill/grow handoff)
**   - Opt 50: Direct-Bridge DynamicShadow:SetSize/Enable,
**             AnimState:SetRayTestOnBB/Hide/Show (dirty bits & sorted vector
**             insert/erase), and 8-slot RM3 client cmask cache
*/

#define _GNU_SOURCE
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sj_dst_opt_linux.h"

/* =========================================================================
** Test 1: Opt 46 — FlushPendingEntities (MT Cache, Heavy Pre-Defer,
**                  Fast PostFlush, & Batched Phase D Compaction)
** ========================================================================= */

static int g_noop_pf_calls = 0;
static int g_real_pf_calls = 0;
static void *g_real_pf_seen[4];

static void mock_comp_noop_pf(void *comp)
{
  (void)comp;
  g_noop_pf_calls++;
}

static void mock_comp_real_pf(void *comp)
{
  if (g_real_pf_calls < 4)
    g_real_pf_seen[g_real_pf_calls] = comp;
  g_real_pf_calls++;
}

typedef struct MockEntity {
  uint8_t pad0[8];
  uint32_t guid;       /* +0x08 */
  uint8_t pad1[0xc4];
  void **comps_beg;    /* +0xd0 */
  void **comps_end;    /* +0xd8 */
  uint8_t pad2[0xca];
  uint8_t post_flushed;/* +0x1aa */
  uint8_t pad3[5];
} MockEntity;

typedef struct MockComp {
  void **vtbl;         /* +0x00 */
  uint8_t pad0[0x10];
  void *owner_ent;     /* +0x18 */
} MockComp;

static const void *test_get_ent_self(const void *elem)
{
  return elem;
}

static const void *test_get_ent_from_comp(const void *elem)
{
  return *(const void *const *)((const uint8_t *)elem + 0x18);
}

static void test_opt46_flush_fast(void)
{
  /* 46A: Per-component-MT cache */
  {
    SjPwMtCache cache;
    /* Three adjacent ints can all hash to the same direct-mapped slot.
       Use distinct 16-byte lines within a single aligned block. */
    _Alignas(64) int keys[16] = {0};
    int *mt_a = &keys[0], *mt_b = &keys[4], *mt_c = &keys[8];
    memset(&cache, 0, sizeof(cache));
    cache.epoch = 1u;

    assert(sj_pw_mt_cache_lookup(&cache, mt_a) == 0u);
    sj_pw_mt_cache_store(&cache, mt_a, 1u);
    sj_pw_mt_cache_store(&cache, mt_b, 2u);
    sj_pw_mt_cache_store(&cache, mt_c, 3u);
    assert(sj_pw_mt_cache_lookup(&cache, mt_a) == 1u);
    assert(sj_pw_mt_cache_lookup(&cache, mt_b) == 2u);
    assert(sj_pw_mt_cache_lookup(&cache, mt_c) == 3u);

    sj_pw_mt_cache_invalidate(&cache);
    assert(sj_pw_mt_cache_lookup(&cache, mt_a) == 0u);
    assert(sj_pw_mt_cache_lookup(&cache, mt_b) == 0u);

    /* Epoch wraparound to 0 must safely clear all slots. */
    cache.epoch = UINT32_MAX;
    sj_pw_mt_cache_store(&cache, mt_a, 1u);
    assert(sj_pw_mt_cache_lookup(&cache, mt_a) == 1u);
    sj_pw_mt_cache_invalidate(&cache);
    assert(cache.epoch == 1u);
    assert(sj_pw_mt_cache_lookup(&cache, mt_a) == 0u);
    sj_pw_mt_cache_store(&cache, mt_a, 1u);
    sj_pw_mt_cache_store(&cache, &keys[1], 2u);
    assert(sj_pw_mt_cache_lookup(&cache, mt_a) == 0u);
    assert(sj_pw_mt_cache_lookup(&cache, &keys[1]) == 2u);
  }

  /* 46A: Heavy-frame pre-defer decision */
  {
    const uint64_t thr = 12000000ULL;
    assert(sj_wake_should_predefer_heavy(0, 1, 0, 20000000ULL, thr) == 0);
    assert(sj_wake_should_predefer_heavy(1, 0, 0, 20000000ULL, thr) == 0);
    assert(sj_wake_should_predefer_heavy(1, 1, 1, 20000000ULL, thr) == 0);
    assert(sj_wake_should_predefer_heavy(1, 1, 0, 20000000ULL, 0ULL) == 0);
    assert(sj_wake_should_predefer_heavy(1, 1, 0, 11999999ULL, thr) == 0);
    assert(sj_wake_should_predefer_heavy(1, 1, 0, 12000000ULL, thr) == 1);
    assert(sj_wake_should_predefer_heavy(1, 1, 0, 25000000ULL, thr) == 1);
  }

  /* 46B: Fast cEntity::PostFlush skipping noop vtbl[9] */
  {
    void *vtbl_noop[10];
    void *vtbl_real[10];
    MockComp comps[8];
    void *comp_ptrs[8];
    MockEntity ent;
    int i;

    memset(vtbl_noop, 0, sizeof(vtbl_noop));
    memset(vtbl_real, 0, sizeof(vtbl_real));
    vtbl_noop[9] = (void *)mock_comp_noop_pf;
    vtbl_real[9] = (void *)mock_comp_real_pf;

    memset(&ent, 0, sizeof(ent));
    for (i = 0; i < 8; i++) {
      memset(&comps[i], 0, sizeof(comps[i]));
      comps[i].vtbl = (i == 2 || i == 6) ? vtbl_real : vtbl_noop;
      comp_ptrs[i] = &comps[i];
    }
    ent.comps_beg = comp_ptrs;
    ent.comps_end = comp_ptrs + 8;
    ent.post_flushed = 0;

    g_noop_pf_calls = 0;
    g_real_pf_calls = 0;
    sj_ent_post_flush_fast(&ent, (void *)mock_comp_noop_pf);
    assert(g_noop_pf_calls == 0);
    assert(g_real_pf_calls == 2);
    assert(g_real_pf_seen[0] == &comps[2]);
    assert(g_real_pf_seen[1] == &comps[6]);
    assert(ent.post_flushed == 1u);
  }

  /* 46C: Single-pass O(N) sorted pointer-vector compaction (entities & pools) */
  {
    enum { N = 1000, K = 200 };
    MockEntity ents[N];
    MockComp comps[N];
    void *ent_vec[N];
    void *comp_vec[N];
    void *rem_sorted[K + 1];
    void *collected[N];
    uint8_t is_removed[N];
    size_t i, k = 0, new_ent_n, new_comp_n, col_cnt = 0;
    MockEntity ghost;

    memset(is_removed, 0, sizeof(is_removed));
    memset(&ghost, 0, sizeof(ghost));
    ghost.guid = 999999u; /* not in vector */

    for (i = 0; i < N; i++) {
      memset(&ents[i], 0, sizeof(ents[i]));
      memset(&comps[i], 0, sizeof(comps[i]));
      ents[i].guid = (uint32_t)(100u + i * 3u);
      comps[i].owner_ent = &ents[i];
      ent_vec[i] = &ents[i];
      comp_vec[i] = &comps[i];
      /* Remove first, adjacent runs, stride pattern, and last element. */
      if (i == 0 || i == N - 1 || (i >= 50 && i < 65) ||
          (i % 5 == 2 && k < K - 1)) {
        if (k < K) {
          is_removed[i] = 1;
          rem_sorted[k++] = &ents[i];
        }
      }
    }
    rem_sorted[k++] = &ghost; /* non-existent tail key */

    new_ent_n = sj_phase_d_compact_sorted_ptrs(
        ent_vec, N, rem_sorted, k, test_get_ent_self, NULL, NULL);
    new_comp_n = sj_phase_d_compact_sorted_ptrs(
        comp_vec, N, rem_sorted, k, test_get_ent_from_comp,
        collected, &col_cnt);

    {
      size_t expect_rem = 0, expect_keep = 0, w = 0, c = 0;
      for (i = 0; i < N; i++) {
        if (is_removed[i]) expect_rem++;
        else expect_keep++;
      }
      assert(new_ent_n == expect_keep);
      assert(new_comp_n == expect_keep);
      assert(col_cnt == expect_rem);

      for (i = 0; i < N; i++) {
        if (is_removed[i]) {
          assert(collected[c++] == &comps[i]);
        } else {
          assert(ent_vec[w] == &ents[i]);
          assert(comp_vec[w] == &comps[i]);
          if (w > 0) {
            uint32_t prev_g = ((MockEntity *)ent_vec[w - 1])->guid;
            uint32_t cur_g  = ((MockEntity *)ent_vec[w])->guid;
            assert(prev_g < cur_g);
          }
          w++;
        }
      }
    }
  }

  printf("  [PASS] test_opt46_flush_fast\n");
}

/* =========================================================================
** Test 2: Opt 47 — Zero-Churn EMWU (Eventless NetVar Skip & SetPristine)
** ========================================================================= */

typedef struct MockNetVar {
  uint8_t pad0[8];
  uint8_t flags;       /* +0x08 */
  uint8_t pad1;        /* +0x09 */
  uint16_t idx;        /* +0x0a */
  uint32_t gen;        /* +0x0c */
  const char *ev_ptr;  /* +0x10 */
  uint64_t ev_len;     /* +0x18 */
  uint8_t pad2[0x18];
} MockNetVar;

static void test_opt47_emwu_zero_churn(void)
{
  MockNetVar nv_noev, nv_withev;
  SjEntNetCache cache;
  uint8_t *vars[2];

  memset(&nv_noev, 0, sizeof(nv_noev));
  memset(&nv_withev, 0, sizeof(nv_withev));
  nv_noev.idx = 0;
  nv_noev.gen = 7u;
  nv_noev.ev_ptr = "";
  nv_noev.ev_len = 0ULL;

  nv_withev.idx = 1;
  nv_withev.gen = 7u;
  nv_withev.ev_ptr = "actioncomponentsdirty";
  nv_withev.ev_len = strlen(nv_withev.ev_ptr);

  assert(sj_nv_has_event_name(NULL) == 0);
  assert(sj_nv_has_event_name((const uint8_t *)&nv_noev) == 0);
  assert(sj_nv_has_event_name((const uint8_t *)&nv_withev) == 1);

  /* Case 1: Clean layout — eventless NetVar sets dirty/nondefault ONLY, NOT event_mask. */
  memset(&cache, 0, sizeof(cache));
  vars[0] = (uint8_t *)&nv_noev;
  vars[1] = (uint8_t *)&nv_withev;
  cache.vars = vars;
  cache.count = 2;
  cache.mask_words = 1;
  cache.layout_gen = 7u;
  cache.layout_dirty = 0;

  sj_ent_cache_on_set(&cache, (uint8_t *)&nv_noev);
  assert((cache.dirty_mask[0] & 1ULL) == 1ULL);
  assert((cache.nondefault_mask[0] & 1ULL) == 1ULL);
  assert(cache.event_mask[0] == 0ULL);
  assert(cache.ev_dirty_cnt == 0u);
  assert(sj_ent_cache_has_pending_events(&cache, 2, 1) == 0);

  /* Event-bearing NetVar DOES set event_mask. */
  sj_ent_cache_on_set(&cache, (uint8_t *)&nv_withev);
  assert((cache.event_mask[0] & 2ULL) == 2ULL);
  assert(sj_ent_cache_has_pending_events(&cache, 2, 1) == 1);

  /* Case 2: SetPristine clears in_wall_queue = 0 AND all event/dirty masks! */
  cache.in_wall_queue = 1;
  sj_ent_cache_on_set_pristine(&cache);
  assert(cache.in_wall_queue == 0);
  assert(cache.dirty_mask[0] == 0ULL);
  assert(cache.nondefault_mask[0] == 0ULL);
  assert(cache.event_mask[0] == 0ULL);
  assert(cache.has_unknown_dirty == 0);
  assert(cache.ev_dirty_cnt == 0);
  assert(sj_ent_cache_has_pending_events(&cache, 2, 1) == 0);

  /* Case 3: Dirty layout — eventless NetVar must NOT touch ev_dirty_list or overflow! */
  cache.layout_dirty = 1;
  sj_ent_cache_on_set(&cache, (uint8_t *)&nv_noev);
  assert(cache.has_unknown_dirty == 1);
  assert(cache.ev_dirty_cnt == 0u);
  assert(cache.ev_dirty_list == NULL);
  assert(cache.ev_dirty_overflow == 0u);
  assert(sj_ent_cache_has_pending_events(&cache, 2, 1) == 0);

  /* Event-bearing NetVar in dirty layout records into ev_dirty_list. */
  sj_ent_cache_on_set(&cache, (uint8_t *)&nv_withev);
  assert(cache.ev_dirty_cnt == 1u);
  assert(cache.ev_dirty_list != NULL);
  assert(cache.ev_dirty_list[0] == (uint8_t *)&nv_withev);
  assert(sj_ent_cache_has_pending_events(&cache, 2, 1) == 1);

  /* Overflow or evfast_on==0 conservatively reports pending events. */
  assert(sj_ent_cache_has_pending_events(&cache, 2, 0) == 1);
  sj_ent_cache_on_set_pristine(&cache);
  assert(cache.ev_dirty_cnt == 0u);
  cache.ev_dirty_overflow = 1;
  assert(sj_ent_cache_has_pending_events(&cache, 2, 1) == 1);
  assert(sj_ent_cache_has_pending_events(&cache, 0, 1) == 0);

  free(cache.ev_dirty_list);
  printf("  [PASS] test_opt47_emwu_zero_churn\n");
}

/* =========================================================================
** Test 3: Opt 48 — Bullet MT v2 (1-Child Cache Recovery, Lower Thresholds,
**                  & Substep Cap Safety for 30 Hz and 60 Hz Modes)
** ========================================================================= */

static void test_opt48_bullet_mt_v2(void)
{
  const float dt30 = 1.0f / 30.0f;
  const float dt60 = 1.0f / 60.0f;
  int max_sub = 0;
  float fixed_dt = 0.0f;

  /* 48A: Opt 42C 1-child cache recovery decision */
  assert(sj_bt_cc_cache_can_recover(0, 0, 1, 1) == 1);
  assert(sj_bt_cc_cache_can_recover(0, 1, 1, 1) == 1);
  assert(sj_bt_cc_cache_can_recover(1, 1, 1, 1) == 2);
  assert(sj_bt_cc_cache_can_recover(1, 0, 1, 1) == 0);
  assert(sj_bt_cc_cache_can_recover(1, 1, 0, 1) == 0);
  assert(sj_bt_cc_cache_can_recover(0, 1, 1, 0) == 0);

  /* 48A: Lowered Opt 42D island parallel threshold (n_par >= 2, manifolds >= 24) */
  assert(sj_bt_should_parallel_islands(1, 40) == 0);
  assert(sj_bt_should_parallel_islands(2, 23) == 0);
  assert(sj_bt_should_parallel_islands(2, 24) == 1);
  assert(sj_bt_should_parallel_islands(4, 48) == 1);

  /* 48B: 30 Hz server mode (fixedTimeStep = 1/30 s) */
  sj_bt_compute_substep_params(dt30, 1, 0, dt30, dt60, &max_sub, &fixed_dt);
  assert(max_sub == 2 && fabsf(fixed_dt - dt30) < 1e-7f);

  sj_bt_compute_substep_params(dt30 * 3.0f, 1, 1, dt30, dt60, &max_sub, &fixed_dt);
  assert(max_sub == 1 && fabsf(fixed_dt - dt30) < 1e-7f);

  /* 48B: 60 Hz physics mode driven by 30 Hz tick (dt = 1/30 > 1.5 * 1/60):
     MUST keep maxSubSteps >= 2 so physics speed is NEVER halved, while capping
     lag catch-up from 4 -> 2! */
  sj_bt_compute_substep_params(dt30, 0, 1, dt30, dt60, &max_sub, &fixed_dt);
  assert(max_sub == 2 && fabsf(fixed_dt - dt60) < 1e-7f);

  sj_bt_compute_substep_params(dt30 * 3.0f, 0, 1, dt30, dt60, &max_sub, &fixed_dt);
  assert(max_sub == 2 && fabsf(fixed_dt - dt60) < 1e-7f);

  /* Stock (cap == 0) in 60 Hz mode stays 4. */
  sj_bt_compute_substep_params(dt30, 0, 0, dt30, dt60, &max_sub, &fixed_dt);
  assert(max_sub == 4 && fabsf(fixed_dt - dt60) < 1e-7f);

  /* ALL 60 Hz physics worlds unconditionally floor eff_cap >= 2 (eliminating
     41..59 FPS & 1.01x..1.49x m_localTime rollover substep loss, with 0% extra
     work at steady 60 Hz 1x since Bullet runs min(numSubSteps, maxSubSteps)). */
  sj_bt_compute_substep_params(dt60, 0, 1, dt30, dt60, &max_sub, &fixed_dt);
  assert(max_sub == 2 && fabsf(fixed_dt - dt60) < 1e-7f);

  sj_bt_compute_substep_params(1.0f / 50.0f, 0, 1, dt30, dt60, &max_sub, &fixed_dt);
  assert(max_sub == 2 && fabsf(fixed_dt - dt60) < 1e-7f);

  /* Rollover regression: 60 frames at 50 FPS (dt = 0.020s, total 1.20s) MUST
     match uncapped stock Bullet (maxSubSteps=4) with 0 dropped rollover substeps
     (whereas capping at 1 would drop to 60 substeps, losing ~16% physics speed). */
  {
    float local_time = 0.0f, stock_lt = 0.0f;
    int total_sub = 0, stock_sub = 0;
    int f;
    for (f = 0; f < 60; f++) {
      int n = 0, sn = 0;
      sj_bt_compute_substep_params(0.020f, 0, 1, dt30, dt60, &max_sub, &fixed_dt);
      local_time += 0.020f;
      if (local_time >= fixed_dt) {
        n = (int)(local_time / fixed_dt);
        local_time -= (float)n * fixed_dt;
      }
      total_sub += (n > max_sub) ? max_sub : n;

      stock_lt += 0.020f;
      if (stock_lt >= fixed_dt) {
        sn = (int)(stock_lt / fixed_dt);
        stock_lt -= (float)sn * fixed_dt;
      }
      stock_sub += (sn > 4) ? 4 : sn;
    }
    assert(total_sub == stock_sub && total_sub >= 71);
  }

  printf("  [PASS] test_opt48_bullet_mt_v2\n");
}

/* =========================================================================
** Test 4: Opt 49 — Fast AddTag (2048-Slot Intern Cache & 12-Tag SBO Insert)
** ========================================================================= */

typedef struct MockTagSet {
  uint32_t inline_buf[12]; /* +0x00..+0x2f */
  uint32_t *ptr;           /* +0x30 */
  uint32_t *heap;          /* +0x38 */
  uint32_t count;          /* +0x40 */
  uint32_t cap;            /* +0x44 */
  uint8_t  dirty;          /* +0x48 */
  uint8_t  pad[7];
} MockTagSet;

static void test_opt49_addtag_fast(void)
{
  /* 49A: 2048-slot direct-mapped HashString intern cache */
  {
    SjHsInternSlot cache[SJ_HS_INTERN_CACHE_SIZE];
    const char *s1 = "player";
    const char *s2 = "FX";
    const char *s_col = "colliding_slot";
    uint32_t h1 = sj_string_hash_fast(s1);
    uint32_t h2 = sj_string_hash_fast(s2);
    uint32_t h_col = h1 + SJ_HS_INTERN_CACHE_SIZE; /* same slot, different hash */

    memset(cache, 0, sizeof(cache));
    assert(sj_hs_intern_cache_lookup(cache, 0u) == NULL);
    assert(sj_hs_intern_cache_lookup(cache, h1) == NULL);

    sj_hs_intern_cache_store(cache, 0u, "ignored");
    assert(sj_hs_intern_cache_lookup(cache, 0u) == NULL);

    sj_hs_intern_cache_store(cache, h1, s1);
    sj_hs_intern_cache_store(cache, h2, s2);
    assert(sj_hs_intern_cache_lookup(cache, h1) == s1);
    assert(sj_hs_intern_cache_lookup(cache, h2) == s2);
    assert(sj_hs_intern_cache_lookup(cache, h_col) == NULL);

    /* Direct-mapped replacement on slot collision */
    sj_hs_intern_cache_store(cache, h_col, s_col);
    assert(sj_hs_intern_cache_lookup(cache, h_col) == s_col);
    assert(sj_hs_intern_cache_lookup(cache, h1) == NULL);
  }

  /* 49B: Inline 12-tag SBO & heap sorted insert */
  {
    MockTagSet ts;
    uint32_t heap_buf[16];
    const uint32_t tags_12[12] = {
      500u, 10u, 900u, 300u, 50u, 700u, 200u, 800u, 400u, 100u, 600u, 5u
    };
    uint32_t i;

    memset(&ts, 0, sizeof(ts));
    ts.ptr = ts.inline_buf;

    for (i = 0; i < 12u; i++) {
      ts.dirty = 0;
      assert(sj_tagset_try_insert_inline_u32((uint8_t *)&ts, tags_12[i]) == 1);
      assert(ts.count == i + 1u);
      assert(ts.dirty == 1u);
    }
    /* Verify strict ascending sort */
    for (i = 1u; i < 12u; i++)
      assert(ts.inline_buf[i - 1u] < ts.inline_buf[i]);

    /* Duplicate tag: returns 1, does NOT modify count or dirty! */
    ts.dirty = 0;
    assert(sj_tagset_try_insert_inline_u32((uint8_t *)&ts, 300u) == 1);
    assert(ts.count == 12u);
    assert(ts.dirty == 0u);

    /* 13th unique tag: SBO full -> returns 0 (caller falls back to 0x3463f0 spill). */
    assert(sj_tagset_try_insert_inline_u32((uint8_t *)&ts, 999u) == 0);
    assert(ts.count == 12u);
    assert(ts.dirty == 0u);

    /* Simulate spill to 16-element heap buffer */
    memcpy(heap_buf, ts.inline_buf, 12u * sizeof(uint32_t));
    ts.ptr = heap_buf;
    ts.heap = heap_buf;
    ts.cap = 16u;

    for (i = 0; i < 4u; i++) {
      ts.dirty = 0;
      assert(sj_tagset_try_insert_inline_u32((uint8_t *)&ts, 1000u + i * 7u) == 1);
      assert(ts.count == 13u + i);
      assert(ts.dirty == 1u);
    }
    for (i = 1u; i < 16u; i++)
      assert(heap_buf[i - 1u] < heap_buf[i]);

    /* 17th unique tag: heap full (count == cap) -> returns 0 (grow via 0x3463f0). */
    ts.dirty = 0;
    assert(sj_tagset_try_insert_inline_u32((uint8_t *)&ts, 2000u) == 0);
    assert(ts.count == 16u);
    assert(ts.dirty == 0u);
  }

  printf("  [PASS] test_opt49_addtag_fast\n");
}

/* =========================================================================
** Test 5: Opt 50 — Direct-Bridge DynamicShadow / AnimState:SetRayTestOnBB /
**                  Hide / Show + 8-Slot RM3 Client cmask Cache
** ========================================================================= */

typedef struct MockHashedStr {
  uint32_t hash;
  uint32_t pad;
  const char *str;
} MockHashedStr;

static void test_opt50_spawn_c_direct(void)
{
  /* 50A: DynamicShadow:SetSize & Enable */
  {
    uint8_t comp[0x40];
    memset(comp, 0, sizeof(comp));
    *(float *)(comp + 0x20) = 1.5f;
    *(float *)(comp + 0x24) = 0.75f;

    /* Unchanged -> no dirty bits */
    sj_dynshadow_set_size_raw(comp, 1.5f, 0.75f);
    assert(comp[0x2a] == 0u);

    /* Change width only -> bit 0x02 */
    sj_dynshadow_set_size_raw(comp, 2.0f, 0.75f);
    assert(*(float *)(comp + 0x20) == 2.0f);
    assert(comp[0x2a] == 0x02u);

    /* Change height only -> bit 0x04 */
    comp[0x2a] = 0u;
    sj_dynshadow_set_size_raw(comp, 2.0f, 1.25f);
    assert(*(float *)(comp + 0x24) == 1.25f);
    assert(comp[0x2a] == 0x04u);

    /* NaN triggers dirty bit (matches ucomiss + jp) */
    comp[0x2a] = 0u;
    sj_dynshadow_set_size_raw(comp, NAN, 1.25f);
    assert((comp[0x2a] & 0x02u) != 0u);

    /* Enable toggles bit 0x01 via XOR */
    comp[0x28] = 0u;
    comp[0x2a] = 0u;
    sj_dynshadow_enable_raw(comp, 0);
    assert(comp[0x2a] == 0u && comp[0x28] == 0u);
    sj_dynshadow_enable_raw(comp, 1);
    assert(comp[0x2a] == 1u && comp[0x28] == 1u);
    sj_dynshadow_enable_raw(comp, 1);
    assert(comp[0x2a] == 1u && comp[0x28] == 1u);
    sj_dynshadow_enable_raw(comp, 0);
    assert(comp[0x2a] == 0u && comp[0x28] == 0u);
  }

  /* 50A: AnimState:SetRayTestOnBB */
  {
    uint8_t anim[0x100];
    memset(anim, 0, sizeof(anim));
    sj_anim_set_ray_test_on_bb_raw(anim, 0);
    assert(*(uint32_t *)(anim + 0xa0) == 0u && anim[0x98] == 0u);
    sj_anim_set_ray_test_on_bb_raw(anim, 1);
    assert(*(uint32_t *)(anim + 0xa0) == 0x10000u && anim[0x98] == 1u);
    sj_anim_set_ray_test_on_bb_raw(anim, 1);
    assert(*(uint32_t *)(anim + 0xa0) == 0x10000u && anim[0x98] == 1u);
    sj_anim_set_ray_test_on_bb_raw(anim, 0);
    assert(*(uint32_t *)(anim + 0xa0) == 0u && anim[0x98] == 0u);
  }

  /* 50B: AnimState:Hide & Show inline sorted vector + dirty bit 0x80 */
  {
    uint8_t anim[0x100];
    uint8_t m_anim[0x150];
    MockHashedStr buf[6];
    const uint32_t hashes[6] = { 400u, 100u, 600u, 200u, 500u, 300u };
    const char *names[6] = { "h400", "h100", "h600", "h200", "h500", "h300" };
    int i;

    memset(anim, 0, sizeof(anim));
    memset(m_anim, 0, sizeof(m_anim));
    memset(buf, 0, sizeof(buf));
    *(void **)(anim + 0xf0) = m_anim;
    *(MockHashedStr **)(m_anim + 0x130) = buf;
    *(MockHashedStr **)(m_anim + 0x138) = buf;
    *(MockHashedStr **)(m_anim + 0x140) = buf + 6;

    for (i = 0; i < 6; i++) {
      *(uint32_t *)(anim + 0xa0) = 0u;
      assert(sj_anim_hide_inline(anim, hashes[i], names[i]) == 1);
      assert((*(uint32_t *)(anim + 0xa0) & 0x80u) == 0x80u);
    }
    assert(*(MockHashedStr **)(m_anim + 0x138) == buf + 6);
    for (i = 0; i < 6; i++)
      assert(buf[i].hash == (uint32_t)((i + 1) * 100));
    assert(strcmp(buf[0].str, "h100") == 0);
    assert(strcmp(buf[5].str, "h600") == 0);

    /* Duplicate hide: returns 1, does NOT set dirty bit */
    *(uint32_t *)(anim + 0xa0) = 0u;
    assert(sj_anim_hide_inline(anim, 300u, "h300") == 1);
    assert(*(uint32_t *)(anim + 0xa0) == 0u);

    /* Realloc needed when end == cap: returns 0 without mutating vector */
    assert(sj_anim_hide_inline(anim, 700u, "h700") == 0);
    assert(*(MockHashedStr **)(m_anim + 0x138) == buf + 6);

    /* Show absent hash: no-op, no dirty bit */
    *(uint32_t *)(anim + 0xa0) = 0u;
    sj_anim_show_inline(anim, 999u);
    assert(*(uint32_t *)(anim + 0xa0) == 0u);
    assert(*(MockHashedStr **)(m_anim + 0x138) == buf + 6);

    /* Show first (100), middle (300), and last (600) */
    sj_anim_show_inline(anim, 100u);
    assert((*(uint32_t *)(anim + 0xa0) & 0x80u) == 0x80u);
    *(uint32_t *)(anim + 0xa0) = 0u;
    sj_anim_show_inline(anim, 300u);
    assert((*(uint32_t *)(anim + 0xa0) & 0x80u) == 0x80u);
    *(uint32_t *)(anim + 0xa0) = 0u;
    sj_anim_show_inline(anim, 600u);
    assert((*(uint32_t *)(anim + 0xa0) & 0x80u) == 0x80u);

    assert(*(MockHashedStr **)(m_anim + 0x138) == buf + 3);
    assert(buf[0].hash == 200u && strcmp(buf[0].str, "h200") == 0);
    assert(buf[1].hash == 400u && strcmp(buf[1].str, "h400") == 0);
    assert(buf[2].hash == 500u && strcmp(buf[2].str, "h500") == 0);
  }

  /* 50D: 8-slot RM3 client cmask cache */
  {
    SjCliCmaskCache cc;
    uint64_t cm = 0;
    uint32_t i;
    int nm_a = 1, sess_a = 2, root_a = 3, root_b = 4;

    sj_cli_cmask_cache_reset(&cc);
    assert(sj_cli_cmask_cache_sync(&cc, &nm_a, &sess_a, &root_a, 8u) == 1);
    assert(sj_cli_cmask_cache_sync(&cc, &nm_a, &sess_a, &root_a, 8u) == 0);

    for (i = 0; i < SJ_CLI_CMASK_CACHE_SLOTS; i++) {
      assert(sj_cli_cmask_cache_lookup(&cc, 0x1000ULL + i, (uint16_t)(5000u + i), &cm) == -1);
      sj_cli_cmask_cache_store(&cc, 0x1000ULL + i, (uint16_t)(5000u + i),
                               (i != 7u), 1ULL << i);
    }
    for (i = 0; i < 7u; i++) {
      assert(sj_cli_cmask_cache_lookup(&cc, 0x1000ULL + i, (uint16_t)(5000u + i), &cm) == 1);
      assert(cm == (1ULL << i));
    }
    /* Slot 7 was stored as not-found (found=0) */
    assert(sj_cli_cmask_cache_lookup(&cc, 0x1007ULL, 5007u, &cm) == 0);
    assert(cm == 0ULL);

    /* 9th entry evicts slot 0 (FIFO), preserving slots 1..7 */
    sj_cli_cmask_cache_store(&cc, 0x2000ULL, 6000u, 1, 0x8000ULL);
    assert(sj_cli_cmask_cache_lookup(&cc, 0x1000ULL, 5000u, &cm) == -1);
    assert(sj_cli_cmask_cache_lookup(&cc, 0x2000ULL, 6000u, &cm) == 1);
    assert(cm == 0x8000ULL);
    assert(sj_cli_cmask_cache_lookup(&cc, 0x1001ULL, 5001u, &cm) == 1);

    /* RB-tree root change invalidates entire cache */
    assert(sj_cli_cmask_cache_sync(&cc, &nm_a, &sess_a, &root_b, 8u) == 1);
    assert(sj_cli_cmask_cache_lookup(&cc, 0x2000ULL, 6000u, &cm) == -1);
    assert(sj_cli_cmask_cache_lookup(&cc, 0x1001ULL, 5001u, &cm) == -1);

    /* Count change also invalidates */
    sj_cli_cmask_cache_store(&cc, 0x2000ULL, 6000u, 1, 0x8000ULL);
    assert(sj_cli_cmask_cache_sync(&cc, &nm_a, &sess_a, &root_b, 9u) == 1);
    assert(sj_cli_cmask_cache_lookup(&cc, 0x2000ULL, 6000u, &cm) == -1);
  }

  printf("  [PASS] test_opt50_spawn_c_direct\n");
}

int main(void)
{
  printf("Running StarveJIT DST Linux Opts Round 11 (Opts 46-50) unit tests...\n");
  test_opt46_flush_fast();
  test_opt47_emwu_zero_churn();
  test_opt48_bullet_mt_v2();
  test_opt49_addtag_fast();
  test_opt50_spawn_c_direct();
  printf("ALL Round 11 (Opts 46-50) unit tests PASSED.\n");
  return 0;
}
