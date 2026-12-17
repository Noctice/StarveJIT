/*
** Standalone host C + live LuaJIT VM integration unit tests for StarveJIT
** Linux Server Engine Optimizations Round 12 (Opts 51-55 + Opt 36 5-arg fix):
**   - Opt 51B: RM3 userReplicaList O(N) sorted pointer-list compaction
**   - Opt 52:  starvejit_filter_dirty_events (early skip, SG/Brain MT cache,
**              override bail, zero-copy event filtering)
**   - Opt 51A/54A: starvejit_check_components_no_field (MT cache states 1/2/3,
**              class.lua `_` property store) + OnEntitySleep skip decision
**   - Opt 53A: 512-slot GC-safe interned-string SDBM hash cache
**   - Opt 53B: Inline libstdc++ _Rb_tree_insert_and_rebalance (1,000-key stress)
**   - Opt 53C: Direct-Bridge SJ_DRET_UDATA for 3-arg & 4-arg __call constructors
**              (SJ_DARG_LUA_STATE, SJ_DARG_OPT_STR_PTR, arg_lua_pos, min_lua_args)
**   - Opt 53D: net_ushortarray 32B/64B backing-buffer slabs + Direct-Bridge
**              SJ_DARG_TAB_PTR + starvejit_read_dense_u16_table/array
**   - Opt 55A: Lock-free read-only btHashedOverlappingPairCache probe
*/

#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "sj_dst_opt_linux.h"

/* =========================================================================
** Test 1: Opt 51B — RM3 userReplicaList O(N) Batch Compaction
** ========================================================================= */

static int ptr_cmp_test(const void *a, const void *b)
{
  uintptr_t pa = *(const uintptr_t *)a;
  uintptr_t pb = *(const uintptr_t *)b;
  return (pa < pb) ? -1 : ((pa > pb) ? 1 : 0);
}

static void test_opt51b_rm3_compact(void)
{
  enum { N = 2000, K = 500 };
  static uint8_t dummy[N];
  void *arr[N];
  void *rem[K];
  void *expected[N - K];
  uint32_t i, exp_n = 0, new_n;

  for (i = 0; i < N; i++)
    arr[i] = &dummy[i];

  /* Remove every 4th element (deterministic scattered subset). */
  {
    size_t rk = 0;
    for (i = 0; i < N; i++) {
      if ((i % 4u) == 1u)
        rem[rk++] = arr[i];
      else
        expected[exp_n++] = arr[i];
    }
    assert(rk == K);
  }
  qsort(rem, K, sizeof(void *), ptr_cmp_test);

  assert(sj_rm3_bsearch_ptr(rem, K, &dummy[1]) == 1);
  assert(sj_rm3_bsearch_ptr(rem, K, &dummy[0]) == 0);
  assert(sj_rm3_bsearch_ptr(rem, K, &dummy[N - 3]) == 1);

  new_n = sj_rm3_compact_ptr_list(arr, N, rem, K);
  assert(new_n == exp_n);
  for (i = 0; i < new_n; i++)
    assert(arr[i] == expected[i]);

  /* Edge cases: empty removal, all removed, disjoint removal. */
  assert(sj_rm3_compact_ptr_list(arr, new_n, rem, 0) == new_n);
  {
    void *disjoint[2] = { (void *)(uintptr_t)0x10, (void *)(uintptr_t)0x20 };
    assert(sj_rm3_compact_ptr_list(arr, new_n, disjoint, 2) == new_n);
  }
  {
    void *all_rem[N];
    memcpy(all_rem, arr, new_n * sizeof(void *));
    qsort(all_rem, new_n, sizeof(void *), ptr_cmp_test);
    assert(sj_rm3_compact_ptr_list(arr, new_n, all_rem, new_n) == 0u);
  }
  printf("  [PASS] Opt 51B: RM3 O(N) userReplicaList batch compaction\n");
}

/* =========================================================================
** Test 2: Opt 53A — 512-Slot GC-Safe Interned-String SDBM Hash Cache
** ========================================================================= */

static void test_opt53a_nv_hash_cache(void)
{
  static SjNvHashSlot cache[SJ_NV_HASH_CACHE_SIZE];
  static const char *const k_names[] = {
    "_health", "_hunger", "_sanity", "actioncomponents",
    "inventoryitem._stacksize", "Classified.TestName",
    "a", "AB", "abc", "x"
  };
  size_t i;
  memset(cache, 0, sizeof(cache));

  assert(sj_nv_hash_cached(cache, NULL, 0) == 0u);
  assert(sj_nv_hash_cached(cache, "", 0) == 0u);

  for (i = 0; i < sizeof(k_names) / sizeof(k_names[0]); i++) {
    size_t len = strlen(k_names[i]);
    uint32_t expected = sj_string_hash_fast_len(k_names[i], len);
    uint32_t h1 = sj_nv_hash_cached(cache, k_names[i], len); /* miss -> fill */
    uint32_t h2 = sj_nv_hash_cached(cache, k_names[i], len); /* hit */
    assert(h1 == expected);
    assert(h2 == expected);
  }

  /* GC address-reuse safety: overwrite SAME address with SAME length, SAME
     first4 & last4 bytes ("inventory._items[1].prefab" vs "...[2]..."). */
  {
    char reused[64];
    uint32_t h1, h2;
    strcpy(reused, "inventory._items[1].prefab");
    h1 = sj_nv_hash_cached(cache, reused, strlen(reused));
    assert(h1 == sj_string_hash_fast_len(reused, strlen(reused)));

    strcpy(reused, "inventory._items[2].prefab");
    h2 = sj_nv_hash_cached(cache, reused, strlen(reused));
    assert(h2 == sj_string_hash_fast_len(reused, strlen(reused)));
    assert(h1 != h2);
  }

  /* Stress 1,024 distinct strings (eviction + collision correctness) + >40B bypass. */
  {
    char bufs[1024][32];
    for (i = 0; i < 1024; i++) {
      snprintf(bufs[i], sizeof(bufs[i]), "netvar.slot_%zu.val", i);
      size_t l = strlen(bufs[i]);
      assert(sj_nv_hash_cached(cache, bufs[i], l) == sj_string_hash_fast_len(bufs[i], l));
    }
    for (i = 0; i < 1024; i++) {
      size_t l = strlen(bufs[i]);
      assert(sj_nv_hash_cached(cache, bufs[i], l) == sj_string_hash_fast_len(bufs[i], l));
    }
    {
      const char *long_s = "very_long_netvar_name_exceeding_forty_bytes_cache_limit_012345";
      size_t l = strlen(long_s);
      assert(l > SJ_NV_HASH_KEY_MAX);
      assert(sj_nv_hash_cached(cache, long_s, l) == sj_string_hash_fast_len(long_s, l));
    }
  }
  printf("  [PASS] Opt 53A: 512-slot GC-safe interned SDBM hash cache\n");
}

/* =========================================================================
** Test 3: Opt 53B — Inline _Rb_tree_insert_and_rebalance (1,000-Key Stress)
** ========================================================================= */

typedef struct TestRbNode {
  uint32_t color; /* 0 = red, 1 = black */
  uint32_t pad;
  struct TestRbNode *parent;
  struct TestRbNode *left;
  struct TestRbNode *right;
  uint32_t key;
  uint32_t pad2;
  void *val;
} TestRbNode;

static int verify_rb_subtree(const TestRbNode *node, const TestRbNode *expected_parent,
                             uint32_t *prev_key, int *has_prev, size_t *count)
{
  int lh, rh;
  if (!node)
    return 1; /* NIL leaf contributes 1 black node */
  assert(node->parent == expected_parent);
  assert(node->color == 0u || node->color == 1u);
  if (node->color == 0u) {
    assert(!node->left || node->left->color == 1u);
    assert(!node->right || node->right->color == 1u);
  }
  lh = verify_rb_subtree(node->left, node, prev_key, has_prev, count);
  if (*has_prev)
    assert(node->key > *prev_key);
  *prev_key = node->key;
  *has_prev = 1;
  (*count)++;
  rh = verify_rb_subtree(node->right, node, prev_key, has_prev, count);
  assert(lh == rh);
  return lh + (node->color == 1u ? 1 : 0);
}

static void run_rb_stress(const uint32_t *keys, size_t n)
{
  TestRbNode header;
  TestRbNode *nodes = (TestRbNode *)calloc(n, sizeof(TestRbNode));
  size_t i, visited = 0;
  uint32_t prev_key = 0, min_k = UINT32_MAX, max_k = 0;
  int has_prev = 0;
  assert(nodes != NULL);

  memset(&header, 0, sizeof(header));
  header.color = 0u; /* libstdc++ _M_header._M_color == _S_red */
  header.parent = NULL;
  header.left = &header;
  header.right = &header;

  for (i = 0; i < n; i++) {
    int ins_left = 1, dup = 0;
    void *parent = sj_rbtree_find_insert_pos(&header, keys[i], &ins_left, &dup);
    assert(dup == 0);
    nodes[i].key = keys[i];
    nodes[i].val = (void *)(uintptr_t)(i + 1u);
    sj_rbtree_insert_and_rebalance(ins_left, &nodes[i], parent, &header);
    if (keys[i] < min_k) min_k = keys[i];
    if (keys[i] > max_k) max_k = keys[i];
  }

  /* Verify root is black and linked to header. */
  assert(header.parent != NULL);
  assert(header.parent->color == 1u);
  assert(header.left != &header && header.left->key == min_k);
  assert(header.right != &header && header.right->key == max_k);

  /* Verify all RB invariants + strict ascending in-order traversal. */
  (void)verify_rb_subtree(header.parent, &header, &prev_key, &has_prev, &visited);
  assert(visited == n);

  /* Verify every key is found as duplicate by sj_rbtree_find_insert_pos. */
  for (i = 0; i < n; i++) {
    int ins_left = 0, dup = 0;
    TestRbNode *found = (TestRbNode *)sj_rbtree_find_insert_pos(
        &header, keys[i], &ins_left, &dup);
    assert(dup == 1);
    assert(found == &nodes[i]);
    assert(found->val == (void *)(uintptr_t)(i + 1u));
  }

  free(nodes);
}

static void test_opt53b_rbtree_stress(void)
{
  enum { N = 1000 };
  uint32_t keys[N];
  size_t i;

  /* Pattern 1: Ascending */
  for (i = 0; i < N; i++) keys[i] = (uint32_t)(i * 3u + 1u);
  run_rb_stress(keys, N);

  /* Pattern 2: Descending */
  for (i = 0; i < N; i++) keys[i] = (uint32_t)((N - i) * 7u);
  run_rb_stress(keys, N);

  /* Pattern 3: Alternating low / high */
  for (i = 0; i < N; i++)
    keys[i] = (i & 1u) ? (uint32_t)(100000u - i) : (uint32_t)(i + 10u);
  run_rb_stress(keys, N);

  /* Pattern 4: Deterministic pseudo-random (Fisher-Yates shuffle of 1..1000) */
  for (i = 0; i < N; i++) keys[i] = (uint32_t)(i + 1u) * 2654435761u;
  {
    uint32_t rng = 0x12345678u;
    for (i = N - 1; i > 0; i--) {
      rng = rng * 1664525u + 1013904223u;
      size_t j = rng % (i + 1u);
      uint32_t t = keys[i]; keys[i] = keys[j]; keys[j] = t;
    }
  }
  run_rb_stress(keys, N);

  printf("  [PASS] Opt 53B: Inline _Rb_tree_insert_and_rebalance (4 x 1000-key stress)\n");
}

/* =========================================================================
** Test 4: Opt 53D — net_ushortarray 32B/64B Backing-Buffer Slabs
** ========================================================================= */

static int g_fb_allocs = 0;
static int g_fb_frees = 0;

static void *test_fb_alloc(size_t sz) { g_fb_allocs++; return malloc(sz); }
static void  test_fb_free(void *p)    { g_fb_frees++;  free(p); }

static void test_opt53d_u16vec_slab(void)
{
  SjSlabPool s16, s32;
  void *ptrs[64];
  size_t cap = 0;
  int i;

  sj_slab_init(&s16, 32u, 32u);
  sj_slab_init(&s32, 64u, 32u);
  g_fb_allocs = 0;
  g_fb_frees = 0;

  /* <=16 elems -> s16 (cap=16) */
  for (i = 0; i < 32; i++) {
    ptrs[i] = sj_u16vec_slab_alloc(&s16, &s32, (size_t)(i % 16) + 1u, &cap, test_fb_alloc);
    assert(ptrs[i] != NULL);
    assert(cap == 16u);
    assert(sj_slab_owns(&s16, ptrs[i]) == 1);
  }
  /* 17..32 elems -> s32 (cap=32) */
  for (i = 32; i < 64; i++) {
    ptrs[i] = sj_u16vec_slab_alloc(&s16, &s32, 17u + (size_t)(i % 16), &cap, test_fb_alloc);
    assert(ptrs[i] != NULL);
    assert(cap == 32u);
    assert(sj_slab_owns(&s32, ptrs[i]) == 1);
  }
  assert(g_fb_allocs == 0);

  /* >32 elems -> fallback heap */
  {
    void *big = sj_u16vec_slab_alloc(&s16, &s32, 48u, &cap, test_fb_alloc);
    assert(big != NULL && cap == 48u && g_fb_allocs == 1);
    assert(!sj_slab_owns(&s16, big) && !sj_slab_owns(&s32, big));
    sj_u16vec_slab_free(&s16, &s32, big, test_fb_free);
    assert(g_fb_frees == 1);
  }

  /* Free all slab pointers and verify freelist reuse. */
  for (i = 0; i < 64; i++)
    sj_u16vec_slab_free(&s16, &s32, ptrs[i], test_fb_free);
  assert(g_fb_frees == 1);

  {
    void *p_reuse = sj_u16vec_slab_alloc(&s16, &s32, 8u, &cap, test_fb_alloc);
    assert(p_reuse == ptrs[31] && cap == 16u);
    sj_u16vec_slab_free(&s16, &s32, p_reuse, test_fb_free);
  }
  sj_u16vec_slab_free(&s16, &s32, NULL, test_fb_free);

  sj_slab_free_all(&s16);
  sj_slab_free_all(&s32);
  printf("  [PASS] Opt 53D: net_ushortarray 32B/64B slab alloc/free & fallback\n");
}

/* =========================================================================
** Test 5: Opt 54A — OnEntitySleep Skip Decision Truth Table
** ========================================================================= */

static void test_opt54a_sleep_skip_decide(void)
{
  int a, b, c, d;
  for (a = 0; a <= 1; a++) {
    for (b = 0; b <= 1; b++) {
      for (c = 0; c <= 1; c++) {
        for (d = 0; d <= 1; d++) {
          int expected = (a == 1 && b == 0 && c == 0 && d == 1) ? 1 : 0;
          assert(sj_entity_sleep_skip_decide(a, b, c, d) == expected);
        }
      }
    }
  }
  printf("  [PASS] Opt 54A: OnEntitySleep skip decision truth table (16/16)\n");
}

/* =========================================================================
** Test 6: Opt 55A — Lock-Free btHashedOverlappingPairCache Probe
** ========================================================================= */

typedef struct MockBtProxy {
  uint8_t pad[0x18];
  int32_t unique_id;
} MockBtProxy;

typedef struct MockBtPair {
  void *p0;
  void *p1;
  void *algo;
  void *user;
} MockBtPair;

typedef struct MockBtPairCache {
  uint8_t pad0[0x10];
  int32_t cap;         /* +0x10 */
  uint32_t pad1;
  MockBtPair *pairs;   /* +0x18 */
  uint8_t pad2[0x1c];
  int32_t ht_size;     /* +0x3c */
  uint8_t pad3[0x08];
  int32_t *ht_data;    /* +0x48 */
  uint8_t pad4[0x18];
  int32_t *next_data;  /* +0x68 */
} MockBtPairCache;

static void test_opt55a_bt_paircache_probe(void)
{
  enum { CAP = 64, NP = 20 };
  MockBtProxy proxies[NP];
  MockBtPair pairs[CAP];
  int32_t ht[CAP];
  int32_t nxt[CAP];
  MockBtPairCache pc;
  int i, n_pairs = 0;

  memset(&pc, 0, sizeof(pc));
  memset(proxies, 0, sizeof(proxies));
  for (i = 0; i < NP; i++) proxies[i].unique_id = i + 1;
  for (i = 0; i < CAP; i++) { ht[i] = -1; nxt[i] = -1; }

  pc.cap = CAP;
  pc.pairs = pairs;
  pc.ht_size = CAP;
  pc.ht_data = ht;
  pc.next_data = nxt;

  /* Verify symmetry & UBSan cleanliness on large/negative IDs. */
  assert(sj_bt_pair_hash_raw(3, 17) == sj_bt_pair_hash_raw(17, 3));
  assert(sj_bt_pair_hash_raw(0, 65535) == sj_bt_pair_hash_raw(65535, 0));
  (void)sj_bt_pair_hash_raw(32767, 65534);

  /* Insert 30 pairs into mock hash table with chaining. */
  for (i = 0; i < 15; i++) {
    MockBtProxy *a = &proxies[i];
    MockBtProxy *b = &proxies[(i + 5) % NP];
    MockBtProxy *lo = (a->unique_id <= b->unique_id) ? a : b;
    MockBtProxy *hi = (a->unique_id <= b->unique_id) ? b : a;
    int32_t bkt = (int32_t)(sj_bt_pair_hash_raw(lo->unique_id, hi->unique_id) & (CAP - 1));
    int idx = n_pairs++;
    pairs[idx].p0 = lo;
    pairs[idx].p1 = hi;
    pairs[idx].algo = NULL;
    pairs[idx].user = NULL;
    nxt[idx] = ht[bkt];
    ht[bkt] = idx;
  }

  for (i = 0; i < 15; i++) {
    MockBtProxy *a = &proxies[i];
    MockBtProxy *b = &proxies[(i + 5) % NP];
    assert(sj_bt_paircache_contains_raw(&pc, a, b) == 1);
    assert(sj_bt_paircache_contains_raw(&pc, b, a) == 1);
  }
  /* Non-existent pairs must return 0. */
  assert(sj_bt_paircache_contains_raw(&pc, &proxies[0], &proxies[1]) == 0);
  assert(sj_bt_paircache_contains_raw(&pc, &proxies[2], &proxies[3]) == 0);
  assert(sj_bt_paircache_contains_raw(NULL, &proxies[0], &proxies[1]) == 0);

  printf("  [PASS] Opt 55A: Lock-free btHashedOverlappingPairCache probe\n");
}

/* =========================================================================
** Test 7: Live LuaJIT VM Integration — R12 Table Helpers + Direct-Bridge
**         SJ_DRET_UDATA (3/4-arg __call) & SJ_DARG_TAB_PTR (net_ushortarray)
** ========================================================================= */

static int g_ud_mt_ref = LUA_NOREF;
static int g_dir_ctor_hits = 0;
static int g_fb_ctor_hits = 0;
static int g_dir_u16_hits = 0;
static int g_fb_u16_hits = 0;

typedef struct MockNv {
  uint32_t guid;
  uint32_t name_hash;
  int has_ev;
  uint16_t arr[64];
  int arr_len;
} MockNv;

static int mock_nv_lua_ctor(lua_State *L)
{
  g_fb_ctor_hits++;
  double guid_d = luaL_checknumber(L, 2);
  const char *name = luaL_checkstring(L, 3);
  const char *ev = lua_isstring(L, 4) ? lua_tostring(L, 4) : NULL;
  MockNv **ud = (MockNv **)starvejit_newuserdata_mt_push(L, 24u, g_ud_mt_ref);
  assert(ud != NULL);
  MockNv *nv = (MockNv *)calloc(1, sizeof(MockNv));
  nv->guid = (uint32_t)guid_d;
  nv->name_hash = sj_string_hash_fast(name);
  nv->has_ev = (ev != NULL) ? 1 : 0;
  ud[0] = nv;
  ud[1] = (MockNv *)(uintptr_t)0xCAFEBABEULL;
  return 1;
}

static void *mock_nv_dir_ctor(lua_State *L, double guid_d,
                              const char *name, const char *ev)
{
  void *pay = NULL;
  void *ud_gc;
  MockNv *nv;
  /* Trigger deliberate deopt when guid_d < 0 to verify clean fallback! */
  if (guid_d < 0.0 || !name)
    return NULL;
  ud_gc = starvejit_newuserdata_mt_nothrow(L, 24u, g_ud_mt_ref, &pay);
  if (!ud_gc || !pay)
    return NULL;
  nv = (MockNv *)calloc(1, sizeof(MockNv));
  nv->guid = (uint32_t)guid_d;
  nv->name_hash = sj_string_hash_fast(name);
  nv->has_ev = (ev != NULL) ? 1 : 0;
  ((void **)pay)[0] = nv;
  ((void **)pay)[1] = (void *)(uintptr_t)0xCAFEBABEULL;
  g_dir_ctor_hits++;
  return ud_gc;
}

static int mock_nv_gc(lua_State *L)
{
  MockNv **ud = (MockNv **)lua_touserdata(L, 1);
  if (ud && ud[0]) {
    free(ud[0]);
    ud[0] = NULL;
  }
  return 0;
}

static int mock_nv_get_guid(lua_State *L)
{
  MockNv **ud = (MockNv **)lua_touserdata(L, 1);
  lua_pushnumber(L, (lua_Number)ud[0]->guid);
  return 1;
}

static int mock_nv_has_ev(lua_State *L)
{
  MockNv **ud = (MockNv **)lua_touserdata(L, 1);
  lua_pushinteger(L, ud[0]->has_ev);
  return 1;
}

static int mock_nv_u16_set_lua(lua_State *L)
{
  MockNv **ud = (MockNv **)lua_touserdata(L, 1);
  uint16_t tmp[64];
  int len = starvejit_read_dense_u16_array(L, 2, tmp, 64);
  g_fb_u16_hits++;
  if (len >= 0) {
    if (len > 0) memcpy(ud[0]->arr, tmp, (size_t)len * sizeof(uint16_t));
    ud[0]->arr_len = len;
  } else {
    ud[0]->arr_len = -1;
  }
  return 0;
}

static int32_t mock_nv_u16_set_dir(void *nv_ptr, void *tab_ptr)
{
  MockNv *nv = (MockNv *)nv_ptr;
  uint16_t tmp[64];
  int len = starvejit_read_dense_u16_table(tab_ptr, tmp, 64);
  if (len < 0)
    return -1; /* Deopt cleanly to mock_nv_u16_set_lua! */
  if (len > 0) memcpy(nv->arr, tmp, (size_t)len * sizeof(uint16_t));
  nv->arr_len = len;
  g_dir_u16_hits++;
  return 0;
}

static int mock_nv_u16_sum(lua_State *L)
{
  MockNv **ud = (MockNv **)lua_touserdata(L, 1);
  int i, sum = 0;
  if (ud[0]->arr_len < 0) {
    lua_pushinteger(L, -1);
    return 1;
  }
  for (i = 0; i < ud[0]->arr_len; i++) sum += ud[0]->arr[i];
  lua_pushinteger(L, sum);
  return 1;
}

static void test_r12_vm_integration(void)
{
  lua_State *L = luaL_newstate();
  assert(L != NULL);
  luaL_openlibs(L);

  /* --- 7A: starvejit_filter_dirty_events & starvejit_check_components_no_field --- */
  {
    const char *setup_lua =
      "Ents = {}\n"
      "local class_idx = function(t, k)\n"
      "  local mt = getmetatable(t)\n"
      "  local v = rawget(mt, k)\n"
      "  if v ~= nil then return v end\n"
      "  local u = rawget(t, '_')\n"
      "  if u then return u[k] end\n"
      "end\n"
      "CLASS_IDX = class_idx\n"
      "local CompClean = {}; CompClean.__index = CompClean\n"
      "local CompProp  = {}; CompProp.__index = class_idx\n"
      "local CompSleep = { OnEntitySleep = function() end }; CompSleep.__index = CompSleep\n"
      "local SGI = {}; SGI.__index = SGI\n"
      "function SGI:IsListeningForEvent(ev) return self.currentstate.events[ev] ~= nil or self.sg.events[ev] ~= nil end\n"
      "STOCK_SGI = SGI\n"
      "local Brain = {}; Brain.__index = Brain\n"
      "function Brain:PushEvent(ev) end\n"
      "STOCK_BRAIN_PUSH = Brain.PushEvent\n"
      "local SubBrain = { PushEvent = Brain.PushEvent }; SubBrain.__index = SubBrain\n"
      "local BadBrain = { PushEvent = function() end }; BadBrain.__index = BadBrain\n"
      "-- Entity 1: clean, empty event_listeners, no sg/brain, clean components\n"
      "Ents[1] = {\n"
      "  event_listeners = {},\n"
      "  components = {\n"
      "    a = setmetatable({}, CompClean),\n"
      "    b = setmetatable({ _ = { x = 1 } }, CompProp),\n"
      "  }\n"
      "}\n"
      "-- Entity 2: has SG + SubBrain + listener for 'ev_el'\n"
      "Ents[2] = {\n"
      "  event_listeners = { ev_el = { true } },\n"
      "  sg = setmetatable({ currentstate = { events = { ev_cs = true } }, sg = { events = { ev_sg = true } } }, SGI),\n"
      "  brain = setmetatable({ events = { ev_br = true } }, SubBrain),\n"
      "  components = {\n"
      "    p = setmetatable({ _ = { OnEntityWake = function() end } }, CompProp),\n"
      "  }\n"
      "}\n"
      "-- Entity 3: has CompSleep + BadBrain\n"
      "Ents[3] = {\n"
      "  brain = setmetatable({ events = {} }, BadBrain),\n"
      "  components = { s = setmetatable({}, CompSleep) }\n"
      "}\n";
    if (luaL_dostring(L, setup_lua) != 0) {
      fprintf(stderr, "Lua error: %s\n", lua_tostring(L, -1));
      abort();
    }

    lua_getglobal(L, "Ents");
    int ents_idx = lua_gettop(L);
    lua_getglobal(L, "CLASS_IDX");
    const void *class_idx_fn = lua_topointer(L, -1);
    lua_getglobal(L, "STOCK_SGI");
    const void *stock_sg_mt = lua_topointer(L, -1);
    lua_getfield(L, -1, "IsListeningForEvent");
    const void *stock_sg_islist = lua_topointer(L, -1);
    lua_getglobal(L, "STOCK_BRAIN_PUSH");
    const void *stock_br_push = lua_topointer(L, -1);

    const void *mt_ptrs[64] = { 0 };
    uint8_t mt_states[64] = { 0 };
    const void *br_ptrs[32] = { 0 };
    uint8_t br_states[32] = { 0 };

    /* Entity 1: proven absent for OnPhysicsWake, OnEntityWake, OnEntitySleep */
    assert(starvejit_check_components_no_field(
               L, ents_idx, 1, "OnEntityWake", 12, class_idx_fn,
               mt_ptrs, mt_states, 63u) == 1);
    /* Second call hits MT cache cleanly */
    assert(starvejit_check_components_no_field(
               L, ents_idx, 1, "OnEntityWake", 12, class_idx_fn,
               mt_ptrs, mt_states, 63u) == 1);
    /* Entity 2: CompProp has comp._.OnEntityWake -> returns 0! */
    assert(starvejit_check_components_no_field(
               L, ents_idx, 2, "OnEntityWake", 12, class_idx_fn,
               mt_ptrs, mt_states, 63u) == 0);
    /* Entity 3: CompSleep has mt.OnEntitySleep -> returns 0! */
    memset(mt_states, 0, sizeof(mt_states));
    assert(starvejit_check_components_no_field(
               L, ents_idx, 3, "OnEntitySleep", 13, class_idx_fn,
               mt_ptrs, mt_states, 63u) == 0);

    /* Early all-skip check on Entity 1 (ev_count == 0) -> 1! */
    assert(starvejit_filter_dirty_events(
               L, ents_idx, 1, 1, stock_sg_mt, stock_sg_islist, stock_br_push,
               br_ptrs, br_states, 31u, NULL, NULL, 0, NULL) == 1);
    /* Entity 2 has sg & brain -> early all-skip returns 0 (must collect). */
    assert(starvejit_filter_dirty_events(
               L, ents_idx, 2, 1, stock_sg_mt, stock_sg_islist, stock_br_push,
               br_ptrs, br_states, 31u, NULL, NULL, 0, NULL) == 0);
    /* Per-event filter on Entity 2: 5 events, only ev_none is skipped! */
    {
      const char *evs[5] = { "ev_el", "ev_cs", "ev_sg", "ev_br", "ev_none" };
      uint32_t lens[5] = { 5, 5, 5, 5, 7 };
      uint8_t skip[5] = { 0 };
      int rc = starvejit_filter_dirty_events(
          L, ents_idx, 2, 1, stock_sg_mt, stock_sg_islist, stock_br_push,
          br_ptrs, br_states, 31u, evs, lens, 5, skip);
      assert(rc == 1);
      assert(skip[0] == 0 && skip[1] == 0 && skip[2] == 0 &&
             skip[3] == 0 && skip[4] == 1);
      /* Repeat to hit SubBrain in br_ptrs/br_states cache. */
      rc = starvejit_filter_dirty_events(
          L, ents_idx, 2, 1, stock_sg_mt, stock_sg_islist, stock_br_push,
          br_ptrs, br_states, 31u, evs, lens, 5, skip);
      assert(rc == 1 && skip[4] == 1);
    }
    /* Entity 3 has BadBrain -> returns 0 with skip_mask zeroed! */
    {
      const char *evs[1] = { "ev_none" };
      uint32_t lens[1] = { 7 };
      uint8_t skip[1] = { 1 };
      int rc = starvejit_filter_dirty_events(
          L, ents_idx, 3, 1, stock_sg_mt, stock_sg_islist, stock_br_push,
          br_ptrs, br_states, 31u, evs, lens, 1, skip);
      assert(rc == 0 && skip[0] == 0);
    }
    lua_settop(L, 0);
  }

  /* --- 7B: Direct-Bridge SJ_DRET_UDATA (3/4-arg __call) & SJ_DARG_TAB_PTR --- */
  {
    /* Create metatable "MockNetVar" in registry + ref. */
    luaL_newmetatable(L, "MockNetVar");
    lua_pushcfunction(L, mock_nv_gc);       lua_setfield(L, -2, "__gc");
    lua_newtable(L); /* __index methods */
    lua_pushcfunction(L, mock_nv_get_guid); lua_setfield(L, -2, "guid");
    lua_pushcfunction(L, mock_nv_has_ev);   lua_setfield(L, -2, "has_ev");
    lua_pushcfunction(L, mock_nv_u16_set_lua); lua_setfield(L, -2, "set");
    lua_pushcfunction(L, mock_nv_u16_sum);  lua_setfield(L, -2, "sum");
    lua_setfield(L, -2, "__index");
    g_ud_mt_ref = luaL_ref(L, LUA_REGISTRYINDEX);

    /* Create callable class table MockNetCtor with mt.__call = mock_nv_lua_ctor. */
    lua_newtable(L);
    lua_newtable(L);
    lua_pushcfunction(L, mock_nv_lua_ctor);
    lua_setfield(L, -2, "__call");
    lua_setmetatable(L, -2);
    lua_setglobal(L, "MockNetCtor");

    /* Register Direct-Bridge for MockNetCtor.__call (SJ_DRET_UDATA, 3..4 args). */
    {
      SJDirectCFuncDesc d;
      memset(&d, 0, sizeof(d));
      d.lua_cfunc = mock_nv_lua_ctor;
      d.native_fn = (void *)mock_nv_dir_ctor;
      d.nlua_args = 4;
      d.min_lua_args = 3;
      d.nnative_args = 4;
      d.arg_kinds[0] = SJ_DARG_LUA_STATE;   d.arg_lua_pos[0] = 0;
      d.arg_kinds[1] = SJ_DARG_NUM;         d.arg_lua_pos[1] = 2;
      d.arg_kinds[2] = SJ_DARG_STR_PTR;     d.arg_lua_pos[2] = 3;
      d.arg_kinds[3] = SJ_DARG_OPT_STR_PTR; d.arg_lua_pos[3] = 4;
      d.ret_kind = SJ_DRET_UDATA;
      assert(starvejit_register_direct_cfunc(L, &d) == 0);
    }

    /* Register Direct-Bridge for MockNetVar:set (SJ_DARG_TAB_PTR). */
    {
      SJDirectCFuncDesc d;
      memset(&d, 0, sizeof(d));
      d.lua_cfunc = mock_nv_u16_set_lua;
      d.native_fn = (void *)mock_nv_u16_set_dir;
      d.nlua_args = 2;
      d.nnative_args = 2;
      d.arg_kinds[0] = SJ_DARG_SELF_THIS;
      d.arg_kinds[1] = SJ_DARG_TAB_PTR;
      d.ret_kind = SJ_DRET_VOID;
      d.ud_mt_name = "MockNetVar";
      d.min_ud_len = 24u;
      d.tag_ofs = 8u;
      d.this_ofs = 0u;
      d.expected_tag = (void *)(uintptr_t)0xCAFEBABEULL;
      assert(starvejit_register_direct_cfunc(L, &d) == 0);
    }

    g_dir_ctor_hits = 0; g_fb_ctor_hits = 0;
    g_dir_u16_hits = 0;  g_fb_u16_hits = 0;

    const char *jit_test_lua =
      "local sum_g, sum_e, sum_u = 0, 0, 0\n"
      "local arr = { 10, 20, 30, 40 }\n"
      "-- Hot 3-arg net_* constructor loop (ev omitted)\n"
      "for i = 1, 300 do\n"
      "  local nv = MockNetCtor(i, 'nv_noev')\n"
      "  sum_g = sum_g + nv:guid()\n"
      "  sum_e = sum_e + nv:has_ev()\n"
      "end\n"
      "-- Hot 4-arg net_* constructor loop (ev present) + net_ushortarray:set\n"
      "local u = MockNetCtor(777, 'actioncomponents', 'dirty')\n"
      "for i = 1, 300 do\n"
      "  local nv = MockNetCtor(i, 'nv_ev', 'dirty_ev')\n"
      "  sum_e = sum_e + nv:has_ev()\n"
      "  u:set(arr)\n"
      "  sum_u = sum_u + u:sum()\n"
      "end\n"
      "-- Trigger clean deopt on NULL (guid < 0) and on non-dense table\n"
      "local fb_nv = MockNetCtor(-5, 'fallback_nv')\n"
      "local bad_t = { 1, 2, extra = 3 }\n"
      "u:set(bad_t)\n"
      "assert(sum_g == 45150, 'bad sum_g: ' .. sum_g)\n"
      "assert(sum_e == 300, 'bad sum_e: ' .. sum_e)\n"
      "assert(sum_u == 30000, 'bad sum_u: ' .. sum_u)\n"
      "assert(u:sum() == -1, 'expected fallback on hash table')\n"
      "collectgarbage('collect')\n";

    if (luaL_dostring(L, jit_test_lua) != 0) {
      fprintf(stderr, "JIT Lua error: %s\n", lua_tostring(L, -1));
      abort();
    }
    assert(g_dir_ctor_hits >= 400);
    assert(g_dir_u16_hits >= 200);
    assert(g_fb_u16_hits >= 1);
    printf("  [PASS] R12 VM Integration: filter_dirty_events, check_components_no_field,\n"
           "         SJ_DRET_UDATA Direct-Bridge (%d direct hits) & SJ_DARG_TAB_PTR (%d direct hits)\n",
           g_dir_ctor_hits, g_dir_u16_hits);
  }

  lua_close(L);
}

int main(void)
{
  printf("Running StarveJIT Linux Server Opts Round 12 unit tests...\n");
  test_opt51b_rm3_compact();
  test_opt53a_nv_hash_cache();
  test_opt53b_rbtree_stress();
  test_opt53d_u16vec_slab();
  test_opt54a_sleep_skip_decide();
  test_opt55a_bt_paircache_probe();
  test_r12_vm_integration();
  printf("ALL Round 12 tests PASSED!\n");
  return 0;
}
