/*
** Standalone host C unit tests for StarveJIT Linux Server Engine Optimizations
** Round 7 (Opts 29-32):
**   - Opt 29: O(1) cNode::AddChild / RemoveChild hash index + self-healing +
**             ordered_only prepend/memmove preservation
**   - Opt 30: O(1) RakNet::NetworkIDManager hash map & GetNewNetworkID
**             (monotonic, wrap-around, custom IDs, remove/reuse, 25K scale)
**   - Opt 31: Incremental NetVar dirty-event list (no O(V^2) rebuild),
**             early no-listener skip decision, and wake budget 40
**   - Opt 32: Fast cEntity::CreateSceneNode "ENT_%u" SDBM hash kernel
*/

#define _GNU_SOURCE
#include <assert.h>
#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sj_dst_opt_linux.h"

static uint32_t g_rng = 0x7a3f51b3u;

static uint32_t xorshift32(void)
{
  uint32_t x = g_rng;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  g_rng = x;
  return x;
}

static uint32_t ref_klei_string_hash(const char *s)
{
  uint32_t h = 0;
  if (!s) return 0;
  for (; *s; s++) {
    int c = tolower((int)(signed char)*s);
    h = (uint32_t)c + (h << 6) + (h << 16) - h;
  }
  return h;
}

/* =========================================================================
** Test 1: Opt 29 — O(1) cNode::mChildren Hash Index & Self-Healing
** ========================================================================= */
static void test_opt29_cnode_child_index(void)
{
  enum { N = 4096 };
  static uint8_t fake_nodes[N][16];
  void *vec[N];
  void **end = vec;
  SjNodeChildIndex ci;
  int parent_dummy = 0;
  int i;

  sj_cnode_idx_init(&ci, &parent_dummy);

  /* 1. Small vector (< 32) rebuilt cleanly on promotion at 32. */
  for (i = 0; i < (int)SJ_CNODE_INDEX_THRESHOLD; i++)
    *end++ = &fake_nodes[i];
  assert(sj_cnode_idx_find(&ci, (void *const *)vec, (size_t)(end - vec),
                           &fake_nodes[0]) == 0);
  assert(sj_cnode_idx_find(&ci, (void *const *)vec, (size_t)(end - vec),
                           &fake_nodes[31]) == 31);
  assert(sj_cnode_idx_find(&ci, (void *const *)vec, (size_t)(end - vec),
                           &fake_nodes[100]) == -1);

  /* 2. O(1) append up to 4,096 children + duplicate detection. */
  for (i = (int)SJ_CNODE_INDEX_THRESHOLD; i < N; i++) {
    size_t cur_len = (size_t)(end - vec);
    assert(sj_cnode_idx_find(&ci, (void *const *)vec, cur_len, &fake_nodes[i]) == -1);
    *end++ = &fake_nodes[i];
    sj_cnode_idx_record_add(&ci, &fake_nodes[i], (uint32_t)cur_len, cur_len + 1u);
    assert(sj_cnode_idx_find(&ci, (void *const *)vec, cur_len + 1u, &fake_nodes[i]) == (int32_t)cur_len);
  }
  assert((size_t)(end - vec) == (size_t)N);
  assert(ci.size == (uint32_t)N);

  /* 3. O(1) swap-with-back removals across front, middle, and back. */
  for (i = 0; i < N; i += 2) {
    assert(sj_cnode_idx_remove(&ci, vec, &end, &fake_nodes[i]) == 1);
    /* Second remove of same child returns 0 immediately. */
    assert(sj_cnode_idx_remove(&ci, vec, &end, &fake_nodes[i]) == 0);
  }
  assert((size_t)(end - vec) == (size_t)(N / 2));
  assert(ci.size == (uint32_t)(N / 2));

  /* Verify every surviving odd node is found at its exact live index. */
  for (i = 1; i < N; i += 2) {
    int32_t pos = sj_cnode_idx_find(&ci, (void *const *)vec, (size_t)(end - vec),
                                    &fake_nodes[i]);
    assert(pos >= 0 && (size_t)pos < (size_t)(end - vec));
    assert(vec[pos] == &fake_nodes[i]);
  }

  /* 4. Self-healing under external mutation (reorder without telling index). */
  {
    size_t len = (size_t)(end - vec);
    void *tmp = vec[0];
    vec[0] = vec[len - 1];
    vec[len - 1] = tmp;
    /* Index had stale positions; find MUST detect mismatch, rebuild, and return exact pos. */
    assert(sj_cnode_idx_find(&ci, (void *const *)vec, len, vec[0]) == 0);
    assert(sj_cnode_idx_find(&ci, (void *const *)vec, len, vec[len - 1]) == (int32_t)(len - 1));
  }

  /* External shrink without telling index. */
  {
    void *dropped = *(end - 1);
    end--;
    assert(sj_cnode_idx_find(&ci, (void *const *)vec, (size_t)(end - vec), dropped) == -1);
    assert(ci.tracked_len == (size_t)(end - vec));
  }

  /* 5. Re-add churn (tombstone stress + rehash). */
  for (i = 0; i < 1000; i++) {
    int idx = (int)(xorshift32() % (uint32_t)N);
    size_t len = (size_t)(end - vec);
    int32_t found = sj_cnode_idx_find(&ci, (void *const *)vec, len, &fake_nodes[idx]);
    if (found >= 0) {
      assert(sj_cnode_idx_remove(&ci, vec, &end, &fake_nodes[idx]) == 1);
    } else {
      *end++ = &fake_nodes[idx];
      sj_cnode_idx_record_add(&ci, &fake_nodes[idx], (uint32_t)len, len + 1u);
    }
  }
  {
    size_t len = (size_t)(end - vec);
    size_t j;
    for (j = 0; j < len; j++) {
      assert(sj_cnode_idx_find(&ci, (void *const *)vec, len, vec[j]) == (int32_t)j);
    }
  }

  /* 6. ordered_only (prepend) mode preserves exact memmove order on remove. */
  sj_cnode_idx_clear(&ci);
  end = vec;
  ci.ordered_only = 1;
  for (i = 0; i < 64; i++) {
    *end++ = &fake_nodes[i];
    sj_cnode_idx_record_add(&ci, &fake_nodes[i], (uint32_t)i, (size_t)(i + 1));
  }
  assert(sj_cnode_idx_remove(&ci, vec, &end, &fake_nodes[10]) == 1);
  assert(sj_cnode_idx_remove(&ci, vec, &end, &fake_nodes[0]) == 1);
  assert((size_t)(end - vec) == 62u);
  /* Exact order check: 1..9, 11..63 */
  for (i = 0; i < 9; i++)
    assert(vec[i] == &fake_nodes[i + 1]);
  for (i = 9; i < 62; i++)
    assert(vec[i] == &fake_nodes[i + 2]);

  sj_cnode_idx_free(&ci);
  printf("  [PASS] test_opt29_cnode_child_index\n");
}

/* =========================================================================
** Test 2: Opt 30 — O(1) RakNet::NetworkIDManager Hash Map & ID Allocator
** ========================================================================= */
static void test_opt30_netid_manager(void)
{
  SjNetIdMap m;
  int mgr_dummy = 0;
  uint64_t shared_id;
  enum { BIG_N = 25000 };
  static uint8_t fake_objs[BIG_N][8];
  uint64_t i;

  sj_netid_map_init(&m, &mgr_dummy);

  /* 1. Initial RakNet ctor state: min=0, max=UINT64_MAX-1, shared=UINT64_MAX-1
        First GetNewNetworkID wraps to 0, then 1, 2, ... */
  shared_id = UINT64_MAX - 1u;
  assert(sj_netid_mgr_get_new_id_kernel(&m, &shared_id, 0u, UINT64_MAX - 1u) == 0u);
  sj_netid_map_insert(&m, 0u, &fake_objs[0]);
  assert(sj_netid_map_find(&m, 0u) == &fake_objs[0]);
  assert(sj_netid_mgr_get_new_id_kernel(&m, &shared_id, 0u, UINT64_MAX - 1u) == 1u);
  sj_netid_map_insert(&m, 1u, &fake_objs[1]);
  assert(sj_netid_map_find(&m, 1u) == &fake_objs[1]);

  /* 2. Custom IDs including high boundary UINT64_MAX-1 and collision skipping. */
  sj_netid_map_insert(&m, 2u, &fake_objs[2]);
  sj_netid_map_insert(&m, 3u, &fake_objs[3]);
  sj_netid_map_insert(&m, UINT64_MAX - 1u, &fake_objs[4]);
  assert(sj_netid_map_find(&m, UINT64_MAX - 1u) == &fake_objs[4]);
  /* Next ID must skip 2 and 3 and return 4. */
  assert(sj_netid_mgr_get_new_id_kernel(&m, &shared_id, 0u, UINT64_MAX - 1u) == 4u);

  /* 3. Small-range wrap-around, remove, reuse, and full-range saturation. */
  sj_netid_map_clear(&m);
  shared_id = 104u; /* min=100, max=104 -> wraps to 100 */
  for (i = 0; i < 5; i++) {
    uint64_t got = sj_netid_mgr_get_new_id_kernel(&m, &shared_id, 100u, 104u);
    assert(got == 100u + i);
    sj_netid_map_insert(&m, got, &fake_objs[i]);
  }
  /* All 5 IDs [100..104] occupied -> returns max_id (104), matching 0x2e8b60. */
  assert(sj_netid_mgr_get_new_id_kernel(&m, &shared_id, 100u, 104u) == 104u);

  /* Remove 102 -> next GetNewNetworkID wraps and reuses 102! */
  assert(sj_netid_map_remove(&m, 102u, &fake_objs[2]) == 1);
  assert(sj_netid_map_find(&m, 102u) == NULL);
  assert(sj_netid_map_remove(&m, 102u, &fake_objs[2]) == 0);
  assert(sj_netid_mgr_get_new_id_kernel(&m, &shared_id, 100u, 104u) == 102u);

  /* Inverted range (min > max) after SetNetworkIDRange(200, 100) sets shared=100 -> returns max (100). */
  shared_id = 100u;
  assert(sj_netid_mgr_get_new_id_kernel(&m, &shared_id, 200u, 100u) == 100u);

  /* 4. 25,000-entity DST server range [0x4001 .. 0xffffff] scale & rehash test. */
  sj_netid_map_clear(&m);
  shared_id = 0xffffffu; /* SetNetworkIDRange(0x4001, 0xffffff) sets shared = max */
  for (i = 0; i < BIG_N; i++) {
    uint64_t id = sj_netid_mgr_get_new_id_kernel(&m, &shared_id, 0x4001u, 0xffffffu);
    assert(id == 0x4001u + i);
    sj_netid_map_insert(&m, id, &fake_objs[i]);
  }
  assert(m.size == BIG_N);
  assert(m.cap >= 65536u);
  for (i = 0; i < BIG_N; i++)
    assert(sj_netid_map_find(&m, 0x4001u + i) == &fake_objs[i]);

  /* Remove half, verify survivors and removed lookups. */
  for (i = 0; i < BIG_N; i += 2)
    assert(sj_netid_map_remove(&m, 0x4001u + i, &fake_objs[i]) == 1);
  assert(m.size == BIG_N / 2);
  for (i = 0; i < BIG_N; i++) {
    if ((i & 1u) == 0)
      assert(sj_netid_map_find(&m, 0x4001u + i) == NULL);
    else
      assert(sj_netid_map_find(&m, 0x4001u + i) == &fake_objs[i]);
  }

  sj_netid_map_free(&m);
  printf("  [PASS] test_opt30_netid_manager\n");
}

/* =========================================================================
** Test 3: Opt 31 — Incremental NetVar Dirty-Event List, No-Listener Skip,
**         and Default Wake Budget 40
** ========================================================================= */
typedef struct FakeRbNode {
  int32_t color;
  int32_t pad;
  struct FakeRbNode *parent;
  struct FakeRbNode *left;
  struct FakeRbNode *right;
  uint32_t hash;
  uint32_t pad2;
  uint8_t *val;
} FakeRbNode;

static void test_opt31_netvar_evfast_and_wake_budget(void)
{
  /* 1. Preserve R4 RAM shrink invariant: sizeof(SjEntNetCache) <= 200 bytes! */
  assert(sizeof(SjEntNetCache) <= 200u);

  /* 2. Simulate inventoryitem_classified: 21 netvars registered & set while
        layout_dirty == 1 -> ZERO rebuilds, ZERO overflow, exact dedup! */
  {
    enum { NV_N = 21 };
    uint8_t fake_ent[0x200];
    uint8_t fake_nvs[NV_N][0x40];
    FakeRbNode nodes[NV_N];
    SjEntNetCache c;
    int i;

    memset(fake_ent, 0, sizeof(fake_ent));
    memset(fake_nvs, 0, sizeof(fake_nvs));
    memset(nodes, 0, sizeof(nodes));
    memset(&c, 0, sizeof(c));
    c.ent = fake_ent;
    c.layout_dirty = 1;

    /* Build a valid 21-node right-spine RB-tree at ent + 0x180. */
    FakeRbNode *hdr = (FakeRbNode *)(fake_ent + 0x180);
    for (i = 0; i < NV_N; i++) {
      fake_nvs[i][0x08] = 0x0bu; /* EVENT_DIRTY | DIRTY | NONDEFAULT */
      fake_nvs[i][0x18] = 1; /* Nonempty event name. */
      nodes[i].hash = (uint32_t)(1000 + i * 17);
      nodes[i].val = fake_nvs[i];
      nodes[i].parent = (i == 0) ? hdr : &nodes[i - 1];
      nodes[i].left = NULL;
      nodes[i].right = (i + 1 < NV_N) ? &nodes[i + 1] : NULL;
    }
    hdr->parent = &nodes[0];
    hdr->left = &nodes[0];
    hdr->right = &nodes[NV_N - 1];
    *(uint64_t *)(fake_ent + 0x1a0) = NV_N;

    /* Set all 21 netvars twice (testing dedup & zero rebuild). */
    for (i = 0; i < NV_N; i++) {
      sj_ent_cache_on_set(&c, fake_nvs[i]);
      sj_ent_cache_on_set(&c, fake_nvs[i]);
    }
    assert(c.layout_dirty == 1);
    assert(c.ev_dirty_overflow == 0);
    assert(c.ev_dirty_cnt == NV_N);
    assert(c.ev_dirty_list != NULL);

    /* Simulate early no-listener clear using ev_dirty_list directly. */
    for (i = 0; i < (int)c.ev_dirty_cnt; i++)
      c.ev_dirty_list[i][0x08] &= (uint8_t)~0x01u;
    sj_ent_cache_clear_ev_dirty(&c);
    assert(c.ev_dirty_cnt == 0);
    assert(c.ev_dirty_list == NULL);
    for (i = 0; i < NV_N; i++)
      assert((fake_nvs[i][0x08] & 0x01u) == 0);

    /* Lazy single rebuild (as on first SerializeLua): builds clean vars[] & masks. */
    assert(sj_ent_cache_rebuild(fake_ent, &c) == 1);
    assert(c.layout_dirty == 0);
    assert(c.count == NV_N);
    assert(c.event_mask[0] == 0u);
    assert(c.dirty_mask[0] == ((1ULL << NV_N) - 1ULL));

    /* Set netvar #5 while clean -> sets event_mask bit 5, zero ev_dirty_list alloc. */
    fake_nvs[5][0x08] |= 0x01u;
    sj_ent_cache_on_set(&c, fake_nvs[5]);
    assert((c.event_mask[0] & (1ULL << 5)) != 0);
    assert(c.ev_dirty_list == NULL);

    /* Registering a new netvar transitions layout_dirty 0->1 AND preserves pending nv #5! */
    sj_ent_cache_on_register_nv(&c);
    assert(c.layout_dirty == 1);
    assert(c.ev_dirty_overflow == 0);
    assert(c.ev_dirty_cnt == 1);
    assert(c.ev_dirty_list != NULL && c.ev_dirty_list[0] == fake_nvs[5]);

    /* SetPristine clears both masks and ev_dirty_list. */
    sj_ent_cache_on_set_pristine(&c);
    assert(c.ev_dirty_cnt == 0);
    assert(c.ev_dirty_overflow == 0);
    assert(c.ev_dirty_list == NULL);

    /* Overflow test: > 32 distinct dirty-event netvars sets ev_dirty_overflow = 1. */
    {
      uint8_t extra[40][0x40];
      memset(extra, 0, sizeof(extra));
      sj_ent_cache_on_set(&c, extra[0]); /* Unnamed NetVars emit no events. */
      assert(c.ev_dirty_cnt == 0);
      for (i = 0; i <= 32; i++) extra[i][0x18] = 1;
      for (i = 0; i < 32; i++)
        sj_ent_cache_on_set(&c, extra[i]);
      assert(c.ev_dirty_cnt == 32);
      assert(c.ev_dirty_overflow == 0);
      sj_ent_cache_on_set(&c, extra[32]);
      assert(c.ev_dirty_overflow == 1);
    }

    sj_ent_cache_free_vars(&c);
    assert(c.ev_dirty_list == NULL);
  }

  /* 3. Early all-events no-listener skip decision truth table. */
  assert(sj_push_all_events_skip_decide(1, 0, 1) == 1);
  assert(sj_push_all_events_skip_decide(0, 0, 1) == 0);
  assert(sj_push_all_events_skip_decide(1, 1, 1) == 0);
  assert(sj_push_all_events_skip_decide(1, -1, 1) == 0);
  assert(sj_push_all_events_skip_decide(1, 0, 0) == 0);
  assert(sj_push_all_events_skip_decide(1, 0, -1) == 0);

  /* 4. Tuned default wake budget = 40 (820 mobs drain in 20 frames < 30f brain period). */
  assert(SJ_WAKE_BUDGET_DEFAULT == 40);
  {
    SjWakeFifo q;
    int sim_dummy = 0;
    int fired = 0, frames = 0;
    uint32_t g;
    int i;

    sj_wake_fifo_init(&q, SJ_WAKE_BUDGET_DEFAULT);
    assert(q.budget == 40);
    sj_wake_fifo_on_frame_begin(&q, &sim_dummy);
    for (i = 0; i < 820; i++) {
      int defer = sj_wake_fifo_on_wake(&q, &sim_dummy, (uint32_t)(10000 + i), 1, 0);
      if (i < 40) {
        assert(defer == 0);
        fired++;
      } else {
        assert(defer == 1);
      }
    }
    assert(fired == 40);
    assert(q.map_size == 780u);
    while (q.map_size > 0) {
      int drained = 0;
      sj_wake_fifo_on_frame_begin(&q, &sim_dummy);
      while (drained < q.budget && sj_wake_fifo_pop(&q, &g)) {
        drained++;
        fired++;
      }
      frames++;
      assert(frames < 30); /* Must complete before 30-frame 1.0s brain period! */
    }
    assert(fired == 820);
    assert(frames == 20); /* ceil(780 / 40) = 20 frames */
    sj_wake_fifo_free(&q);
  }

  printf("  [PASS] test_opt31_netvar_evfast_and_wake_budget\n");
}

/* =========================================================================
** Test 4: Opt 32 — Fast cEntity::CreateSceneNode "ENT_%u" Hash Kernel
** ========================================================================= */
static void test_opt32_ent_guid_hash(void)
{
  static const uint32_t k_edges[] = {
    0u, 1u, 9u, 10u, 99u, 100u, 999u, 1000u,
    100001u, 105432u, 16777215u, 999999999u, 2147483647u, UINT32_MAX
  };
  char buf[32];
  size_t i;

  for (i = 0; i < sizeof(k_edges) / sizeof(k_edges[0]); i++) {
    snprintf(buf, sizeof(buf), "ENT_%u", k_edges[i]);
    assert(sj_ent_guid_hash(k_edges[i]) == ref_klei_string_hash(buf));
  }

  for (i = 0; i < 5000; i++) {
    uint32_t g = xorshift32();
    snprintf(buf, sizeof(buf), "ENT_%u", g);
    assert(sj_ent_guid_hash(g) == ref_klei_string_hash(buf));
  }

  printf("  [PASS] test_opt32_ent_guid_hash\n");
}

int main(void)
{
  printf("Running StarveJIT Linux Server Engine Opt R7 unit tests...\n");
  test_opt29_cnode_child_index();
  test_opt30_netid_manager();
  test_opt31_netvar_evfast_and_wake_budget();
  test_opt32_ent_guid_hash();
  printf("All R7 tests PASSED!\n");
  return 0;
}
