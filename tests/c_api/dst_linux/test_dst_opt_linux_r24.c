/*
** Unit tests for StarveJIT Linux DST Dedicated Server Engine Optimizations
** Round 24 (Opts 67A-67D):
**   - Opt 67A: Inlined component PostSerialize (10/11 classes), Uses32BitSize,
**              and RakNet BitStream 16/32-bit length header writer
**   - Opt 67B: Bullet step pipeline kernels (applyDamping powf cache,
**              zero-angVel predictIntegratedTransform, O(N) UnionFind::sortIslands)
*/

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sj_dst_opt_linux.h"

/* Build 765779 RVAs mirrored for mock vtable layout tests */
#define MOCK_PIE_BASE          0x000010000000ULL
#define RVA_COMP_GETNET_NULL   0x0a4270UL
#define RVA_COMP_GETNET_SELF   0x06ea40UL
#define RVA_COMP_USES32_FALSE  0x06ea50UL
#define RVA_COMP_USES32_TRUE   0x0bbcc0UL
#define RVA_VTBL_ANIMSTATE     0x516a98UL
#define RVA_VTBL_TRANSFORM     0x518fe0UL
#define RVA_VTBL_PHYSICS       0x518408UL
#define RVA_VTBL_MINIMAP       0x517388UL
#define RVA_VTBL_LIGHT         0x518708UL
#define RVA_VTBL_NET6C28       0x516c28UL
#define RVA_VTBL_NET7148       0x517148UL
#define RVA_VTBL_NET7BF8       0x517bf8UL
#define RVA_VTBL_SOUNDEMITTER  0x5177c8UL
#define RVA_VTBL_SHARDCLIENT   0x5178a0UL
#define RVA_VTBL_DYNSHADOW     0x51e8b0UL

static void test_opt67a_postser_inline(void)
{
  /* Allocate a fake PIE window big enough to hold mock vtables at exact RVAs */
  const size_t win_sz = 0x520000UL;
  uint8_t *pie = (uint8_t *)calloc(1, win_sz);
  uintptr_t pie_base = (uintptr_t)pie;
  uint8_t comp[0x200];
  void *vtbl_non_net[32];
  void *vtbl_unknown[32];
  assert(pie != NULL);

  /* Populate mock vtables at exact RVAs inside our fake PIE window */
  {
    static const uintptr_t k_all_net_vtbls[] = {
      RVA_VTBL_ANIMSTATE, RVA_VTBL_TRANSFORM, RVA_VTBL_PHYSICS,
      RVA_VTBL_MINIMAP, RVA_VTBL_LIGHT, RVA_VTBL_NET6C28,
      RVA_VTBL_NET7148, RVA_VTBL_NET7BF8, RVA_VTBL_SOUNDEMITTER,
      RVA_VTBL_SHARDCLIENT, RVA_VTBL_DYNSHADOW
    };
    size_t i;
    for (i = 0; i < sizeof(k_all_net_vtbls) / sizeof(k_all_net_vtbls[0]); i++) {
      void **vt = (void **)(pie + k_all_net_vtbls[i]);
      vt[0x88 / sizeof(void *)] = (void *)(pie_base + RVA_COMP_GETNET_SELF);
      vt[0x98 / sizeof(void *)] = (void *)(pie_base +
          (k_all_net_vtbls[i] == RVA_VTBL_NET6C28 ? RVA_COMP_USES32_TRUE : RVA_COMP_USES32_FALSE));
    }
  }
  memset(vtbl_non_net, 0, sizeof(vtbl_non_net));
  vtbl_non_net[0x88 / sizeof(void *)] = (void *)(pie_base + RVA_COMP_GETNET_NULL);
  memset(vtbl_unknown, 0, sizeof(vtbl_unknown));
  vtbl_unknown[0x88 / sizeof(void *)] = (void *)(pie_base + RVA_COMP_GETNET_SELF);

  /* 1. NULL & non-networked */
  assert(sj_netcomp_comp_postser_inline_r24(NULL, pie_base) == 0);
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)vtbl_non_net;
  assert(sj_netcomp_comp_postser_inline_r24(comp, pie_base) == 1);

  /* 2. Transform (p30==NULL inline, p30!=NULL fallback) */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(pie + RVA_VTBL_TRANSFORM);
  *(uint16_t *)(comp + 0x1b8) = 0x0001u;
  *(uint16_t *)(comp + 0x1ba) = 0xffffu;
  assert(sj_netcomp_comp_postser_inline_r24(comp, pie_base) == 1);
  assert(*(uint16_t *)(comp + 0x1b8) == 0xef9fu);
  assert(*(uint16_t *)(comp + 0x1ba) == 0u);
  *(void **)(comp + 0x30) = (void *)comp;
  assert(sj_netcomp_comp_postser_inline_r24(comp, pie_base) == 0);

  /* 3. AnimState (exact bitwise update + auto bit2 when active, skipped when paused/stopped) */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(pie + RVA_VTBL_ANIMSTATE);
  *(uint32_t *)(comp + 0x90) = 1u; /* playing */
  comp[0x99] = 0u;                 /* not paused */
  *(uint32_t *)(comp + 0x9c) = 0x00000000u;
  *(uint32_t *)(comp + 0xa0) = 0x00000021u; /* bit0 + bit5(toggle) */
  assert(sj_netcomp_comp_postser_inline_r24(comp, pie_base) == 1);
  /* ((0x21 & 0x9efeffdf) | 0) ^ (0x21 & 0x61010020) = 0x01 ^ 0x20 = 0x21, then |= 4 -> 0x25 */
  assert(*(uint32_t *)(comp + 0x9c) == 0x25u);
  assert(*(uint32_t *)(comp + 0xa0) == 0u);

  /* Paused AnimState should NOT set bit2 */
  *(uint32_t *)(comp + 0x9c) = 0u;
  *(uint32_t *)(comp + 0xa0) = 0u;
  comp[0x99] = 1u;
  assert(sj_netcomp_comp_postser_inline_r24(comp, pie_base) == 1);
  assert(*(uint32_t *)(comp + 0x9c) == 0u);

  /* Stopped AnimState (+0x90 == 2) should NOT set bit2 */
  comp[0x99] = 0u;
  *(uint32_t *)(comp + 0x90) = 2u;
  assert(sj_netcomp_comp_postser_inline_r24(comp, pie_base) == 1);
  assert(*(uint32_t *)(comp + 0x9c) == 0u);

  /* 4. Physics */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(pie + RVA_VTBL_PHYSICS);
  *(uint16_t *)(comp + 0xb2) = 0x0401u;
  *(uint16_t *)(comp + 0xb4) = 0x0413u; /* toggle bits 0x0403, OR bits 0x0010 */
  assert(sj_netcomp_comp_postser_inline_r24(comp, pie_base) == 1);
  /* ((0x0413 & 0xfbfc) | 0x0401) ^ 0x0403 = (0x0010 | 0x0401) ^ 0x0403 = 0x0411 ^ 0x0403 = 0x0012 */
  assert(*(uint16_t *)(comp + 0xb2) == 0x0012u);
  assert(*(uint16_t *)(comp + 0xb4) == 0u);

  /* 5. SoundEmitter */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(pie + RVA_VTBL_SOUNDEMITTER);
  comp[0x82] = 0x05u;
  comp[0x83] = 0x07u;
  assert(sj_netcomp_comp_postser_inline_r24(comp, pie_base) == 1);
  assert(comp[0x82] == 0x07u);
  assert(comp[0x83] == 0u);

  /* 6. DynShadow */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(pie + RVA_VTBL_DYNSHADOW);
  comp[0x29] = 0x01u;
  comp[0x2a] = 0x05u;
  assert(sj_netcomp_comp_postser_inline_r24(comp, pie_base) == 1);
  assert(comp[0x29] == 0x04u);
  assert(comp[0x2a] == 0u);

  /* 7. MiniMap */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(pie + RVA_VTBL_MINIMAP);
  comp[0x39] = 0x01u;
  comp[0x3a] = 0x0bu;
  assert(sj_netcomp_comp_postser_inline_r24(comp, pie_base) == 1);
  assert(comp[0x39] == 0x0au);
  assert(comp[0x3a] == 0u);

  /* 8. Light */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(pie + RVA_VTBL_LIGHT);
  comp[0x37] = 0x41u;
  comp[0x38] = 0x45u; /* toggle 0x41, OR 0x04 */
  assert(sj_netcomp_comp_postser_inline_r24(comp, pie_base) == 1);
  assert(comp[0x37] == 0x04u);
  assert(comp[0x38] == 0u);

  /* 9. Net7148 */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(pie + RVA_VTBL_NET7148);
  comp[0x4c] = 0x01u;
  comp[0x4d] = 0x06u;
  assert(sj_netcomp_comp_postser_inline_r24(comp, pie_base) == 1);
  assert(comp[0x4c] == 0x07u);
  assert(comp[0x4d] == 0u);

  /* 10. Net7BF8 */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(pie + RVA_VTBL_NET7BF8);
  comp[0x20] = 0x07u;
  assert(sj_netcomp_comp_postser_inline_r24(comp, pie_base) == 1);
  assert(comp[0x20] == 0x05u);

  /* 11. Net6C28 (no-op) & ShardClient (fallback) & unknown (fallback) */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(pie + RVA_VTBL_NET6C28);
  assert(sj_netcomp_comp_postser_inline_r24(comp, pie_base) == 1);
  assert(sj_netcomp_comp_uses_u32_size_r24(comp, pie_base) == 1);

  *(void **)comp = (void *)(pie + RVA_VTBL_TRANSFORM);
  assert(sj_netcomp_comp_uses_u32_size_r24(comp, pie_base) == 0);

  *(void **)comp = (void *)(pie + RVA_VTBL_SHARDCLIENT);
  assert(sj_netcomp_comp_postser_inline_r24(comp, pie_base) == 0);
  assert(sj_netcomp_comp_uses_u32_size_r24(comp, pie_base) == 0);

  *(void **)comp = (void *)vtbl_unknown;
  assert(sj_netcomp_comp_postser_inline_r24(comp, pie_base) == 0);
  assert(sj_netcomp_comp_uses_u32_size_r24(comp, pie_base) == -1);
  assert(sj_netcomp_comp_uses_u32_size_r24(NULL, pie_base) == -1);

  /* 12. BitStream length header writer (big-endian & little-endian, 16-bit & 32-bit) */
  {
    uint8_t buf[16];
    memset(buf, 0xcc, sizeof(buf));
    sj_rm3_bitstream_write_len_hdr(buf, 16u, 0x1234u, 0, 0);
    assert(buf[2] == 0x12u && buf[3] == 0x34u);
    sj_rm3_bitstream_write_len_hdr(buf, 32u, 0x1234u, 0, 1);
    assert(buf[4] == 0x34u && buf[5] == 0x12u);
    sj_rm3_bitstream_write_len_hdr(buf, 64u, 0x12345678u, 1, 0);
    assert(buf[8] == 0x12u && buf[9] == 0x34u && buf[10] == 0x56u && buf[11] == 0x78u);
    sj_rm3_bitstream_write_len_hdr(buf, 96u, 0x12345678u, 1, 1);
    assert(buf[12] == 0x78u && buf[13] == 0x56u && buf[14] == 0x34u && buf[15] == 0x12u);
  }

  free(pie);
  printf("  [PASS] Opt 67A: inlined PostSerialize (11 classes), Uses32BitSize, BitStream len headers\n");
}

static void test_opt67b_damping_cache(void)
{
  SjBtDampCache cache;
  const float dts[3] = { 1.0f / 60.0f, 1.0f / 30.0f, 0.05f };
  const float damps[6] = { 0.0f, 0.05f, 0.25f, 0.5f, 0.8f, 0.99f };
  int i, j;

  memset(&cache, 0, sizeof(cache));
  /* Zero damping always returns exact 1.0f even with NULL cache */
  assert(sj_bt_damping_factor_cached(NULL, 0.0f, 1.0f / 60.0f) == 1.0f);
  assert(sj_bt_damping_factor_cached(&cache, 0.0f, 1.0f / 30.0f) == 1.0f);

  /* Verify miss + hit + eviction are 100% bit-identical to powf(1 - damp, dt) */
  for (i = 0; i < 6; i++) {
    for (j = 0; j < 3; j++) {
      float ref = powf(1.0f - damps[i], dts[j]);
      float got1 = sj_bt_damping_factor_cached(&cache, damps[i], dts[j]);
      float got2 = sj_bt_damping_factor_cached(&cache, damps[i], dts[j]);
      assert(memcmp(&ref, &got1, sizeof(float)) == 0);
      assert(memcmp(&ref, &got2, sizeof(float)) == 0);
    }
  }
  printf("  [PASS] Opt 67B-1: btRigidBody::applyDamping powf cache bit-exactness\n");
}

static void test_opt67b_predict_integrated(void)
{
  uint8_t body[0x200];
  uint8_t out[0x40];
  float dt = 1.0f / 60.0f;

  memset(body, 0, sizeof(body));
  memset(out, 0xaa, sizeof(out));

  /* Identity rotation basis at +0x08..+0x34, origin at +0x38..+0x44 */
  *(float *)(body + 0x08) = 1.0f;  *(float *)(body + 0x0c) = 0.25f; *(float *)(body + 0x10) = -0.5f;
  *(float *)(body + 0x18) = -0.25f;*(float *)(body + 0x1c) = 1.0f;  *(float *)(body + 0x20) = 0.75f;
  *(float *)(body + 0x28) = 0.5f;  *(float *)(body + 0x2c) = -0.75f;*(float *)(body + 0x30) = 1.0f;
  *(float *)(body + 0x38) = 10.0f; *(float *)(body + 0x3c) = -2.5f; *(float *)(body + 0x40) = 30.0f;
  *(float *)(body + 0x154) = 6.0f; *(float *)(body + 0x158) = 12.0f;*(float *)(body + 0x15c) = -18.0f;
  /* Zero angVel (+0x164..+0x16c), including -0.0f */
  *(float *)(body + 0x164) = -0.0f;
  *(float *)(body + 0x168) = 0.0f;
  *(float *)(body + 0x16c) = -0.0f;

  assert(sj_bt_predict_integrated_zero_angvel(body, dt, out) == 1);
  assert(*(float *)(out + 0x00) == 1.0f && *(float *)(out + 0x04) == 0.25f && *(float *)(out + 0x08) == -0.5f);
  assert(*(uint32_t *)(out + 0x0c) == 0u);
  assert(*(float *)(out + 0x10) == -0.25f && *(float *)(out + 0x14) == 1.0f && *(float *)(out + 0x18) == 0.75f);
  assert(*(uint32_t *)(out + 0x1c) == 0u);
  assert(*(float *)(out + 0x20) == 0.5f && *(float *)(out + 0x24) == -0.75f && *(float *)(out + 0x28) == 1.0f);
  assert(*(uint32_t *)(out + 0x2c) == 0u);
  assert(fabsf(*(float *)(out + 0x30) - (10.0f + 6.0f * dt)) < 1e-6f);
  assert(fabsf(*(float *)(out + 0x34) - (-2.5f + 12.0f * dt)) < 1e-6f);
  assert(fabsf(*(float *)(out + 0x38) - (30.0f - 18.0f * dt)) < 1e-6f);
  assert(*(uint32_t *)(out + 0x3c) == 0u);

  /* Safe in-place aliasing out == body + 0x08 */
  assert(sj_bt_predict_integrated_zero_angvel(body, dt, body + 0x08) == 1);
  assert(fabsf(*(float *)(body + 0x38) - (10.0f + 6.0f * dt)) < 1e-6f);

  /* Non-zero angular velocity must return 0 (fallback to stock) */
  *(float *)(body + 0x168) = 0.001f;
  assert(sj_bt_predict_integrated_zero_angvel(body, dt, out) == 0);
  *(float *)(body + 0x168) = 0.0f;
  *(float *)(body + 0x16c) = NAN;
  assert(sj_bt_predict_integrated_zero_angvel(body, dt, out) == 0);
  assert(sj_bt_predict_integrated_zero_angvel(NULL, dt, out) == 0);

  printf("  [PASS] Opt 67B-2: btRigidBody::predictIntegratedTransform zero-angVel fast path\n");
}

static int cmp_uf_elem(const void *a, const void *b)
{
  const SjBtUfElem *ea = (const SjBtUfElem *)a;
  const SjBtUfElem *eb = (const SjBtUfElem *)b;
  if (ea->m_id != eb->m_id) return (ea->m_id < eb->m_id) ? -1 : 1;
  if (ea->m_sz != eb->m_sz) return (ea->m_sz < eb->m_sz) ? -1 : 1;
  return 0;
}

static void test_opt67b_uf_sort_islands(void)
{
  /* 1. Edge cases: empty, n=1, already sorted (works with NULL scratch!) */
  SjBtUfElem single[1] = { { 0, 0 } };
  SjBtUfElem sorted4[4] = { { 0, 0 }, { 1, 1 }, { 2, 2 }, { 3, 3 } };
  assert(sj_bt_uf_sort_islands_kernel(NULL, 0, NULL, NULL) == 1);
  assert(sj_bt_uf_sort_islands_kernel(single, 1, NULL, NULL) == 1);
  assert(single[0].m_id == 0 && single[0].m_sz == 0);
  assert(sj_bt_uf_sort_islands_kernel(sorted4, 4, NULL, NULL) == 1);
  assert(sorted4[3].m_id == 3 && sorted4[3].m_sz == 3);

  /* 2. Out-of-bounds root ID or NULL scratch when unsorted -> returns 0 */
  {
    SjBtUfElem bad[2] = { { 5, 0 }, { 1, 1 } };
    SjBtUfElem u3[3] = { { 2, 0 }, { 1, 1 }, { 2, 2 } };
    int32_t cnt[2];
    SjBtUfElem tmp[2];
    assert(sj_bt_uf_sort_islands_kernel(bad, 2, cnt, tmp) == 0);
    assert(sj_bt_uf_sort_islands_kernel(u3, 3, NULL, NULL) == 0);
  }

  /* 3. Randomized stress against reference path-compression + qsort (200 trials) */
  {
    uint32_t rng = 0x12345678u;
    int trial;
    for (trial = 0; trial < 200; trial++) {
      int n = 1 + (int)((rng = rng * 1664525u + 1013904223u) % 512u);
      SjBtUfElem *got = (SjBtUfElem *)malloc((size_t)n * sizeof(SjBtUfElem));
      SjBtUfElem *ref = (SjBtUfElem *)malloc((size_t)n * sizeof(SjBtUfElem));
      int32_t *cnt = (int32_t *)malloc((size_t)n * sizeof(int32_t));
      SjBtUfElem *tmp = (SjBtUfElem *)malloc((size_t)n * sizeof(SjBtUfElem));
      int i, merges;
      assert(got && ref && cnt && tmp);
      for (i = 0; i < n; i++) {
        got[i].m_id = i;
        got[i].m_sz = i;
      }
      /* Apply random unions */
      merges = (int)((rng = rng * 1664525u + 1013904223u) % (uint32_t)(n + 1));
      for (i = 0; i < merges; i++) {
        int a = (int)((rng = rng * 1664525u + 1013904223u) % (uint32_t)n);
        int b = (int)((rng = rng * 1664525u + 1013904223u) % (uint32_t)n);
        int ra = a, rb = b;
        while (got[ra].m_id != ra) ra = got[ra].m_id;
        while (got[rb].m_id != rb) rb = got[rb].m_id;
        if (ra != rb)
          got[ra].m_id = rb;
      }
      memcpy(ref, got, (size_t)n * sizeof(SjBtUfElem));
      /* Reference: compress + qsort */
      for (i = 0; i < n; i++) {
        int r = i;
        while (ref[r].m_id != r) r = ref[r].m_id;
        ref[i].m_id = r;
      }
      qsort(ref, (size_t)n, sizeof(SjBtUfElem), cmp_uf_elem);

      /* Kernel under test */
      assert(sj_bt_uf_sort_islands_kernel(got, n, cnt, tmp) == 1);
      /* Verify ascending m_id order AND identical multiset of (m_id, m_sz) */
      for (i = 1; i < n; i++)
        assert(got[i - 1].m_id <= got[i].m_id);
      qsort(got, (size_t)n, sizeof(SjBtUfElem), cmp_uf_elem);
      assert(memcmp(got, ref, (size_t)n * sizeof(SjBtUfElem)) == 0);

      free(got);
      free(ref);
      free(cnt);
      free(tmp);
    }
  }
  printf("  [PASS] Opt 67B-4: O(N) btUnionFind::sortIslands (200 randomized UF trials)\n");
}

int main(void)
{
  printf("=== StarveJIT Linux DST Engine Opts Round 24 Unit Tests ===\n");
  test_opt67a_postser_inline();
  test_opt67b_damping_cache();
  test_opt67b_predict_integrated();
  test_opt67b_uf_sort_islands();
  printf("ALL ROUND 24 TESTS PASSED!\n");
  return 0;
}
