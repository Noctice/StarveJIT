/*
** Standalone host C unit tests for StarveJIT Linux Server Engine Optimizations
** Round 6 (Opts 25-28):
**   - Opt 25A: Fast inline ASCII StringHash (exact match to Klei 0x34bbf0)
**   - Opt 25B: Single-pass libstdc++ RB-tree lookup for RegisterNetVar
**   - Opt 26:  No-op PushEvent & OnEntityWake skip decisions + Wake budget 24
**   - Opt 27:  Direct-Bridge Round 2 clamping & Light::SetColour byte conversion
**   - Opt 28:  Bullet solver iterations sanitizer & lazy btDbvt predicate
*/

#define _GNU_SOURCE
#include <assert.h>
#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

/* Reference Klei StringHash (0x34bbf0): signed-char tolower + SDBM. */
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
** Test 1: Opt 25A — sj_string_hash_fast & sj_string_hash_fast_len
** ========================================================================= */
static void test_opt25a_string_hash(void)
{
  static const char *const k_samples[] = {
    "",
    "a",
    "A",
    "Z",
    "z",
    "_stacksize",
    "_STACKSIZE",
    "_image",
    "_Image",
    "CLASSIFIED",
    "player",
    "INLIMBO",
    "inventoryitem_classified",
    "swap_object",
    "idle_loop",
    "0123456789_!@#$%^&*()-+=[]{}|;:',.<>/?~`",
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz",
  };
  size_t i;
  char buf[128];

  assert(sj_string_hash_fast(NULL) == 0u);
  assert(sj_string_hash_fast_len(NULL, 10) == 0u);

  for (i = 0; i < sizeof(k_samples) / sizeof(k_samples[0]); i++) {
    const char *s = k_samples[i];
    uint32_t exp = ref_klei_string_hash(s);
    assert(sj_string_hash_fast(s) == exp);
    assert(sj_string_hash_fast_len(s, strlen(s)) == exp);
    assert(sj_string_hash_fast_len(s, strlen(s) + 32) == exp);
  }

  /* Case-insensitivity check */
  assert(sj_string_hash_fast("_stacksize") == sj_string_hash_fast("_STACKSIZE"));
  assert(sj_string_hash_fast("CLASSIFIED") == sj_string_hash_fast("classified"));

  /* Every single non-zero byte value 0x01..0xff (including high bytes >= 0x80) */
  for (i = 1; i < 256; i++) {
    buf[0] = (char)(unsigned char)i;
    buf[1] = '\0';
    assert(sj_string_hash_fast(buf) == ref_klei_string_hash(buf));
    assert(sj_string_hash_fast_len(buf, 1) == ref_klei_string_hash(buf));
  }

  /* Embedded NUL and length truncation */
  memcpy(buf, "abc\0xyz", 8);
  assert(sj_string_hash_fast_len(buf, 7) == ref_klei_string_hash("abc"));
  assert(sj_string_hash_fast_len("abcdef", 3) == ref_klei_string_hash("abc"));
  assert(sj_string_hash_fast_len("abcdef", 0) == 0u);

  /* 1,000 random mixed strings */
  for (i = 0; i < 1000; i++) {
    size_t len = (size_t)(xorshift32() % 64u);
    size_t j;
    for (j = 0; j < len; j++) {
      unsigned char ch = (unsigned char)((xorshift32() % 255u) + 1u);
      buf[j] = (char)ch;
    }
    buf[len] = '\0';
    {
      uint32_t exp = ref_klei_string_hash(buf);
      assert(sj_string_hash_fast(buf) == exp);
      assert(sj_string_hash_fast_len(buf, len) == exp);
    }
  }

  printf("  [PASS] test_opt25a_string_hash\n");
}

/* =========================================================================
** Test 2: Opt 25B — sj_rbtree_find_insert_pos (libstdc++ std::_Rb_tree layout)
** ========================================================================= */
typedef struct FakeRbNode {
  uint64_t color;  /* +0x00 */
  struct FakeRbNode *parent; /* +0x08 (header: root) */
  struct FakeRbNode *left;   /* +0x10 */
  struct FakeRbNode *right;  /* +0x18 */
  uint32_t key;    /* +0x20 */
  uint32_t pad;    /* +0x24 */
  void *val;       /* +0x28 */
} FakeRbNode;

static void check_bst_inorder(const FakeRbNode *n, uint32_t *prev, int *has_prev,
                              size_t *count)
{
  if (!n) return;
  check_bst_inorder(n->left, prev, has_prev, count);
  if (*has_prev)
    assert(n->key > *prev);
  *prev = n->key;
  *has_prev = 1;
  (*count)++;
  check_bst_inorder(n->right, prev, has_prev, count);
}

static void test_opt25b_rbtree_insert_pos(void)
{
  FakeRbNode header;
  FakeRbNode nodes[128];
  uint32_t keys[128];
  size_t n_inserted = 0, i;
  int ins_left = -1, dup = -1;
  void *p;

  /* Verify exact libstdc++ offsets expected by sj_rbtree_find_insert_pos */
  assert(offsetof(FakeRbNode, parent) == 0x08);
  assert(offsetof(FakeRbNode, left)   == 0x10);
  assert(offsetof(FakeRbNode, right)  == 0x18);
  assert(offsetof(FakeRbNode, key)    == 0x20);
  assert(offsetof(FakeRbNode, val)    == 0x28);
  assert(sizeof(FakeRbNode)           == 0x30);

  memset(&header, 0, sizeof(header));
  memset(nodes, 0, sizeof(nodes));

  /* Empty tree */
  p = sj_rbtree_find_insert_pos(&header, 42u, &ins_left, &dup);
  assert(p == &header && ins_left == 1 && dup == 0);

  /* Insert 100 distinct keys (including 0, UINT32_MAX, and random hashes) */
  keys[0] = 0x80000000u;
  keys[1] = 0u;
  keys[2] = UINT32_MAX;
  keys[3] = 1u;
  keys[4] = UINT32_MAX - 1u;
  for (i = 5; i < 100; i++)
    keys[i] = xorshift32();

  for (i = 0; i < 100; i++) {
    uint32_t k = keys[i];
    p = sj_rbtree_find_insert_pos(&header, k, &ins_left, &dup);
    if (dup) {
      /* Duplicate key must match an already-inserted node */
      FakeRbNode *hit = (FakeRbNode *)p;
      assert(hit->key == k);
      continue;
    }
    FakeRbNode *nn = &nodes[n_inserted++];
    nn->key = k;
    nn->val = (void *)(uintptr_t)(i + 1);
    nn->parent = (FakeRbNode *)p;
    nn->left = NULL;
    nn->right = NULL;
    if (p == &header) {
      assert(ins_left == 1);
      header.parent = nn;
    } else {
      FakeRbNode *par = (FakeRbNode *)p;
      if (ins_left) {
        assert(k < par->key);
        assert(par->left == NULL);
        par->left = nn;
      } else {
        assert(k > par->key);
        assert(par->right == NULL);
        par->right = nn;
      }
    }
  }

  /* Verify every inserted key is found as duplicate, and in-order is strictly sorted */
  for (i = 0; i < n_inserted; i++) {
    p = sj_rbtree_find_insert_pos(&header, nodes[i].key, &ins_left, &dup);
    assert(p == &nodes[i] && dup == 1 && ins_left == 0);
  }
  {
    uint32_t prev = 0;
    int has_prev = 0;
    size_t count = 0;
    check_bst_inorder(header.parent, &prev, &has_prev, &count);
    assert(count == n_inserted);
  }

  /* Verify non-existent neighbor keys land on valid empty child slots */
  for (i = 0; i < n_inserted; i++) {
    uint32_t probe = nodes[i].key ^ 0x00000101u;
    p = sj_rbtree_find_insert_pos(&header, probe, &ins_left, &dup);
    if (!dup) {
      FakeRbNode *par = (FakeRbNode *)p;
      if (ins_left) {
        assert(probe < par->key && par->left == NULL);
      } else {
        assert(probe > par->key && par->right == NULL);
      }
    }
  }

  printf("  [PASS] test_opt25b_rbtree_insert_pos\n");
}

/* =========================================================================
** Test 3: Opt 26 — No-Op PushEvent / OnEntityWake Decisions & Wake Budget 24
** ========================================================================= */
static void test_opt26_event_wake_skip_and_budget(void)
{
  int stock, fields, listener, empty;

  /* Exhaustive PushEvent skip decision truth table */
  for (stock = 0; stock <= 1; stock++) {
    for (fields = -1; fields <= 1; fields++) {
      for (listener = -1; listener <= 1; listener++) {
        int got = sj_push_event_skip_decide(stock, fields, listener);
        int exp = (stock == 1 && fields == 0 && listener == 0) ? 1 : 0;
        assert(got == exp);
      }
    }
  }

  /* Exhaustive OnEntityWake skip decision truth table */
  for (stock = 0; stock <= 1; stock++) {
    for (fields = -1; fields <= 1; fields++) {
      for (listener = -1; listener <= 1; listener++) {
        for (empty = -1; empty <= 1; empty++) {
          int got = sj_entity_wake_skip_decide(stock, fields, listener, empty);
          int exp = (stock == 1 && fields == 0 && listener == 0 && empty == 1) ? 1 : 0;
          assert(got == exp);
        }
      }
    }
  }

  /* Default Wake FIFO budget = 24 (when budget <= 0) & 1,060-entity burst drain */
  {
    SjWakeFifo q;
    int sim = 1;
    uint32_t i, g;
    int fired[1060];
    int total_fired = 0, frames = 0;

    sj_wake_fifo_init(&q, 0);
    assert(q.budget == 24);
    assert(q.active == 1);

    memset(fired, 0, sizeof(fired));
    sj_wake_fifo_on_frame_begin(&q, &sim);
    for (i = 0; i < 1060; i++) {
      uint32_t guid = 200001u + i;
      int defer = sj_wake_fifo_on_wake(&q, &sim, guid, 1, 0);
      if (i < 24) {
        assert(defer == 0);
        fired[i]++;
        total_fired++;
      } else {
        assert(defer == 1);
      }
    }
    assert(total_fired == 24);
    assert(q.map_size == 1060u - 24u);

    /* Exempt tag bypasses budget immediately */
    assert(sj_wake_fifo_on_wake(&q, &sim, 999999u, 1, 1) == 0);
    assert(!sj_wake_fifo_contains(&q, 999999u));

    /* Drain remaining at 24/frame */
    while (q.map_size > 0) {
      int drained = 0;
      sj_wake_fifo_on_frame_begin(&q, &sim);
      frames++;
      while (drained < q.budget && sj_wake_fifo_pop(&q, &g)) {
        assert(g >= 200001u && g < 200001u + 1060u);
        fired[g - 200001u]++;
        total_fired++;
        drained++;
      }
    }
    assert(total_fired == 1060);
    assert(frames == 44); /* ceil((1060-24)/24) = ceil(1036/24) = 44 frames */
    for (i = 0; i < 1060; i++)
      assert(fired[i] == 1);

    sj_wake_fifo_free(&q);
  }

  printf("  [PASS] test_opt26_event_wake_skip_and_budget\n");
}

/* =========================================================================
** Test 4: Opt 27 — Direct-Bridge Round 2 Clamping & Light::SetColour
** ========================================================================= */
static void test_opt27_direct_bridge_helpers(void)
{
  int i;

  /* AnimState::SetSortOrder clamp [-3, 3] */
  assert(sj_dir_clamp_sort_order(INT32_MIN) == -3);
  assert(sj_dir_clamp_sort_order(-100) == -3);
  assert(sj_dir_clamp_sort_order(-4) == -3);
  assert(sj_dir_clamp_sort_order(-3) == -3);
  assert(sj_dir_clamp_sort_order(-2) == -2);
  assert(sj_dir_clamp_sort_order(0) == 0);
  assert(sj_dir_clamp_sort_order(2) == 2);
  assert(sj_dir_clamp_sort_order(3) == 3);
  assert(sj_dir_clamp_sort_order(4) == 3);
  assert(sj_dir_clamp_sort_order(100) == 3);
  assert(sj_dir_clamp_sort_order(INT32_MAX) == 3);

  /* AnimState::SetFinalOffset clamp [-7, 7] */
  assert(sj_dir_clamp_final_offset(INT32_MIN) == -7);
  assert(sj_dir_clamp_final_offset(-100) == -7);
  assert(sj_dir_clamp_final_offset(-8) == -7);
  assert(sj_dir_clamp_final_offset(-7) == -7);
  assert(sj_dir_clamp_final_offset(-6) == -6);
  assert(sj_dir_clamp_final_offset(0) == 0);
  assert(sj_dir_clamp_final_offset(6) == 6);
  assert(sj_dir_clamp_final_offset(7) == 7);
  assert(sj_dir_clamp_final_offset(8) == 7);
  assert(sj_dir_clamp_final_offset(100) == 7);
  assert(sj_dir_clamp_final_offset(INT32_MAX) == 7);

  /* Light::SetColour byte conversion (exact match to 0xff92d..0xffa18) */
  assert(sj_dir_light_colour_byte(-1e9) == 0u);
  assert(sj_dir_light_colour_byte(-1.0) == 0u);
  assert(sj_dir_light_colour_byte(-0.002) == 0u);
  assert(sj_dir_light_colour_byte(0.0) == 0u);
  assert(sj_dir_light_colour_byte(0.5) == 128u);
  assert(sj_dir_light_colour_byte(1.0) == 255u);
  assert(sj_dir_light_colour_byte(2.5) == 255u);
  assert(sj_dir_light_colour_byte((double)INFINITY) == 255u);
  assert(sj_dir_light_colour_byte((double)-INFINITY) == 0u);
  assert(sj_dir_light_colour_byte((double)NAN) == 255u);

  for (i = 0; i <= 255; i++) {
    assert(sj_dir_light_colour_byte((double)i / 255.0) == (uint8_t)i);
  }

  printf("  [PASS] test_opt27_direct_bridge_helpers\n");
}

/* =========================================================================
** Test 5: Opt 28 — Bullet Solver Iterations & Lazy btDbvt Predicate
** ========================================================================= */
static void test_opt28_spawn_bullet_helpers(void)
{
  uint8_t fake_shape[0x78];
  int dummy_tree = 1;

  assert(sj_bt_sanitize_solver_iters(-10) == 0);
  assert(sj_bt_sanitize_solver_iters(0) == 0);
  assert(sj_bt_sanitize_solver_iters(1) == 1);
  assert(sj_bt_sanitize_solver_iters(6) == 6);
  assert(sj_bt_sanitize_solver_iters(10) == 10);
  assert(sj_bt_sanitize_solver_iters(100) == 100);
  assert(sj_bt_sanitize_solver_iters(101) == 100);
  assert(sj_bt_sanitize_solver_iters(999999) == 100);

  memset(fake_shape, 0, sizeof(fake_shape));
  assert(sj_bt_compound_needs_dbvt(NULL) == 0);
  assert(sj_bt_compound_needs_dbvt(fake_shape) == 1);
  *(void **)(fake_shape + 0x58) = &dummy_tree;
  assert(sj_bt_compound_needs_dbvt(fake_shape) == 0);

  printf("  [PASS] test_opt28_spawn_bullet_helpers\n");
}

int main(void)
{
  printf("Running StarveJIT Linux Server Engine Opts Round 6 unit tests...\n");
  test_opt25a_string_hash();
  test_opt25b_rbtree_insert_pos();
  test_opt26_event_wake_skip_and_budget();
  test_opt27_direct_bridge_helpers();
  test_opt28_spawn_bullet_helpers();
  printf("ALL ROUND 6 UNIT TESTS PASSED!\n");
  return 0;
}
