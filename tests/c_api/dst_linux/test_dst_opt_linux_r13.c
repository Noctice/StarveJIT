/*
** Standalone ASan/UBSan host C unit tests for StarveJIT Linux Server Engine
** Optimizations Round 13 (Opts 56, 57, 58, 55D):
**   - Opt 56:  Net WallUpdate fast path (inline 4-slot dirty-event list +
**              slab promotion + single-probe EMWU decision gate)
**   - Opt 57A: 128-slot direct-mapped open-addressing component awake-pool hash
**   - Opt 57C: Batched Connection_RM3 4-list LastSerializationResult* compaction
**              and unique pointer deduplication
**   - Opt 58:  Bitwise-safe AnimState SetAddColour/SetMultColour RGBA dedup &
**              1-entry MRU (-0.0/+0.0/NaN/clamping/stale cur_rgba safety)
**   - Opt 55D: Giant-island graph-colored parallel Bullet constraint solver
**              (static-body non-conflict, 2-direction friction binding,
**               high-degree overflow bucket, 4-thread race-free execution test)
*/

#define _GNU_SOURCE
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sj_dst_opt_linux.h"

/* =========================================================================
** Test 1: Opt 56 — Single-Probe EMWU Gate + Inline 4-Slot Dirty-Event List
** ========================================================================= */

static void init_fake_netvar(uint8_t nv[0x40], const char *ev_name)
{
  memset(nv, 0, 0x40);
  nv[0x08] = 0x0bu;
  if (ev_name) {
    uint64_t len = (uint64_t)strlen(ev_name);
    memcpy(nv + 0x10, &ev_name, sizeof(ev_name));
    memcpy(nv + 0x18, &len, sizeof(len));
  }
}

static void test_opt56_emwu_and_inline_ev_list(void)
{
  SjEntNetCache c;
  uint8_t nvs[40][0x40];
  int i;

  /* 1A: Single-probe gate avoids wasted ev_count==0 probe on fast paths. */
  assert(sj_emwu_should_early_probe(1, 0, 100, 1) == 0);
  assert(sj_emwu_should_early_probe(0, 1, 100, 1) == 0);
  assert(sj_emwu_should_early_probe(0, 0, 8,   1) == 0);
  assert(sj_emwu_should_early_probe(0, 0, 16,  1) == 0);
  assert(sj_emwu_should_early_probe(0, 0, 17,  1) == 1);
  assert(sj_emwu_should_early_probe(1, 0, 4,   0) == 1); /* legacy fallback */

  /* 1B: Inline 4-slot dirty-event list -> zero slab alloc for 1..4 netvars. */
  memset(&c, 0, sizeof(c));
  c.layout_dirty = 1;
  for (i = 0; i < 40; i++)
    init_fake_netvar(nvs[i], "actioncomponentsdirty");

  /* 1..4 distinct event netvars stay inside c.ev_dirty_inline. */
  for (i = 0; i < 4; i++) {
    sj_ent_cache_on_set(&c, nvs[i]);
    assert(c.ev_dirty_list == c.ev_dirty_inline);
    assert(c.ev_dirty_cnt == (uint8_t)(i + 1));
    assert(c.ev_dirty_overflow == 0);
    assert(c.ev_dirty_inline[i] == nvs[i]);
  }
  /* Duplicate sets do not grow count or promote to slab. */
  sj_ent_cache_on_set(&c, nvs[0]);
  sj_ent_cache_on_set(&c, nvs[3]);
  assert(c.ev_dirty_list == c.ev_dirty_inline);
  assert(c.ev_dirty_cnt == 4);

  /* Clear inline buffer safely (must NOT free inline array!). */
  sj_ent_cache_clear_ev_dirty(&c);
  assert(c.ev_dirty_list == NULL);
  assert(c.ev_dirty_cnt == 0);
  assert(c.ev_dirty_overflow == 0);

  /* 5th distinct event netvar promotes cleanly to 32-slot heap slab. */
  for (i = 0; i < 5; i++)
    sj_ent_cache_on_set(&c, nvs[i]);
  assert(c.ev_dirty_list != NULL);
  assert(c.ev_dirty_list != c.ev_dirty_inline);
  assert(c.ev_dirty_cnt == 5);
  assert(c.ev_dirty_overflow == 0);
  for (i = 0; i < 5; i++)
    assert(c.ev_dirty_list[i] == nvs[i]);

  /* Up to 32 distinct netvars fit; 33rd sets ev_dirty_overflow cleanly. */
  for (i = 5; i < 32; i++)
    sj_ent_cache_on_set(&c, nvs[i]);
  assert(c.ev_dirty_cnt == 32);
  assert(c.ev_dirty_overflow == 0);
  sj_ent_cache_on_set(&c, nvs[32]);
  assert(c.ev_dirty_overflow == 1);

  sj_ent_cache_clear_ev_dirty(&c);
  assert(c.ev_dirty_list == NULL);
  assert(c.ev_dirty_cnt == 0);
  assert(c.ev_dirty_overflow == 0);

  /* Eventless netvars never allocate ev_dirty_list. */
  {
    uint8_t evless[0x40];
    init_fake_netvar(evless, NULL);
    sj_ent_cache_on_set(&c, evless);
    assert(c.ev_dirty_list == NULL);
    assert(c.ev_dirty_cnt == 0);
    assert(sj_ent_cache_has_pending_events(&c, 5, 1) == 0);
  }

  printf("  [PASS] Opt 56: single-probe EMWU gate & inline 4-slot dirty-event list\n");
}

/* =========================================================================
** Test 2: Opt 57A — 128-Slot Direct-Mapped Component Awake-Pool Hash
** ========================================================================= */

static void test_opt57a_comp_awake_ht(void)
{
  SjCompAwakeHtSlot ht[SJ_COMP_AWAKE_HT_SIZE];
  uint8_t dummy_vecs[64][64];
  uint8_t missing_vec[64];
  uint32_t i;

  memset(ht, 0, sizeof(ht));
  assert(sj_comp_awake_ht_lookup(ht, NULL) == 0u);
  assert(sj_comp_awake_ht_lookup(NULL, dummy_vecs[0]) == 0u);
  assert(sj_comp_awake_ht_lookup(ht, missing_vec) == 0u);

  for (i = 0; i < 64u; i++) {
    assert(sj_comp_awake_ht_lookup(ht, dummy_vecs[i]) == 0u);
    sj_comp_awake_ht_insert(ht, dummy_vecs[i], i);
    assert(sj_comp_awake_ht_lookup(ht, dummy_vecs[i]) == i + 1u);
  }

  /* Verify all 64 pools resolve with zero collisions lost and miss returns 0. */
  for (i = 0; i < 64u; i++)
    assert(sj_comp_awake_ht_lookup(ht, dummy_vecs[i]) == i + 1u);
  assert(sj_comp_awake_ht_lookup(ht, missing_vec) == 0u);

  /* Idempotent overwrite check. */
  sj_comp_awake_ht_insert(ht, dummy_vecs[17], 42u);
  assert(sj_comp_awake_ht_lookup(ht, dummy_vecs[17]) == 43u);

  printf("  [PASS] Opt 57A: 128-slot direct-mapped component awake-pool hash\n");
}

/* =========================================================================
** Test 3: Opt 57C — Batched Connection_RM3 4-List LSR Compaction & Dedup
** ========================================================================= */

typedef struct FakeLsr {
  void *replica;
  uint64_t tag;
} FakeLsr;

static int test_ptr_cmp(const void *a, const void *b)
{
  uintptr_t pa = *(const uintptr_t *)a;
  uintptr_t pb = *(const uintptr_t *)b;
  return (pa < pb) ? -1 : ((pa > pb) ? 1 : 0);
}

static void test_opt57c_rm3_lsr_batch(void)
{
  enum { N = 1200, K = 350 };
  static uint8_t reps[N][16];
  static FakeLsr lsrs[N];
  void *lists[4][N];
  uint32_t lens[4] = { 0, 0, 0, 0 };
  void *rem_sorted[K];
  void *removed_lsrs[N * 4];
  size_t removed_cnt = 0;
  uint32_t i, l;
  size_t rk = 0;

  for (i = 0; i < N; i++) {
    lsrs[i].replica = &reps[i][0];
    lsrs[i].tag = (uint64_t)i;
    /* List 0 (constructed): all N */
    lists[0][lens[0]++] = &lsrs[i];
    /* List 1 (queryToConstruct): even indices */
    if ((i & 1u) == 0u) lists[1][lens[1]++] = &lsrs[i];
    /* List 2 (queryToSerialize): i % 3 == 0 */
    if ((i % 3u) == 0u) lists[2][lens[2]++] = &lsrs[i];
    /* List 3 (queryToDestruct): i % 5 == 0 */
    if ((i % 5u) == 0u) lists[3][lens[3]++] = &lsrs[i];
  }

  /* Select K=350 scattered replicas to destroy. */
  for (i = 0; i < N && rk < K; i++) {
    if ((i * 7u + 3u) % 10u < 3u)
      rem_sorted[rk++] = &reps[i][0];
  }
  assert(rk == K);
  qsort(rem_sorted, rk, sizeof(void *), test_ptr_cmp);

  for (l = 0; l < 4u; l++) {
    uint32_t new_n = sj_rm3_compact_lsr_list(
        lists[l], lens[l], rem_sorted, rk,
        removed_lsrs, &removed_cnt, N * 4);
    uint32_t prev_tag = 0;
    for (i = 0; i < new_n; i++) {
      FakeLsr *f = (FakeLsr *)lists[l][i];
      assert(!sj_rm3_bsearch_ptr(rem_sorted, rk, f->replica));
      if (i > 0) assert(f->tag > prev_tag); /* strict relative order preserved */
      prev_tag = (uint32_t)f->tag;
    }
    if (l == 0)
      assert(new_n == N - K);
  }

  /* Deduplicate collected LSR pointers: must equal exact K unique destroyed LSRs! */
  {
    size_t uniq = sj_rm3_dedup_ptrs(removed_lsrs, removed_cnt);
    assert(uniq == K);
    for (i = 0; i < uniq; i++) {
      FakeLsr *f = (FakeLsr *)removed_lsrs[i];
      assert(sj_rm3_bsearch_ptr(rem_sorted, rk, f->replica));
      if (i > 0) assert(removed_lsrs[i] != removed_lsrs[i - 1]);
    }
  }

  printf("  [PASS] Opt 57C: Connection_RM3 4-list LSR batch compaction & dedup\n");
}

/* =========================================================================
** Test 4: Opt 58 — AnimState Bitwise RGBA Dedup & 1-Entry MRU
** ========================================================================= */

static void test_opt58_anim_rgba_dedup(void)
{
  SjAnimRgbaMru mru;
  int dummy_comp_a = 1, dummy_comp_b = 2;
  uint32_t out = 0;
  double fr = 82.0 / 255.0, fg = 115.0 / 255.0, fb = 124.0 / 255.0, fa = 0.0;
  uint32_t freeze_packed = 82u | (115u << 8) | (124u << 16) | (0u << 24);
  double neg_zero = -0.0;
  double qnan = strtod("NAN", NULL);

  memset(&mru, 0, sizeof(mru));

  /* Freezable:UpdateTint() exact freeze tint dedup. */
  assert(sj_anim_rgba_dedup_raw(0u, fr, fg, fb, fa, &out) == 0);
  assert(out == freeze_packed);
  assert(sj_anim_rgba_dedup_raw(freeze_packed, fr, fg, fb, fa, &out) == 1);

  /* MRU hit on same component + same cur_rgba + identical IEEE-754 bits. */
  sj_anim_rgba_mru_store(&mru, &dummy_comp_a, fr, fg, fb, fa, freeze_packed);
  assert(sj_anim_rgba_mru_hit(&mru, &dummy_comp_a, freeze_packed, fr, fg, fb, fa) == 1);

  /* Different component or mutated cur_rgba must miss MRU. */
  assert(sj_anim_rgba_mru_hit(&mru, &dummy_comp_b, freeze_packed, fr, fg, fb, fa) == 0);
  assert(sj_anim_rgba_mru_hit(&mru, &dummy_comp_a, 0u, fr, fg, fb, fa) == 0);

  /* -0.0 vs +0.0: bitwise MRU distinguishes them safely; packed dedup matches 0. */
  sj_anim_rgba_mru_store(&mru, &dummy_comp_a, 0.0, 0.0, 0.0, 0.0, 0u);
  assert(sj_anim_rgba_mru_hit(&mru, &dummy_comp_a, 0u, 0.0, 0.0, 0.0, 0.0) == 1);
  assert(sj_anim_rgba_mru_hit(&mru, &dummy_comp_a, 0u, neg_zero, 0.0, 0.0, 0.0) == 0);
  assert(sj_anim_rgba_dedup_raw(0u, neg_zero, 0.0, 0.0, 0.0, &out) == 1);
  assert(out == 0u);

  /* NaN never poisons MRU and clamps to 0xff matching stock 0xd8c49. */
  sj_anim_rgba_mru_store(&mru, &dummy_comp_a, qnan, 0.0, 0.0, 0.0, 0xffu);
  assert(mru.valid == 0u);
  assert(sj_anim_rgba_mru_hit(&mru, &dummy_comp_a, 0xffu, qnan, 0.0, 0.0, 0.0) == 0);
  assert(sj_anim_rgba_dedup_raw(0u, qnan, -0.5, 2.5, 1.0, &out) == 0);
  assert(out == (0xffu | (0x00u << 8) | (0xffu << 16) | (0xffu << 24)));
  assert(sj_anim_rgba_dedup_raw(out, qnan, -1.0, 99.0, 1.0, NULL) == 1);

  printf("  [PASS] Opt 58: AnimState bitwise RGBA dedup & MRU (-0.0/NaN/clamp safe)\n");
}

/* =========================================================================
** Test 5: Opt 55D — Giant-Island Graph Coloring + 4-Thread Concurrency Stress
** ========================================================================= */

typedef struct TestParSolverCtx {
  int32_t n_bodies;
  const uint8_t *dyn;
  const int32_t *c_a;
  const int32_t *c_b;
  const int32_t *c_ord;
  const int32_t *c_f0;
  const int32_t *c_f1;
  const SjBtColorPlan *plan;
  int32_t nthreads;
  double *body_acc;        /* non-atomic: ASan/race-check verifies exact sum! */
  _Atomic uint32_t *active_owner; /* detects any concurrent write to same dynamic body! */
  _Atomic uint32_t bar_arrived;
  _Atomic uint32_t bar_sense;
} TestParSolverCtx;

typedef struct TestWorkerArg {
  TestParSolverCtx *ctx;
  int tid;
} TestWorkerArg;

static void test_barrier(TestParSolverCtx *ctx, uint32_t *sense)
{
  uint32_t target = (*sense) ^ 1u;
  *sense = target;
  if (atomic_fetch_add_explicit(&ctx->bar_arrived, 1u, memory_order_acq_rel) + 1u ==
      (uint32_t)ctx->nthreads) {
    atomic_store_explicit(&ctx->bar_arrived, 0u, memory_order_relaxed);
    atomic_store_explicit(&ctx->bar_sense, target, memory_order_release);
  } else {
    while (atomic_load_explicit(&ctx->bar_sense, memory_order_acquire) != target) {
      __asm__ volatile("pause" ::: "memory");
    }
  }
}

static void *test_par_solver_thread(void *arg)
{
  TestWorkerArg *wa = (TestWorkerArg *)arg;
  TestParSolverCtx *ctx = wa->ctx;
  int tid = wa->tid;
  int nt = ctx->nthreads;
  uint32_t sense = 0u;
  int32_t iter, col;

  for (iter = 0; iter < 4; iter++) {
    for (col = 0; col < ctx->plan->n_colors; col++) {
      int32_t base = ctx->plan->color_off[col];
      int32_t cnt = ctx->plan->color_off[col + 1] - base;
      int32_t s = (int32_t)(((int64_t)cnt * tid) / nt);
      int32_t e = (int32_t)(((int64_t)cnt * (tid + 1)) / nt);
      int32_t k;
      for (k = s; k < e; k++) {
        int32_t ci = ctx->c_ord[base + k];
        int32_t a = ctx->c_a[ci];
        int32_t b = ctx->c_b[ci];
        /* Assert exclusive ownership of dynamic bodies inside this color bucket! */
        if (ctx->dyn[a]) {
          uint32_t prev = atomic_exchange_explicit(&ctx->active_owner[a], (uint32_t)(tid + 1), memory_order_acq_rel);
          assert(prev == 0u);
          ctx->body_acc[a] += 1.0;
          if (ctx->c_f0[ci] >= 0) ctx->body_acc[a] += 0.25;
          if (ctx->c_f1[ci] >= 0) ctx->body_acc[a] += 0.25;
          atomic_store_explicit(&ctx->active_owner[a], 0u, memory_order_release);
        }
        if (ctx->dyn[b]) {
          uint32_t prev = atomic_exchange_explicit(&ctx->active_owner[b], (uint32_t)(tid + 1), memory_order_acq_rel);
          assert(prev == 0u);
          ctx->body_acc[b] += 1.0;
          if (ctx->c_f0[ci] >= 0) ctx->body_acc[b] += 0.25;
          if (ctx->c_f1[ci] >= 0) ctx->body_acc[b] += 0.25;
          atomic_store_explicit(&ctx->active_owner[b], 0u, memory_order_release);
        }
      }
      test_barrier(ctx, &sense);
    }
  }
  return NULL;
}

static void test_opt55d_giant_island_coloring_and_mt(void)
{
  /* Threshold gate tests. */
  assert(sj_bt_should_parallel_giant_island(95, 0, 4) == 0);
  assert(sj_bt_should_parallel_giant_island(96, 0, 4) == 1);
  assert(sj_bt_should_parallel_giant_island(500, 1, 4) == 0);
  assert(sj_bt_should_parallel_giant_island(500, 0, 1) == 0);

  /* Realistic 30x30 = 900 dynamic creatures + 1 static ground body (body 0):
     900 ground contacts + ~1,740 grid-neighbor contacts = 2,640 contacts,
     2 friction directions each = 5,280 frictions! */
  {
    enum { GRID = 30, NDYN = GRID * GRID, NBODIES = NDYN + 1 };
    uint8_t dyn[NBODIES];
    int32_t c_a[4096], c_b[4096];
    int32_t f_ci[8192];
    int32_t c_ord[4096], c_f0[4096], c_f1[4096], f_ovf[8192];
    SjBtColorPlan plan;
    int32_t nc = 0, nf = 0;
    int32_t i, r, c, col;
    double expected_acc[NBODIES];
    double body_acc[NBODIES];
    _Atomic uint32_t active_owner[NBODIES];

    dyn[0] = 0u; /* static ground plane */
    expected_acc[0] = 0.0;
    body_acc[0] = 0.0;
    atomic_init(&active_owner[0], 0u);
    for (i = 1; i < NBODIES; i++) {
      dyn[i] = 1u;
      expected_acc[i] = 0.0;
      body_acc[i] = 0.0;
      atomic_init(&active_owner[i], 0u);
    }

    /* Ground contacts: every creature resting on static ground body 0. */
    for (i = 1; i <= NDYN; i++) {
      c_a[nc] = i;
      c_b[nc] = 0;
      f_ci[nf++] = nc;
      f_ci[nf++] = nc;
      expected_acc[i] += 4.0 * 1.5; /* 4 iters * (1.0 contact + 2*0.25 fric) */
      nc++;
    }
    /* Planar creature-creature contacts (right, down, diagonal). */
    for (r = 0; r < GRID; r++) {
      for (c = 0; c < GRID; c++) {
        int32_t u = 1 + r * GRID + c;
        if (c + 1 < GRID) {
          int32_t v = u + 1;
          c_a[nc] = u; c_b[nc] = v;
          f_ci[nf++] = nc; f_ci[nf++] = nc;
          expected_acc[u] += 4.0 * 1.5;
          expected_acc[v] += 4.0 * 1.5;
          nc++;
        }
        if (r + 1 < GRID) {
          int32_t v = u + GRID;
          c_a[nc] = u; c_b[nc] = v;
          f_ci[nf++] = nc; f_ci[nf++] = nc;
          expected_acc[u] += 4.0 * 1.5;
          expected_acc[v] += 4.0 * 1.5;
          nc++;
        }
      }
    }

    assert(sj_bt_color_constraints(NBODIES, dyn, nc, c_a, c_b, nf, f_ci,
                                   c_ord, c_f0, c_f1, f_ovf, &plan) == 1);
    /* Static ground body 0 does NOT conflict -> tiny chromatic number! */
    assert(plan.n_colors >= 2 && plan.n_colors <= 12);
    assert(plan.overflow_cnt == 0);
    assert(plan.fric_overflow_cnt == 0);
    assert(plan.color_off[plan.n_colors] == nc);

    /* Verify strict independent-set invariant on EVERY color bucket! */
    {
      uint8_t seen[NBODIES];
      uint8_t contact_seen[4096];
      memset(contact_seen, 0, (size_t)nc);
      for (col = 0; col < plan.n_colors; col++) {
        int32_t k;
        memset(seen, 0, sizeof(seen));
        for (k = plan.color_off[col]; k < plan.color_off[col + 1]; k++) {
          int32_t ci = c_ord[k];
          int32_t a = c_a[ci], b = c_b[ci];
          assert(ci >= 0 && ci < nc);
          assert(contact_seen[ci] == 0);
          contact_seen[ci] = 1;
          if (dyn[a]) { assert(seen[a] == 0); seen[a] = 1; }
          if (dyn[b]) { assert(seen[b] == 0); seen[b] = 1; }
          assert(c_f0[ci] >= 0 && c_f1[ci] >= 0 && c_f0[ci] != c_f1[ci]);
        }
      }
      for (i = 0; i < nc; i++) assert(contact_seen[i] == 1);
    }

    /* Execute real 4-thread parallel iterations with atomic race detector! */
    {
      TestParSolverCtx ctx;
      pthread_t tids[4];
      TestWorkerArg args[4];
      int t;
      ctx.n_bodies = NBODIES;
      ctx.dyn = dyn;
      ctx.c_a = c_a;
      ctx.c_b = c_b;
      ctx.c_ord = c_ord;
      ctx.c_f0 = c_f0;
      ctx.c_f1 = c_f1;
      ctx.plan = &plan;
      ctx.nthreads = 4;
      ctx.body_acc = body_acc;
      ctx.active_owner = active_owner;
      atomic_init(&ctx.bar_arrived, 0u);
      atomic_init(&ctx.bar_sense, 0u);

      for (t = 0; t < 4; t++) {
        args[t].ctx = &ctx;
        args[t].tid = t;
        assert(pthread_create(&tids[t], NULL, test_par_solver_thread, &args[t]) == 0);
      }
      for (t = 0; t < 4; t++)
        assert(pthread_join(tids[t], NULL) == 0);

      for (i = 1; i < NBODIES; i++)
        assert(fabs(body_acc[i] - expected_acc[i]) < 1e-9);
    }
  }

  /* High-degree (>64) star graph must route excess contacts & frictions to overflow! */
  {
    enum { NB = 80, NC = 75 };
    uint8_t dyn[NB];
    int32_t c_a[NC], c_b[NC], f_ci[NC * 3];
    int32_t c_ord[NC], c_f0[NC], c_f1[NC], f_ovf[NC * 3];
    SjBtColorPlan plan;
    int32_t i, nf = 0;

    for (i = 0; i < NB; i++) dyn[i] = 1u;
    for (i = 0; i < NC; i++) {
      c_a[i] = 0;          /* star hub of degree 75 > 64! */
      c_b[i] = i + 1;
      f_ci[nf++] = i;
      f_ci[nf++] = i;
      if (i == 0) f_ci[nf++] = i; /* 3rd friction on contact 0 -> fric_overflow */
    }
    f_ci[nf++] = -1; /* invalid contact idx -> fric_overflow */

    assert(sj_bt_color_constraints(NB, dyn, NC, c_a, c_b, nf, f_ci,
                                   c_ord, c_f0, c_f1, f_ovf, &plan) == 1);
    assert(plan.n_colors == 64);
    assert(plan.overflow_cnt == NC - 64);
    /* 11 overflow contacts * 2 frics + 1 extra 3rd fric + 1 invalid idx = 24 */
    assert(plan.fric_overflow_cnt == (NC - 64) * 2 + 2);
  }

  printf("  [PASS] Opt 55D: giant-island graph coloring, overflow & 4-thread race check\n");
}

int main(void)
{
  printf("=== StarveJIT Linux Server Engine Opts Round 13 Unit Tests ===\n");
  test_opt56_emwu_and_inline_ev_list();
  test_opt57a_comp_awake_ht();
  test_opt57c_rm3_lsr_batch();
  test_opt58_anim_rgba_dedup();
  test_opt55d_giant_island_coloring_and_mt();
  printf("ALL ROUND 13 TESTS PASSED!\n");
  return 0;
}
