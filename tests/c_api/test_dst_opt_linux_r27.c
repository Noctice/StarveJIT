/*
** StarveJIT Round 27B (Opts 70A-70E) Linux Server C++ Engine Opt Unit Tests
*/

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../dst/opt/sj_dst_opt_linux.h"

static void test_70a1_predict_unconstrained(void)
{
  uint8_t body[0x220];
  SjBtDampCache dc;
  float dt = 1.0f / 30.0f;
  float exp_f;

  memset(&dc, 0, sizeof(dc));
  memset(body, 0, sizeof(body));
  /* Identity basis in m_worldTransform (body+0x08..0x44), origin at (10, 2, -5). */
  *(float *)(body + 0x08) = 1.0f;
  *(float *)(body + 0x1c) = 1.0f;
  *(float *)(body + 0x30) = 1.0f;
  *(float *)(body + 0x38) = 10.0f;
  *(float *)(body + 0x3c) = 2.0f;
  *(float *)(body + 0x40) = -5.0f;
  /* linVel = (3.0, -6.0, 9.0), angVel = (0, 0, 0), linDamp = 0, angDamp = 0. */
  *(float *)(body + 0x154) = 3.0f;
  *(float *)(body + 0x158) = -6.0f;
  *(float *)(body + 0x15c) = 9.0f;

  assert(sj_bt_predict_unconstrained_body_r27(body, dt, &dc) == 1);
  assert(fabsf(*(float *)(body + 0x78) - (10.0f + 3.0f * dt)) < 1e-6f);
  assert(fabsf(*(float *)(body + 0x7c) - (2.0f - 6.0f * dt)) < 1e-6f);
  assert(fabsf(*(float *)(body + 0x80) - (-5.0f + 9.0f * dt)) < 1e-6f);
  /* Zero damping leaves linVel unchanged and never populates damp cache. */
  assert(*(float *)(body + 0x154) == 3.0f);

  /* Non-zero damping -> memoized powf(1 - linDamp, dt). */
  *(float *)(body + 0x1d8) = 0.25f;
  *(float *)(body + 0x1dc) = 0.1f;
  exp_f = powf(1.0f - 0.25f, dt);
  assert(sj_bt_predict_unconstrained_body_r27(body, dt, &dc) == 1);
  assert(fabsf(*(float *)(body + 0x154) - 3.0f * exp_f) < 1e-6f);
  assert(fabsf(*(float *)(body + 0x158) - (-6.0f) * exp_f) < 1e-6f);
  assert(fabsf(*(float *)(body + 0x15c) - 9.0f * exp_f) < 1e-6f);
  assert(fabsf(*(float *)(body + 0x78) - (10.0f + (3.0f * exp_f) * dt)) < 1e-5f);

  /* Second call hits SjBtDampCache with bit-exact factor. */
  *(float *)(body + 0x154) = 4.0f;
  assert(sj_bt_predict_unconstrained_body_r27(body, dt, &dc) == 1);
  assert(fabsf(*(float *)(body + 0x154) - 4.0f * exp_f) < 1e-6f);

  /* Edge cases that MUST fall back (return 0): */
  /* 1. m_additionalDamping != 0 */
  body[0x1e0] = 1u;
  assert(sj_bt_predict_unconstrained_body_r27(body, dt, &dc) == 0);
  body[0x1e0] = 0u;

  /* 2. Non-zero angular velocity */
  *(float *)(body + 0x168) = 0.01f;
  assert(sj_bt_predict_unconstrained_body_r27(body, dt, &dc) == 0);
  *(float *)(body + 0x168) = 0.0f;

  /* 3. Negative / NaN dt */
  assert(sj_bt_predict_unconstrained_body_r27(body, -0.01f, &dc) == 0);
  assert(sj_bt_predict_unconstrained_body_r27(body, NAN, &dc) == 0);

  /* 4. Damping out of [0, 1] or NaN */
  *(float *)(body + 0x1d8) = 1.5f;
  assert(sj_bt_predict_unconstrained_body_r27(body, dt, &dc) == 0);
  *(float *)(body + 0x1d8) = NAN;
  assert(sj_bt_predict_unconstrained_body_r27(body, dt, &dc) == 0);
  *(float *)(body + 0x1d8) = 0.0f;
  *(float *)(body + 0x1dc) = -0.1f;
  assert(sj_bt_predict_unconstrained_body_r27(body, dt, &dc) == 0);
  assert(sj_bt_predict_unconstrained_body_r27(NULL, dt, &dc) == 0);
  assert(sj_bt_predict_unconstrained_body_r27(body, dt, NULL) == 0);
}

static void test_70a3_update_ent_pos_guard(void)
{
  uint8_t ent[0x200];
  uint32_t tags_no[3]  = { 0x10000001u, 0x20000002u, 0x40000004u };
  uint32_t tags_yes[3] = { 0x10000001u, 0x383225a1u, 0x40000004u };
  int dummy_child = 0;

  memset(ent, 0, sizeof(ent));
  *(const uint32_t **)(ent + 0x150) = tags_no;
  *(uint32_t *)(ent + 0x160) = 3u;

  /* Clean root entity, small move -> fast path! */
  assert(sj_em_update_pos_can_fast_r27(ent, 1u, 0.2f, 0.0f, -0.3f) == 1);
  assert(sj_em_update_pos_can_fast_r27(ent, 1u, 1.0f, 0.0f, 0.0f) == 1);

  /* dist_sq > 1.0f with wake enabled -> must fall back; with wake disabled -> fast! */
  assert(sj_em_update_pos_can_fast_r27(ent, 1u, 1.01f, 0.0f, 0.0f) == 0);
  assert(sj_em_update_pos_can_fast_r27(ent, 0u, 10.0f, 0.0f, 0.0f) == 1);
  assert(sj_em_update_pos_can_fast_r27(ent, 1u, NAN, 0.0f, 0.0f) == 0);

  /* Has children (+0x70 != +0x78) -> fall back. */
  *(void **)(ent + 0x70) = &dummy_child;
  *(void **)(ent + 0x78) = &dummy_child + 1;
  assert(sj_em_update_pos_can_fast_r27(ent, 1u, 0.1f, 0.0f, 0.0f) == 0);
  *(void **)(ent + 0x78) = &dummy_child;

  /* Has platform children (+0x90 != +0x98) -> fall back. */
  *(void **)(ent + 0x90) = &dummy_child;
  *(void **)(ent + 0x98) = &dummy_child + 1;
  assert(sj_em_update_pos_can_fast_r27(ent, 1u, 0.1f, 0.0f, 0.0f) == 0);
  *(void **)(ent + 0x98) = &dummy_child;

  /* Active map/ocean node (+0x1d0 != NULL && +0x1ac == 0) -> fall back; dormant (+0x1ac == 1) -> fast! */
  *(void **)(ent + 0x1d0) = &dummy_child;
  ent[0x1ac] = 0u;
  assert(sj_em_update_pos_can_fast_r27(ent, 1u, 0.1f, 0.0f, 0.0f) == 0);
  ent[0x1ac] = 1u;
  assert(sj_em_update_pos_can_fast_r27(ent, 1u, 0.1f, 0.0f, 0.0f) == 1);
  *(void **)(ent + 0x1d0) = NULL;

  /* Tag 0x383225a1 present -> must fall back. */
  *(const uint32_t **)(ent + 0x150) = tags_yes;
  assert(sj_em_update_pos_can_fast_r27(ent, 1u, 0.1f, 0.0f, 0.0f) == 0);
  assert(sj_em_update_pos_can_fast_r27(NULL, 1u, 0.1f, 0.0f, 0.0f) == 0);
}

static int ref_aabb_overlap_comiss_jb(const float amin[4], const float amax[4],
                                      const float bmin[4], const float bmax[4])
{
  /* Exact C equivalent of x86 `comiss bmin, amax; jb remove` (CF=1 on < or NaN). */
  int i;
  for (i = 0; i < 3; i++) {
    if (!(amax[i] >= bmin[i])) return 0;
    if (!(bmax[i] >= amin[i])) return 0;
  }
  return 1;
}

static void test_70a4_dbvt_sse2_and_idx(void)
{
  float a0[4] = { 0.0f, 0.0f, 0.0f, NAN };   /* W-lane NaN must be ignored! */
  float a1[4] = { 2.0f, 2.0f, 2.0f, -1e9f };
  float b0[4] = { 1.0f, 1.0f, 1.0f, 1e9f };
  float b1[4] = { 3.0f, 3.0f, 3.0f, NAN };
  int axis;
  uint32_t seed = 0x12345678u;
  int iter;

  /* Overlapping (even with NaN in W lane). */
  assert(sj_bt_dbvt_aabb_overlap_sse2_r27(a0, a1, b0, b1) == 1);

  /* Touching boundary (a_max == b_min) -> overlap (keep). */
  b0[0] = 2.0f;
  assert(sj_bt_dbvt_aabb_overlap_sse2_r27(a0, a1, b0, b1) == 1);
  /* Negative zero vs positive zero -> equal -> overlap (keep). */
  a1[0] = -0.0f; b0[0] = +0.0f; a0[0] = -1.0f; b1[0] = 1.0f;
  assert(sj_bt_dbvt_aabb_overlap_sse2_r27(a0, a1, b0, b1) == 1);

  /* Separated on each axis X, Y, Z. */
  for (axis = 0; axis < 3; axis++) {
    float t0[4] = { 0, 0, 0, 0 }, t1[4] = { 1, 1, 1, 0 };
    float u0[4] = { 0, 0, 0, 0 }, u1[4] = { 1, 1, 1, 0 };
    u0[axis] = 1.0001f; u1[axis] = 2.0f;
    assert(sj_bt_dbvt_aabb_overlap_sse2_r27(t0, t1, u0, u1) == 0);
    assert(sj_bt_dbvt_aabb_overlap_sse2_r27(u0, u1, t0, t1) == 0);
  }

  /* NaN in ANY X/Y/Z lane of any of the 4 vectors -> MUST return 0 (remove)! */
  for (axis = 0; axis < 3; axis++) {
    float t0[4] = { 0, 0, 0, 0 }, t1[4] = { 2, 2, 2, 0 };
    float u0[4] = { 1, 1, 1, 0 }, u1[4] = { 3, 3, 3, 0 };
    t0[axis] = NAN; assert(sj_bt_dbvt_aabb_overlap_sse2_r27(t0, t1, u0, u1) == 0); t0[axis] = 0;
    t1[axis] = NAN; assert(sj_bt_dbvt_aabb_overlap_sse2_r27(t0, t1, u0, u1) == 0); t1[axis] = 2;
    u0[axis] = NAN; assert(sj_bt_dbvt_aabb_overlap_sse2_r27(t0, t1, u0, u1) == 0); u0[axis] = 1;
    u1[axis] = NAN; assert(sj_bt_dbvt_aabb_overlap_sse2_r27(t0, t1, u0, u1) == 0); u1[axis] = 3;
  }

  /* 1,000 randomized tests vs scalar x86 reference. */
  for (iter = 0; iter < 1000; iter++) {
    float p0[4], p1[4], q0[4], q1[4];
    int k;
    for (k = 0; k < 4; k++) {
      seed = seed * 1664525u + 1013904223u;
      p0[k] = (float)((int32_t)(seed >> 16) - 32768) * 0.01f;
      seed = seed * 1664525u + 1013904223u;
      p1[k] = p0[k] + (float)(seed & 0xffu) * 0.1f;
      seed = seed * 1664525u + 1013904223u;
      q0[k] = (float)((int32_t)(seed >> 16) - 32768) * 0.01f;
      seed = seed * 1664525u + 1013904223u;
      q1[k] = q0[k] + (float)(seed & 0xffu) * 0.1f;
    }
    assert(sj_bt_dbvt_aabb_overlap_sse2_r27(p0, p1, q0, q1) ==
           ref_aabb_overlap_comiss_jb(p0, p1, q0, q1));
  }

  /* Branchless modular increment. */
  assert(sj_bt_dbvt_next_idx_r27(0, 5) == 1);
  assert(sj_bt_dbvt_next_idx_r27(3, 5) == 4);
  assert(sj_bt_dbvt_next_idx_r27(4, 5) == 0);
  assert(sj_bt_dbvt_next_idx_r27(0, 1) == 0);
  assert(sj_bt_dbvt_next_idx_r27(2, 0) == 0);
  assert(sj_bt_dbvt_next_idx_r27(2, -3) == 0);
}

static void test_70c_nv_spawn_kernels(void)
{
  void *q[6];
  void **q_end;
  int e1 = 1, e2 = 2, e3 = 3;

  assert(sj_nv_preflush_should_skip_cache_r27(0u, 0) == 1);
  assert(sj_nv_preflush_should_skip_cache_r27(0u, 1) == 0);
  assert(sj_nv_preflush_should_skip_cache_r27(1u, 0) == 0);
  assert(sj_nv_preflush_should_skip_cache_r27(1u, 1) == 0);

  q[0] = &e1; q[1] = &e2; q[2] = &e2; q[3] = &e3;
  q_end = &q[4];
  /* Non-matching tail -> 0 popped. */
  assert(sj_nv_pristine_tail_pop_r27(q, &q_end, &e2) == 0);
  assert(q_end == &q[4]);
  /* Single tail match -> 1 popped. */
  assert(sj_nv_pristine_tail_pop_r27(q, &q_end, &e3) == 1);
  assert(q_end == &q[3]);
  /* Duplicate tail matches -> 2 popped. */
  assert(sj_nv_pristine_tail_pop_r27(q, &q_end, &e2) == 2);
  assert(q_end == &q[1]);
  /* Last item popped -> empty queue. */
  assert(sj_nv_pristine_tail_pop_r27(q, &q_end, &e1) == 1);
  assert(q_end == &q[0]);
  /* Empty queue -> 0 popped. */
  assert(sj_nv_pristine_tail_pop_r27(q, &q_end, &e1) == 0);
  assert(sj_nv_pristine_tail_pop_r27(NULL, &q_end, &e1) == 0);
}

static void test_70d_luna_cached_mt_valid(void)
{
  int reg1 = 0, reg2 = 0, node = 0, str1 = 0, str2 = 0, mt1 = 0, mt2 = 0;

  /* Exact match -> 1. */
  assert(sj_luna_cached_mt_valid_r27(&reg1, &reg1, 63u, 63u, &node,
                                     &str1, &str1, 1, &mt1, &mt1) == 1);
  /* Registry pointer changed (new lua_State) -> 0. */
  assert(sj_luna_cached_mt_valid_r27(&reg2, &reg1, 63u, 63u, &node,
                                     &str1, &str1, 1, &mt1, &mt1) == 0);
  /* Registry rehashed (hmask changed) -> 0. */
  assert(sj_luna_cached_mt_valid_r27(&reg1, &reg1, 127u, 63u, &node,
                                     &str1, &str1, 1, &mt1, &mt1) == 0);
  /* Node key evicted/replaced -> 0. */
  assert(sj_luna_cached_mt_valid_r27(&reg1, &reg1, 63u, 63u, &node,
                                     &str2, &str1, 1, &mt1, &mt1) == 0);
  /* Node value cleared to nil (not a table) -> 0. */
  assert(sj_luna_cached_mt_valid_r27(&reg1, &reg1, 63u, 63u, &node,
                                     &str1, &str1, 0, &mt1, &mt1) == 0);
  /* Mod replaced metatable in registry -> 0. */
  assert(sj_luna_cached_mt_valid_r27(&reg1, &reg1, 63u, 63u, &node,
                                     &str1, &str1, 1, &mt2, &mt1) == 0);
  /* NULL cached node -> 0. */
  assert(sj_luna_cached_mt_valid_r27(&reg1, &reg1, 63u, 63u, NULL,
                                     &str1, &str1, 1, &mt1, &mt1) == 0);
}

static void test_70e_retire_guard_and_lua_close(void)
{
  int dummy = 0;
  uint32_t before, after;

  assert(sj_dir_ent_retire_is_nonreentrant_r27(NULL, NULL, NULL, NULL, NULL) == 1);
  assert(sj_dir_ent_retire_is_nonreentrant_r27(NULL, &dummy, &dummy, &dummy, &dummy) == 1);
  /* Has NetworkComponent -> MUST return 0 (re-enters Lua via 0xe4980->0x1a03a0). */
  assert(sj_dir_ent_retire_is_nonreentrant_r27(&dummy, NULL, NULL, NULL, NULL) == 0);
  /* Has children -> MUST return 0 (re-enters Lua via 0x1a26f0->0x1a03a0). */
  assert(sj_dir_ent_retire_is_nonreentrant_r27(NULL, &dummy, &dummy + 1, NULL, NULL) == 0);
  /* Has followers -> MUST return 0. */
  assert(sj_dir_ent_retire_is_nonreentrant_r27(NULL, NULL, NULL, &dummy, &dummy + 1) == 0);

  /* Verify lua_close invalidation hook increments cleanly. */
  before = sj_dst_opt_lua_close_reset_count();
  sj_dst_opt_on_lua_close(NULL);
  after = sj_dst_opt_lua_close_reset_count();
  assert(after == before + 1u);
}

int main(void)
{
  test_70a1_predict_unconstrained();
  test_70a3_update_ent_pos_guard();
  test_70a4_dbvt_sse2_and_idx();
  test_70c_nv_spawn_kernels();
  test_70d_luna_cached_mt_valid();
  test_70e_retire_guard_and_lua_close();
  printf("test_dst_opt_linux_r27: ALL PASSED\n");
  return 0;
}
