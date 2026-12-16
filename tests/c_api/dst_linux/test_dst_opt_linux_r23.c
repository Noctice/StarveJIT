#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STARVEJIT_OPT_UNIT_TEST 1
#include "sj_dst_opt_linux.h"

static int g_fails = 0;

#define CHECK(cond, msg) do { \
  if (!(cond)) { \
    fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
    g_fails++; \
  } \
} while (0)

/* 1. Opt 66A: Bullet 16B-aligned 5-class slab allocator (single-thread + 4-thread stress) */
static void test_bt_slab_classes(void)
{
  CHECK(sj_bt_slab_class_for_size(0u, 16) == -1, "size 0 -> -1");
  CHECK(sj_bt_slab_class_for_size(48u, 0) == -1, "align 0 -> -1");
  CHECK(sj_bt_slab_class_for_size(48u, 32) == -1, "align 32 -> -1");
  CHECK(sj_bt_slab_class_for_size(1u, 16) == 0, "1B -> class 0");
  CHECK(sj_bt_slab_class_for_size(48u, 16) == 0, "48B btDbvtNode -> class 0");
  CHECK(sj_bt_slab_class_for_size(64u, 16) == 0, "64B -> class 0");
  CHECK(sj_bt_slab_class_for_size(65u, 16) == 1, "65B -> class 1");
  CHECK(sj_bt_slab_class_for_size(72u, 16) == 1, "72B btCapsuleShape -> class 1");
  CHECK(sj_bt_slab_class_for_size(80u, 16) == 1, "80B -> class 1");
  CHECK(sj_bt_slab_class_for_size(120u, 16) == 2, "120B btCompoundShape -> class 2");
  CHECK(sj_bt_slab_class_for_size(128u, 16) == 2, "128B -> class 2");
  CHECK(sj_bt_slab_class_for_size(256u, 16) == 3, "256B -> class 3");
  CHECK(sj_bt_slab_class_for_size(664u, 16) == 4, "664B btRigidBody -> class 4");
  CHECK(sj_bt_slab_class_for_size(672u, 16) == 4, "672B -> class 4");
  CHECK(sj_bt_slab_class_for_size(673u, 16) == -1, "673B -> fallback -1");
}

static void test_bt_slab_spawn_burst(void)
{
  enum { N = 1060 };
  SjBtAlignedSlab slab;
  void *nodes[N], *caps[N], *comps[N], *bodies[N];
  int stack_dummy = 42;
  int i;

  sj_bt_slab_init(&slab);
  CHECK(sj_bt_slab_free(&slab, &stack_dummy) == 0, "empty slab rejects foreign ptr");

  for (i = 0; i < N; i++) {
    nodes[i]  = sj_bt_slab_alloc(&slab, 48u, 16);
    caps[i]   = sj_bt_slab_alloc(&slab, 72u, 16);
    comps[i]  = sj_bt_slab_alloc(&slab, 120u, 16);
    bodies[i] = sj_bt_slab_alloc(&slab, 664u, 16);
    CHECK(nodes[i]  != NULL && (((uintptr_t)nodes[i]  & 15u) == 0u), "node 16B aligned");
    CHECK(caps[i]   != NULL && (((uintptr_t)caps[i]   & 15u) == 0u), "capsule 16B aligned");
    CHECK(comps[i]  != NULL && (((uintptr_t)comps[i]  & 15u) == 0u), "compound 16B aligned");
    CHECK(bodies[i] != NULL && (((uintptr_t)bodies[i] & 15u) == 0u), "rigidbody 16B aligned");
    memset(nodes[i],  0x11, 48u);
    memset(caps[i],   0x22, 72u);
    memset(comps[i],  0x33, 120u);
    memset(bodies[i], 0x44, 664u);
  }
  CHECK(slab.cls[0].nchunks == 1u && slab.cls[1].nchunks == 1u &&
        slab.cls[2].nchunks == 1u && slab.cls[4].nchunks == 1u,
        "1,060 entities fit in 1 chunk per class");
  CHECK(sj_bt_slab_free(&slab, &stack_dummy) == 0, "populated slab rejects foreign ptr");

  /* Free all & reallocate from freelist without growing chunks */
  for (i = 0; i < N; i++) {
    CHECK(sj_bt_slab_free(&slab, nodes[i])  == 1, "free node");
    CHECK(sj_bt_slab_free(&slab, caps[i])   == 1, "free cap");
    CHECK(sj_bt_slab_free(&slab, comps[i])  == 1, "free comp");
    CHECK(sj_bt_slab_free(&slab, bodies[i]) == 1, "free body");
  }
  for (i = 0; i < N; i++) {
    void *p = sj_bt_slab_alloc(&slab, 664u, 16);
    CHECK(p != NULL && (((uintptr_t)p & 15u) == 0u), "reuse rigidbody 16B aligned");
    bodies[i] = p;
  }
  CHECK(slab.cls[4].nchunks == 1u, "freelist reuse must not grow chunk count");
  for (i = 0; i < N; i++)
    CHECK(sj_bt_slab_free(&slab, bodies[i]) == 1, "free reused body");

  sj_bt_slab_destroy(&slab);
}

typedef struct MtSlabArg {
  SjBtAlignedSlab *slab;
  int tid;
  int bad;
} MtSlabArg;

static void *mt_slab_worker(void *arg)
{
  static const size_t k_sz[5] = { 48u, 72u, 120u, 200u, 664u };
  MtSlabArg *a = (MtSlabArg *)arg;
  void *held[16];
  int i, j;

  memset(held, 0, sizeof(held));
  for (i = 0; i < 1000; i++) {
    int slot = i & 15;
    size_t sz = k_sz[(i + a->tid) % 5];
    if (held[slot]) {
      if (!sj_bt_slab_free(a->slab, held[slot]))
        a->bad++;
      held[slot] = NULL;
    }
    held[slot] = sj_bt_slab_alloc(a->slab, sz, 16);
    if (!held[slot] || (((uintptr_t)held[slot] & 15u) != 0u)) {
      a->bad++;
    } else {
      memset(held[slot], (int)(a->tid + 1), sz);
    }
  }
  for (j = 0; j < 16; j++) {
    if (held[j] && !sj_bt_slab_free(a->slab, held[j]))
      a->bad++;
  }
  return NULL;
}

static void test_bt_slab_mt(void)
{
  SjBtAlignedSlab slab;
  pthread_t th[4];
  MtSlabArg args[4];
  int i;

  sj_bt_slab_init(&slab);
  for (i = 0; i < 4; i++) {
    args[i].slab = &slab;
    args[i].tid = i;
    args[i].bad = 0;
    CHECK(pthread_create(&th[i], NULL, mt_slab_worker, &args[i]) == 0, "pthread_create");
  }
  for (i = 0; i < 4; i++) {
    pthread_join(th[i], NULL);
    CHECK(args[i].bad == 0, "MT slab worker had 0 errors");
  }
  sj_bt_slab_destroy(&slab);
}

/* 2. Opt 66B: Itanium C++ pointer-to-member-function resolver */
static void test_luna_resolve_mfunc(void)
{
  uintptr_t vtbl[3] = { 0x111110UL, 0x222220UL, 0x333330UL };
  struct {
    void *vtbl_ptr;
    void *base2_vtbl;
  } fake_obj;
  uintptr_t out_fn = 0;
  void *out_this = NULL;

  fake_obj.vtbl_ptr = (void *)vtbl;
  fake_obj.base2_vtbl = (void *)vtbl;

  /* Direct non-virtual member function, adj=0 */
  CHECK(sj_luna_resolve_mfunc(0x1af8c0UL, 0, &fake_obj, &out_fn, &out_this) == 1 &&
        out_fn == 0x1af8c0UL && out_this == (void *)&fake_obj,
        "direct mfunc adj=0");

  /* Direct non-virtual member function, adj=8 */
  CHECK(sj_luna_resolve_mfunc(0x1af8c0UL, 8, &fake_obj, &out_fn, &out_this) == 1 &&
        out_fn == 0x1af8c0UL && out_this == (void *)((uint8_t *)&fake_obj + 8),
        "direct mfunc adj=8");

  /* Virtual member function slots 0, 1, 2 (mfunc_raw = 1, 9, 17) */
  CHECK(sj_luna_resolve_mfunc(1UL, 0, &fake_obj, &out_fn, &out_this) == 1 &&
        out_fn == 0x111110UL && out_this == (void *)&fake_obj, "virtual slot 0");
  CHECK(sj_luna_resolve_mfunc(9UL, 0, &fake_obj, &out_fn, &out_this) == 1 &&
        out_fn == 0x222220UL && out_this == (void *)&fake_obj, "virtual slot 1");
  CHECK(sj_luna_resolve_mfunc(17UL, 8, &fake_obj, &out_fn, &out_this) == 1 &&
        out_fn == 0x333330UL && out_this == (void *)((uint8_t *)&fake_obj + 8),
        "virtual slot 2 adj=8");

  /* Rejection cases */
  CHECK(sj_luna_resolve_mfunc(0UL, 0, &fake_obj, &out_fn, &out_this) == 0, "zero mfunc rejected");
  CHECK(sj_luna_resolve_mfunc(0x1af8c0UL, 0, NULL, &out_fn, &out_this) == 0, "NULL proxy rejected");
  fake_obj.vtbl_ptr = NULL;
  CHECK(sj_luna_resolve_mfunc(1UL, 0, &fake_obj, &out_fn, &out_this) == 0, "NULL vtbl rejected");
}

/* 3. Opt 66C: Inline SSO fast path for cEntity::SetPrefabName */
static void test_ent_set_prefab_sso_fast(void)
{
  uint8_t ent[0x80];
  uint8_t heap_buf[32];
  uint8_t *p;

  memset(ent, 0, sizeof(ent));
  /* Initialize libstdc++ SSO std::string at ent+0x30 (ptr == ent+0x40) */
  p = ent + 0x40;
  memcpy(ent + 0x30, &p, sizeof(p));

  CHECK(sj_ent_set_prefab_sso_fast(ent, "pigman", sj_string_hash_fast("pigman")) == 1,
        "pigman SSO fast");
  CHECK(*(uint64_t *)(ent + 0x38) == 6u, "pigman len == 6");
  CHECK(strcmp((const char *)(ent + 0x40), "pigman") == 0, "pigman bytes");
  CHECK(*(uint32_t *)(ent + 0x50) == sj_string_hash_fast("pigman"), "pigman hash");
  CHECK(*(uint64_t *)(ent + 0x58) == 0u, "pigman hs.str == NULL");

  /* Exact 15-byte boundary */
  CHECK(sj_ent_set_prefab_sso_fast(ent, "123456789012345", 0x12345678u) == 1,
        "15B SSO boundary accepted");
  CHECK(*(uint64_t *)(ent + 0x38) == 15u, "15B len == 15");
  CHECK(strcmp((const char *)(ent + 0x40), "123456789012345") == 0, "15B bytes");
  CHECK(*(uint32_t *)(ent + 0x50) == 0x12345678u, "15B hash");

  /* Empty string */
  CHECK(sj_ent_set_prefab_sso_fast(ent, "", 0u) == 1, "empty SSO accepted");
  CHECK(*(uint64_t *)(ent + 0x38) == 0u && ent[0x40] == '\0', "empty SSO len/nul");

  /* 16-byte & 24-byte strings must fall back cleanly (return 0) without clobbering */
  CHECK(sj_ent_set_prefab_sso_fast(ent, "1234567890123456", 0xdeadbeefu) == 0,
        "16B exceeds SSO -> fallback");
  CHECK(sj_ent_set_prefab_sso_fast(ent, "inventoryitem_classified", 0xdeadbeefu) == 0,
        "24B exceeds SSO -> fallback");
  CHECK(*(uint64_t *)(ent + 0x38) == 0u, "fallback did not clobber len");

  /* Heap-allocated std::string (ptr != ent+0x40) must fall back cleanly */
  p = heap_buf;
  memcpy(ent + 0x30, &p, sizeof(p));
  CHECK(sj_ent_set_prefab_sso_fast(ent, "fx", 1u) == 0, "heap std::string -> fallback");
}

int main(void)
{
  test_bt_slab_classes();
  test_bt_slab_spawn_burst();
  test_bt_slab_mt();
  test_luna_resolve_mfunc();
  test_ent_set_prefab_sso_fast();

  if (g_fails == 0) {
    printf("PASS: test_dst_opt_linux_r23 (Opts 66A-66C: all assertions + 4-thread stress passed)\n");
    return 0;
  }
  fprintf(stderr, "FAIL: test_dst_opt_linux_r23 (%d failures)\n", g_fails);
  return 1;
}
