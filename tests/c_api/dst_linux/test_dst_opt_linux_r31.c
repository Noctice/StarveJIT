/* Unit tests for Round 31B (Opts 74A, 74B, 74C, 74D, 74F + 72D-1 fix)
   Linux Server C++ engine optimizations. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sj_dst_opt_linux.h"

static uint32_t xorshift32(uint32_t *st)
{
  uint32_t x = *st;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  *st = x;
  return x;
}

/* =========================================================================
** Opt 72D-1 Hygiene Fix: SetParent pre-flush (ent[0x1aa]==0) vs post-flush
** ========================================================================= */
static void test_72d1_setparent_preflush_fix(void)
{
  /* Pre-flush (ent[0x1aa] == 0 -> pre_or_rem = 1) with no existing parent:
     can take inline fast path (decision == 1) when new_par is NULL, or
     fallback (decision == 0) when new_par != NULL, and never falsely claims
     already-flushed when ent[0x1aa] == 0. */
  uint8_t fake_ent[0x200];
  uint8_t fake_par[0x200];
  uint8_t pre_or_rem;

  memset(fake_ent, 0, sizeof(fake_ent));
  memset(fake_par, 0, sizeof(fake_par));

  /* Case 1: Newly spawned pre-flush entity (mFlushed=0, mRemoved=0), SetParent(nil) -> no-op (0) */
  fake_ent[0x1aa] = 0u;
  fake_ent[0x1f4] = 0u;
  pre_or_rem = (fake_ent[0x1aa] == 0u || fake_ent[0x1f4] != 0u) ? 1u : 0u;
  assert(pre_or_rem == 1u);
  assert(sj_dir_setparent_decide_r29(fake_ent, NULL, NULL, pre_or_rem, 1u, 1u, 1u, 1) == 0);

  /* Case 2: Newly spawned pre-flush entity (mFlushed=0, mRemoved=0) with sleepable
     flags: pre_or_rem==1 proves 0x1b2ff0 is skipped -> safe direct C++ (1)! */
  assert(sj_dir_setparent_decide_r29(fake_ent, NULL, fake_par, pre_or_rem, 1u, 1u, 1u, 1) == 1);

  /* Case 3: Post-flush entity (mFlushed=1, mRemoved=0) in SpatialHash & can_sleep=1:
     pre_or_rem==0 -> could sleep/wake -> bail cleanly to stock (-1)! */
  fake_ent[0x1aa] = 1u;
  fake_ent[0x1f4] = 0u;
  pre_or_rem = (fake_ent[0x1aa] == 0u || fake_ent[0x1f4] != 0u) ? 1u : 0u;
  assert(pre_or_rem == 0u);
  assert(sj_dir_setparent_decide_r29(fake_ent, NULL, fake_par, pre_or_rem, 1u, 1u, 0u, 0) == -1);
  /* Post-flush entity NOT in SpatialHash (in_spatial_hash=0) -> safe direct C++ (1) */
  assert(sj_dir_setparent_decide_r29(fake_ent, NULL, fake_par, pre_or_rem, 0u, 1u, 1u, 1) == 1);

  /* Case 4: Removed post-flush entity (mFlushed=1, mRemoved=1) -> pre_or_rem==1 -> direct C++ (1) */
  fake_ent[0x1aa] = 1u;
  fake_ent[0x1f4] = 1u;
  pre_or_rem = (fake_ent[0x1aa] == 0u || fake_ent[0x1f4] != 0u) ? 1u : 0u;
  assert(pre_or_rem == 1u);
  assert(sj_dir_setparent_decide_r29(fake_ent, NULL, fake_par, pre_or_rem, 1u, 1u, 1u, 1) == 1);

  /* Case 5: Post-flush entity with cur_parent == new_parent -> no-op (0) */
  fake_ent[0x1aa] = 1u;
  fake_ent[0x1f4] = 0u;
  pre_or_rem = (fake_ent[0x1aa] == 0u || fake_ent[0x1f4] != 0u) ? 1u : 0u;
  assert(sj_dir_setparent_decide_r29(fake_ent, fake_par, fake_par, pre_or_rem, 1u, 1u, 1u, 1) == 0);

  printf("  [PASS] test_72d1_setparent_preflush_fix\n");
}

/* =========================================================================
** Opt 74A: Pre-flush NetVar side-buffer (dedup, multi-nv, gen-reset, overflow)
** ========================================================================= */
static void test_74a_preflush_dirty_buf(void)
{
  SjPreflushDirtyBufR31 *buf = (SjPreflushDirtyBufR31 *)calloc(1, sizeof(*buf));
  uint8_t owners[64][16];
  uint8_t nvs[128][0x30];
  uint8_t nv_noev[0x30];
  int aq = -1;
  int32_t head, idx;
  int cnt;
  uint32_t i;

  assert(buf != NULL);
  memset(owners, 0, sizeof(owners));
  memset(nvs, 0, sizeof(nvs));
  memset(nv_noev, 0, sizeof(nv_noev));
  for (i = 0u; i < 128u; i++)
    *(uint64_t *)(nvs[i] + 0x18) = 6u; /* non-empty event name */

  sj_preflush_buf_reset_r31(buf);
  assert(buf->gen == 1u);
  assert(buf->ent_cnt == 0u && buf->node_cnt == 0u && buf->overflowed == 0);

  /* 1. Interleaved non-consecutive owner dedup + duplicate nv suppression. */
  assert(sj_preflush_buf_record_r31(buf, owners[0], nvs[0], &aq) == 1);
  assert(aq == 0);
  assert(sj_preflush_buf_record_r31(buf, owners[1], nvs[1], &aq) == 1);
  assert(aq == 0);
  /* Owner 0 again (non-consecutive!) with a DIFFERENT nv -> already_queued == 1 */
  assert(sj_preflush_buf_record_r31(buf, owners[0], nvs[2], &aq) == 1);
  assert(aq == 1);
  /* Owner 0 again with SAME nv nvs[0] (non-consecutive duplicate!) -> no duplicate node! */
  assert(sj_preflush_buf_record_r31(buf, owners[0], nvs[0], &aq) == 1);
  assert(aq == 1);
  /* Owner 2 with event-less netvar (nv+0x18 == 0) -> tracked for dedup, 0 nodes */
  assert(sj_preflush_buf_record_r31(buf, owners[2], nv_noev, &aq) == 1);
  assert(aq == 0);
  assert(sj_preflush_buf_record_r31(buf, owners[2], NULL, &aq) == 1);
  assert(aq == 1);

  assert(buf->ent_cnt == 3u);
  assert(buf->node_cnt == 3u); /* nvs[0], nvs[1], nvs[2] only */

  /* Verify owner[0] list has exactly nvs[2] and nvs[0]. */
  head = sj_preflush_buf_find_head_r31(buf, owners[0]);
  assert(head >= 0);
  cnt = 0;
  {
    int seen0 = 0, seen2 = 0;
    for (idx = head; idx >= 0; idx = buf->nodes[idx].next) {
      if (buf->nodes[idx].nv == nvs[0]) seen0++;
      else if (buf->nodes[idx].nv == nvs[2]) seen2++;
      else assert(0 && "unexpected nv in owner[0] list");
      cnt++;
    }
    assert(cnt == 2 && seen0 == 1 && seen2 == 1);
  }
  /* Owner[2] has no event-bearing nodes (-1), unknown owner[3] returns -2. */
  assert(sj_preflush_buf_find_head_r31(buf, owners[2]) == -1);
  assert(sj_preflush_buf_find_head_r31(buf, owners[3]) == -2);

  /* 2. O(1) generation-bump reset clears all entries without memset. */
  sj_preflush_buf_reset_r31(buf);
  assert(buf->gen == 2u);
  assert(buf->ent_cnt == 0u && buf->node_cnt == 0u && buf->overflowed == 0);
  assert(sj_preflush_buf_find_head_r31(buf, owners[0]) == -2);
  assert(sj_preflush_buf_record_r31(buf, owners[0], nvs[0], &aq) == 1);
  assert(aq == 0);

  /* 3. Generation wraparound (UINT32_MAX -> 0 -> memset & gen=1). */
  buf->gen = UINT32_MAX;
  sj_preflush_buf_reset_r31(buf);
  assert(buf->gen == 1u);
  assert(sj_preflush_buf_find_head_r31(buf, owners[0]) == -2);

  /* 4. Node pool overflow sets overflowed=1 cleanly with zero OOB writes. */
  {
    uint32_t n_extra = SJ_PREFLUSH_EV_MAX_R31 + 1u;
    uint8_t (*ov_nvs)[0x30] = (uint8_t (*)[0x30])calloc(n_extra, sizeof(*ov_nvs));
    assert(ov_nvs != NULL);
    for (i = 0u; i < n_extra; i++)
      *(uint64_t *)(ov_nvs[i] + 0x18) = 4u;
    for (i = 0u; i < SJ_PREFLUSH_EV_MAX_R31; i++) {
      uint8_t *fake_ow = owners[i & 63u];
      int ok = sj_preflush_buf_record_r31(buf, fake_ow, ov_nvs[i], &aq);
      assert(ok == 1);
      assert(buf->overflowed == 0);
    }
    /* Next distinct node triggers overflow gracefully. */
    assert(sj_preflush_buf_record_r31(buf, owners[0], ov_nvs[SJ_PREFLUSH_EV_MAX_R31], &aq) == 0);
    assert(buf->overflowed == 1);
    free(ov_nvs);
  }

  free(buf);
  printf("  [PASS] test_74a_preflush_dirty_buf\n");
}

/* =========================================================================
** Opt 74B: Classified-child passthrough + lock-free Bullet slab fast path
** ========================================================================= */
static void test_74b_classified_children_and_bt_slab(void)
{
  uint8_t root[0x200];
  uint8_t ch[5][0x200];
  void *ch_ptrs[5];
  uint32_t tags_ok[2] = { 0x11111111u, 0x22222222u };
  uint32_t tags_pw[2] = { 0x11111111u, 0x383225a1u }; /* DST_TAG_HASH_PLATFORM_WALK */
  int i;

  memset(root, 0, sizeof(root));
  memset(ch, 0, sizeof(ch));
  for (i = 0; i < 5; i++) {
    ch_ptrs[i] = ch[i];
    *(uint32_t **)(ch[i] + 0x150) = tags_ok;
    *(uint32_t *)(ch[i] + 0x160) = 2u;
    *(void **)(ch[i] + 0x1c0) = NULL; /* transformless */
    *(void **)(ch[i] + 0x1d0) = NULL; /* no scene node */
    ch[i][0x1f4] = 0u;                /* not removed */
    *(void **)(ch[i] + 0x70) = NULL;  /* no grandchildren */
    *(void **)(ch[i] + 0x78) = NULL;
    *(void **)(ch[i] + 0x90) = NULL;  /* no phys children */
    *(void **)(ch[i] + 0x98) = NULL;
  }

  /* NULL root -> 0; 0 children -> vacuously 1. */
  assert(sj_ent_children_all_classified_r31(NULL) == 0);
  *(void ***)(root + 0x70) = ch_ptrs;
  *(void ***)(root + 0x78) = ch_ptrs;
  assert(sj_ent_children_all_classified_r31(root) == 1);

  /* 1 and 2 valid transformless children -> returns 1! */
  *(void ***)(root + 0x78) = ch_ptrs + 1;
  assert(sj_ent_children_all_classified_r31(root) == 1);
  *(void ***)(root + 0x78) = ch_ptrs + 2;
  assert(sj_ent_children_all_classified_r31(root) == 1);

  /* Child has transform (ch+0x1c0 != NULL) -> reject */
  *(void **)(ch[1] + 0x1c0) = (void *)(uintptr_t)0xdeadbeefUL;
  assert(sj_ent_children_all_classified_r31(root) == 0);
  *(void **)(ch[1] + 0x1c0) = NULL;

  /* Child has scene node (ch+0x1d0 != NULL) -> reject */
  *(void **)(ch[1] + 0x1d0) = (void *)(uintptr_t)0xfeedfaceUL;
  assert(sj_ent_children_all_classified_r31(root) == 0);
  *(void **)(ch[1] + 0x1d0) = NULL;

  /* Child is removed (ch[0x1f4] != 0) -> reject */
  ch[1][0x1f4] = 1u;
  assert(sj_ent_children_all_classified_r31(root) == 0);
  ch[1][0x1f4] = 0u;

  /* Child has grandchildren -> reject */
  *(void ***)(ch[1] + 0x70) = ch_ptrs;
  *(void ***)(ch[1] + 0x78) = ch_ptrs + 1;
  assert(sj_ent_children_all_classified_r31(root) == 0);
  *(void ***)(ch[1] + 0x70) = NULL;
  *(void ***)(ch[1] + 0x78) = NULL;

  /* Child has physics children -> reject */
  *(void ***)(ch[1] + 0x90) = ch_ptrs;
  *(void ***)(ch[1] + 0x98) = ch_ptrs + 1;
  assert(sj_ent_children_all_classified_r31(root) == 0);
  *(void ***)(ch[1] + 0x90) = NULL;
  *(void ***)(ch[1] + 0x98) = NULL;

  /* Child has platform_walk tag (0x3a64270a) -> reject */
  *(uint32_t **)(ch[1] + 0x150) = tags_pw;
  assert(sj_ent_children_all_classified_r31(root) == 0);
  *(uint32_t **)(ch[1] + 0x150) = tags_ok;
  assert(sj_ent_children_all_classified_r31(root) == 1);

  /* Opt 74B-2: Lock-free main-thread slab alloc/free (workers_active=0 vs 1). */
  {
    SjBtAlignedSlab slab;
    void *ptrs[64];
    sj_bt_slab_init(&slab);

    /* Workers inactive (lock-free fast path) */
    sj_bt_slab_set_workers_active_r31(0);
    for (i = 0; i < 64; i++) {
      ptrs[i] = sj_bt_slab_alloc(&slab, 128u + (size_t)(i & 3) * 128u, 16);
      assert(ptrs[i] != NULL);
      assert(((uintptr_t)ptrs[i] & 15u) == 0u);
      memset(ptrs[i], (int)(i & 0xff), 64);
    }
    for (i = 0; i < 64; i++)
      assert(sj_bt_slab_free(&slab, ptrs[i]) == 1);

    /* Workers active (mutex-locked path) */
    sj_bt_slab_set_workers_active_r31(1);
    for (i = 0; i < 64; i++) {
      ptrs[i] = sj_bt_slab_alloc(&slab, 256u, 16);
      assert(ptrs[i] != NULL);
      assert(((uintptr_t)ptrs[i] & 15u) == 0u);
    }
    for (i = 0; i < 64; i++)
      assert(sj_bt_slab_free(&slab, ptrs[i]) == 1);

    sj_bt_slab_set_workers_active_r31(0);
    sj_bt_slab_destroy(&slab);
  }

  printf("  [PASS] test_74b_classified_children_and_bt_slab\n");
}

/* =========================================================================
** Opt 74C: Batch RM3 per-client OrderedList compaction
** ========================================================================= */
static void test_74c_rm3_ol_compact_sorted(void)
{
  SjOrderedPair arr[16];
  void *rm[8];
  size_t i, n;
  memset(arr, 0, sizeof(arr));
  memset(rm, 0, sizeof(rm));

  /* 1. Empty list */
  assert(sj_rm3_ol_compact_sorted_r31(arr, 0u, rm, 0u) == 0u);

  /* 2. Remove none */
  for (i = 0u; i < 10u; i++) {
    arr[i].key = (void *)(uintptr_t)(0x1000UL + i * 0x100UL);
    arr[i].val = (void *)(uintptr_t)(0x5000UL + i);
  }
  rm[0] = (void *)(uintptr_t)0x500UL;
  rm[1] = (void *)(uintptr_t)0x9999UL;
  n = sj_rm3_ol_compact_sorted_r31(arr, 10u, rm, 2u);
  assert(n == 10u);
  for (i = 0u; i < 10u; i++) {
    assert(arr[i].key == (void *)(uintptr_t)(0x1000UL + i * 0x100UL));
    assert(arr[i].val == (void *)(uintptr_t)(0x5000UL + i));
  }

  /* 3. Interleaved removal with duplicates in rm_sorted */
  rm[0] = (void *)(uintptr_t)0x1000UL;
  rm[1] = (void *)(uintptr_t)0x1200UL;
  rm[2] = (void *)(uintptr_t)0x1200UL; /* duplicate */
  rm[3] = (void *)(uintptr_t)0x1500UL;
  rm[4] = (void *)(uintptr_t)0x1900UL;
  rm[5] = (void *)(uintptr_t)0x2000UL; /* absent past end */
  n = sj_rm3_ol_compact_sorted_r31(arr, 10u, rm, 6u);
  assert(n == 6u);
  assert(arr[0].key == (void *)(uintptr_t)0x1100UL && arr[0].val == (void *)(uintptr_t)0x5001UL);
  assert(arr[1].key == (void *)(uintptr_t)0x1300UL && arr[1].val == (void *)(uintptr_t)0x5003UL);
  assert(arr[2].key == (void *)(uintptr_t)0x1400UL && arr[2].val == (void *)(uintptr_t)0x5004UL);
  assert(arr[3].key == (void *)(uintptr_t)0x1600UL && arr[3].val == (void *)(uintptr_t)0x5006UL);
  assert(arr[4].key == (void *)(uintptr_t)0x1700UL && arr[4].val == (void *)(uintptr_t)0x5007UL);
  assert(arr[5].key == (void *)(uintptr_t)0x1800UL && arr[5].val == (void *)(uintptr_t)0x5008UL);

  /* 4. Remove all */
  for (i = 0u; i < 6u; i++) rm[i] = arr[i].key;
  n = sj_rm3_ol_compact_sorted_r31(arr, 6u, rm, 6u);
  assert(n == 0u);

  printf("  [PASS] test_74c_rm3_ol_compact_sorted\n");
}

/* =========================================================================
** Opt 74D: 64-bit Tag Bloom Filter (0% false negatives over 2,000 random queries)
** ========================================================================= */
static int cmp_u32_r31(const void *a, const void *b)
{
  uint32_t va = *(const uint32_t *)a;
  uint32_t vb = *(const uint32_t *)b;
  return (va < vb) ? -1 : ((va > vb) ? 1 : 0);
}

static void test_74d_tag_bloom_parity(void)
{
  uint32_t rng = 0x74d5beefu;
  uint32_t pool[64];
  int q, total_nonmatch = 0, bloom_rejected = 0;

  for (q = 0; q < 64; q++)
    pool[q] = xorshift32(&rng) | 1u;

  for (q = 0; q < 2000; q++) {
    uint32_t etags[12], must[4], cant[4], oneof[4];
    uint32_t ecnt = xorshift32(&rng) % 10u;
    uint32_t nm = xorshift32(&rng) % 4u;
    uint32_t nc = xorshift32(&rng) % 4u;
    uint32_t no = xorshift32(&rng) % 4u;
    uint32_t i;
    uint64_t ebloom, mmask, cmask, omask;
    int exact, may;

    for (i = 0u; i < ecnt; i++) etags[i] = pool[xorshift32(&rng) & 63u];
    qsort(etags, ecnt, sizeof(uint32_t), cmp_u32_r31);
    for (i = 0u; i < nm; i++) must[i] = pool[xorshift32(&rng) & 63u];
    for (i = 0u; i < nc; i++) cant[i] = pool[xorshift32(&rng) & 63u];
    for (i = 0u; i < no; i++) oneof[i] = pool[xorshift32(&rng) & 63u];

    ebloom = sj_fe_tags_bloom_mask_r31(etags, ecnt);
    mmask  = sj_fe_tags_bloom_mask_r31(must, nm);
    cmask  = sj_fe_tags_bloom_mask_r31(cant, nc);
    omask  = sj_fe_tags_bloom_mask_r31(oneof, no);

    exact = sj_find_ent_match_tags_u32(etags, ecnt, must, nm, cant, nc, oneof, no);
    may   = sj_fe_bloom_may_match_r31(ebloom, mmask, omask, no);

    /* INVARIANT 1: ZERO false negatives! */
    if (exact) {
      assert(may == 1);
    } else if (nm > 0u) {
      total_nonmatch++;
      if (!may) bloom_rejected++;
    }

    /* INVARIANT 2: If (ebloom & cmask) == 0, entity MUST NOT have any cant tag! */
    if ((ebloom & cmask) == 0ULL && nc > 0u) {
      int exact_nocant = sj_find_ent_match_tags_u32(etags, ecnt, must, nm, NULL, 0u, oneof, no);
      assert(exact == exact_nocant);
    }
  }
  /* Sanity check that bloom rejects the vast majority of non-matching must queries. */
  assert(total_nonmatch > 100);
  assert(bloom_rejected * 100 / total_nonmatch >= 75);

  printf("  [PASS] test_74d_tag_bloom_parity (rejected %d/%d = %d%%, 0 false negatives)\n",
         bloom_rejected, total_nonmatch, bloom_rejected * 100 / total_nonmatch);
}

/* =========================================================================
** Opt 74F-1: O(1) Hinted SpatialHash RB-tree Insert Parity
** ========================================================================= */
static void test_74f1_sh_rbtree_hinted(void)
{
  uint8_t hdr[0x30];
  uint8_t nodes[1024][0x30];
  uint32_t rng = 0x74f1c0deu;
  void *hint = NULL;
  int i, ins_left = 0, found = 0;

  memset(hdr, 0, sizeof(hdr));
  memset(nodes, 0, sizeof(nodes));
  /* Empty libstdc++ _Rb_tree_header: parent=NULL, left=hdr, right=hdr */
  *(void **)(hdr + 0x08) = NULL;
  *(void **)(hdr + 0x10) = hdr;
  *(void **)(hdr + 0x18) = hdr;

  /* 1. Empty tree */
  {
    void *p = sj_sh_rbtree_find_hinted_r31(hdr, (void *)(uintptr_t)0x1000UL, NULL, &ins_left, &found);
    assert(p == hdr && ins_left == 1 && found == 0);
  }

  /* 2. 400 ascending inserts (every single one must match sj_sh_rbtree_find_ptr!) */
  for (i = 0; i < 400; i++) {
    void *key = (void *)(uintptr_t)(0x10000UL + (uintptr_t)i * 0x400UL);
    int il_ref = 0, f_ref = 0;
    void *p_ref = sj_sh_rbtree_find_ptr(hdr, key, &il_ref, &f_ref);
    void *p_hnt = sj_sh_rbtree_find_hinted_r31(hdr, key, hint, &ins_left, &found);
    assert(p_hnt == p_ref && ins_left == il_ref && found == f_ref && found == 0);

    *(void **)(nodes[i] + 0x20) = key;
    sj_rbtree_insert_and_rebalance(ins_left, nodes[i], p_hnt, hdr);
    hint = nodes[i];
  }

  /* 3. Verify existing key lookup (including rightmost & hint hit) */
  for (i = 0; i < 400; i++) {
    void *key = (void *)(uintptr_t)(0x10000UL + (uintptr_t)i * 0x400UL);
    void *p_hnt = sj_sh_rbtree_find_hinted_r31(hdr, key, nodes[i], &ins_left, &found);
    assert(p_hnt == nodes[i] && found == 1);
  }

  /* 4. Insert 400 gap/random keys interleaved with hints, checking 100% parity */
  hint = nodes[50];
  for (i = 400; i < 800; i++) {
    uintptr_t raw = (i < 550)
        /* Ascending in a middle gap (exercises hint left-child neighbor fast path!) */
        ? (0x10000UL + (uintptr_t)(50 * 0x400UL) + (uintptr_t)(i - 399))
        : (0x08000UL + (uintptr_t)(xorshift32(&rng) & 0x3ffffu) * 2u + 1u);
    void *key = (void *)raw;
    int il_ref = 0, f_ref = 0;
    void *p_ref = sj_sh_rbtree_find_ptr(hdr, key, &il_ref, &f_ref);
    void *p_hnt = sj_sh_rbtree_find_hinted_r31(hdr, key, hint, &ins_left, &found);
    assert(p_hnt == p_ref && ins_left == il_ref && found == f_ref);
    if (!found) {
      *(void **)(nodes[i] + 0x20) = key;
      sj_rbtree_insert_and_rebalance(ins_left, nodes[i], p_hnt, hdr);
      hint = nodes[i];
    }
  }

  printf("  [PASS] test_74f1_sh_rbtree_hinted\n");
}

int main(void)
{
  printf("Running Round 31B Linux Server C++ engine unit tests...\n");
  test_72d1_setparent_preflush_fix();
  test_74a_preflush_dirty_buf();
  test_74b_classified_children_and_bt_slab();
  test_74c_rm3_ol_compact_sorted();
  test_74d_tag_bloom_parity();
  test_74f1_sh_rbtree_hinted();
  printf("ALL Round 31B tests PASSED!\n");
  return 0;
}
