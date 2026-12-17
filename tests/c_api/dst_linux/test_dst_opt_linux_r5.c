/*
** Standalone host C unit tests for StarveJIT Linux Server Engine Optimizations
** Round 5 (Opts 20-24):
**   - Opt 20C: Lua-only OnEntityWake FIFO burst pacing (SjWakeFifo)
**   - Opt 21A/B: Analytical Capsule/Sphere vs Capsule/Sphere & StaticPlane
**   - Opt 21C/D: SSE2 AABB overlap/containment & Capsule/TriMesh getAabb
**   - Opt 22: Closed-form cTransform T*S*R_y + Inverse & SSE2 Matrix4x4::Inverse
**   - Opt 23: SSE2 cTagSet::HasTag & 64-bit RakNet::BitStream::WriteBits
*/

#define _GNU_SOURCE
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sj_dst_opt_linux.h"

static uint32_t g_rng = 0x12345678u;

static uint32_t xorshift32(void)
{
  uint32_t x = g_rng;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  g_rng = x;
  return x;
}

static float randf_range(float lo, float hi)
{
  float u = (float)(xorshift32() & 0x00ffffffu) / (float)0x01000000u;
  return lo + u * (hi - lo);
}

static void random_unit_vec3(float out[3])
{
  for (;;) {
    float x = randf_range(-1.0f, 1.0f);
    float y = randf_range(-1.0f, 1.0f);
    float z = randf_range(-1.0f, 1.0f);
    float l2 = x*x + y*y + z*z;
    if (l2 > 0.05f && l2 <= 1.0f) {
      float inv = 1.0f / sqrtf(l2);
      out[0] = x * inv;
      out[1] = y * inv;
      out[2] = z * inv;
      return;
    }
  }
}

static void random_bt_transform(float tr[16])
{
  float ax[3], ay[3], az[3];
  float dot, inv;
  random_unit_vec3(ax);
  random_unit_vec3(ay);
  dot = ax[0]*ay[0] + ax[1]*ay[1] + ax[2]*ay[2];
  ay[0] -= dot * ax[0];
  ay[1] -= dot * ax[1];
  ay[2] -= dot * ax[2];
  inv = 1.0f / sqrtf(ay[0]*ay[0] + ay[1]*ay[1] + ay[2]*ay[2]);
  ay[0] *= inv; ay[1] *= inv; ay[2] *= inv;
  az[0] = ax[1]*ay[2] - ax[2]*ay[1];
  az[1] = ax[2]*ay[0] - ax[0]*ay[2];
  az[2] = ax[0]*ay[1] - ax[1]*ay[0];

  tr[0] = ax[0]; tr[1] = ay[0]; tr[2]  = az[0]; tr[3]  = 0.0f;
  tr[4] = ax[1]; tr[5] = ay[1]; tr[6]  = az[1]; tr[7]  = 0.0f;
  tr[8] = ax[2]; tr[9] = ay[2]; tr[10] = az[2]; tr[11] = 0.0f;
  tr[12] = randf_range(-50.0f, 50.0f);
  tr[13] = randf_range(-50.0f, 50.0f);
  tr[14] = randf_range(-50.0f, 50.0f);
  tr[15] = 0.0f;
}

/* =========================================================================
** Test 1: Opt 20C — SjWakeFifo Dedup, Sleep-Cancel, Exempt Tags & 16-Frame Drain
** ========================================================================= */
static void test_opt20c_wake_pacer(void)
{
  SjWakeFifo q;
  int dummy_sim1 = 1, dummy_sim2 = 2;
  uint32_t i, g;
  int fired[1060];
  int total_fired = 0;
  int drain_frames = 0;

  sj_wake_fifo_init(&q, 64);

  /* 1. World-gen / non-playing never defers or enqueues */
  for (i = 0; i < 200; i++) {
    assert(sj_wake_fifo_on_wake(&q, &dummy_sim1, 100001u + i, 0, 0) == 0);
  }
  assert(q.map_size == 0);
  assert(q.wakes_this_frame == 0);

  /* 2. Sentinel GUIDs (0, 0xffffffff) safely fall back to synchronous */
  q.wakes_this_frame = 64;
  assert(sj_wake_fifo_on_wake(&q, &dummy_sim1, 0u, 1, 0) == 0);
  assert(sj_wake_fifo_on_wake(&q, &dummy_sim1, 0xffffffffu, 1, 0) == 0);
  assert(q.map_size == 0);

  /* 3. Frame 0: Burst wake of 1,060 entities (GUIDs 100001..101060) */
  memset(fired, 0, sizeof(fired));
  sj_wake_fifo_on_frame_begin(&q, &dummy_sim1);
  assert(q.wakes_this_frame == 0);

  for (i = 0; i < 1060; i++) {
    uint32_t guid = 100001u + i;
    int defer = sj_wake_fifo_on_wake(&q, &dummy_sim1, guid, 1, 0);
    if (i < 64) {
      assert(defer == 0);
      fired[i]++;
      total_fired++;
    } else {
      assert(defer == 1);
      assert(sj_wake_fifo_contains(&q, guid) == 1);
    }
  }
  assert(total_fired == 64);
  assert(q.wakes_this_frame == 64);
  assert(q.map_size == 996u);

  /* 4. Dedup: re-waking already-queued GUIDs does not increase size or double-enqueue */
  for (i = 64; i < 200; i++) {
    assert(sj_wake_fifo_on_wake(&q, &dummy_sim1, 100001u + i, 1, 0) == 1);
  }
  assert(q.map_size == 996u);

  /* 5. Exempt tags run synchronously even when budget is spent, and cancel if queued */
  assert(sj_wake_fifo_on_wake(&q, &dummy_sim1, 200001u, 1, 1) == 0);
  assert(q.map_size == 996u);
  assert(q.wakes_this_frame == 64);
  /* Entity 100100 (index 99) wakes with exempt tag -> removed from FIFO & fires immediately */
  assert(sj_wake_fifo_contains(&q, 100100u) == 1);
  assert(sj_wake_fifo_on_wake(&q, &dummy_sim1, 100100u, 1, 1) == 0);
  assert(sj_wake_fifo_contains(&q, 100100u) == 0);
  assert(q.map_size == 995u);
  fired[99]++;
  total_fired++;

  /* 6. Sleep-cancel: entities 100101..100110 (indices 100..109) go back to sleep */
  for (i = 100; i < 110; i++) {
    assert(sj_wake_fifo_cancel(&q, 100001u + i) == 1);
    assert(sj_wake_fifo_contains(&q, 100001u + i) == 0);
    assert(sj_wake_fifo_cancel(&q, 100001u + i) == 0); /* idempotent */
  }
  assert(q.map_size == 985u);

  /* 7. Cancel + re-push generation check: entity 100105 (index 104) wakes again ->
        must appear ONCE at the tail (stale earlier ring entry skipped!) */
  assert(sj_wake_fifo_on_wake(&q, &dummy_sim1, 100105u, 1, 0) == 1);
  assert(sj_wake_fifo_contains(&q, 100105u) == 1);
  assert(q.map_size == 986u);

  /* 8. Multi-frame 60Hz budget drain: 986 queued / 64 per frame = 16 frames */
  {
    uint32_t last_popped = 0;
    while (q.map_size > 0) {
      int popped_this_frame = 0;
      sj_wake_fifo_on_frame_begin(&q, &dummy_sim1);
      assert(q.wakes_this_frame == 0);
      drain_frames++;
      while (q.wakes_this_frame < q.budget && sj_wake_fifo_pop(&q, &g)) {
        uint32_t idx = g - 100001u;
        assert(idx < 1060u);
        /* Cancelled entities (100..109 except re-pushed 104) must NEVER fire */
        if (idx >= 100u && idx < 110u)
          assert(idx == 104u);
        assert(fired[idx] == 0); /* zero double-fires */
        fired[idx]++;
        total_fired++;
        q.wakes_this_frame++;
        popped_this_frame++;
        last_popped = g;
      }
      assert(popped_this_frame > 0 && popped_this_frame <= 64);
    }
    /* Re-pushed 100105 must have been popped LAST (FIFO tail) */
    assert(last_popped == 100105u);
  }
  assert(drain_frames == 16);
  assert(total_fired == 1060 - 9); /* 9 permanently cancelled */
  assert(q.map_size == 0);
  assert(sj_wake_fifo_pop(&q, &g) == 0);

  for (i = 0; i < 1060; i++) {
    if (i >= 100 && i < 110 && i != 104)
      assert(fired[i] == 0);
    else
      assert(fired[i] == 1);
  }

  /* 9. Churn stress: 2,500 push/cancel cycles test ring compaction & tombstone cleanup */
  sj_wake_fifo_on_frame_begin(&q, &dummy_sim1);
  q.wakes_this_frame = q.budget;
  for (i = 0; i < 2500; i++) {
    uint32_t guid = 300000u + i;
    assert(sj_wake_fifo_on_wake(&q, &dummy_sim1, guid, 1, 0) == 1);
    if (i >= 10) {
      assert(sj_wake_fifo_cancel(&q, 300000u + (i - 10u)) == 1);
    }
  }
  assert(q.map_size == 10u);
  for (i = 2490; i < 2500; i++) {
    assert(sj_wake_fifo_pop(&q, &g) == 1);
    assert(g == 300000u + i);
  }
  assert(q.map_size == 0);
  assert(sj_wake_fifo_pop(&q, &g) == 0);

  /* 10. Clear/reset & simulation instance switch drop stale entries cleanly */
  q.wakes_this_frame = q.budget;
  for (i = 0; i < 100; i++)
    assert(sj_wake_fifo_on_wake(&q, &dummy_sim1, 400000u + i, 1, 0) == 1);
  assert(q.map_size == 100u);
  sj_wake_fifo_clear(&q);
  assert(q.map_size == 0);
  assert(sj_wake_fifo_pop(&q, &g) == 0);

  q.wakes_this_frame = q.budget;
  for (i = 0; i < 50; i++)
    assert(sj_wake_fifo_on_wake(&q, &dummy_sim1, 500000u + i, 1, 0) == 1);
  assert(q.map_size == 50u);
  sj_wake_fifo_on_frame_begin(&q, &dummy_sim2);
  assert(q.map_size == 0);
  assert(q.wakes_this_frame == 0);

  sj_wake_fifo_free(&q);
  printf("[PASS] Opt 20C: SjWakeFifo (1060-entity 16-frame drain, dedup, sleep-cancel, churn, clear)\n");
}

/* =========================================================================
** Test 2: Opt 21A — Analytical Capsule/Sphere vs Capsule/Sphere
** ========================================================================= */
static void ref_capsule_capsule_dist(const float c0[3], const float u0[3], float h0, float r0,
                                     const float c1[3], const float u1[3], float h1, float r1,
                                     float *out_depth)
{
  /* Fine 400x400 grid + local refinement for ground-truth closest distance. */
  const int N = (h0 > 0.0f) ? 400 : 1;
  const int M = (h1 > 0.0f) ? 400 : 1;
  double best_d2 = 1e30;
  double best_s = 0.0, best_t = 0.0;
  int i, j;

  for (i = 0; i < N; i++) {
    double s = (N > 1) ? (-h0 + (2.0 * h0 * i) / (N - 1)) : 0.0;
    double x0 = c0[0] + s * u0[0];
    double y0 = c0[1] + s * u0[1];
    double z0 = c0[2] + s * u0[2];
    for (j = 0; j < M; j++) {
      double t = (M > 1) ? (-h1 + (2.0 * h1 * j) / (M - 1)) : 0.0;
      double dx = x0 - (c1[0] + t * u1[0]);
      double dy = y0 - (c1[1] + t * u1[1]);
      double dz = z0 - (c1[2] + t * u1[2]);
      double d2 = dx*dx + dy*dy + dz*dz;
      if (d2 < best_d2) {
        best_d2 = d2;
        best_s = s;
        best_t = t;
      }
    }
  }
  /* Local refinement around (best_s, best_t) */
  if (N > 1 || M > 1) {
    double ds = (N > 1) ? (2.0 * h0 / (N - 1)) : 0.0;
    double dt = (M > 1) ? (2.0 * h1 / (M - 1)) : 0.0;
    int iter;
    for (iter = 0; iter < 3; iter++) {
      double s0 = best_s, t0 = best_t;
      for (i = -10; i <= 10; i++) {
        double s = s0 + (ds * i) / 10.0;
        if (s < -h0) s = -h0;
        if (s > h0) s = h0;
        for (j = -10; j <= 10; j++) {
          double t = t0 + (dt * j) / 10.0;
          if (t < -h1) t = -h1;
          if (t > h1) t = h1;
          double dx = (c0[0] + s * u0[0]) - (c1[0] + t * u1[0]);
          double dy = (c0[1] + s * u0[1]) - (c1[1] + t * u1[1]);
          double dz = (c0[2] + s * u0[2]) - (c1[2] + t * u1[2]);
          double d2 = dx*dx + dy*dy + dz*dz;
          if (d2 < best_d2) {
            best_d2 = d2;
            best_s = s;
            best_t = t;
          }
        }
      }
      ds *= 0.1;
      dt *= 0.1;
    }
  }
  *out_depth = (float)(sqrt(best_d2) - (double)r0 - (double)r1);
}

static void test_opt21a_capsule_capsule(void)
{
  float n[3], p[3], depth, ref_depth;
  const float uy[3] = { 0.0f, 1.0f, 0.0f };
  int k;

  /* 1. Sphere-Sphere penetrating */
  {
    const float c0[3] = { 1.0f, 0.0f, 0.0f };
    const float c1[3] = { 0.0f, 0.0f, 0.0f };
    sj_bt_capsule_capsule_contact(c0, uy, 0.0f, 0.6f, c1, uy, 0.0f, 0.6f, n, p, &depth);
    assert(fabsf(depth - (-0.2f)) < 1e-5f);
    assert(fabsf(n[0] - 1.0f) < 1e-5f && fabsf(n[1]) < 1e-5f && fabsf(n[2]) < 1e-5f);
    assert(fabsf(p[0] - 0.6f) < 1e-5f);
  }

  /* 2. Coincident centers -> normal = (1,0,0), depth = -(r0+r1) */
  {
    const float c0[3] = { 2.0f, 3.0f, 4.0f };
    sj_bt_capsule_capsule_contact(c0, uy, 1.0f, 0.5f, c0, uy, 1.0f, 0.4f, n, p, &depth);
    assert(fabsf(depth - (-0.9f)) < 1e-5f);
    assert(fabsf(n[0] - 1.0f) < 1e-5f && fabsf(n[1]) < 1e-5f && fabsf(n[2]) < 1e-5f);
    assert(fabsf(p[0] - 2.4f) < 1e-5f);
  }

  /* 3. Vertical parallel capsules: side-by-side & stacked vertically */
  {
    const float c0[3] = { 0.0f, 0.0f, 0.0f };
    const float c1[3] = { 0.0f, 3.5f, 0.0f };
    sj_bt_capsule_capsule_contact(c0, uy, 1.0f, 0.5f, c1, uy, 1.0f, 0.5f, n, p, &depth);
    /* Top of c0 is y=1, bottom of c1 is y=2.5 -> seg dist 1.5, depth = 0.5, normal (0,-1,0) */
    assert(fabsf(depth - 0.5f) < 1e-5f);
    assert(fabsf(n[0]) < 1e-5f && fabsf(n[1] - (-1.0f)) < 1e-5f && fabsf(n[2]) < 1e-5f);
    assert(fabsf(p[1] - 2.0f) < 1e-5f);
  }

  /* 4. 200 random 3D pairs: capsule-capsule, capsule-sphere, sphere-capsule, parallel-tilted */
  for (k = 0; k < 200; k++) {
    float c0[3], c1[3], u0[3], u1[3];
    float h0, h1, r0, r1, nlen;
    c0[0] = randf_range(-4.0f, 4.0f); c0[1] = randf_range(-4.0f, 4.0f); c0[2] = randf_range(-4.0f, 4.0f);
    c1[0] = randf_range(-4.0f, 4.0f); c1[1] = randf_range(-4.0f, 4.0f); c1[2] = randf_range(-4.0f, 4.0f);
    random_unit_vec3(u0);
    if (k % 5 == 0) {
      /* Nearly parallel tilted */
      u1[0] = u0[0]; u1[1] = u0[1]; u1[2] = u0[2];
    } else if (k % 5 == 1) {
      /* Vertical parallel */
      u0[0] = 0.0f; u0[1] = 1.0f; u0[2] = 0.0f;
      u1[0] = 0.0f; u1[1] = 1.0f; u1[2] = 0.0f;
    } else {
      random_unit_vec3(u1);
    }
    h0 = (k % 7 == 0) ? 0.0f : randf_range(0.2f, 2.0f);
    h1 = (k % 7 == 1) ? 0.0f : randf_range(0.2f, 2.0f);
    r0 = randf_range(0.2f, 1.5f);
    r1 = randf_range(0.2f, 1.5f);

    sj_bt_capsule_capsule_contact(c0, u0, h0, r0, c1, u1, h1, r1, n, p, &depth);
    ref_capsule_capsule_dist(c0, u0, h0, r0, c1, u1, h1, r1, &ref_depth);
    assert(fabsf(depth - ref_depth) < 1e-3f);
    nlen = sqrtf(n[0]*n[0] + n[1]*n[1] + n[2]*n[2]);
    assert(fabsf(nlen - 1.0f) < 1e-5f);
  }

  printf("[PASS] Opt 21A: Analytical Capsule/Sphere vs Capsule/Sphere (200 random 3D + edge cases)\n");
}

/* =========================================================================
** Test 3: Opt 21B — Analytical Capsule/Sphere vs StaticPlane
** ========================================================================= */
static void test_opt21b_capsule_plane(void)
{
  int k;
  for (k = 0; k < 100; k++) {
    float c[3], u[3], pn[3], pd, h, r;
    float n0[3], p0[3], d0, n1[3], p1[3], d1;
    c[0] = randf_range(-5.0f, 5.0f); c[1] = randf_range(-5.0f, 5.0f); c[2] = randf_range(-5.0f, 5.0f);
    random_unit_vec3(u);
    if (k < 20) {
      pn[0] = 0.0f; pn[1] = 1.0f; pn[2] = 0.0f;
      pd = 0.0f;
    } else {
      random_unit_vec3(pn);
      pd = randf_range(-3.0f, 3.0f);
    }
    h = (k % 4 == 0) ? 0.0f : randf_range(0.2f, 2.0f);
    r = randf_range(0.1f, 1.5f);

    sj_bt_capsule_plane_contact(c, u, h, r, pn, pd, 0, n0, p0, &d0);
    sj_bt_capsule_plane_contact(c, u, h, r, pn, pd, 1, n1, p1, &d1);

    /* Same depth, opposite normals */
    assert(fabsf(d0 - d1) < 1e-5f);
    assert(fabsf(n0[0] + n1[0]) < 1e-5f);
    assert(fabsf(n0[1] + n1[1]) < 1e-5f);
    assert(fabsf(n0[2] + n1[2]) < 1e-5f);

    /* p0 lies on the plane: dot(p0, pn) == pd */
    float p0_plane = p0[0]*pn[0] + p0[1]*pn[1] + p0[2]*pn[2];
    assert(fabsf(p0_plane - pd) < 1e-4f);

    /* Bullet invariant: pointOnA = pointOnB + normalOnB * depth -> p0 + n0 * d0 == p1 */
    assert(fabsf((p0[0] + n0[0]*d0) - p1[0]) < 1e-4f);
    assert(fabsf((p0[1] + n0[1]*d0) - p1[1]) < 1e-4f);
    assert(fabsf((p0[2] + n0[2]*d0) - p1[2]) < 1e-4f);

    /* Verify depth matches min signed distance of both endpoints minus radius */
    float e_plus = (c[0]+h*u[0])*pn[0] + (c[1]+h*u[1])*pn[1] + (c[2]+h*u[2])*pn[2] - pd - r;
    float e_minus = (c[0]-h*u[0])*pn[0] + (c[1]-h*u[1])*pn[1] + (c[2]-h*u[2])*pn[2] - pd - r;
    float expected_d = (e_plus < e_minus) ? e_plus : e_minus;
    assert(fabsf(d0 - expected_d) < 1e-4f);
  }
  printf("[PASS] Opt 21B: Analytical Capsule/Sphere vs StaticPlane (100 poses, swapped & unswapped)\n");
}

/* =========================================================================
** Test 4: Opt 21C/D — SSE2 AABB Overlap/Contains + Capsule/TriMesh getAabb
** ========================================================================= */
static void test_opt21cd_aabb(void)
{
  int k, up, i;

  /* AABB overlap & containment vs scalar + NaN safety */
  for (k = 0; k < 500; k++) {
    float mn0[4], mx0[4], mn1[4], mx1[4];
    for (i = 0; i < 3; i++) {
      float a = randf_range(-10.0f, 10.0f);
      float b = randf_range(-10.0f, 10.0f);
      mn0[i] = (a < b) ? a : b;
      mx0[i] = (a < b) ? b : a;
      a = randf_range(-10.0f, 10.0f);
      b = randf_range(-10.0f, 10.0f);
      mn1[i] = (a < b) ? a : b;
      mx1[i] = (a < b) ? b : a;
    }
    mn0[3] = 123.0f; mx0[3] = -456.0f; /* garbage in w lane must be ignored! */
    mn1[3] = -999.0f; mx1[3] = 777.0f;

    int ref_ov = (mn0[0] <= mx1[0] && mn1[0] <= mx0[0] &&
                  mn0[1] <= mx1[1] && mn1[1] <= mx0[1] &&
                  mn0[2] <= mx1[2] && mn1[2] <= mx0[2]);
    int ref_ct = (mn0[0] <= mn1[0] && mx1[0] <= mx0[0] &&
                  mn0[1] <= mn1[1] && mx1[1] <= mx0[1] &&
                  mn0[2] <= mn1[2] && mx1[2] <= mx0[2]);
    assert(sj_bt_aabb_overlap_sse2(mn0, mx0, mn1, mx1) == ref_ov);
    assert(sj_bt_aabb_contains_sse2(mn0, mx0, mn1, mx1) == ref_ct);
  }
  {
    float nan_v = strtof("NAN", NULL);
    float mn0[4] = { 0, 0, 0, 0 }, mx0[4] = { 1, 1, 1, 0 };
    float mn1[4] = { nan_v, 0, 0, 0 }, mx1[4] = { 1, 1, 1, 0 };
    assert(sj_bt_aabb_overlap_sse2(mn0, mx0, mn1, mx1) == 0);
    assert(sj_bt_aabb_contains_sse2(mn0, mx0, mn1, mx1) == 0);
  }

  /* Capsule getAabb vs exact scalar reference */
  for (up = 0; up < 3; up++) {
    for (k = 0; k < 50; k++) {
      float dims[3] = { randf_range(0.1f, 3.0f), randf_range(0.1f, 3.0f), randf_range(0.1f, 3.0f) };
      float margin = randf_range(0.0f, 0.2f);
      float tr[16], mn[4], mx[4];
      int rad_axis = (up + 2) % 3;
      float he[3] = { dims[rad_axis], dims[rad_axis], dims[rad_axis] };
      he[up] += dims[up];
      he[0] += margin; he[1] += margin; he[2] += margin;
      random_bt_transform(tr);
      sj_bt_capsule_get_aabb_raw(dims, up, margin, tr, mn, mx);
      for (i = 0; i < 3; i++) {
        float ext = fabsf(tr[i*4+0])*he[0] + fabsf(tr[i*4+1])*he[1] + fabsf(tr[i*4+2])*he[2];
        float rmn = tr[12+i] - ext;
        float rmx = tr[12+i] + ext;
        assert(fabsf(mn[i] - rmn) < 1e-4f);
        assert(fabsf(mx[i] - rmx) < 1e-4f);
      }
      assert(mn[3] == 0.0f && mx[3] == 0.0f);
    }
  }

  /* TriMesh getAabb vs exact scalar reference */
  for (k = 0; k < 100; k++) {
    float lmin[3], lmax[3], tr[16], mn[4], mx[4];
    float margin = randf_range(0.0f, 0.2f);
    for (i = 0; i < 3; i++) {
      lmin[i] = randf_range(-20.0f, 0.0f);
      lmax[i] = randf_range(0.1f, 20.0f);
    }
    random_bt_transform(tr);
    sj_bt_trimesh_get_aabb_raw(lmin, lmax, margin, tr, mn, mx);
    float lc[3] = { 0.5f*(lmax[0]+lmin[0]), 0.5f*(lmax[1]+lmin[1]), 0.5f*(lmax[2]+lmin[2]) };
    float he[3] = { 0.5f*(lmax[0]-lmin[0])+margin, 0.5f*(lmax[1]-lmin[1])+margin, 0.5f*(lmax[2]-lmin[2])+margin };
    for (i = 0; i < 3; i++) {
      float ctr = tr[i*4+0]*lc[0] + tr[i*4+1]*lc[1] + tr[i*4+2]*lc[2] + tr[12+i];
      float ext = fabsf(tr[i*4+0])*he[0] + fabsf(tr[i*4+1])*he[1] + fabsf(tr[i*4+2])*he[2];
      assert(fabsf(mn[i] - (ctr - ext)) < 1e-3f);
      assert(fabsf(mx[i] - (ctr + ext)) < 1e-3f);
    }
    assert(mn[3] == 0.0f && mx[3] == 0.0f);
  }

  printf("[PASS] Opt 21C/D: SSE2 AABB overlap/contains & Capsule/TriMesh getAabb\n");
}

/* =========================================================================
** Test 5: Opt 22 — cTransform Closed-Form T*S*R_y & SSE2 Matrix4x4::Inverse
** ========================================================================= */
static int ref_mat4_inv_f64(double out[16], const float in_f[16])
{
  double a[4][8];
  int i, j, col, piv;
  for (i = 0; i < 4; i++) {
    for (j = 0; j < 4; j++) {
      a[i][j] = (double)in_f[i * 4 + j];
      a[i][j + 4] = (i == j) ? 1.0 : 0.0;
    }
  }
  for (col = 0; col < 4; col++) {
    double best = fabs(a[col][col]);
    piv = col;
    for (i = col + 1; i < 4; i++) {
      if (fabs(a[i][col]) > best) {
        best = fabs(a[i][col]);
        piv = i;
      }
    }
    if (best < 1e-12) return 0;
    if (piv != col) {
      for (j = 0; j < 8; j++) {
        double tmp = a[col][j]; a[col][j] = a[piv][j]; a[piv][j] = tmp;
      }
    }
    double inv_p = 1.0 / a[col][col];
    for (j = 0; j < 8; j++) a[col][j] *= inv_p;
    for (i = 0; i < 4; i++) {
      if (i == col) continue;
      double f = a[i][col];
      for (j = 0; j < 8; j++) a[i][j] -= f * a[col][j];
    }
  }
  for (i = 0; i < 4; i++)
    for (j = 0; j < 4; j++)
      out[i * 4 + j] = a[i][j + 4];
  return 1;
}

static void test_opt22_transform_and_inv(void)
{
  int k, i;
  float max_err_inv = 0.0f, max_err_trs = 0.0f;

  /* 1. Closed-form T*S*R_y and inverse vs explicit multiply + reference inverse */
  for (k = 0; k < 500; k++) {
    float pos[3] = { randf_range(-100.0f, 100.0f), randf_range(-100.0f, 100.0f), randf_range(-100.0f, 100.0f) };
    float scale[3] = { randf_range(0.2f, 5.0f), randf_range(0.2f, 5.0f), randf_range(0.2f, 5.0f) };
    if (k % 5 == 0) scale[0] = -scale[0];
    if (k % 7 == 0) scale[2] = -scale[2];
    float rot = randf_range(-6.283185f, 6.283185f);
    float s = sinf(rot), c = cosf(rot);

    float T[16] = { 1,0,0,pos[0], 0,1,0,pos[1], 0,0,1,pos[2], 0,0,0,1 };
    float S[16] = { scale[0],0,0,0, 0,scale[1],0,0, 0,0,scale[2],0, 0,0,0,1 };
    float R[16] = { c,0,s,0, 0,1,0,0, -s,0,c,0, 0,0,0,1 };
    float TS[16], refM[16], loc[16], inv[16], prod[16];

    sj_mat4_mul(TS, T, S);
    sj_mat4_mul(refM, TS, R);
    sj_transform_compute_trs_inv(pos, scale, rot, loc, inv);

    for (i = 0; i < 16; i++) {
      float err = fabsf(loc[i] - refM[i]);
      if (err > max_err_trs) max_err_trs = err;
      assert(err < 1e-4f);
    }

    sj_mat4_mul(prod, loc, inv);
    for (i = 0; i < 16; i++) {
      float expected = ((i / 4) == (i % 4)) ? 1.0f : 0.0f;
      assert(fabsf(prod[i] - expected) < 1e-4f);
    }
  }

  /* Singular scale -> identity inverse */
  {
    float pos[3] = { 1, 2, 3 }, scale[3] = { 1, 0, 1 }, loc[16], inv[16];
    sj_transform_compute_trs_inv(pos, scale, 0.5f, loc, inv);
    for (i = 0; i < 16; i++)
      assert(inv[i] == (((i / 4) == (i % 4)) ? 1.0f : 0.0f));
  }

  /* 2. SSE2 Matrix4x4::Inverse on 500 random well-conditioned matrices + aliasing */
  for (k = 0; k < 500; k++) {
    float M[16], inv[16], inv_alias[16], prod[16];
    double ref[16];
    for (i = 0; i < 16; i++) M[i] = randf_range(-1.5f, 1.5f);
    /* Add diagonal dominance so condition number is well-behaved in float32 */
    M[0] += 3.5f; M[5] += 3.5f; M[10] += 3.5f; M[15] += 3.5f;
    assert(ref_mat4_inv_f64(ref, M) == 1);

    assert(sj_mat4_inv(inv, M) == inv);
    memcpy(inv_alias, M, sizeof(M));
    assert(sj_mat4_inv(inv_alias, inv_alias) == inv_alias);

    for (i = 0; i < 16; i++) {
      float err = fabsf(inv[i] - (float)ref[i]);
      if (err > max_err_inv) max_err_inv = err;
      assert(err < 1e-5f);
      assert(inv_alias[i] == inv[i]);
    }
    sj_mat4_mul(prod, M, inv);
    for (i = 0; i < 16; i++) {
      float expected = ((i / 4) == (i % 4)) ? 1.0f : 0.0f;
      assert(fabsf(prod[i] - expected) < 1e-5f);
    }
  }

  /* Singular matrices -> exact Identity */
  {
    float zero_m[16];
    float dup_row[16] = { 1,2,3,4, 1,2,3,4, 5,6,7,8, 9,10,11,12 };
    float out[16];
    memset(zero_m, 0, sizeof(zero_m));
    sj_mat4_inv(out, zero_m);
    for (i = 0; i < 16; i++) assert(out[i] == (((i / 4) == (i % 4)) ? 1.0f : 0.0f));
    sj_mat4_inv(out, dup_row);
    for (i = 0; i < 16; i++) assert(out[i] == (((i / 4) == (i % 4)) ? 1.0f : 0.0f));
  }

  printf("[PASS] Opt 22: cTransform TRS+Inv (max_err=%.2e) & SSE2 Mat4::Inv (max_err=%.2e)\n",
         max_err_trs, max_err_inv);
}

/* =========================================================================
** Test 6: Opt 23 — SSE2 cTagSet::HasTag + 64-bit RakNet::BitStream::WriteBits
** ========================================================================= */
static void ref_bs_write_bits(uint32_t *bits_used, uint8_t *data,
                              const uint8_t *in, uint32_t num_bits,
                              uint8_t right_aligned)
{
  /* Exact replica of Build 765779 0x2ed420..0x2ed500 */
  uint32_t bit_off = *bits_used & 7u;
  uint32_t rem = num_bits;
  const uint8_t *src = in;

  if (num_bits == 0) return;
  if (bit_off == 0 && (num_bits & 7u) == 0) {
    memcpy(data + (*bits_used >> 3), in, num_bits >> 3);
    *bits_used += num_bits;
    return;
  }

  while (rem > 0) {
    uint8_t b = *src++;
    if (rem < 8 && right_aligned)
      b = (uint8_t)(b << (8u - rem));
    uint32_t byte_idx = *bits_used >> 3;
    if (bit_off == 0) {
      data[byte_idx] = b;
    } else {
      data[byte_idx] |= (uint8_t)(b >> bit_off);
      if ((8u - bit_off) < rem)
        data[byte_idx + 1] = (uint8_t)(b << (8u - bit_off));
    }
    if (rem >= 8) {
      *bits_used += 8;
      rem -= 8;
    } else {
      *bits_used += rem;
      rem = 0;
    }
  }
}

static void test_opt23_tag_and_bitstream(void)
{
  /* 1. cTagSet::HasTag across sizes 0..100 (both SSE2 <=24 and CMOV bsearch >24) */
  uint32_t arr[100];
  uint32_t n, i;

  assert(sj_tagset_has_tag_u32(NULL, 0, 42) == 0);
  for (n = 0; n <= 100; n++) {
    uint32_t cur = 10u;
    for (i = 0; i < n; i++) {
      cur += 3u + (xorshift32() & 0x7fu);
      arr[i] = cur;
    }
    assert(sj_tagset_has_tag_u32(arr, n, 0u) == 0);
    assert(sj_tagset_has_tag_u32(arr, n, 5u) == 0);
    assert(sj_tagset_has_tag_u32(arr, n, 0xffffffffu) == 0);
    for (i = 0; i < n; i++) {
      assert(sj_tagset_has_tag_u32(arr, n, arr[i]) == 1);
      assert(sj_tagset_has_tag_u32(arr, n, arr[i] - 1u) == 0);
      assert(sj_tagset_has_tag_u32(arr, n, arr[i] + 1u) == 0);
    }
  }

  /* 2. Exhaustive bit-exact test of 64-bit WriteBits */
  uint8_t ref_buf[128], opt_buf[128], src[32];
  uint32_t start_bit, nbits, ra;

  for (start_bit = 0; start_bit < 24; start_bit++) {
    for (nbits = 0; nbits <= 145; nbits++) {
      for (ra = 0; ra <= 1; ra++) {
        uint32_t u_ref = start_bit, u_opt = start_bit;
        for (i = 0; i < sizeof(src); i++) src[i] = (uint8_t)(xorshift32() & 0xffu);

        /* Fill buffers with sentinel 0xA5, and set valid prefix bits with low bits zeroed
           (exact RakNet BitStream invariant). */
        memset(ref_buf, 0xA5, sizeof(ref_buf));
        memset(opt_buf, 0xA5, sizeof(opt_buf));
        for (i = 0; i < (start_bit >> 3); i++) {
          uint8_t p = (uint8_t)(0x5Au ^ i);
          ref_buf[i] = p;
          opt_buf[i] = p;
        }
        if (start_bit & 7u) {
          uint8_t mask = (uint8_t)(0xFFu << (8u - (start_bit & 7u)));
          uint8_t p = (uint8_t)(0xC3u & mask);
          ref_buf[start_bit >> 3] = p;
          opt_buf[start_bit >> 3] = p;
        }

        ref_bs_write_bits(&u_ref, ref_buf, src, nbits, (uint8_t)ra);
        sj_bs_write_bits_raw(&u_opt, opt_buf, src, nbits, (uint8_t)ra);

        assert(u_opt == u_ref);
        assert(memcmp(opt_buf, ref_buf, sizeof(ref_buf)) == 0);
      }
    }
  }

  /* 3. Chained multi-write packet simulation */
  {
    uint32_t u_ref = 0, u_opt = 0;
    uint8_t pkt_ref[2048], pkt_opt[2048];
    memset(pkt_ref, 0x5A, sizeof(pkt_ref));
    memset(pkt_opt, 0x5A, sizeof(pkt_opt));
    for (i = 0; i < 200; i++) {
      uint32_t nb = 1u + (xorshift32() % 75u);
      uint8_t r = (uint8_t)(xorshift32() & 1u);
      uint32_t j;
      for (j = 0; j < 12; j++) src[j] = (uint8_t)(xorshift32() & 0xffu);
      ref_bs_write_bits(&u_ref, pkt_ref, src, nb, r);
      sj_bs_write_bits_raw(&u_opt, pkt_opt, src, nb, r);
      assert(u_opt == u_ref);
      assert(memcmp(pkt_opt, pkt_ref, sizeof(pkt_ref)) == 0);
    }
  }

  printf("[PASS] Opt 23: SSE2 cTagSet::HasTag (n=0..100) & 64-bit WriteBits (7,008 exhaustive + chained)\n");
}

int main(void)
{
  test_opt20c_wake_pacer();
  test_opt21a_capsule_capsule();
  test_opt21b_capsule_plane();
  test_opt21cd_aabb();
  test_opt22_transform_and_inv();
  test_opt23_tag_and_bitstream();
  printf("ALL ROUND 5 LINUX SERVER ENGINE OPT UNIT TESTS PASSED!\n");
  return 0;
}
