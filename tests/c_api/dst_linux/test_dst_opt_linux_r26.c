/*
** Unit tests for StarveJIT Linux DST Dedicated Server Engine Optimizations
** Round 26 (Opts 69A-69E + Critical lua_close ABA Fix):
**   - Opt 69B-1: Fused zero-angVel/no-CCD integrateTransforms + proceedToTransform
**   - Opt 69B-2: Identity-basis updateInertiaTensor fast path
**   - Opt 69B-3: Bit-exact updateActivationState body kernel
**   - Phase D callback ordering, including removals queued by callbacks
**   - Opt 69D-3: Single-pass SSE2 FindEntities tag matcher (2,000-trial fuzz parity)
**   - ABA Fix:   sj_dst_opt_on_lua_close() invalidation cycle verification
*/

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sj_dst_opt_linux.h"

static void set_identity_basis(uint8_t *body)
{
  memset(body + 0x08, 0, 48u);
  *(float *)(body + 0x08) = 1.0f;
  *(float *)(body + 0x1c) = 1.0f;
  *(float *)(body + 0x30) = 1.0f;
}

static void test_opt69b_integrate_zero_angvel(void)
{
  uint8_t body[0x220];
  memset(body, 0, sizeof(body));
  set_identity_basis(body);
  *(float *)(body + 0x38) = 10.0f;
  *(float *)(body + 0x3c) = 2.0f;
  *(float *)(body + 0x40) = -5.0f;
  *(float *)(body + 0x154) = 3.0f;
  *(float *)(body + 0x158) = -1.5f;
  *(float *)(body + 0x15c) = 4.0f;
  /* -0.0f in angVel must still take the zero-angVel fast path */
  *(float *)(body + 0x164) = -0.0f;
  *(float *)(body + 0x168) = 0.0f;
  *(float *)(body + 0x16c) = -0.0f;
  *(uint32_t *)(body + 0xe0) = 0u; /* dynamic */
  *(float *)(body + 0x118) = 0.0f; /* CCD threshold = 0 */

  assert(sj_bt_integrate_body_zero_angvel_r26(body, 0.5f, 1) == 1);
  assert(*(float *)(body + 0x38) == 11.5f);
  assert(*(float *)(body + 0x3c) == 1.25f);
  assert(*(float *)(body + 0x40) == -3.0f);
  /* m_interpolationWorldTransform (+0x48..+0x84) synced identically */
  assert(memcmp(body + 0x48, body + 0x08, 48u) == 0);
  assert(*(float *)(body + 0x78) == 11.5f);
  assert(*(float *)(body + 0x7c) == 1.25f);
  assert(*(float *)(body + 0x80) == -3.0f);
  assert(*(uint32_t *)(body + 0x84) == 0u);
  /* m_interpolationLinearVelocity / AngularVelocity synced */
  assert(memcmp(body + 0x88, body + 0x154, 16u) == 0);
  assert(memcmp(body + 0x98, body + 0x164, 16u) == 0);

  /* Reject non-zero angVel on each axis */
  *(float *)(body + 0x164) = 0.01f;
  assert(sj_bt_integrate_body_zero_angvel_r26(body, 0.5f, 1) == 0);
  *(float *)(body + 0x164) = 0.0f;
  *(float *)(body + 0x168) = -0.01f;
  assert(sj_bt_integrate_body_zero_angvel_r26(body, 0.5f, 1) == 0);
  *(float *)(body + 0x168) = 0.0f;
  *(float *)(body + 0x16c) = 0.01f;
  assert(sj_bt_integrate_body_zero_angvel_r26(body, 0.5f, 1) == 0);
  *(float *)(body + 0x16c) = 0.0f;

  /* Reject active CCD when use_ccd=1, accept when use_ccd=0 */
  *(float *)(body + 0x118) = 0.25f;
  assert(sj_bt_integrate_body_zero_angvel_r26(body, 0.5f, 1) == 0);
  assert(sj_bt_integrate_body_zero_angvel_r26(body, 0.5f, 0) == 1);
  *(float *)(body + 0x118) = 0.0f;

  /* Reject static & kinematic collision flags */
  *(uint32_t *)(body + 0xe0) = 1u;
  assert(sj_bt_integrate_body_zero_angvel_r26(body, 0.5f, 1) == 0);
  *(uint32_t *)(body + 0xe0) = 2u;
  assert(sj_bt_integrate_body_zero_angvel_r26(body, 0.5f, 1) == 0);
}

static void test_opt69b_update_inertia_fast(void)
{
  uint8_t body[0x220];
  uint8_t zero48[48];
  memset(body, 0xaa, sizeof(body));
  memset(zero48, 0, sizeof(zero48));
  set_identity_basis(body);

  /* Finite diagonal inertia */
  *(float *)(body + 0x1a8) = 1.5f;
  *(float *)(body + 0x1ac) = 2.5f;
  *(float *)(body + 0x1b0) = 3.5f;
  assert(sj_bt_update_inertia_tensor_fast_r26(body) == 1);
  assert(*(float *)(body + 0x124) == 1.5f);
  assert(*(float *)(body + 0x128) == 0.0f && *(float *)(body + 0x12c) == 0.0f && *(float *)(body + 0x130) == 0.0f);
  assert(*(float *)(body + 0x134) == 0.0f && *(float *)(body + 0x138) == 2.5f && *(float *)(body + 0x13c) == 0.0f && *(float *)(body + 0x140) == 0.0f);
  assert(*(float *)(body + 0x144) == 0.0f && *(float *)(body + 0x148) == 0.0f && *(float *)(body + 0x14c) == 3.5f && *(float *)(body + 0x150) == 0.0f);

  /* Zero inertia (static body) */
  *(float *)(body + 0x1a8) = 0.0f;
  *(float *)(body + 0x1ac) = 0.0f;
  *(float *)(body + 0x1b0) = 0.0f;
  assert(sj_bt_update_inertia_tensor_fast_r26(body) == 1);
  assert(memcmp(body + 0x124, zero48, 48u) == 0);

  /* NaN / Inf in invInertiaLocal must fall back */
  *(float *)(body + 0x1a8) = (float)NAN;
  assert(sj_bt_update_inertia_tensor_fast_r26(body) == 0);
  *(float *)(body + 0x1a8) = (float)INFINITY;
  assert(sj_bt_update_inertia_tensor_fast_r26(body) == 0);
  *(float *)(body + 0x1a8) = 1.0f;

  /* Non-identity basis must fall back */
  *(float *)(body + 0x0c) = 0.001f;
  assert(sj_bt_update_inertia_tensor_fast_r26(body) == 0);
  *(float *)(body + 0x0c) = 0.0f;
  *(float *)(body + 0x08) = -1.0f;
  assert(sj_bt_update_inertia_tensor_fast_r26(body) == 0);
}

static void test_opt69b_update_activation(void)
{
  uint8_t body[0x220];

  /* Case 1: Active dynamic body below thresholds accumulates deactTime -> WANTS_DEACTIVATION (3) */
  memset(body, 0, sizeof(body));
  *(int32_t *)(body + 0xec) = 1;
  *(float *)(body + 0x1f4) = 0.8f;
  *(float *)(body + 0x1f8) = 1.0f;
  *(float *)(body + 0xf0) = 1.9f;
  sj_bt_update_activation_body_r26(body, 0.2f, 0, 2.0f);
  assert(*(float *)(body + 0xf0) > 2.0f);
  assert(*(int32_t *)(body + 0xec) == 3);

  /* Case 2: Active dynamic body above linVel threshold resets deactTime and stays active (1) */
  memset(body, 0, sizeof(body));
  *(int32_t *)(body + 0xec) = 1;
  *(float *)(body + 0x154) = 5.0f;
  *(float *)(body + 0x1f4) = 0.8f;
  *(float *)(body + 0x1f8) = 1.0f;
  *(float *)(body + 0xf0) = 1.9f;
  sj_bt_update_activation_body_r26(body, 0.2f, 0, 2.0f);
  assert(*(float *)(body + 0xf0) == 0.0f);
  assert(*(int32_t *)(body + 0xec) == 1);

  /* Case 3: ISLAND_SLEEPING (2) increments m_updateRevision += 2 and zeroes linVel+angVel */
  memset(body, 0, sizeof(body));
  *(int32_t *)(body + 0xec) = 2;
  *(int32_t *)(body + 0x120) = 10;
  *(float *)(body + 0x154) = 1.0f;
  *(float *)(body + 0x164) = 2.0f;
  sj_bt_update_activation_body_r26(body, 0.033f, 0, 2.0f);
  assert(*(int32_t *)(body + 0xec) == 2);
  assert(*(int32_t *)(body + 0x120) == 12);
  assert(*(float *)(body + 0x154) == 0.0f && *(float *)(body + 0x164) == 0.0f);

  /* Case 4: Static/kinematic past deact_time -> ISLAND_SLEEPING (2) */
  memset(body, 0, sizeof(body));
  *(int32_t *)(body + 0xec) = 1;
  *(uint32_t *)(body + 0xe0) = 1u;
  *(float *)(body + 0x1f4) = 0.8f;
  *(float *)(body + 0x1f8) = 1.0f;
  *(float *)(body + 0xf0) = 2.5f;
  sj_bt_update_activation_body_r26(body, 0.033f, 0, 2.0f);
  assert(*(int32_t *)(body + 0xec) == 2);

  /* Case 5: DISABLE_DEACTIVATION (4) and DISABLE_SIMULATION (5) preserved */
  memset(body, 0, sizeof(body));
  *(int32_t *)(body + 0xec) = 4;
  *(float *)(body + 0xf0) = 99.0f;
  sj_bt_update_activation_body_r26(body, 0.5f, 0, 2.0f);
  assert(*(int32_t *)(body + 0xec) == 4);

  memset(body, 0, sizeof(body));
  *(int32_t *)(body + 0xec) = 5;
  *(float *)(body + 0x154) = 10.0f;
  sj_bt_update_activation_body_r26(body, 0.5f, 0, 2.0f);
  assert(*(int32_t *)(body + 0xec) == 5);

  /* Case 6: disable_deact == 1 or deact_time == 0.0f forces ACTIVE_TAG (1) */
  memset(body, 0, sizeof(body));
  *(int32_t *)(body + 0xec) = 3;
  *(float *)(body + 0xf0) = 10.0f;
  sj_bt_update_activation_body_r26(body, 0.1f, 1, 2.0f);
  assert(*(int32_t *)(body + 0xec) == 1);

  *(int32_t *)(body + 0xec) = 3;
  sj_bt_update_activation_body_r26(body, 0.1f, 0, 0.0f);
  assert(*(int32_t *)(body + 0xec) == 1);
}

typedef struct {
  void *pending[3];
  uint8_t *mgr;
  unsigned calls;
} RemovalFixture;

static void on_remove(void *sim, uint32_t guid)
{
  RemovalFixture *f = (RemovalFixture *)sim;
  assert(f->calls < 3 && guid == 90001u + f->calls);
  /* The first callback extends the live list. Drain it after the third
     notification so the mock never enters C++ component destruction. */
  ++f->calls;
  *(void ***)(f->mgr + 0xc8) = f->pending + (f->calls == 3 ? 0 : 3);
}

static void test_removal_order(void)
{
  uint64_t manager[80] = {0}, entities[3][64] = {{0}};
  uint8_t *mgr = (uint8_t *)manager;
  RemovalFixture f = {{0}, mgr, 0};
  unsigned i;
  for (i = 0; i < 3; ++i) {
    f.pending[i] = entities[i];
    *(uint32_t *)((uint8_t *)entities[i] + 8) = 90001u + i;
  }
  *(void **)(mgr + 0x10) = &f;
  *(void ***)(mgr + 0xc0) = f.pending;
  *(void ***)(mgr + 0xc8) = f.pending + 2;
  assert(sj_em_phase_d_dispatch(mgr, on_remove) == 1);
  assert(f.calls == 3);
}

static uint32_t xorshift32(uint32_t *st)
{
  uint32_t x = *st;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  *st = x;
  return x;
}

static int cmp_u32(const void *a, const void *b)
{
  uint32_t va = *(const uint32_t *)a;
  uint32_t vb = *(const uint32_t *)b;
  return (va < vb) ? -1 : ((va > vb) ? 1 : 0);
}

static void test_opt69d_findents_sse2_fuzz(void)
{
  uint32_t rng = 0x26b0cafeu;
  int trial;

  /* Each exclusion lane against each entity tag, including unaligned
     vectors, overlapping tails and disjoint sets. */
  {
    uint32_t tags[34], cant[5], count, n, i, j;
    for (i = 0; i < 34; i++) tags[i] = 100u + i;
    for (count = 0; count <= 33; count++) {
      for (n = 1; n <= 5; n++) {
        for (j = 0; j < n; j++) cant[j] = 500u + j;
        assert(sj_find_ent_match_tags_sse2_r26(tags+1, count, NULL, 0, cant, n, NULL, 0));
        for (i = 0; i < count; i++) {
          for (j = 0; j < n; j++) {
            cant[j] = tags[i+1];
            assert(!sj_find_ent_match_tags_sse2_r26(tags+1, count, NULL, 0, cant, n, NULL, 0));
            cant[j] = 500u + j;
          }
        }
      }
    }
  }

  /* 2,000 randomized trials covering empty, small, SIMD-aligned, tail, and
     overflow (>4 must / >8 cant / >4 oneof) query shapes vs scalar reference. */
  for (trial = 0; trial < 2000; trial++) {
    uint32_t etags[32], must[8], cant[12], oneof[8];
    uint32_t ecnt = xorshift32(&rng) % 25u;
    uint32_t nm   = xorshift32(&rng) % 6u;
    uint32_t nc   = xorshift32(&rng) % 10u;
    uint32_t no   = xorshift32(&rng) % 6u;
    uint32_t i, u = 0;

    for (i = 0; i < ecnt; i++)
      etags[i] = 100u + (xorshift32(&rng) % 24u);
    qsort(etags, ecnt, sizeof(uint32_t), cmp_u32);
    for (i = 0; i < ecnt; i++) {
      if (u == 0 || etags[i] != etags[u - 1u])
        etags[u++] = etags[i];
    }
    ecnt = u;

    for (i = 0; i < nm; i++) must[i]  = 100u + (xorshift32(&rng) % 24u);
    for (i = 0; i < nc; i++) cant[i]  = 100u + (xorshift32(&rng) % 24u);
    for (i = 0; i < no; i++) oneof[i] = 100u + (xorshift32(&rng) % 24u);

    {
      int got = sj_find_ent_match_tags_sse2_r26(etags, ecnt, must, nm, cant, nc, oneof, no);
      int ref = sj_find_ent_match_tags_u32(etags, ecnt, must, nm, cant, nc, oneof, no);
      assert(got == ref);
    }
  }
}

static void test_lua_close_aba_reset(void)
{
  uint32_t c0 = sj_dst_opt_lua_close_reset_count();
  sj_dst_opt_on_lua_close(NULL);
  assert(sj_dst_opt_lua_close_reset_count() == c0 + 1u);
  sj_dst_opt_on_lua_close((struct lua_State *)(uintptr_t)0x12345678UL);
  assert(sj_dst_opt_lua_close_reset_count() == c0 + 2u);
}

int main(void)
{
  test_opt69b_integrate_zero_angvel();
  test_opt69b_update_inertia_fast();
  test_opt69b_update_activation();
  test_removal_order();
  test_opt69d_findents_sse2_fuzz();
  test_lua_close_aba_reset();
  printf("test_dst_opt_linux_r26: ALL PASSED\n");
  return 0;
}
