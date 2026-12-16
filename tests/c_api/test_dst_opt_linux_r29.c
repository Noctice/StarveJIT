/*
** StarveJIT Round 29B (Opts 72A-72D) Linux Server C++ Engine Opt Unit Tests
*/

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../dst/opt/sj_dst_opt_linux.h"

/* =========================================================================
** 72A-1: Zero-work worker-pool wake gate for Opt 70A-2 fused dispatch
** ========================================================================= */
static void test_72a1_dispatch_choose_mode(void)
{
  /* 0 pairs -> always skip (0). */
  assert(sj_bt_dispatch_choose_mode_r29(0, 0, 64) == 0);
  assert(sj_bt_dispatch_choose_mode_r29(0, 1, 64) == 0);
  assert(sj_bt_dispatch_choose_mode_r29(-5, 1, 64) == 0);

  /* All sleeping -> ALWAYS skip (0), regardless of pair_count!
     (Fixes the 400-5270us futex wake jitter on tot=133, par=0, ser=0!) */
  assert(sj_bt_dispatch_choose_mode_r29(64, 0, 64) == 0);
  assert(sj_bt_dispatch_choose_mode_r29(133, 0, 64) == 0);
  assert(sj_bt_dispatch_choose_mode_r29(256, 0, 64) == 0);
  assert(sj_bt_dispatch_choose_mode_r29(4096, 0, 64) == 0);

  /* Active pairs below 256 -> run serial fused on main thread (1), zero futex wake! */
  assert(sj_bt_dispatch_choose_mode_r29(1, 1, 64) == 1);
  assert(sj_bt_dispatch_choose_mode_r29(64, 1, 64) == 1);
  assert(sj_bt_dispatch_choose_mode_r29(133, 1, 64) == 1);
  assert(sj_bt_dispatch_choose_mode_r29(255, 1, 64) == 1);

  /* Active pairs >= max(256, mt_min_pairs) -> parallel worker pool (2). */
  assert(sj_bt_dispatch_choose_mode_r29(256, 1, 64) == 2);
  assert(sj_bt_dispatch_choose_mode_r29(3800, 1, 64) == 2);
  assert(sj_bt_dispatch_choose_mode_r29(300, 1, 512) == 1);
  assert(sj_bt_dispatch_choose_mode_r29(512, 1, 512) == 2);
}

/* =========================================================================
** 72A-2: Per-island btTypedConstraint isolation
** ========================================================================= */
static void test_72a2_mark_constraint_islands(void)
{
  int32_t island_ids[6] = { 10, 20, 30, 40, 50, 60 };
  uint8_t has_kin[6]    = { 0, 1, 0, 0, 0, 0 };
  int32_t cons_ids[3]   = { 20, 40, 999 };

  /* NULL / zero edge cases -> 0 newly marked. */
  assert(sj_bt_mark_constraint_islands_r29(NULL, 3, island_ids, has_kin, 6u) == 0);
  assert(sj_bt_mark_constraint_islands_r29(cons_ids, 0, island_ids, has_kin, 6u) == 0);
  assert(sj_bt_mark_constraint_islands_r29(cons_ids, 3, island_ids, has_kin, 0u) == 0);

  /* Island 20 was already kinematic (1); only island 40 is newly marked!
     Islands 10, 30, 50, 60 remain 0 (100% parallel!). */
  assert(sj_bt_mark_constraint_islands_r29(cons_ids, 3, island_ids, has_kin, 6u) == 1);
  assert(has_kin[0] == 0u);
  assert(has_kin[1] == 1u);
  assert(has_kin[2] == 0u);
  assert(has_kin[3] == 1u);
  assert(has_kin[4] == 0u);
  assert(has_kin[5] == 0u);

  /* Re-running marks 0 newly marked. */
  assert(sj_bt_mark_constraint_islands_r29(cons_ids, 3, island_ids, has_kin, 6u) == 0);
}

/* =========================================================================
** 72A-4: Fast translation-only 4x4 local/world + inverse matrix update
** ========================================================================= */
static void mat4_mul_vec4(const float m[16], const float v[4], float out[4])
{
  int r;
  for (r = 0; r < 4; r++) {
    out[r] = m[r * 4 + 0] * v[0] + m[r * 4 + 1] * v[1] +
             m[r * 4 + 2] * v[2] + m[r * 4 + 3] * v[3];
  }
}

static void test_72a4_transform_translate_only(void)
{
  uint8_t tr[0x200];
  float old_wpos[3];
  float pos[3] = { 12.5f, -3.25f, 44.75f };
  float *lmat, *imat, *wmat, *iwmat;
  float ang = 0.7f, c = cosf(ang), s = sinf(ang);
  float sx = 2.0f, sy = 0.5f, sz = 1.25f;

  memset(tr, 0, sizeof(tr));
  lmat  = (float *)(tr + 0x90);
  imat  = (float *)(tr + 0xd0);
  wmat  = (float *)(tr + 0x110);
  iwmat = (float *)(tr + 0x150);

  /* Uninitialized matrix (bottom row != 0,0,0,1) -> returns 0 (safe fallback). */
  assert(sj_bt_transform_translate_only_r29(tr, pos, old_wpos) == 0);

  /* Build rotated + non-uniformly scaled affine matrix M = T(1,2,3) * S * R_y(ang)
     and its exact inverse M^-1 = R_y(-ang) * S^-1 * T(-1,-2,-3). */
  lmat[0]  = sx * c;  lmat[1]  = 0.0f; lmat[2]  = sx * s;  lmat[3]  = 1.0f;
  lmat[4]  = 0.0f;    lmat[5]  = sy;   lmat[6]  = 0.0f;    lmat[7]  = 2.0f;
  lmat[8]  = -sz * s; lmat[9]  = 0.0f; lmat[10] = sz * c;  lmat[11] = 3.0f;
  lmat[12] = 0.0f;    lmat[13] = 0.0f; lmat[14] = 0.0f;    lmat[15] = 1.0f;

  /* Upper 3x3 inverse A^-1 = (S * R_y)^-1 = R_y(-ang) * S^-1 */
  imat[0]  = c / sx;  imat[1]  = 0.0f;     imat[2]  = -s / sz;
  imat[4]  = 0.0f;    imat[5]  = 1.0f/sy;  imat[6]  = 0.0f;
  imat[8]  = s / sx;  imat[9]  = 0.0f;     imat[10] = c / sz;
  imat[3]  = -(imat[0]*1.0f + imat[1]*2.0f + imat[2]*3.0f);
  imat[7]  = -(imat[4]*1.0f + imat[5]*2.0f + imat[6]*3.0f);
  imat[11] = -(imat[8]*1.0f + imat[9]*2.0f + imat[10]*3.0f);
  imat[12] = 0.0f; imat[13] = 0.0f; imat[14] = 0.0f; imat[15] = 1.0f;

  *(float *)(tr + 0x38) = 1.0f;
  *(float *)(tr + 0x3c) = 2.0f;
  *(float *)(tr + 0x40) = 3.0f;
  *(float *)(tr + 0x50) = 1.0f;
  *(float *)(tr + 0x54) = 2.0f;
  *(float *)(tr + 0x58) = 3.0f;
  *(uint16_t *)(tr + 0x1ba) = 0u;

  /* NaN pos -> returns 0 cleanly without mutating tr. */
  {
    float nan_pos[3] = { NAN, 0.0f, 0.0f };
    assert(sj_bt_transform_translate_only_r29(tr, nan_pos, old_wpos) == 0);
  }

  /* Valid translation update -> returns 1 and maintains M * M^-1 == I! */
  assert(sj_bt_transform_translate_only_r29(tr, pos, old_wpos) == 1);
  assert(old_wpos[0] == 1.0f && old_wpos[1] == 2.0f && old_wpos[2] == 3.0f);
  assert(*(float *)(tr + 0x38) == pos[0] && *(float *)(tr + 0x3c) == pos[1] && *(float *)(tr + 0x40) == pos[2]);
  assert(*(float *)(tr + 0x50) == pos[0] && *(float *)(tr + 0x54) == pos[1] && *(float *)(tr + 0x58) == pos[2]);
  assert(*(uint16_t *)(tr + 0x1ba) == 0x0fu); /* bits 0x1 | 0x2 | 0x4 | 0x8 */
  assert(memcmp(wmat, lmat, 64u) == 0);
  assert(memcmp(iwmat, imat, 64u) == 0);

  /* Verify M * (M^-1 * p) == p for arbitrary test point! */
  {
    float pt[4] = { 7.0f, -4.0f, 19.0f, 1.0f };
    float tmp[4], back[4];
    mat4_mul_vec4(imat, pt, tmp);
    mat4_mul_vec4(lmat, tmp, back);
    assert(fabsf(back[0] - pt[0]) < 1e-4f);
    assert(fabsf(back[1] - pt[1]) < 1e-4f);
    assert(fabsf(back[2] - pt[2]) < 1e-4f);
    assert(fabsf(back[3] - 1.0f) < 1e-4f);
  }

  /* Partial axis change (only Y changes): only bit 0x4 + 0x1 set. */
  *(uint16_t *)(tr + 0x1ba) = 0u;
  pos[1] = 9.0f;
  assert(sj_bt_transform_translate_only_r29(tr, pos, old_wpos) == 1);
  assert(*(uint16_t *)(tr + 0x1ba) == 0x05u);
}

/* =========================================================================
** 72A-5: Parallel giant-island convertContacts merge helpers
** ========================================================================= */
static void test_72a5_giant_setup_merge(void)
{
  uint8_t main_b[3 * 0xf8];
  uint8_t w0_b[3 * 0xf8];
  uint8_t w1_b[3 * 0xf8];
  const uint8_t *wptrs[2] = { w0_b, w1_b };
  int i;

  memset(main_b, 0, sizeof(main_b));
  memset(w0_b, 0, sizeof(w0_b));
  memset(w1_b, 0, sizeof(w1_b));

  for (i = 0; i < 3; i++) {
    float *ml = (float *)(main_b + i * 0xf8 + 0x40);
    float *w0l = (float *)(w0_b + i * 0xf8 + 0x40);
    float *w1l = (float *)(w1_b + i * 0xf8 + 0x40);
    float *w0p = (float *)(w0_b + i * 0xf8 + 0x90);
    float *w1t = (float *)(w1_b + i * 0xf8 + 0xa0);
    ml[0] = 1.0f;
    w0l[0] = (float)(i + 1); w0l[1] = 2.0f; w0l[2] = 3.0f;
    w1l[0] = 10.0f; w1l[1] = -0.5f; w1l[2] = 4.0f;
    w0p[2] = 5.5f;
    w1t[1] = -2.25f;
  }

  sj_bt_merge_worker_deltas_r29(main_b, wptrs, 2, 3);
  for (i = 0; i < 3; i++) {
    const float *ml = (const float *)(main_b + i * 0xf8 + 0x40);
    const float *mp = (const float *)(main_b + i * 0xf8 + 0x90);
    const float *mt = (const float *)(main_b + i * 0xf8 + 0xa0);
    assert(fabsf(ml[0] - (1.0f + (float)(i + 1) + 10.0f)) < 1e-6f);
    assert(fabsf(ml[1] - 1.5f) < 1e-6f);
    assert(fabsf(ml[2] - 7.0f) < 1e-6f);
    assert(fabsf(mp[2] - 5.5f) < 1e-6f);
    assert(fabsf(mt[1] - (-2.25f)) < 1e-6f);
  }

  /* Friction contact-index rebase check. */
  {
    uint8_t src_f[4 * 0xa0];
    uint8_t dst_f[4 * 0xa0];
    memset(src_f, 0, sizeof(src_f));
    *(int32_t *)(src_f + 0 * 0xa0 + 0x94) = 0;
    *(int32_t *)(src_f + 1 * 0xa0 + 0x94) = 5;
    *(int32_t *)(src_f + 2 * 0xa0 + 0x94) = -1;
    *(int32_t *)(src_f + 3 * 0xa0 + 0x94) = 12;
    sj_bt_merge_worker_frics_r29(dst_f, src_f, 4, 100);
    assert(*(int32_t *)(dst_f + 0 * 0xa0 + 0x94) == 100);
    assert(*(int32_t *)(dst_f + 1 * 0xa0 + 0x94) == 105);
    assert(*(int32_t *)(dst_f + 2 * 0xa0 + 0x94) == -1);
    assert(*(int32_t *)(dst_f + 3 * 0xa0 + 0x94) == 112);
  }
}

/* =========================================================================
** 72B-1: 64-slot direct-mapped SpatialHash cell hash cache
** ========================================================================= */
static void test_72b1_sh_cell_ht64(void)
{
  SjSpatialCell cells[25];
  SjShCellHt64 ht;
  int idx = 0, x, z;
  int dummy_sh = 1;

  memset(&ht, 0, sizeof(ht));
  memset(cells, 0, sizeof(cells));
  /* Sorted by (cx, cz) ascending — matches Klei SpatialHash cell vector! */
  for (x = -2; x <= 2; x++) {
    for (z = -2; z <= 2; z++) {
      cells[idx].cx = x;
      cells[idx].cz = z;
      idx++;
    }
  }

  /* Query every cell twice (miss then cache hit) + missing cell. */
  for (x = -2; x <= 2; x++) {
    for (z = -2; z <= 2; z++) {
      const SjSpatialCell *c1 = sj_sh_cell_ht64_find_r29(&ht, &dummy_sh, cells, cells + 25, x, z);
      const SjSpatialCell *c2 = sj_sh_cell_ht64_find_r29(&ht, &dummy_sh, cells, cells + 25, x, z);
      assert(c1 != NULL && c1 == c2);
      assert(c1->cx == x && c1->cz == z);
    }
  }
  assert(sj_sh_cell_ht64_find_r29(&ht, &dummy_sh, cells, cells + 25, 99, -99) == NULL);
  assert(sj_sh_cell_ht64_find_r29(&ht, &dummy_sh, cells, cells, 0, 0) == NULL);
}

/* =========================================================================
** 72B-2: ReplicaManager3::SetVisibilityMask ctzll + empty-list elision
** ========================================================================= */
static void test_72b2_rm3_vismask_plan(void)
{
  uint32_t sizes[64];
  int rem_bits[64], ins_bits[64];
  int n_rem = -1, n_ins = -1;

  memset(sizes, 0, sizeof(sizes));
  /* Live 1-player Spawn case: only slot 0 has replicas; new_mask = ~1ULL (bits 1..63 hidden),
     changed_bits = ~1ULL -> ALL 63 empty slots skipped, 0 remove calls! */
  sizes[0] = 1200u;
  sj_rm3_vismask_plan_r29(~1ULL, ~1ULL, sizes, rem_bits, &n_rem, ins_bits, &n_ins);
  assert(n_rem == 0);
  assert(n_ins == 0);

  /* Multi-client mixed case: slots 0, 5, 63 non-empty; flip bits 0, 1, 5, 17, 63. */
  sizes[5] = 42u;
  sizes[63] = 7u;
  {
    uint64_t changed = (1ULL << 0) | (1ULL << 1) | (1ULL << 5) | (1ULL << 17) | (1ULL << 63);
    /* Bit 0 -> visible (ins), bit 1 -> hidden & empty (skip!), bit 5 -> hidden & non-empty (rem),
       bit 17 -> visible (ins), bit 63 -> hidden & non-empty (rem). */
    uint64_t new_mask = (1ULL << 1) | (1ULL << 5) | (1ULL << 63);
    sj_rm3_vismask_plan_r29(new_mask, changed, sizes, rem_bits, &n_rem, ins_bits, &n_ins);
    assert(n_rem == 2);
    assert(rem_bits[0] == 5 && rem_bits[1] == 63);
    assert(n_ins == 2);
    assert(ins_bits[0] == 0 && ins_bits[1] == 17);
  }

  /* Zero changed bits -> 0 work. */
  sj_rm3_vismask_plan_r29(UINT64_MAX, 0ULL, sizes, rem_bits, &n_rem, ins_bits, &n_ins);
  assert(n_rem == 0 && n_ins == 0);
}

/* =========================================================================
** 72C: SimProxy::SpawnPrefab nil-tail arg validator
** ========================================================================= */
static void test_72c_spawnprefab_args(void)
{
  assert(sj_sim_spawnprefab_args_ok_r29(1, 1, 1, 0) == 1);
  assert(sj_sim_spawnprefab_args_ok_r29(5, 1, 1, 0) == 1);
  assert(sj_sim_spawnprefab_args_ok_r29(5, 1, 0, 0) == 0); /* non-nil skin -> fallback */
  assert(sj_sim_spawnprefab_args_ok_r29(0, 0, 1, 0) == 0);
  assert(sj_sim_spawnprefab_args_ok_r29(6, 1, 1, 0) == 0);
  assert(sj_sim_spawnprefab_args_ok_r29(1, 0, 1, 0) == 0); /* non-string arg1 */
  assert(sj_sim_spawnprefab_args_ok_r29(1, 1, 1, 2) == 0); /* shutting down */
}

/* =========================================================================
** 72D-1: Post-flush Entity:SetParent safe direct-C++ decision kernel
** ========================================================================= */
static void test_72d1_setparent_postflush(void)
{
  int e = 1, p1 = 2, p2 = 3;

  /* NULL or unchanged parent -> no-op (0). */
  assert(sj_dir_setparent_decide_r29(NULL, NULL, &p1, 0, 1, 1, 0, 0) == 0);
  assert(sj_dir_setparent_decide_r29(&e, &p1, &p1, 0, 1, 1, 0, 0) == 0);

  /* Self-parent -> bail (-1). */
  assert(sj_dir_setparent_decide_r29(&e, NULL, &e, 1, 0, 0, 0, 0) == -1);

  /* Pre-flush (in_pending_add == 1) -> always safe direct C++ (1). */
  assert(sj_dir_setparent_decide_r29(&e, NULL, &p1, 1, 1, 1, 1, 1) == 1);

  /* Post-flush & NOT in SpatialHash (in_spatial_hash == 0, e.g. inventoryitem_classified, FX)
     -> 0x1b2ff0 returns immediately -> safe direct C++ (1)! */
  assert(sj_dir_setparent_decide_r29(&e, &p1, &p2, 0, 0, 1, 1, 1) == 1);
  assert(sj_dir_setparent_decide_r29(&e, &p1, NULL, 0, 0, 1, 0, 0) == 1);

  /* Post-flush & in SpatialHash, non-sleeping awake leaf -> safe direct C++ (1)! */
  assert(sj_dir_setparent_decide_r29(&e, NULL, &p1, 0, 1, 0, 0, 0) == 1);

  /* Post-flush & in SpatialHash & can_sleep or sleeping or has_children -> bail (-1)! */
  assert(sj_dir_setparent_decide_r29(&e, NULL, &p1, 0, 1, 1, 0, 0) == -1);
  assert(sj_dir_setparent_decide_r29(&e, NULL, &p1, 0, 1, 0, 1, 0) == -1);
  assert(sj_dir_setparent_decide_r29(&e, NULL, &p1, 0, 1, 0, 0, 1) == -1);
}

/* =========================================================================
** lua_close ABA reset sanity
** ========================================================================= */
static void test_r29_lua_close_reset(void)
{
  uint64_t before = sj_dst_opt_lua_close_reset_count();
  sj_dst_opt_on_lua_close(NULL);
  assert(sj_dst_opt_lua_close_reset_count() == before + 1ULL);
}

int main(void)
{
  test_72a1_dispatch_choose_mode();
  test_72a2_mark_constraint_islands();
  test_72a4_transform_translate_only();
  test_72a5_giant_setup_merge();
  test_72b1_sh_cell_ht64();
  test_72b2_rm3_vismask_plan();
  test_72c_spawnprefab_args();
  test_72d1_setparent_postflush();
  test_r29_lua_close_reset();
  printf("test_dst_opt_linux_r29: ALL PASSED\n");
  return 0;
}
