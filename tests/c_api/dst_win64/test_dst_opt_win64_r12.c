/*
** Host unit tests for Win64 DST Client Opt 7 (Bloom Occluder Culling),
** Opt 8 (GLES2 Uniform Value Cache, Hash-Slot Cache & fastanim_bones Trim),
** and Opt 9A (Bullet stepSimulation maxSubSteps cap).
*/

#define SJ_BULLET_ADJ_UNIT_TEST
#include "../../../dst/opt/sj_dst_opt_win64.c"

#include <assert.h>
#include <math.h>
#include <stdio.h>

static int approx_eq(float a, float b, float eps)
{
  float d = a - b;
  if (d < 0.0f) d = -d;
  return d <= eps;
}

static void test_opt7_bloom_cull(void)
{
  /* Row-major perspective PV looking down +Z:
     clip_x = x, clip_y = y, clip_z = z, clip_w = z.
     NDC = (x/z, y/z). */
  const float pv_persp[16] = {
    1.0f, 0.0f, 0.0f, 0.0f,
    0.0f, 1.0f, 0.0f, 0.0f,
    0.0f, 0.0f, 1.0f, 0.0f,
    0.0f, 0.0f, 1.0f, 0.0f
  };
  /* Orthographic PV: clip_w = 1.0, NDC = (x/10, y/10). */
  const float pv_ortho[16] = {
    0.1f, 0.0f, 0.0f, 0.0f,
    0.0f, 0.1f, 0.0f, 0.0f,
    0.0f, 0.0f, 0.1f, 0.0f,
    0.0f, 0.0f, 0.0f, 1.0f
  };
  SjBloomState st;
  SjBloomRect r;
  int i;

  /* 1. Reset state & Day (0 bloomers) */
  sj_bloom_reset(&st);
  assert(st.count == 0);
  assert(st.fullscreen == 0);
  assert(st.pv_valid == 0);
  assert(st.last_view_id == -1);

  /* 2. Perspective projection accuracy */
  assert(sj_bloom_project_aabb(pv_persp, -2.0f, -1.0f, 4.0f,
                                          2.0f,  3.0f, 8.0f, &r) == 1);
  /* minx = -2/4 = -0.5, maxx = 2/4 = 0.5, miny = -1/4 = -0.25, maxy = 3/4 = 0.75 */
  assert(approx_eq(r.minx, -0.5f, 1e-5f));
  assert(approx_eq(r.maxx,  0.5f, 1e-5f));
  assert(approx_eq(r.miny, -0.25f, 1e-5f));
  assert(approx_eq(r.maxy,  0.75f, 1e-5f));

  /* 3. Behind-camera corner (z <= 0.1) fails projection safely */
  assert(sj_bloom_project_aabb(pv_persp, -1.0f, -1.0f, 0.05f,
                                          1.0f,  1.0f, 5.0f, &r) == 0);
  assert(sj_bloom_project_aabb(pv_persp, -1.0f, -1.0f, -2.0f,
                                          1.0f,  1.0f, -1.0f, &r) == 0);

  /* 4. NaN corner fails projection safely */
  {
    float nan_v = 0.0f / 0.0f;
    assert(sj_bloom_project_aabb(pv_ortho, nan_v, 0.0f, 0.0f,
                                           1.0f,  1.0f, 1.0f, &r) == 0);
  }

  /* 5. Overlap tests with ortho projection */
  sj_bloom_add_world_aabb(&st, pv_ortho, 0.0f, 0.0f, 0.0f, 2.0f, 2.0f, 2.0f);
  assert(st.count == 1 && st.fullscreen == 0);

  /* Overlapping rect: [0.1, 0.1]..[0.5, 0.5] vs [0.0, 0.0]..[0.2, 0.2] */
  assert(sj_bloom_project_aabb(pv_ortho, 1.0f, 1.0f, 0.0f, 5.0f, 5.0f, 1.0f, &r) == 1);
  assert(sj_bloom_overlaps_any(&st, &r) == 1);

  /* Touching edge: [0.2, 0.2]..[0.4, 0.4] overlaps conservatively */
  assert(sj_bloom_project_aabb(pv_ortho, 2.0f, 2.0f, 0.0f, 4.0f, 4.0f, 1.0f, &r) == 1);
  assert(sj_bloom_overlaps_any(&st, &r) == 1);

  /* Disjoint in X */
  assert(sj_bloom_project_aabb(pv_ortho, 3.0f, 0.0f, 0.0f, 5.0f, 2.0f, 1.0f, &r) == 1);
  assert(sj_bloom_overlaps_any(&st, &r) == 0);

  /* Disjoint in Y */
  assert(sj_bloom_project_aabb(pv_ortho, 0.0f, -5.0f, 0.0f, 2.0f, -1.0f, 1.0f, &r) == 1);
  assert(sj_bloom_overlaps_any(&st, &r) == 0);

  /* 6. Bloomer behind camera promotes to fullscreen */
  sj_bloom_add_world_aabb(&st, pv_persp, -1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f);
  assert(st.fullscreen == 1);

  /* 7. Overflow beyond SJ_BLOOM_MAX_RECTS (64) promotes to fullscreen */
  sj_bloom_reset(&st);
  for (i = 0; i < SJ_BLOOM_MAX_RECTS; i++) {
    sj_bloom_add_world_aabb(&st, pv_ortho, (float)i, 0.0f, 0.0f,
                            (float)i + 0.5f, 0.5f, 0.5f);
  }
  assert(st.count == SJ_BLOOM_MAX_RECTS && st.fullscreen == 0);
  sj_bloom_add_world_aabb(&st, pv_ortho, 100.0f, 0.0f, 0.0f, 101.0f, 1.0f, 1.0f);
  assert(st.fullscreen == 1);

  /* 8. Conservative rotation-invariant scale helper */
  {
    const float ident[16] = {
      1,0,0,10, 0,1,0,20, 0,0,1,30, 0,0,0,1
    };
    const float rot90_scale3[16] = {
      0,0,3,0, 0,3,0,0, -3,0,0,0, 0,0,0,1
    };
    const float tiny[16] = {
      0.2f,0,0,0, 0,0.2f,0,0, 0,0,0.2f,0, 0,0,0,1
    };
    /* A-17: Row-major nonuniform scale S=diag(4,1,1) * R_y(45 deg) with large
       translation in [3, 7, 11]. Row 0 = [4*c, 0, 4*s] has L1 norm 8*c = 5.65685,
       whereas buggy column sums only gave 5*c = 3.53553 (under-sizing AABB!). */
    const float c45 = 0.70710678f;
    const float nonunif_rot[16] = {
      4.0f * c45, 0.0f,  4.0f * c45, 1000.0f,
      0.0f,       1.0f,  0.0f,       2000.0f,
      -c45,       0.0f,  c45,        3000.0f,
      0.0f,       0.0f,  0.0f,       1.0f
    };
    const float with_nan[16] = {
      0.0f / 0.0f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1
    };
    assert(approx_eq(sj_bloom_mat4_max_scale(ident), 1.0f, 1e-5f));
    assert(approx_eq(sj_bloom_mat4_max_scale(rot90_scale3), 3.0f, 1e-5f));
    assert(approx_eq(sj_bloom_mat4_max_scale(tiny), 1.0f, 1e-5f));
    assert(approx_eq(sj_bloom_mat4_max_scale(nonunif_rot), 8.0f * c45, 1e-4f));
    assert(approx_eq(sj_bloom_mat4_max_scale(with_nan), 1.0f, 1e-5f));
  }
}

static void test_opt8_uniform_cache_and_bones(void)
{
  static SjUniformValCache vc;
  static SjUniformSlotCache sc;
  const char *shader_a = "shaderA";
  const char *shader_b = "shaderB";
  const char *defs_a   = "defsA";
  const char *defs_b   = "defsB";
  float v1[4] = { 1.0f, 0.5f, 0.25f, 1.0f };
  float v2[4] = { 1.0f, 0.5f, 0.25f, 0.5f };
  float m4[16] = {
    1,2,3,4, 5,6,7,8, 9,10,11,12, 13,14,15,16
  };
  float pos_zero = +0.0f;
  float neg_zero = -0.0f;
  uint32_t slot = 0;
  uint32_t i;

  memset(&vc, 0, sizeof(vc));
  memset(&sc, 0, sizeof(sc));

  /* 1. Basic miss -> hit -> change miss -> hit */
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 3, 4, v1, 16, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 3, 4, v1, 16, 0) == 1);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 3, 4, v2, 16, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 3, 4, v2, 16, 0) == 1);

  /* 2. Program invalidation: different gl_prog with same gl_loc misses independently */
  assert(sj_uc_val_check_and_update(&vc, shader_b, defs_b, 11, 3, 4, v2, 16, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_b, defs_b, 11, 3, 4, v2, 16, 0) == 1);
  /* Program 10 still cached! */
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 3, 4, v2, 16, 0) == 1);

  /* 3. Recycled gl_prog with different shader pointer invalidates in-place */
  assert(sj_uc_val_check_and_update(&vc, shader_b, defs_b, 10, 3, 4, v2, 16, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_b, defs_b, 10, 3, 4, v2, 16, 0) == 1);
  /* Old shader_a on prog 10 must now miss! */
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 3, 4, v2, 16, 0) == 0);

  /* 4. force_upload (first apply of new/reloaded binding) always misses */
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 3, 4, v2, 16, 1) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 3, 4, v2, 16, 0) == 1);

  /* 5. Bit-exact -0.0f vs +0.0f */
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 7, 1, &pos_zero, 4, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 7, 1, &pos_zero, 4, 0) == 1);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 7, 1, &neg_zero, 4, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 7, 1, &neg_zero, 4, 0) == 1);

  /* 6. 64-byte mat4 cached; >64B or invalid prog/loc never cached */
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 9, 20, m4, 64, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 9, 20, m4, 64, 0) == 1);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 0,  9, 20, m4, 64, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, -1, 20, m4, 64, 0) == 0);
  assert(sj_uc_val_check_and_update(&vc, shader_a, defs_a, 10, 9, 4, m4, 80, 0) == 0);

  /* 7. Hash-slot cache insert, hit, table growth, and table invalidation */
  sj_uc_slot_validate_table(&sc, (const void *)0x1000, 128);
  for (i = 0; i < 64; i++) {
    uint32_t h = 0x9e3779b9U * (i + 1U);
    assert(sj_uc_slot_lookup(&sc, h, 128, &slot) == 0);
    sj_uc_slot_insert(&sc, h, i);
  }
  /* Growth preserves cache */
  sj_uc_slot_validate_table(&sc, (const void *)0x1000, 200);
  for (i = 0; i < 64; i++) {
    uint32_t h = 0x9e3779b9U * (i + 1U);
    assert(sj_uc_slot_lookup(&sc, h, 200, &slot) == 1);
    assert(slot == i);
  }
  /* Out-of-bounds slot_idx is rejected */
  assert(sj_uc_slot_lookup(&sc, 0x9e3779b9U * 64U, 10, &slot) == 0);
  /* Table shrink invalidates */
  sj_uc_slot_validate_table(&sc, (const void *)0x1000, 50);
  assert(sj_uc_slot_lookup(&sc, 0x9e3779b9U, 50, &slot) == 0);
  /* Table pointer change invalidates */
  sj_uc_slot_insert(&sc, 0x12345678U, 5);
  assert(sj_uc_slot_lookup(&sc, 0x12345678U, 50, &slot) == 1 && slot == 5);
  sj_uc_slot_validate_table(&sc, (const void *)0x2000, 50);
  assert(sj_uc_slot_lookup(&sc, 0x12345678U, 50, &slot) == 0);

  /* 8. fastanim_bones active count clamping */
  assert(sj_fastanim_bone_vec4_count_from_n(0) == 2);
  assert(sj_fastanim_bone_vec4_count_from_n(1) == 2);
  assert(sj_fastanim_bone_vec4_count_from_n(5) == 10);
  assert(sj_fastanim_bone_vec4_count_from_n(31) == 62);
  assert(sj_fastanim_bone_vec4_count_from_n(32) == 64);
  assert(sj_fastanim_bone_vec4_count_from_n(128) == 64);
  assert(sj_fastanim_trim_count(64, 0) == 64);
  assert(sj_fastanim_trim_count(64, 2) == 2);
  assert(sj_fastanim_trim_count(64, 14) == 14);
  assert(sj_fastanim_trim_count(64, 64) == 64);
  assert(sj_fastanim_trim_count(4, 10) == 4);
}

static void test_opt9a_bt_substeps(void)
{
  float lt = 0.05f;
  float fixed60 = 1.0f / 60.0f;

  /* Client 60Hz world: maxSubSteps=10 -> clamped to 1, local_time clamped to fixed60 */
  assert(sj_bt_clamp_step_params(10, fixed60, 1, &lt) == 1);
  assert(approx_eq(lt, fixed60, 1e-6f));

  /* local_time already below fixed60 stays unchanged */
  lt = 0.005f;
  assert(sj_bt_clamp_step_params(4, fixed60, 1, &lt) == 1);
  assert(approx_eq(lt, 0.005f, 1e-6f));

  /* Custom cap = 2: preserves 1.5*fixed60 and clamps excessive lt to 2*fixed60 */
  lt = 1.5f * fixed60;
  assert(sj_bt_clamp_step_params(10, fixed60, 2, &lt) == 2);
  assert(approx_eq(lt, 1.5f * fixed60, 1e-6f));
  lt = 0.1f;
  assert(sj_bt_clamp_step_params(10, fixed60, 2, &lt) == 2);
  assert(approx_eq(lt, 2.0f * fixed60, 1e-6f));

  /* Effective cap on client: default uncapped (0), explicit override respected */
  assert(sj_bt_effective_substep_cap(1, 0, 1) == 0);
  assert(sj_bt_effective_substep_cap(1, 0, 0) == 0);
  assert(sj_bt_effective_substep_cap(1, 1, 1) == 1);
  assert(sj_bt_effective_substep_cap(2, 1, 1) == 2);
  assert(sj_bt_effective_substep_cap(0, 1, 1) == 0);

  /* A-11: Aligned with sj_srv_bt_clamp_step_params (no >=4 or <0.02s gate). */
  lt = 0.1f;
  assert(sj_bt_clamp_step_params(3, fixed60, 1, &lt) == 1);
  assert(approx_eq(lt, fixed60, 1e-6f));
  lt = 0.1f;
  assert(sj_bt_clamp_step_params(10, 1.0f / 30.0f, 1, &lt) == 1);
  assert(approx_eq(lt, 1.0f / 30.0f, 1e-6f));
  lt = 0.1f;
  assert(sj_bt_clamp_step_params(10, 0.0f, 1, &lt) == 1);
  assert(approx_eq(lt, 0.1f, 1e-6f));

  /* Resolve policy (mirrors sj_srv_bt_resolve_step_params):
     - Client default (cap_explicit=0): uncapped.
     - Client explicit override: clamped to cap.
     - Server 60Hz default (cap_explicit=0): floored to eff_cap >= 2.
     - Server 30Hz default (cap_explicit=0): clamped to cap (1).
     - Server explicit override (cap_explicit=1): clamped to exact cap (1). */
  lt = 0.1f;
  assert(sj_bt_resolve_step_params(1, 4, fixed60, 1, 0, &lt) == 4);
  assert(approx_eq(lt, 0.1f, 1e-6f));
  assert(sj_bt_resolve_step_params(1, 4, fixed60, 1, 1, &lt) == 1);
  assert(approx_eq(lt, fixed60, 1e-6f));
  lt = 0.1f;
  assert(sj_bt_resolve_step_params(0, 4, fixed60, 1, 0, &lt) == 2);
  assert(approx_eq(lt, 2.0f * fixed60, 1e-6f));
  lt = 0.1f;
  assert(sj_bt_resolve_step_params(0, 4, 1.0f / 30.0f, 1, 0, &lt) == 1);
  assert(approx_eq(lt, 1.0f / 30.0f, 1e-6f));
  lt = 0.1f;
  assert(sj_bt_resolve_step_params(0, 4, fixed60, 1, 1, &lt) == 1);
  assert(approx_eq(lt, fixed60, 1e-6f));

  /* Disabled (cap=0) left untouched */
  lt = 0.1f;
  assert(sj_bt_clamp_step_params(10, fixed60, 0, &lt) == 10);
  assert(approx_eq(lt, 0.1f, 1e-6f));
}

int main(void)
{
  test_opt7_bloom_cull();
  test_opt8_uniform_cache_and_bones();
  test_opt9a_bt_substeps();
  printf("test_dst_opt_win64_r12: ALL PASSED\n");
  return 0;
}
