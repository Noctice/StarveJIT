/*
** StarveJIT Round 28B (Opts 71B-71F) Linux Server C++ Engine Opt Unit Tests
*/

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../dst/opt/sj_dst_opt_linux.h"

/* =========================================================================
** 71B: Hoisted ServerSleepPred::operator() (0x2747c0) client snapshot eval
** ========================================================================= */
static const void *g_test_desc_ent = NULL;
static const void *g_test_desc_anc = NULL;

static int test_is_descendant_cb(const void *ent, const void *anc)
{
  return (ent == g_test_desc_ent && anc == g_test_desc_anc) ? 1 : 0;
}

static void test_71b_server_sleep_pred_eval(void)
{
  SjFlushClientSnap snap;
  uint64_t awake_mask = 0xdeadbeefULL;
  uint8_t should_sleep = 99u;
  int dummy_ent = 1, dummy_root = 2, dummy_p0 = 3, dummy_p1 = 4;

  /* 1. Invalid snapshot -> returns 0 (caller falls back to stock). */
  memset(&snap, 0, sizeof(snap));
  snap.valid = 0;
  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       0.0f, 0.0f, 1, 0ULL, 0u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 0);

  /* 2. Empty client snapshot (headless 0 players): everything sleeps, mask=0. */
  snap.valid = 1;
  snap.count = 0u;
  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       10.0f, 20.0f, 1, 0x7ULL, 0u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 1);
  assert(awake_mask == 0ULL);
  assert(should_sleep == 1u);

  /* 3. Single client at (0, 0), bit 0x4:
        Wake threshold^2 = 4096.0f (r = 64.0), Sleep threshold^2 = 5898.240234375f (r = 76.8). */
  snap.count = 1u;
  snap.entries[0].player_ent = &dummy_p0;
  snap.entries[0].px = 0.0f;
  snap.entries[0].pz = 0.0f;
  snap.entries[0].client_bit = (1ULL << 2);

  /* Inside wake radius (dist = 50 -> r2 = 2500 < 4096): wakes even if sleeping & vismask=0! */
  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       30.0f, 40.0f, 1, 0ULL, 1u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 1);
  assert(awake_mask == (1ULL << 2));
  assert(should_sleep == 0u);

  /* Hysteresis band (dist = 70 -> r2 = 4900, between 4096 and 5898.24):
     net+0x1c0 is mSleepMask (~awake_mask): bit CLEAR = awake, bit SET = sleeping!
     - If currently awake for client (cur_vismask has bit CLEAR = 0): stays awake!
     - If currently sleeping for client (cur_vismask has bit SET): stays asleep! */
  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       70.0f, 0.0f, 1, 0ULL, 0u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 1);
  assert(awake_mask == (1ULL << 2));
  assert(should_sleep == 0u);

  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       70.0f, 0.0f, 1, (1ULL << 2), 1u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 1);
  assert(awake_mask == 0ULL);
  assert(should_sleep == 1u);

  /* Outside sleep radius (dist = 80 -> r2 = 6400 > 5898.24): sleeps even if was awake. */
  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       80.0f, 0.0f, 1, 0ULL, 0u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 1);
  assert(awake_mask == 0ULL);
  assert(should_sleep == 1u);

  /* Non-networked entity (has_net == 0): uses cur_sleeping instead of vismask for hysteresis! */
  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       70.0f, 0.0f, 0, 0ULL, 0u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 1);
  assert(should_sleep == 0u);

  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       70.0f, 0.0f, 0, 0ULL, 1u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 1);
  assert(should_sleep == 1u);

  /* 4. Descendant of player is ALWAYS awake for that client even at dist = 1000! */
  snap.count = 2u;
  snap.entries[1].player_ent = &dummy_p1;
  snap.entries[1].px = 500.0f;
  snap.entries[1].pz = 500.0f;
  snap.entries[1].client_bit = (1ULL << 5);
  g_test_desc_ent = &dummy_ent;
  g_test_desc_anc = &dummy_p1;
  assert(sj_server_sleep_pred_eval_r28(&snap, &dummy_ent, &dummy_root,
                                       -1000.0f, -1000.0f, 1, 0ULL, 1u,
                                       test_is_descendant_cb,
                                       &awake_mask, &should_sleep) == 1);
  assert(awake_mask == (1ULL << 5));
  assert(should_sleep == 0u);
  g_test_desc_ent = NULL;
  g_test_desc_anc = NULL;

  printf("  [PASS] 71B server_sleep_pred_eval\n");
}

/* =========================================================================
** 71C-1: SSE2 btDbvt::collideTV vs brute-force scalar reference
** ========================================================================= */
typedef struct MockDbvtNode {
  float mins[4]; /* +0x00 */
  float maxs[4]; /* +0x10 */
  void *parent;  /* +0x20 */
  void *child0;  /* +0x28 (or data proxy when child1 == NULL) */
  void *child1;  /* +0x30 (NULL for leaf) */
} MockDbvtNode;

typedef struct MockDbvtProxy {
  uint8_t pad0[8];
  int16_t group; /* +0x08 */
  int16_t mask;  /* +0x0a */
  uint8_t pad1[12];
  int32_t uid;   /* +0x18 */
  uint8_t pad2[36];
  MockDbvtNode *leaf; /* +0x40 */
} MockDbvtProxy;

static uint32_t xorshift32(uint32_t *st)
{
  uint32_t x = *st;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  *st = x;
  return x;
}

static MockDbvtNode *build_mock_dbvt(MockDbvtNode *pool, int *pool_used,
                                     MockDbvtNode **leaves, int lo, int hi)
{
  if (hi - lo == 1)
    return leaves[lo];
  {
    int mid = lo + (hi - lo) / 2;
    MockDbvtNode *n = &pool[(*pool_used)++];
    MockDbvtNode *c0 = build_mock_dbvt(pool, pool_used, leaves, lo, mid);
    MockDbvtNode *c1 = build_mock_dbvt(pool, pool_used, leaves, mid, hi);
    int k;
    memset(n, 0, sizeof(*n));
    n->child0 = c0;
    n->child1 = c1;
    c0->parent = n;
    c1->parent = n;
    for (k = 0; k < 3; k++) {
      n->mins[k] = (c0->mins[k] < c1->mins[k]) ? c0->mins[k] : c1->mins[k];
      n->maxs[k] = (c0->maxs[k] > c1->maxs[k]) ? c0->maxs[k] : c1->maxs[k];
    }
    return n;
  }
}

static int ptr_cmp(const void *a, const void *b)
{
  uintptr_t pa = *(const uintptr_t *)a;
  uintptr_t pb = *(const uintptr_t *)b;
  return (pa < pb) ? -1 : (pa > pb ? 1 : 0);
}

static void test_71c1_dbvt_collide_tv_sse2(void)
{
  enum { N = 160 };
  static MockDbvtProxy proxies[N];
  static MockDbvtNode leaf_nodes[N];
  static MockDbvtNode internal_pool[N * 2];
  MockDbvtNode *leaf_ptrs[N];
  MockDbvtNode *root;
  int pool_used = 0;
  uint32_t rng = 0x12345678u;
  int i, j;
  int32_t prev_gid = 80; /* first 80 are old, last 80 are newly bulk-inserted */

  for (i = 0; i < N; i++) {
    float cx = (float)((int32_t)(xorshift32(&rng) % 200u) - 100) * 0.25f;
    float cy = (float)((int32_t)(xorshift32(&rng) % 40u) - 20) * 0.25f;
    float cz = (float)((int32_t)(xorshift32(&rng) % 200u) - 100) * 0.25f;
    float ex = 1.0f + (float)(xorshift32(&rng) % 30u) * 0.2f;
    float ey = 1.0f + (float)(xorshift32(&rng) % 20u) * 0.2f;
    float ez = 1.0f + (float)(xorshift32(&rng) % 30u) * 0.2f;
    memset(&proxies[i], 0, sizeof(proxies[i]));
    memset(&leaf_nodes[i], 0, sizeof(leaf_nodes[i]));
    proxies[i].uid = i + 1;
    proxies[i].group = (int16_t)(1u << (xorshift32(&rng) % 4u));
    proxies[i].mask  = (int16_t)(xorshift32(&rng) & 0x0fu);
    proxies[i].leaf  = &leaf_nodes[i];
    leaf_nodes[i].mins[0] = cx - ex; leaf_nodes[i].maxs[0] = cx + ex;
    leaf_nodes[i].mins[1] = cy - ey; leaf_nodes[i].maxs[1] = cy + ey;
    leaf_nodes[i].mins[2] = cz - ez; leaf_nodes[i].maxs[2] = cz + ez;
    leaf_nodes[i].mins[3] = 0.0f;    leaf_nodes[i].maxs[3] = 0.0f;
    leaf_nodes[i].child0 = &proxies[i];
    leaf_nodes[i].child1 = NULL;
    leaf_ptrs[i] = &leaf_nodes[i];
  }

  root = build_mock_dbvt(internal_pool, &pool_used, leaf_ptrs, 0, N);

  /* Verify EVERY new proxy matches brute-force scalar reference for both
     check_filter=0 and check_filter=1, and verify zero duplicate unordered pairs! */
  for (int check_filter = 0; check_filter <= 1; check_filter++) {
    int total_pairs = 0;
    for (i = 80; i < N; i++) {
      void *got[N], *exp[N];
      int n_got = sj_bt_dbvt_collide_tv_sse2_r28(
          (const uint8_t *)root, (const uint8_t *)&proxies[i],
          (const uint8_t *)proxies[i].leaf,
          proxies[i].leaf->mins, proxies[i].leaf->maxs,
          prev_gid, check_filter, got, N);
      int n_exp = 0;
      assert(n_got >= 0);
      for (j = 0; j < N; j++) {
        const MockDbvtNode *a = proxies[i].leaf;
        const MockDbvtNode *b = proxies[j].leaf;
        if (i == j) continue;
        if (!(a->mins[0] <= b->maxs[0] && a->maxs[0] >= b->mins[0] &&
              a->mins[1] <= b->maxs[1] && a->maxs[1] >= b->mins[1] &&
              a->mins[2] <= b->maxs[2] && a->maxs[2] >= b->mins[2]))
          continue;
        if (proxies[j].uid > prev_gid && proxies[i].uid <= proxies[j].uid)
          continue;
        if (check_filter) {
          if ((((uint16_t)proxies[i].group & (uint16_t)proxies[j].mask) == 0u) ||
              (((uint16_t)proxies[j].group & (uint16_t)proxies[i].mask) == 0u))
            continue;
        }
        exp[n_exp++] = &proxies[j];
      }
      assert(n_got == n_exp);
      qsort(got, (size_t)n_got, sizeof(void *), ptr_cmp);
      qsort(exp, (size_t)n_exp, sizeof(void *), ptr_cmp);
      for (j = 0; j < n_got; j++)
        assert(got[j] == exp[j]);
      total_pairs += n_got;
    }
    assert(total_pairs > 50);
  }

  /* Verify NaN query AABB yields 0 overlaps (matches comiss jb semantics). */
  {
    float nan_v = NAN;
    float qmin[4] = { nan_v, 0.0f, 0.0f, 0.0f };
    float qmax[4] = { 10.0f, 10.0f, 10.0f, 0.0f };
    void *got[16];
    assert(sj_bt_dbvt_collide_tv_sse2_r28((const uint8_t *)root,
                                          (const uint8_t *)&proxies[80],
                                          (const uint8_t *)proxies[80].leaf,
                                          qmin, qmax, prev_gid, 0, got, 16) == 0);
  }

  /* Verify overflow when max_out is too small returns -1 (triggers caller grow/fallback). */
  {
    void *tiny[1];
    float big_min[4] = { -1e6f, -1e6f, -1e6f, 0.0f };
    float big_max[4] = {  1e6f,  1e6f,  1e6f, 0.0f };
    int r = sj_bt_dbvt_collide_tv_sse2_r28((const uint8_t *)root,
                                           (const uint8_t *)&proxies[159],
                                           (const uint8_t *)proxies[159].leaf,
                                           big_min, big_max, prev_gid, 0, tiny, 1);
    assert(r == -1);
  }

  printf("  [PASS] 71C-1 dbvt_collide_tv_sse2 (exact brute-force parity + dedup + filter + NaN + overflow)\n");
}

/* =========================================================================
** 71C-2: 128-color giant-island constraint solver colorer
** ========================================================================= */
static void test_71c2_color_constraints_128(void)
{
  /* Test 1: Star hub of degree 100 -> 64-color overflows 36, 128-color fits 100 with 0 overflow! */
  {
    enum { NB = 101, NC = 100 };
    uint8_t is_dyn[NB];
    int32_t ca[NC], cb[NC], c_ord[NC], cf0[NC], cf1[NC], f_ovf[1];
    SjBtColorPlan128 plan;
    int i, col;

    memset(is_dyn, 1, sizeof(is_dyn));
    for (i = 0; i < NC; i++) {
      ca[i] = 0;      /* dynamic hub */
      cb[i] = i + 1;
    }
    assert(sj_bt_color_constraints_128_r28(NB, is_dyn, NC, ca, cb, 0, NULL,
                                           c_ord, cf0, cf1, f_ovf, &plan) == 1);
    assert(plan.n_colors == 100);
    assert(plan.overflow_cnt == 0);
    assert(plan.color_off[100] == 100);

    /* Independent-set invariant: no dynamic body appears twice in any color bucket. */
    for (col = 0; col < plan.n_colors; col++) {
      uint8_t seen[NB];
      memset(seen, 0, sizeof(seen));
      for (i = plan.color_off[col]; i < plan.color_off[col + 1]; i++) {
        int32_t ci = c_ord[i];
        int32_t a = ca[ci], b = cb[ci];
        assert(!seen[a]); seen[a] = 1;
        assert(!seen[b]); seen[b] = 1;
      }
    }
  }

  /* Test 2: Star hub of degree 140 -> caps cleanly at 128 colors + 12 overflow,
     with friction rows properly partitioned between colored & overflow. */
  {
    enum { NB = 141, NC = 140, NF = 280 };
    uint8_t is_dyn[NB];
    int32_t ca[NC], cb[NC], c_ord[NC], cf0[NC], cf1[NC], f_ci[NF], f_ovf[NF];
    SjBtColorPlan128 plan;
    int i;

    memset(is_dyn, 1, sizeof(is_dyn));
    for (i = 0; i < NC; i++) {
      ca[i] = 0;
      cb[i] = i + 1;
      f_ci[2 * i] = i;
      f_ci[2 * i + 1] = i;
    }
    assert(sj_bt_color_constraints_128_r28(NB, is_dyn, NC, ca, cb, NF, f_ci,
                                           c_ord, cf0, cf1, f_ovf, &plan) == 1);
    assert(plan.n_colors == 128);
    assert(plan.overflow_cnt == 12);
    assert(plan.overflow_off == 128);
    assert(plan.fric_overflow_cnt == 24); /* 2 friction rows per 12 overflow contacts */
  }

  /* Test 3: Static ground body (is_dyn[0] == 0) shared by 100 dynamic bodies -> 1 color! */
  {
    enum { NB = 101, NC = 100 };
    uint8_t is_dyn[NB];
    int32_t ca[NC], cb[NC], c_ord[NC], cf0[NC], cf1[NC], f_ovf[1];
    SjBtColorPlan128 plan;
    int i;
    memset(is_dyn, 1, sizeof(is_dyn));
    is_dyn[0] = 0;
    for (i = 0; i < NC; i++) { ca[i] = 0; cb[i] = i + 1; }
    assert(sj_bt_color_constraints_128_r28(NB, is_dyn, NC, ca, cb, 0, NULL,
                                           c_ord, cf0, cf1, f_ovf, &plan) == 1);
    assert(plan.n_colors == 1);
    assert(plan.overflow_cnt == 0);
  }

  printf("  [PASS] 71C-2 color_constraints_128 (deg-100=0 ovf, deg-140=128+12, static ground=1 color)\n");
}

/* =========================================================================
** 71D: 64B cNetVar event-string slab + cached strlen
** ========================================================================= */
static void test_71d_nv_evstr_slab_and_cstr_len(void)
{
  SjSlabPool slab;
  uint8_t nv[0x40];
  int i;

  sj_slab_init(&slab, 64u, 256u);
  memset(nv, 0, sizeof(nv));
  *(uint8_t **)(nv + 0x10) = nv + 0x20;
  *(uint64_t *)(nv + 0x18) = 0ULL;
  nv[0x20] = 0u;

  /* Lengths <= 15 (SSO) and > 63 must return 0 (rejected cleanly). */
  assert(sj_nv_evstr_write_long_r28(nv, &slab, "short_15_chars!", 15u) == 0);
  assert(sj_nv_evstr_write_long_r28(nv, &slab,
         "0123456789012345678901234567890123456789012345678901234567890123", 64u) == 0);

  /* Length 16..63 succeeds, writes valid libstdc++ __cxx11::basic_string layout. */
  {
    const char *s16 = "0123456789abcdef";
    const char *s63 = "012345678901234567890123456789012345678901234567890123456789012";
    char *p;
    assert(sj_nv_evstr_write_long_r28(nv, &slab, s16, 16u) == 1);
    p = *(char **)(nv + 0x10);
    assert(p != (char *)(nv + 0x20));
    assert(*(uint64_t *)(nv + 0x18) == 16ULL);
    assert(*(uint64_t *)(nv + 0x20) == 63ULL); /* allocated capacity */
    assert(strcmp(p, s16) == 0);
    assert(sj_nv_evstr_free_if_slab_r28(nv, &slab) == 1);
    /* Must restore valid empty SSO state! */
    assert(*(uint8_t **)(nv + 0x10) == nv + 0x20);
    assert(*(uint64_t *)(nv + 0x18) == 0ULL);
    assert(nv[0x20] == 0u);
    /* Double-free on SSO returns 0 safely! */
    assert(sj_nv_evstr_free_if_slab_r28(nv, &slab) == 0);

    assert(sj_nv_evstr_write_long_r28(nv, &slab, s63, 63u) == 1);
    assert(strcmp(*(char **)(nv + 0x10), s63) == 0);
    assert(sj_nv_evstr_free_if_slab_r28(nv, &slab) == 1);
  }

  /* Heap-allocated pointer outside slab must NOT be freed by slab freer (returns 0). */
  {
    char *heap_s = (char *)malloc(32u);
    assert(heap_s != NULL);
    strcpy(heap_s, "heap_event_string_name");
    *(char **)(nv + 0x10) = heap_s;
    *(uint64_t *)(nv + 0x18) = strlen(heap_s);
    assert(sj_nv_evstr_free_if_slab_r28(nv, &slab) == 0);
    assert(*(char **)(nv + 0x10) == heap_s);
    free(heap_s);
    *(uint8_t **)(nv + 0x10) = nv + 0x20;
    *(uint64_t *)(nv + 0x18) = 0ULL;
  }

  /* 10,000-op alloc/verify/free stress across slab reuse. */
  for (i = 0; i < 10000; i++) {
    char buf[64];
    size_t len = (size_t)snprintf(buf, sizeof(buf), "animstate_dirty_event_%06d", i);
    assert(len > 15u && len <= 63u);
    assert(sj_nv_evstr_write_long_r28(nv, &slab, buf, len) == 1);
    assert(strcmp(*(const char **)(nv + 0x10), buf) == 0);
    assert(sj_nv_evstr_free_if_slab_r28(nv, &slab) == 1);
  }

  /* Cached strlen in SjCstrHashSlot */
  {
    static SjCstrHashSlot cache[SJ_CSTR_HASH_CACHE_SIZE];
    const char *e1 = "inventoryitem_dirty";
    const char *e2 = "a_very_long_event_name_that_exceeds_56_characters_to_test_uncached_fallback";
    memset(cache, 0, sizeof(cache));
    assert(sj_cstr_len_cached_r28(cache, e1) == strlen(e1));
    assert(sj_cstr_len_cached_r28(cache, e1) == strlen(e1)); /* cache hit */
    assert(sj_cstr_len_cached_r28(cache, e2) == strlen(e2)); /* >55B fallback */
    assert(sj_cstr_len_cached_r28(cache, "") == 0u);
    assert(sj_cstr_len_cached_r28(cache, NULL) == 0u);
  }

  /* Free slab chunks cleanly for LSan. */
  sj_slab_free_all(&slab);

  printf("  [PASS] 71D nv_evstr_slab (10,000-op stress + SSO restore + heap-safe + cstr_len_cached)\n");
}

/* =========================================================================
** 71E: RM3 PostSerialize clean skip, bit-exact SerializeTags, BitStream copy
** ========================================================================= */
static void ref_write_bit(uint8_t *buf, uint32_t *bp, int bit)
{
  uint32_t p = *bp;
  if ((p & 7u) == 0u) buf[p >> 3] = 0u;
  if (bit) buf[p >> 3] |= (uint8_t)(0x80u >> (p & 7u));
  *bp = p + 1u;
}

static void ref_write_bits_u8(uint8_t *buf, uint32_t *bp, uint8_t v, uint32_t n)
{
  uint32_t k;
  for (k = 0u; k < n; k++)
    ref_write_bit(buf, bp, (int)((v >> (n - 1u - k)) & 1u));
}

static void ref_write_u32(uint8_t *buf, uint32_t *bp, uint32_t v, int is_net_order)
{
  uint32_t w = is_net_order ? v : __builtin_bswap32(v);
  const uint8_t *sb = (const uint8_t *)&w;
  uint32_t b;
  for (b = 0u; b < 4u; b++)
    ref_write_bits_u8(buf, bp, sb[b], 8u);
}

static void test_71e_rm3_full_pipeline(void)
{
  /* 71E-1: Clean PostSerialize skip */
  assert(sj_netcomp_postser_can_skip_clean_r28(2u, 0u, 0u, 0u) == 1);
  assert(sj_netcomp_postser_can_skip_clean_r28(1u, 0u, 0u, 0u) == 0); /* initial sync */
  assert(sj_netcomp_postser_can_skip_clean_r28(0u, 0u, 0u, 0u) == 0);
  assert(sj_netcomp_postser_can_skip_clean_r28(2u, 16u, 0u, 0u) == 0); /* wrote bits */
  assert(sj_netcomp_postser_can_skip_clean_r28(2u, 0u, 1u, 0u) == 0);  /* tag dirty */
  assert(sj_netcomp_postser_can_skip_clean_r28(2u, 0u, 0u, 1u) == 0);  /* nv dirty */

  /* 71E-3: Bit-exact SerializeTags verification across all branches, unaligned
     starting bit offsets (0..7), and both endianness modes (is_net_order 0/1). */
  for (int is_net = 0; is_net <= 1; is_net++) {
    for (uint32_t start_bp = 0u; start_bp < 8u; start_bp++) {
      uint8_t got[512], exp[512];
      uint32_t gbp, ebp;

      /* Case A: clean & !full_sync -> 3 zero bits, returns 0 */
      memset(got, 0, sizeof(got));
      memset(exp, 0, sizeof(exp));
      if (start_bp > 0u) {
        uint8_t prefix = (uint8_t)(0xaaU & (0xffu << (8u - start_bp)));
        got[0] = prefix;
        exp[0] = prefix;
      }
      gbp = start_bp; ebp = start_bp;
      ref_write_bit(exp, &ebp, 0); ref_write_bit(exp, &ebp, 0); ref_write_bit(exp, &ebp, 0);
      assert(sj_ent_serialize_tags_encode_r28(NULL, 0u, NULL, 0u, 0, 0u, 1u, 0u,
                                              is_net, got, sizeof(got)*8u, &gbp) == 0);
      assert(gbp == ebp);
      assert(memcmp(got, exp, (ebp + 7u) >> 3) == 0);

      /* Case B: full_sync=1 with 3 tags -> (1, 1, 6b=3, t0, t1, t2), returns 1 */
      {
        const uint32_t cur[3] = { 0x11223344u, 0x55667788u, 0xaabbccddu };
        memset(got, 0, sizeof(got));
        memset(exp, 0, sizeof(exp));
        gbp = start_bp; ebp = start_bp;
        ref_write_bit(exp, &ebp, 1); ref_write_bit(exp, &ebp, 1);
        ref_write_bits_u8(exp, &ebp, 3u, 6u);
        ref_write_u32(exp, &ebp, cur[0], is_net);
        ref_write_u32(exp, &ebp, cur[1], is_net);
        ref_write_u32(exp, &ebp, cur[2], is_net);
        assert(sj_ent_serialize_tags_encode_r28(cur, 3u, NULL, 0u, 0, 1u, 1u, 1u,
                                                is_net, got, sizeof(got)*8u, &gbp) == 1);
        assert(gbp == ebp);
        assert(memcmp(got, exp, (ebp + 7u) >> 3) == 0);
      }

      /* Case C: incremental diff (prev={10,20,30}, cur={10,25,30,40}, full_sync=0):
         Stock emits added-first (25, 40) then common (10, 30) with header (1,1,6b=4)! */
      {
        const uint32_t prev[3] = { 10u, 20u, 30u };
        const uint32_t cur[4]  = { 10u, 25u, 30u, 40u };
        memset(got, 0, sizeof(got));
        memset(exp, 0, sizeof(exp));
        gbp = start_bp; ebp = start_bp;
        ref_write_bit(exp, &ebp, 1); ref_write_bit(exp, &ebp, 1);
        ref_write_bits_u8(exp, &ebp, 4u, 6u);
        ref_write_u32(exp, &ebp, 25u, is_net);
        ref_write_u32(exp, &ebp, 40u, is_net);
        ref_write_u32(exp, &ebp, 10u, is_net);
        ref_write_u32(exp, &ebp, 30u, is_net);
        assert(sj_ent_serialize_tags_encode_r28(cur, 4u, prev, 3u, 1, 1u, 1u, 0u,
                                                is_net, got, sizeof(got)*8u, &gbp) == 1);
        assert(gbp == ebp);
        assert(memcmp(got, exp, (ebp + 7u) >> 3) == 0);
      }

      /* Case D: all tags removed (prev={10,20}, cur={}) -> (0, 1), returns 1 */
      {
        const uint32_t prev[2] = { 10u, 20u };
        memset(got, 0, sizeof(got));
        memset(exp, 0, sizeof(exp));
        gbp = start_bp; ebp = start_bp;
        ref_write_bit(exp, &ebp, 0); ref_write_bit(exp, &ebp, 1);
        assert(sj_ent_serialize_tags_encode_r28(NULL, 0u, prev, 2u, 1, 1u, 1u, 0u,
                                                is_net, got, sizeof(got)*8u, &gbp) == 1);
        assert(gbp == ebp);
        assert(memcmp(got, exp, (ebp + 7u) >> 3) == 0);
      }
    }
  }

  /* Case E: >63 tags triggers clean -1 fallback. */
  {
    uint32_t big[64], bp = 0u;
    uint8_t buf[512];
    memset(big, 0, sizeof(big));
    assert(sj_ent_serialize_tags_encode_r28(big, 64u, NULL, 0u, 0, 1u, 1u, 1u,
                                            0, buf, sizeof(buf)*8u, &bp) == -1);
  }

  /* 71E-4: Fast BitStream Reset+Copy (byte-aligned & non-multiple-of-8 tail masking) */
  {
    uint8_t src[8] = { 0xde, 0xad, 0xbe, 0xff, 0x00, 0x00, 0x00, 0x00 };
    uint8_t dst[8];
    uint32_t d_used = 0u, d_read = 0u, s_read = 0u;

    /* 27 bits = 3 full bytes + top 3 bits of byte 3 (0xff & 0xe0 = 0xe0). */
    memset(dst, 0x55, sizeof(dst));
    assert(sj_bs_fast_copy_reset_r28(dst, 64u, &d_used, &d_read, src, 27u, &s_read) == 1);
    assert(d_used == 27u);
    assert(s_read == 27u);
    assert(dst[0] == 0xde && dst[1] == 0xad && dst[2] == 0xbe && dst[3] == 0xe0);

    /* Non-zero dst_bits_used or non-zero src_read_off -> returns 0 (fallback). */
    assert(sj_bs_fast_copy_reset_r28(dst, 64u, &d_used, &d_read, src, 27u, &s_read) == 0);
    d_used = 0u;
    assert(sj_bs_fast_copy_reset_r28(dst, 64u, &d_used, &d_read, src, 27u, &s_read) == 0);
    s_read = 0u;
    /* Insufficient capacity -> returns 0 (fallback). */
    assert(sj_bs_fast_copy_reset_r28(dst, 16u, &d_used, &d_read, src, 27u, &s_read) == 0);
  }

  printf("  [PASS] 71E rm3_full_pipeline (PostSerialize skip + bit-exact SerializeTags + BS copy)\n");
}

/* =========================================================================
** 71A-Part2: Direct-Bridge Add*, CreateEntity, SetParent(ent), net_entity
** ========================================================================= */
static void test_71a2_spawn_direct_kernels(void)
{
  int dummy_ent = 1, dummy_p1 = 2, dummy_p2 = 3;

  /* 1. Entity:Add* pre-mutation check: ALL 6 conditions required (rehash -> 0!). */
  assert(sj_dir_addcomp_precheck_r28(1, 0, 1, 1, 1, 1) == 1);
  assert(sj_dir_addcomp_precheck_r28(0, 0, 1, 1, 1, 1) == 0); /* no Ents tab */
  assert(sj_dir_addcomp_precheck_r28(1, 1, 1, 1, 1, 1) == 0); /* Ents has MT */
  assert(sj_dir_addcomp_precheck_r28(1, 0, 0, 1, 1, 1) == 0); /* no inst tab */
  assert(sj_dir_addcomp_precheck_r28(1, 0, 1, 0, 1, 1) == 0); /* rehash needed -> bail pre-mutation! */
  assert(sj_dir_addcomp_precheck_r28(1, 0, 1, 1, 0, 1) == 0); /* no MT ref */
  assert(sj_dir_addcomp_precheck_r28(1, 0, 1, 1, 1, 0) == 0); /* factory/clist uncached */

  /* 2. Sim:CreateEntity pre-mutation check: guid range + can_setint_norehash. */
  assert(sj_dir_createent_precheck_r28(1, 0, 100001u, 1, 1, 1) == 1);
  assert(sj_dir_createent_precheck_r28(1, 0, (uint32_t)INT32_MAX, 1, 1, 1) == 1);
  assert(sj_dir_createent_precheck_r28(1, 0, (uint32_t)INT32_MAX + 1u, 1, 1, 1) == 0); /* > INT32_MAX */
  assert(sj_dir_createent_precheck_r28(1, 0, 100001u, 0, 1, 1) == 0); /* rehash needed -> bail pre-mutation! */
  assert(sj_dir_createent_precheck_r28(0, 0, 100001u, 1, 1, 1) == 0);
  assert(sj_dir_createent_precheck_r28(1, 1, 100001u, 1, 1, 1) == 0);
  assert(sj_dir_createent_precheck_r28(1, 0, 100001u, 1, 0, 1) == 0);
  assert(sj_dir_createent_precheck_r28(1, 0, 100001u, 1, 1, 0) == 0);

  /* 3. Entity:SetParent(parent_ent_or_nil) pre-flush soundness guard. */
  assert(sj_dir_setparent_decide_r28(NULL, NULL, &dummy_p1, 1u) == 0);          /* dead ent -> no-op */
  assert(sj_dir_setparent_decide_r28(&dummy_ent, &dummy_p1, &dummy_p1, 0u) == 0); /* identical parent -> no-op even post-flush */
  assert(sj_dir_setparent_decide_r28(&dummy_ent, NULL, NULL, 0u) == 0);         /* nil->nil no-op */
  assert(sj_dir_setparent_decide_r28(&dummy_ent, NULL, &dummy_p1, 1u) == 1);    /* pre-flush SetParent(ent) -> direct! */
  assert(sj_dir_setparent_decide_r28(&dummy_ent, &dummy_p1, NULL, 1u) == 1);    /* pre-flush SetParent(nil) -> direct! */
  assert(sj_dir_setparent_decide_r28(&dummy_ent, &dummy_p1, &dummy_p2, 0u) == -1); /* post-flush -> bail! */
  assert(sj_dir_setparent_decide_r28(&dummy_ent, NULL, &dummy_p1, 0u) == -1);   /* post-flush -> bail! */
  assert(sj_dir_setparent_decide_r28(&dummy_ent, NULL, &dummy_ent, 1u) == -1);  /* self-parent -> bail! */

  /* 4. net_entity:set(inst) NetID extraction (NULL/no-net -> UINT64_MAX, else net+0x28). */
  {
    uint8_t mock_ent[0x200];
    uint8_t mock_net[0x40];
    memset(mock_ent, 0, sizeof(mock_ent));
    memset(mock_net, 0, sizeof(mock_net));
    assert(sj_nv_entity_extract_netid_r28(NULL) == UINT64_MAX);
    assert(sj_nv_entity_extract_netid_r28(mock_ent) == UINT64_MAX); /* no cNetworkComponent */
    *(uint64_t *)(mock_net + 0x28) = 0x123456789abcdef0ULL;
    *(void **)(mock_ent + 0x1b8) = mock_net;
    assert(sj_nv_entity_extract_netid_r28(mock_ent) == 0x123456789abcdef0ULL);
  }

  printf("  [PASS] 71A-Part2 spawn_direct_kernels (Add* + CreateEntity + SetParent + net_entity)\n");
}

/* =========================================================================
** 71F: Variadic Physics:SetCollisionMask combiner + ABA lua_close check
** ========================================================================= */
static void test_71f_phys_mask_and_aba(void)
{
  uint32_t m1[1] = { 0x0004u };
  uint32_t m6[6] = { 0x0001u, 0x0002u, 0x0010u, 0x0040u, 0x0100u, 0x0400u };
  uint32_t before = sj_dst_opt_lua_close_reset_count();

  assert(sj_phys_pack_coll_mask_r28(NULL, 0) == 0);
  assert(sj_phys_pack_coll_mask_r28(m1, 1) == 0x0004);
  assert(sj_phys_pack_coll_mask_r28(m6, 6) == (int16_t)0x0553);

  sj_dst_opt_on_lua_close(NULL);
  assert(sj_dst_opt_lua_close_reset_count() == before + 1u);

  printf("  [PASS] 71F phys_pack_coll_mask + lua_close ABA reset\n");
}

int main(void)
{
  printf("Running StarveJIT Round 28B Linux Server Engine Opt unit tests...\n");
  test_71a2_spawn_direct_kernels();
  test_71b_server_sleep_pred_eval();
  test_71c1_dbvt_collide_tv_sse2();
  test_71c2_color_constraints_128();
  test_71d_nv_evstr_slab_and_cstr_len();
  test_71e_rm3_full_pipeline();
  test_71f_phys_mask_and_aba();
  printf("ALL Round 28B unit tests PASSED!\n");
  return 0;
}
