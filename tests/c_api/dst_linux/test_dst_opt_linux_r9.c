/*
** Standalone host C unit tests for StarveJIT Linux Server Engine Optimizations
** Round 9 (Opts 37-40):
**   - Opt 37:  SG/Brain-aware PushEvent skip decision kernel
**              (`sj_push_event_skip_decide_ex`)
**   - Opt 38:  O(1) noop-pool check (`sj_postupdate_pool_is_noop`) &
**              headless SoundEmitter empty check (`sj_sound_emitter_is_empty`)
**   - Opt 39:  Main-thread lock-free slab allocator (`SjSlabPool` alloc/owns/free/fallback),
**              SetPristine inline RB-tree walk (`sj_set_pristine_clear_rbtree`), &
**              NetworkComponent visibility fast reject (`sj_netcomp_vis_fast_reject`)
**   - Opt 40:  TagSet sorted binary-search & early-exit remove
**              (`sj_tagset_contains_u32`, `sj_tagset_try_remove_u32`) &
**              AnimState RGBA unchanged skip (`sj_anim_colour_unchanged`)
*/

#define _GNU_SOURCE
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sj_dst_opt_linux.h"

static uint32_t g_rng = 0x5c3a91e7u;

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
** Test 1: Opt 37 — SG/Brain-Aware PushEvent Skip Decision Kernel
** ========================================================================= */
static void test_opt37_evfast_sg_brain(void)
{
  int stock, ovr, el, sg, br;

  /* Exhaustive 32-entry truth table: skip == 1 IFF stock && !ovr && !el && !sg && !br. */
  for (stock = 0; stock <= 1; stock++) {
    for (ovr = 0; ovr <= 1; ovr++) {
      for (el = 0; el <= 1; el++) {
        for (sg = 0; sg <= 1; sg++) {
          for (br = 0; br <= 1; br++) {
            int expected = (stock && !ovr && !el && !sg && !br) ? 1 : 0;
            int got = sj_push_event_skip_decide_ex(stock, ovr, el, sg, br);
            assert(got == expected);
          }
        }
      }
    }
  }

  /* Realistic scenarios on entities WITH .sg and .brain:
     - "actioncomponentsdirty": neither event_listeners, sg, nor brain listens -> SKIP (1)
     - "attacked": sg listens -> DO NOT SKIP (0)
     - "gotnewitem": brain listens -> DO NOT SKIP (0)
     - custom PushEvent method override -> DO NOT SKIP (0) */
  assert(sj_push_event_skip_decide_ex(1, 0, 0, 0, 0) == 1);
  assert(sj_push_event_skip_decide_ex(1, 0, 0, 1, 0) == 0);
  assert(sj_push_event_skip_decide_ex(1, 0, 0, 0, 1) == 0);
  assert(sj_push_event_skip_decide_ex(1, 1, 0, 0, 0) == 0);
  assert(sj_push_event_skip_decide_ex(1, 0, 1, 0, 0) == 0);
  assert(sj_push_event_skip_decide_ex(0, 0, 0, 0, 0) == 0);

  printf("  [PASS] Opt 37: SG/Brain-aware PushEvent skip decision kernel\n");
}

/* =========================================================================
** Test 2: Opt 38 — O(1) Noop-Pool Skip & Headless SoundEmitter Empty Check
** ========================================================================= */
static void dummy_noop_pu(void *c) { (void)c; }
static void dummy_real_pu(void *c) { (void)c; }

static void test_opt38_empu_headless(void)
{
  /* 2A: O(1) noop-pool check */
  void *noop_vtbl[8];
  void *real_vtbl[8];
  struct { void **vtbl; } comp_noop, comp_real;
  void *pool_noop[2];
  void *pool_real[2];
  void *pool_null[1];

  memset(noop_vtbl, 0, sizeof(noop_vtbl));
  memset(real_vtbl, 0, sizeof(real_vtbl));
  noop_vtbl[5] = (void *)dummy_noop_pu;
  real_vtbl[5] = (void *)dummy_real_pu;
  comp_noop.vtbl = noop_vtbl;
  comp_real.vtbl = real_vtbl;
  pool_noop[0] = &comp_noop;
  pool_noop[1] = &comp_noop;
  pool_real[0] = &comp_real;
  pool_real[1] = &comp_real;
  pool_null[0] = NULL;

  assert(sj_postupdate_pool_is_noop(NULL, NULL, (void *)dummy_noop_pu) == 1);
  assert(sj_postupdate_pool_is_noop(pool_noop, pool_noop, (void *)dummy_noop_pu) == 1);
  assert(sj_postupdate_pool_is_noop(pool_noop, pool_noop + 2, (void *)dummy_noop_pu) == 1);
  assert(sj_postupdate_pool_is_noop(pool_real, pool_real + 2, (void *)dummy_noop_pu) == 0);
  assert(sj_postupdate_pool_is_noop(pool_null, pool_null + 1, (void *)dummy_noop_pu) == 0);

  /* 2B: cSoundEmitterComponent empty check (exact Build 765779 offsets) */
  uint8_t snd[0x98];
  uint8_t dummy_buf[64];
  memset(snd, 0, sizeof(snd));

  assert(sj_sound_emitter_is_empty(NULL) == 1);
  /* All zero (disabled, all queues empty) -> empty */
  assert(sj_sound_emitter_is_empty(snd) == 1);

  /* Disabled (0x80 == 0) + active/named non-empty + killQueue empty -> still empty! */
  *(uintptr_t *)(snd + 0x20) = (uintptr_t)&dummy_buf[0];
  *(uintptr_t *)(snd + 0x28) = (uintptr_t)&dummy_buf[8];
  *(uint64_t *)(snd + 0x78) = 3ULL;
  assert(sj_sound_emitter_is_empty(snd) == 1);

  /* Disabled + non-empty killQueue ([0x38] != [0x40]) -> NOT empty (must flush strings!) */
  *(uintptr_t *)(snd + 0x38) = (uintptr_t)&dummy_buf[0];
  *(uintptr_t *)(snd + 0x40) = (uintptr_t)&dummy_buf[32];
  assert(sj_sound_emitter_is_empty(snd) == 0);

  /* Clear killQueue, enable emitter (0x80 = 1) */
  *(uintptr_t *)(snd + 0x40) = (uintptr_t)&dummy_buf[0];
  snd[0x80] = 1;
  /* Both active & named non-empty -> NOT empty */
  assert(sj_sound_emitter_is_empty(snd) == 0);
  /* Clear active, named still non-empty -> NOT empty */
  *(uintptr_t *)(snd + 0x28) = (uintptr_t)&dummy_buf[0];
  assert(sj_sound_emitter_is_empty(snd) == 0);
  /* Clear named too -> empty! */
  *(uint64_t *)(snd + 0x78) = 0ULL;
  assert(sj_sound_emitter_is_empty(snd) == 1);
  /* Active non-empty alone -> NOT empty */
  *(uintptr_t *)(snd + 0x28) = (uintptr_t)&dummy_buf[8];
  assert(sj_sound_emitter_is_empty(snd) == 0);

  printf("  [PASS] Opt 38: O(1) noop-pool skip & headless SoundEmitter empty check\n");
}

/* =========================================================================
** Test 3: Opt 39 — Slab Allocator, SetPristine RB-Tree Walk, Vis Fast Reject
** ========================================================================= */
typedef struct TestRbNode {
  int color;
  uint32_t pad;
  struct TestRbNode *parent;
  struct TestRbNode *left;
  struct TestRbNode *right;
  uint32_t key;
  uint32_t pad2;
  uint8_t *val;
} TestRbNode;

static void link_bst_balanced(TestRbNode *nodes, int lo, int hi,
                              TestRbNode *parent, int is_left,
                              TestRbNode *header)
{
  int mid;
  if (lo > hi) return;
  mid = lo + (hi - lo) / 2;
  nodes[mid].parent = parent;
  if (parent == header) {
    header->parent = &nodes[mid];
  } else if (is_left) {
    parent->left = &nodes[mid];
  } else {
    parent->right = &nodes[mid];
  }
  link_bst_balanced(nodes, lo, mid - 1, &nodes[mid], 1, header);
  link_bst_balanced(nodes, mid + 1, hi, &nodes[mid], 0, header);
}

static void test_opt39_slab_rbtree_vis(void)
{
  /* 3A: Lock-free slab allocator multi-chunk + LIFO reuse + foreign fallback + fuzz */
  SjSlabPool pool;
  void *ptrs[300];
  int i, iter;
  uint8_t stack_obj[64];
  void *heap_foreign;

  sj_slab_init(&pool, 0x30u, 64u);
  assert(pool.elem_size == 0x30u);
  assert(pool.nchunks == 0);
  assert(sj_slab_owns(&pool, stack_obj) == 0);
  assert(sj_slab_free(&pool, stack_obj) == 0);

  /* Allocate 200 items -> spans 4 chunks (64 * 4 = 256) */
  for (i = 0; i < 200; i++) {
    ptrs[i] = sj_slab_alloc(&pool);
    assert(ptrs[i] != NULL);
    assert(((uintptr_t)ptrs[i] & 7u) == 0);
    assert(sj_slab_owns(&pool, ptrs[i]) == 1);
    memset(ptrs[i], (int)(i & 0xff), 0x30u);
  }
  assert(pool.nchunks == 4);

  /* Foreign heap pointer must NOT be claimed by slab */
  heap_foreign = malloc(0x30u);
  assert(heap_foreign != NULL);
  assert(sj_slab_owns(&pool, heap_foreign) == 0);
  assert(sj_slab_free(&pool, heap_foreign) == 0);
  free(heap_foreign);

  /* Free all 200 and re-allocate 200 -> MUST reuse freelist without adding chunks! */
  for (i = 0; i < 200; i++) {
    assert(sj_slab_free(&pool, ptrs[i]) == 1);
    ptrs[i] = NULL;
  }
  for (i = 0; i < 200; i++) {
    ptrs[i] = sj_slab_alloc(&pool);
    assert(ptrs[i] != NULL);
    assert(sj_slab_owns(&pool, ptrs[i]) == 1);
  }
  assert(pool.nchunks == 4);

  /* Randomized 20,000-op alloc/free stress test (verifies zero corruption under ASan/UBSan) */
  for (iter = 0; iter < 20000; iter++) {
    int idx = (int)(xorshift32() % 200u);
    if (ptrs[idx]) {
      assert(sj_slab_free(&pool, ptrs[idx]) == 1);
      ptrs[idx] = NULL;
    } else {
      ptrs[idx] = sj_slab_alloc(&pool);
      assert(ptrs[idx] != NULL);
      *(uint64_t *)ptrs[idx] = (uint64_t)iter;
    }
  }
  sj_slab_free_all(&pool);
  assert(pool.nchunks == 0);

  /* 3B: SetPristine inline RB-tree walk (`sj_set_pristine_clear_rbtree`) */
  {
    TestRbNode header;
    TestRbNode nodes[15];
    uint8_t nvs[15][0x40];
    uint64_t visited;

    memset(&header, 0, sizeof(header));
    memset(nodes, 0, sizeof(nodes));
    memset(nvs, 0, sizeof(nvs));
    header.left = &header;
    header.right = &header;

    /* Empty tree */
    assert(sj_set_pristine_clear_rbtree(&header, header.left, 0) == 0);

    for (i = 0; i < 15; i++) {
      nodes[i].key = (uint32_t)(i * 10 + 1);
      nodes[i].val = nvs[i];
      nvs[i][0x08] = (uint8_t)((i & 1) ? 0x0bu : 0x0fu);
    }
    link_bst_balanced(nodes, 0, 14, &header, 1, &header);
    header.left = &nodes[0];
    header.right = &nodes[14];

    visited = sj_set_pristine_clear_rbtree(&header, header.left, 15);
    assert(visited == 15);
    for (i = 0; i < 15; i++)
      assert(nvs[i][0x08] == 0u);

    /* Respects max_nodes bound */
    for (i = 0; i < 15; i++) nvs[i][0x08] = 0x0bu;
    visited = sj_set_pristine_clear_rbtree(&header, header.left, 5);
    assert(visited == 5);
    for (i = 0; i < 5; i++) assert(nvs[i][0x08] == 0u);
    for (i = 5; i < 15; i++) assert(nvs[i][0x08] == 0x0bu);
  }

  /* 3C: NetworkComponent visibility fast reject (`sj_netcomp_vis_fast_reject`) */
  {
    const uint64_t UNASSIGNED = 0xffffffffffffffffULL;
    uint8_t net[0x200];
    uint8_t ent[0x200];
    memset(net, 0, sizeof(net));
    memset(ent, 0, sizeof(ent));

    assert(sj_netcomp_vis_fast_reject(NULL, UNASSIGNED) == 1);
    assert(sj_netcomp_vis_fast_reject(net, UNASSIGNED) == 1); /* ent == NULL */

    *(uint8_t **)(net + 0x18) = ent;
    *(uint64_t *)(net + 0x1d8) = UNASSIGNED;

    /* Awake, valid, not in limbo -> NOT rejected (0) */
    assert(sj_netcomp_vis_fast_reject(net, UNASSIGNED) == 0);

    /* Asleep -> rejected (1) */
    ent[0x1ac] = 1;
    assert(sj_netcomp_vis_fast_reject(net, UNASSIGNED) == 1);
    ent[0x1ac] = 0;

    /* Pending removal -> rejected (1) */
    ent[0x1f4] = 1;
    assert(sj_netcomp_vis_fast_reject(net, UNASSIGNED) == 1);
    ent[0x1f4] = 0;

    /* Unclassified + in limbo -> rejected (1) */
    ent[0x1b0] = 1;
    assert(sj_netcomp_vis_fast_reject(net, UNASSIGNED) == 1);

    /* Classified (net+0x1d8 != UNASSIGNED) + in limbo -> NOT rejected (0) */
    *(uint64_t *)(net + 0x1d8) = 0x0102030405060708ULL;
    assert(sj_netcomp_vis_fast_reject(net, UNASSIGNED) == 0);
  }

  printf("  [PASS] Opt 39: slab allocator, SetPristine RB-tree walk & vis fast reject\n");
}

/* =========================================================================
** Test 4: Opt 40 — TagSet Early-Exit & AnimState RGBA Unchanged Skip
** ========================================================================= */
static void test_opt40_tag_anim_fast(void)
{
  /* 4A: TagSet sorted contains & early-exit remove */
  uint32_t tags[64];
  uint32_t n = 0;
  uint8_t dirty = 0;
  uint32_t i;

  assert(sj_tagset_contains_u32(NULL, 0, 42u) == 0);
  assert(sj_tagset_contains_u32(tags, 0, 42u) == 0);
  assert(sj_tagset_try_remove_u32(tags, &n, &dirty, 42u) == 0);
  assert(n == 0 && dirty == 0);

  n = 32;
  for (i = 0; i < n; i++)
    tags[i] = (i + 1u) * 100u;

  for (i = 0; i < n; i++) {
    assert(sj_tagset_contains_u32(tags, n, (i + 1u) * 100u) == 1);
    assert(sj_tagset_contains_u32(tags, n, (i + 1u) * 100u + 1u) == 0);
  }
  assert(sj_tagset_contains_u32(tags, n, 0u) == 0);
  assert(sj_tagset_contains_u32(tags, n, 999999u) == 0);

  /* Absent removals: 19/20 SGTagsToEntTags simulation -> zero mutation, dirty stays 0 */
  dirty = 0;
  for (i = 0; i < 19; i++) {
    assert(sj_tagset_try_remove_u32(tags, &n, &dirty, i * 100u + 50u) == 0);
    assert(n == 32 && dirty == 0);
  }

  /* Remove first, middle, and last elements; verify sorted order preserved */
  assert(sj_tagset_try_remove_u32(tags, &n, &dirty, 100u) == 1);
  assert(n == 31 && dirty == 1 && tags[0] == 200u);
  assert(sj_tagset_contains_u32(tags, n, 100u) == 0);

  dirty = 0;
  assert(sj_tagset_try_remove_u32(tags, &n, &dirty, 1600u) == 1);
  assert(n == 30 && dirty == 1);
  assert(sj_tagset_contains_u32(tags, n, 1600u) == 0);

  dirty = 0;
  assert(sj_tagset_try_remove_u32(tags, &n, &dirty, 3200u) == 1);
  assert(n == 29 && dirty == 1 && tags[n - 1] == 3100u);

  for (i = 1; i < n; i++)
    assert(tags[i - 1] < tags[i]);

  /* 4B: AnimState RGBA unchanged skip */
  {
    uint32_t out = 0;
    uint32_t cur = sj_anim_pack_rgba(0.25, 0.5, 0.75, 1.0);
    assert(sj_anim_colour_unchanged(cur, 0.25, 0.5, 0.75, 1.0, &out) == 1);
    assert(out == cur);
    assert(sj_anim_colour_unchanged(cur, 0.25, 0.5, 0.75, 0.0, &out) == 0);
    assert(out == sj_anim_pack_rgba(0.25, 0.5, 0.75, 0.0));

    /* Edge cases: negative, >1, NaN, +Inf, -Inf, -0.0 */
    cur = sj_anim_pack_rgba(-1.0, 2.5, (double)NAN, -0.0);
    assert(cur == sj_anim_pack_rgba(0.0, 1.0, 1.0, 0.0));
    assert(sj_anim_colour_unchanged(cur, -10.0, (double)INFINITY, (double)NAN, -0.0, &out) == 1);
    assert(out == cur);
  }

  printf("  [PASS] Opt 40: TagSet early-exit & AnimState RGBA unchanged skip\n");
}

int main(void)
{
  printf("Running StarveJIT Linux Server Engine Opts Round 9 unit tests (Opts 37-40)...\n");
  test_opt37_evfast_sg_brain();
  test_opt38_empu_headless();
  test_opt39_slab_rbtree_vis();
  test_opt40_tag_anim_fast();
  printf("ALL ROUND 9 ENGINE OPT UNIT TESTS PASSED!\n");
  return 0;
}
