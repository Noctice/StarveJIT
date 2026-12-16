/*
** Standalone ASan/UBSan unit tests for Track 18B (Round 18, Opts 61A-61D)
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
/* 1. Opt 61A-1: Zero-strlen NUL-safe pointer-indexed C-string hash cache    */
/* ------------------------------------------------------------------------- */
static void test_cstr_hash_cached(void)
{
  SjCstrHashSlot *cache = (SjCstrHashSlot *)calloc(SJ_CSTR_HASH_CACHE_SIZE,
                                                   sizeof(SjCstrHashSlot));
  const char *long49 = "inventoryitem.canonlygoinpocketorpocketcontainers";
  const char *over62 = "this_is_a_very_long_netvar_name_exceeding_fifty_six_bytes_1234";
  uint32_t h_exp, h1, h2;

  assert(cache != NULL);
  assert(strlen(long49) == 49u);
  assert(strlen(over62) == 62u);

  /* NULL and empty string */
  assert(sj_cstr_hash_cached(cache, NULL) == 0u);
  assert(sj_cstr_hash_cached(cache, "") == sj_string_hash_fast(""));
  assert(sj_cstr_hash_cached(cache, "") == sj_string_hash_fast(""));

  /* 49-byte inventoryitem_classified netvar fits inside SJ_CSTR_HASH_KEY_MAX=56 */
  h_exp = sj_string_hash_fast(long49);
  h1 = sj_cstr_hash_cached(cache, long49);
  h2 = sj_cstr_hash_cached(cache, long49);
  assert(h1 == h_exp && h2 == h_exp);

  /* Also verify SJ_NV_HASH_KEY_MAX=56 caches 49-byte string cleanly */
  {
    SjNvHashSlot *nv_cache = (SjNvHashSlot *)calloc(SJ_NV_HASH_CACHE_SIZE,
                                                    sizeof(SjNvHashSlot));
    assert(nv_cache != NULL);
    assert(sj_nv_hash_cached(nv_cache, long49, strlen(long49)) == h_exp);
    assert(sj_nv_hash_cached(nv_cache, long49, strlen(long49)) == h_exp);
    assert(sj_nv_hash_cached(nv_cache, over62, strlen(over62)) == sj_string_hash_fast(over62));
    free(nv_cache);
  }

  /* Overflow (> 55 chars) falls back cleanly without caching/truncating */
  assert(sj_cstr_hash_cached(cache, over62) == sj_string_hash_fast(over62));
  assert(sj_cstr_hash_cached(cache, over62) == sj_string_hash_fast(over62));

  /* Boundary lengths 54, 55, 56 (55 fits with NUL; 56 overflows) */
  {
    char b55[56], b56[57];
    memset(b55, 'a', 55); b55[55] = '\0';
    memset(b56, 'b', 56); b56[56] = '\0';
    assert(sj_cstr_hash_cached(cache, b55) == sj_string_hash_fast(b55));
    assert(sj_cstr_hash_cached(cache, b55) == sj_string_hash_fast(b55));
    assert(sj_cstr_hash_cached(cache, b56) == sj_string_hash_fast(b56));
  }

  /* ASan OOB proof: allocate exact-length heap buffers, overwrite in place with
     a MUCH shorter string (e.g. 2 bytes), and verify zero OOB reads beyond NUL! */
  {
    char *buf = (char *)malloc(32);
    assert(buf != NULL);
    strcpy(buf, "inventoryitem.isacidimmune");
    assert(sj_cstr_hash_cached(cache, buf) == sj_string_hash_fast("inventoryitem.isacidimmune"));
    assert(sj_cstr_hash_cached(cache, buf) == sj_string_hash_fast("inventoryitem.isacidimmune"));

    /* Mutate same pointer to a shorter string & different case */
    strcpy(buf, "FX");
    assert(sj_cstr_hash_cached(cache, buf) == sj_string_hash_fast("fx"));
    assert(sj_cstr_hash_cached(cache, buf) == sj_string_hash_fast("FX"));

    /* Mutate same pointer to a longer string sharing prefix "FX" */
    strcpy(buf, "FX_longer_tag_name");
    assert(sj_cstr_hash_cached(cache, buf) == sj_string_hash_fast("fx_longer_tag_name"));

    /* Shrink to 1-byte exact allocation at a fresh pointer to force ASan redzone */
    {
      char *tiny = (char *)malloc(2);
      tiny[0] = 'x';
      tiny[1] = '\0';
      assert(sj_cstr_hash_cached(cache, tiny) == sj_string_hash_fast("X"));
      assert(sj_cstr_hash_cached(cache, tiny) == sj_string_hash_fast("x"));
      free(tiny);
    }
    free(buf);
  }

  free(cache);
  printf("  [PASS] test_cstr_hash_cached\n");
}

/* ------------------------------------------------------------------------- */
/* 2. Opt 61A-2: 2-slot MRU + negative-miss cache for SjEntNetCache          */
/* ------------------------------------------------------------------------- */
static void test_ent_cache_mru(void)
{
  SjEntCacheMru mru;
  int e1 = 1, e2 = 2, e3 = 3, e_miss = 4;
  int v1 = 11, v2 = 22, v3 = 33;
  void *out = (void *)0xdeadbeefULL;

  memset(&mru, 0, sizeof(mru));

  /* Empty MRU misses */
  assert(sj_ent_cache_mru_lookup(&mru, &e1, 0, &out) == 0);
  assert(sj_ent_cache_mru_lookup(&mru, NULL, 0, &out) == 0);

  /* Record negative miss: hits ONLY when create == 0, misses when create == 1 */
  sj_ent_cache_mru_record(&mru, &e_miss, NULL);
  out = (void *)0x1234ULL;
  assert(sj_ent_cache_mru_lookup(&mru, &e_miss, 0, &out) == 1);
  assert(out == NULL);
  assert(sj_ent_cache_mru_lookup(&mru, &e_miss, 1, &out) == 0);

  /* Positive record on same entity clears miss_ent and returns val for both create=0/1 */
  sj_ent_cache_mru_record(&mru, &e_miss, &v1);
  assert(mru.miss_ent == NULL);
  assert(sj_ent_cache_mru_lookup(&mru, &e_miss, 0, &out) == 1 && out == &v1);
  assert(sj_ent_cache_mru_lookup(&mru, &e_miss, 1, &out) == 1 && out == &v1);

  /* Invalidate single entity */
  sj_ent_cache_mru_invalidate(&mru, &e_miss);
  assert(sj_ent_cache_mru_lookup(&mru, &e_miss, 0, &out) == 0);

  /* 2-slot round-robin fill + update in place + eviction */
  sj_ent_cache_mru_record(&mru, &e1, &v1);
  sj_ent_cache_mru_record(&mru, &e2, &v2);
  assert(sj_ent_cache_mru_lookup(&mru, &e1, 0, &out) == 1 && out == &v1);
  assert(sj_ent_cache_mru_lookup(&mru, &e2, 0, &out) == 1 && out == &v2);

  /* Updating e1 in place must not evict e2 */
  sj_ent_cache_mru_record(&mru, &e1, &v3);
  assert(sj_ent_cache_mru_lookup(&mru, &e1, 0, &out) == 1 && out == &v3);
  assert(sj_ent_cache_mru_lookup(&mru, &e2, 0, &out) == 1 && out == &v2);

  /* Inserting e3 evicts one slot, keeping the other + e3 */
  sj_ent_cache_mru_record(&mru, &e3, &v3);
  assert(sj_ent_cache_mru_lookup(&mru, &e3, 0, &out) == 1 && out == &v3);
  {
    int h1 = sj_ent_cache_mru_lookup(&mru, &e1, 0, &out);
    int h2 = sj_ent_cache_mru_lookup(&mru, &e2, 0, &out);
    assert(h1 + h2 == 1);
  }

  /* Full invalidation (ent == NULL) clears everything including miss_ent */
  sj_ent_cache_mru_record(&mru, &e_miss, NULL);
  sj_ent_cache_mru_invalidate(&mru, NULL);
  assert(sj_ent_cache_mru_lookup(&mru, &e1, 0, &out) == 0);
  assert(sj_ent_cache_mru_lookup(&mru, &e2, 0, &out) == 0);
  assert(sj_ent_cache_mru_lookup(&mru, &e3, 0, &out) == 0);
  assert(sj_ent_cache_mru_lookup(&mru, &e_miss, 0, &out) == 0);

  printf("  [PASS] test_ent_cache_mru\n");
}

/* ------------------------------------------------------------------------- */
/* 3. Opt 61B: Exhaustive 32-case truth table for Physics zero-Lua guard     */
/* ------------------------------------------------------------------------- */
static void test_phys_direct_action_decide(void)
{
  int has_body, in_world, want_after, notify_lua, wake_skip_proven;
  int total_cases = 0;

  for (has_body = 0; has_body <= 1; has_body++) {
    for (in_world = 0; in_world <= 1; in_world++) {
      for (want_after = 0; want_after <= 1; want_after++) {
        for (notify_lua = 0; notify_lua <= 1; notify_lua++) {
          for (wake_skip_proven = 0; wake_skip_proven <= 1; wake_skip_proven++) {
            int got = sj_phys_direct_action_decide(has_body, in_world, want_after,
                                                   notify_lua, wake_skip_proven);
            int expected;
            if (!has_body) {
              /* No rigid body -> UpdateActiveState cannot add/remove -> never calls Lua. */
              expected = 0;
            } else if (!notify_lua) {
              /* notify_lua == 0 -> UpdateActiveState never calls CallLuaFunction. */
              expected = 0;
            } else if (want_after && !in_world) {
              /* Adding body to world with notify_lua=1 -> triggers OnPhysicsWake!
                 ONLY safe if wake_skip_proven == 1 (return 1 = suppress Lua call),
                 else MUST fall back (-1). */
              expected = wake_skip_proven ? 1 : -1;
            } else if (!want_after && in_world) {
              /* Removing body from world with notify_lua=1 -> triggers OnPhysicsSleep!
                 ALWAYS fall back (-1). */
              expected = -1;
            } else {
              /* State unchanged (both in_world or both out of world) -> no Lua call! */
              expected = 0;
            }
            assert(got == expected);
            total_cases++;
          }
        }
      }
    }
  }
  assert(total_cases == 32);

  /* Key concrete scenarios:
     - SetCapsule during spawn (has_body=1, in_world=0, want_after=1, notify_lua=1):
       * wake_skip_proven=1 -> 1 (safe direct with suppressed Lua wake)
       * wake_skip_proven=0 -> -1 (fallback to stock Lua C-call!)
     - SetActive(false) on live body (has_body=1, in_world=1, want_after=0, notify_lua=1):
       * ALWAYS -1 (OnPhysicsSleep may run Lua!) */
  assert(sj_phys_direct_action_decide(1, 0, 1, 1, 1) == 1);
  assert(sj_phys_direct_action_decide(1, 0, 1, 1, 0) == -1);
  assert(sj_phys_direct_action_decide(1, 1, 0, 1, 1) == -1);
  assert(sj_phys_direct_action_decide(1, 1, 0, 1, 0) == -1);

  printf("  [PASS] test_phys_direct_action_decide (32/32 truth-table cases)\n");
}

/* ------------------------------------------------------------------------- */
/* 4. Opt 61C: createProxy exact margin + O(1) swap-with-last cell erase     */
/* ------------------------------------------------------------------------- */
static void test_phys_and_empu_r18(void)
{
  /* 61C-1: Exact Bullet createProxy margin */
  {
    float m_dyn  = sj_bt_create_proxy_margin(0u, 0.02f);
    float m_stat = sj_bt_create_proxy_margin(1u, 0.02f);
    float m_kin  = sj_bt_create_proxy_margin(2u, 0.02f);
    float m_bad1 = sj_bt_create_proxy_margin(0u, -1.0f);
    float m_bad2 = sj_bt_create_proxy_margin(1u, NAN);

    assert(fabsf(m_dyn  - 0.07f)  < 1e-6f);
    assert(fabsf(m_stat - 0.021f) < 1e-6f);
    assert(fabsf(m_kin  - 0.07f)  < 1e-6f);
    assert(fabsf(m_bad1 - 0.07f)  < 1e-6f);
    assert(fabsf(m_bad2 - 0.021f) < 1e-6f);
  }

  /* 61C-2: O(1) swap-with-last SpatialHash cell erase */
  {
    void *arr[5];
    void **end = arr;
    int a = 1, b = 2, c = 3, d = 4, e = 5, missing = 6;

    /* Empty / NULL safety */
    assert(sj_sh_cell_swap_erase(NULL, &end, &a) == 0);
    assert(sj_sh_cell_swap_erase(arr, NULL, &a) == 0);
    assert(sj_sh_cell_swap_erase(arr, &end, &a) == 0);
    assert(end == arr);

    /* 1-element erase */
    arr[0] = &a; end = arr + 1;
    assert(sj_sh_cell_swap_erase(arr, &end, &missing) == 0);
    assert(end == arr + 1 && arr[0] == &a);
    assert(sj_sh_cell_swap_erase(arr, &end, &a) == 1);
    assert(end == arr);

    /* Multi-element: head, middle, tail, missing */
    arr[0] = &a; arr[1] = &b; arr[2] = &c; arr[3] = &d; arr[4] = &e;
    end = arr + 5;

    /* Erase head (&a) -> swapped with tail (&e) */
    assert(sj_sh_cell_swap_erase(arr, &end, &a) == 1);
    assert(end == arr + 4 && arr[0] == &e && arr[1] == &b && arr[2] == &c && arr[3] == &d);

    /* Erase tail (&d) -> no overwrite, just shrink */
    assert(sj_sh_cell_swap_erase(arr, &end, &d) == 1);
    assert(end == arr + 3 && arr[0] == &e && arr[1] == &b && arr[2] == &c);

    /* Erase middle (&b) -> swapped with &c */
    assert(sj_sh_cell_swap_erase(arr, &end, &b) == 1);
    assert(end == arr + 2 && arr[0] == &e && arr[1] == &c);

    /* Duplicate erase of already-removed &b -> 0 */
    assert(sj_sh_cell_swap_erase(arr, &end, &b) == 0);
    assert(end == arr + 2);

    /* Drain remaining to 0 */
    assert(sj_sh_cell_swap_erase(arr, &end, &e) == 1);
    assert(end == arr + 1 && arr[0] == &c);
    assert(sj_sh_cell_swap_erase(arr, &end, &c) == 1);
    assert(end == arr);
    assert(sj_sh_cell_swap_erase(arr, &end, &c) == 0);
  }

  printf("  [PASS] test_phys_and_empu_r18\n");
}

/* ------------------------------------------------------------------------- */
/* 5. Opt 61D-1: 8-slot GC-safe & mutation-safe FindEntities tag-table cache */
/* ------------------------------------------------------------------------- */
static void test_fe_tag_tab_cache(void)
{
  SjFeTagTabCache cache;
  int tab1 = 1, tab2 = 2;
  int s0 = 10, s1 = 11, s2 = 12, s3 = 13, s_new = 99;
  const void *ptrs[4] = { &s0, &s1, &s2, &s3 };
  uint32_t hashes[4]  = { 0x100u, 0x200u, 0x300u, 0x400u };
  uint32_t lens[4]    = { 2u, 5u, 7u, 5u };
  uint32_t tags[4]    = { 0xaaaa0001u, 0xbbbb0002u, 0xcccc0003u, 0xdddd0004u };
  uint32_t out[8];
  uint32_t out_cnt = 0;

  memset(&cache, 0, sizeof(cache));

  /* Empty cache misses */
  assert(sj_fe_tag_tab_cache_lookup(&cache, &tab1, 5u, 4u,
                                    ptrs, hashes, lens, out, &out_cnt, 8u) == 0);

  /* Insert and exact hit */
  sj_fe_tag_tab_cache_insert(&cache, &tab1, 5u, 4u, ptrs, hashes, lens, tags, 4u);
  assert(sj_fe_tag_tab_cache_lookup(&cache, &tab1, 5u, 4u,
                                    ptrs, hashes, lens, out, &out_cnt, 8u) == 1);
  assert(out_cnt == 4u && memcmp(out, tags, sizeof(tags)) == 0);

  /* max_tags guard: reject cleanly if output buffer too small */
  assert(sj_fe_tag_tab_cache_lookup(&cache, &tab1, 5u, 4u,
                                    ptrs, hashes, lens, out, &out_cnt, 3u) == 0);

  /* Different tab pointer misses */
  assert(sj_fe_tag_tab_cache_lookup(&cache, &tab2, 5u, 4u,
                                    ptrs, hashes, lens, out, &out_cnt, 8u) == 0);

  /* Mutated asize or n_elems misses */
  assert(sj_fe_tag_tab_cache_lookup(&cache, &tab1, 6u, 4u,
                                    ptrs, hashes, lens, out, &out_cnt, 8u) == 0);
  assert(sj_fe_tag_tab_cache_lookup(&cache, &tab1, 5u, 3u,
                                    ptrs, hashes, lens, out, &out_cnt, 8u) == 0);

  /* Mutation-safety: changing a single GCstr pointer, hash, or len misses! */
  {
    const void *ptrs_mut[4] = { &s0, &s1, &s_new, &s3 };
    uint32_t hashes_mut[4]  = { 0x100u, 0x200u, 0x300u, 0x401u };
    uint32_t lens_mut[4]    = { 2u, 6u, 7u, 5u };
    assert(sj_fe_tag_tab_cache_lookup(&cache, &tab1, 5u, 4u,
                                      ptrs_mut, hashes, lens, out, &out_cnt, 8u) == 0);
    assert(sj_fe_tag_tab_cache_lookup(&cache, &tab1, 5u, 4u,
                                      ptrs, hashes_mut, lens, out, &out_cnt, 8u) == 0);
    assert(sj_fe_tag_tab_cache_lookup(&cache, &tab1, 5u, 4u,
                                      ptrs, hashes, lens_mut, out, &out_cnt, 8u) == 0);
  }

  /* In-place update for same tab replaces slot without consuming extra slots */
  {
    uint32_t tags_v2[2] = { 0x1111u, 0x2222u };
    sj_fe_tag_tab_cache_insert(&cache, &tab1, 3u, 2u, ptrs, hashes, lens, tags_v2, 2u);
    assert(sj_fe_tag_tab_cache_lookup(&cache, &tab1, 3u, 2u,
                                      ptrs, hashes, lens, out, &out_cnt, 8u) == 1);
    assert(out_cnt == 2u && out[0] == 0x1111u && out[1] == 0x2222u);
    assert(sj_fe_tag_tab_cache_lookup(&cache, &tab1, 5u, 4u,
                                      ptrs, hashes, lens, out, &out_cnt, 8u) == 0);
  }

  /* 8-slot FIFO eviction test: insert 10 distinct tabs -> last 8 hit, first 2 miss */
  {
    int tabs[10];
    uint32_t i;
    memset(&cache, 0, sizeof(cache));
    for (i = 0; i < 10u; i++) {
      uint32_t t_val[1] = { 0x5000u + i };
      tabs[i] = (int)i;
      sj_fe_tag_tab_cache_insert(&cache, &tabs[i], 2u, 1u, ptrs, hashes, lens, t_val, 1u);
    }
    for (i = 0; i < 2u; i++) {
      assert(sj_fe_tag_tab_cache_lookup(&cache, &tabs[i], 2u, 1u,
                                        ptrs, hashes, lens, out, &out_cnt, 8u) == 0);
    }
    for (i = 2u; i < 10u; i++) {
      assert(sj_fe_tag_tab_cache_lookup(&cache, &tabs[i], 2u, 1u,
                                        ptrs, hashes, lens, out, &out_cnt, 8u) == 1);
      assert(out_cnt == 1u && out[0] == 0x5000u + i);
    }
  }

  printf("  [PASS] test_fe_tag_tab_cache\n");
}

int main(void)
{
  printf("Running StarveJIT DST Linux Server Round 18 (Opts 61A-61D) ASan/UBSan tests...\n");
  test_cstr_hash_cached();
  test_ent_cache_mru();
  test_phys_direct_action_decide();
  test_phys_and_empu_r18();
  test_fe_tag_tab_cache();
  printf("ALL ROUND 18 TESTS PASSED!\n");
  return 0;
}
