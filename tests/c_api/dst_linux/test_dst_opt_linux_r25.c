/*
** Unit tests for StarveJIT Linux DST Dedicated Server Engine Optimizations
** Round 25 (Opts 68A-68D):
**   - Opt 68A: AddComponent v2 (Network TypeID fix 0x64d5c3ee, known component
**              vtable -> TypeID mapper, sorted mComponents insertion index)
**   - Opt 68B: AddTag v2 (unified 2048-slot NUL-safe pointer-indexed hash+intern
**              cache + single-binary-search merged SBO/heap cTagSet insert)
**   - Opt 68C: Physics::SetShape CF_STATIC_OBJECT flags update (NaN/±0.0f/±inf)
**              + bit-exact cached-AABB btCompoundShape::calculateLocalInertia
*/

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sj_dst_opt_linux.h"

#define MOCK_PIE_BASE          0x0000555555554000ULL

/* Build 765779 verified component vtable RVAs & TypeIDs */
#define RVA_VTBL_NETWORK       0x51edf0UL
#define RVA_VTBL_TRANSFORM     0x518fe0UL
#define RVA_VTBL_ANIMSTATE     0x516a98UL
#define RVA_VTBL_SOUNDEMITTER  0x5177c8UL
#define RVA_VTBL_PHYSICS       0x518408UL
#define RVA_VTBL_FOLLOWER      0x517060UL
#define RVA_VTBL_MINIMAP       0x517388UL
#define RVA_VTBL_LIGHT         0x518708UL
#define RVA_VTBL_DYNSHADOW     0x51e8b0UL
#define RVA_VTBL_NET7148       0x517148UL
#define RVA_VTBL_NET7BF8       0x517bf8UL
#define RVA_VTBL_NET6C28       0x516c28UL

static void test_opt68a_vtable_to_tid(void)
{
  static const struct {
    uintptr_t rva;
    uint32_t  tid;
  } cases[] = {
    { RVA_VTBL_NETWORK,      0x64d5c3eeu },
    { RVA_VTBL_TRANSFORM,    0x36e2166cu },
    { RVA_VTBL_ANIMSTATE,    0x1f59da00u },
    { RVA_VTBL_SOUNDEMITTER, 0xeea70effu },
    { RVA_VTBL_PHYSICS,      0xea2ffc07u },
    { RVA_VTBL_FOLLOWER,     0x3f8e281eu },
    { RVA_VTBL_MINIMAP,      0xdf465b08u },
    { RVA_VTBL_LIGHT,        0xb7134338u },
    { RVA_VTBL_DYNSHADOW,    0x56462bdfu },
    { RVA_VTBL_NET7148,      0x8a4ef7a6u },
    { RVA_VTBL_NET7BF8,      0x7eebc81du },
    { RVA_VTBL_NET6C28,      0xb66c4a9bu },
  };
  size_t i;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    uint32_t got = sj_ent_comp_vtable_to_tid_r25(
        (uintptr_t)MOCK_PIE_BASE + cases[i].rva, (uintptr_t)MOCK_PIE_BASE);
    assert(got == cases[i].tid);
  }
  /* Network must NEVER map to the old buggy 0xe3406024u */
  assert(sj_ent_comp_vtable_to_tid_r25(
             (uintptr_t)MOCK_PIE_BASE + RVA_VTBL_NETWORK,
             (uintptr_t)MOCK_PIE_BASE) != 0xe3406024u);
  /* Unknown vtable & below-PIE address must return 0 (safe virtual fallback) */
  assert(sj_ent_comp_vtable_to_tid_r25((uintptr_t)MOCK_PIE_BASE + 0x123456UL,
                                       (uintptr_t)MOCK_PIE_BASE) == 0u);
  assert(sj_ent_comp_vtable_to_tid_r25((uintptr_t)MOCK_PIE_BASE - 8u,
                                       (uintptr_t)MOCK_PIE_BASE) == 0u);
  assert(sj_ent_comp_vtable_to_tid_r25(0u, (uintptr_t)MOCK_PIE_BASE) == 0u);
}

static void test_opt68a_sorted_attach_pos(void)
{
  uint32_t arr[16];
  size_t n = 0, i, pos;
  int exists = -1;
  static const uint32_t seq[9] = {
    0x64d5c3eeu, /* Network */
    0x36e2166cu, /* Transform */
    0x1f59da00u, /* AnimState */
    0xeea70effu, /* SoundEmitter */
    0xea2ffc07u, /* Physics */
    0x3f8e281eu, /* Follower */
    0xdf465b08u, /* MiniMapEntity */
    0xb7134338u, /* Light */
    0x56462bdfu  /* DynamicShadow */
  };

  /* Empty array */
  pos = sj_ent_attach_sorted_pos_u32(arr, 0, seq[0], &exists);
  assert(pos == 0 && exists == 0);
  /* NULL out_exists safety */
  assert(sj_ent_attach_sorted_pos_u32(arr, 0, seq[0], NULL) == 0);

  /* Insert all 9 component TypeIDs maintaining strict ascending order */
  for (i = 0; i < 9; i++) {
    size_t j;
    pos = sj_ent_attach_sorted_pos_u32(arr, n, seq[i], &exists);
    assert(exists == 0);
    for (j = n; j > pos; j--)
      arr[j] = arr[j - 1u];
    arr[pos] = seq[i];
    n++;
  }
  assert(n == 9);
  for (i = 1; i < n; i++)
    assert(arr[i - 1u] < arr[i]);

  /* Duplicate checks for every element */
  for (i = 0; i < 9; i++) {
    pos = sj_ent_attach_sorted_pos_u32(arr, n, seq[i], &exists);
    assert(exists == 1 && arr[pos] == seq[i]);
  }
  /* Min & max boundary insertions */
  pos = sj_ent_attach_sorted_pos_u32(arr, n, 0x00000001u, &exists);
  assert(pos == 0 && exists == 0);
  pos = sj_ent_attach_sorted_pos_u32(arr, n, 0xffffffffu, &exists);
  assert(pos == n && exists == 0);
}

static void test_opt68b_tag_add_cache(void)
{
  SjTagAddSlot *cache = (SjTagAddSlot *)calloc(SJ_TAG_ADD_CACHE_SIZE,
                                               sizeof(SjTagAddSlot));
  uint32_t out_h = 0;
  const char *out_i = NULL;
  char mut_buf[32];
  char long_buf[64];
  const char *intern_a = "INTERN_CHARACTER";
  const char *intern_b = "INTERN_PLAYER";

  assert(cache != NULL);

  /* NULL / empty safety */
  assert(sj_tag_add_cache_lookup_r25(NULL, "abc", &out_h, &out_i) == 0);
  assert(sj_tag_add_cache_lookup_r25(cache, NULL, &out_h, &out_i) == 0);
  assert(sj_tag_add_cache_lookup_r25(cache, "", &out_h, &out_i) == 0);

  /* Cold miss -> store -> warm hit */
  strcpy(mut_buf, "character");
  assert(sj_tag_add_cache_lookup_r25(cache, mut_buf, &out_h, &out_i) == 0);
  sj_tag_add_cache_store_r25(cache, mut_buf, strlen(mut_buf), 0x11223344u, intern_a);
  assert(sj_tag_add_cache_lookup_r25(cache, mut_buf, &out_h, &out_i) == 1);
  assert(out_h == 0x11223344u && out_i == intern_a);

  /* Same pointer but modified string content MUST miss (NUL-safe check!) */
  strcpy(mut_buf, "characteX");
  assert(sj_tag_add_cache_lookup_r25(cache, mut_buf, &out_h, &out_i) == 0);
  strcpy(mut_buf, "char");
  assert(sj_tag_add_cache_lookup_r25(cache, mut_buf, &out_h, &out_i) == 0);
  strcpy(mut_buf, "character2");
  assert(sj_tag_add_cache_lookup_r25(cache, mut_buf, &out_h, &out_i) == 0);

  /* Overwrite slot with new value at same pointer */
  strcpy(mut_buf, "player");
  sj_tag_add_cache_store_r25(cache, mut_buf, strlen(mut_buf), 0x55667788u, intern_b);
  assert(sj_tag_add_cache_lookup_r25(cache, mut_buf, &out_h, &out_i) == 1);
  assert(out_h == 0x55667788u && out_i == intern_b);

  /* Overlong string (>= SJ_TAG_ADD_KEY_MAX = 48) must safely not store/overflow */
  memset(long_buf, 'a', 55);
  long_buf[55] = '\0';
  sj_tag_add_cache_store_r25(cache, long_buf, 55, 0x99887766u, intern_a);
  assert(sj_tag_add_cache_lookup_r25(cache, long_buf, &out_h, &out_i) == 0);

  free(cache);
}

static void test_opt68b_tagset_add_merged(void)
{
  uint8_t tagset[0x50];
  uint32_t heap_buf[16];
  uint32_t *sbo;
  uint32_t i;
  static const uint32_t tags12[12] = {
    900u, 100u, 500u, 200u, 800u, 300u,
    700u, 400u, 600u, 150u, 950u, 50u
  };

  /* Initialize SBO cTagSet layout (+0x00..+0x2f SBO[12], +0x30 ptr, +0x38 heap,
     +0x40 count, +0x44 cap, +0x48 dirty). */
  memset(tagset, 0, sizeof(tagset));
  sbo = (uint32_t *)tagset;
  *(uint32_t **)(tagset + 0x30) = sbo;
  *(uint32_t **)(tagset + 0x38) = NULL;
  *(uint32_t *)(tagset + 0x40) = 0u;
  *(uint32_t *)(tagset + 0x44) = 12u;
  tagset[0x48] = 0u;

  /* Insert 12 tags out of order: each returns 2 and sets dirty=1 */
  for (i = 0; i < 12; i++) {
    tagset[0x48] = 0u;
    assert(sj_tagset_add_merged_u32(tagset, tags12[i]) == 2);
    assert(tagset[0x48] == 1u);
    assert(*(uint32_t *)(tagset + 0x40) == i + 1u);
  }
  /* Verify strict ascending sorted order */
  for (i = 1; i < 12; i++)
    assert(sbo[i - 1u] < sbo[i]);

  /* Duplicate check MUST return 1 and leave dirty=0 untouched */
  for (i = 0; i < 12; i++) {
    tagset[0x48] = 0u;
    assert(sj_tagset_add_merged_u32(tagset, tags12[i]) == 1);
    assert(tagset[0x48] == 0u);
    assert(*(uint32_t *)(tagset + 0x40) == 12u);
  }

  /* 13th distinct tag in full SBO MUST return 0 (spill to 0x3463f0) */
  tagset[0x48] = 0u;
  assert(sj_tagset_add_merged_u32(tagset, 999u) == 0);
  assert(tagset[0x48] == 0u);
  assert(*(uint32_t *)(tagset + 0x40) == 12u);

  /* Switch to heap buffer with cap=14, count=12 */
  memcpy(heap_buf, sbo, 12u * sizeof(uint32_t));
  *(uint32_t **)(tagset + 0x30) = heap_buf;
  *(uint32_t **)(tagset + 0x38) = heap_buf;
  *(uint32_t *)(tagset + 0x40) = 12u;
  *(uint32_t *)(tagset + 0x44) = 14u;

  /* Insert 2 more inline into heap */
  assert(sj_tagset_add_merged_u32(tagset, 25u) == 2);
  assert(sj_tagset_add_merged_u32(tagset, 999u) == 2);
  assert(*(uint32_t *)(tagset + 0x40) == 14u);
  for (i = 1; i < 14; i++)
    assert(heap_buf[i - 1u] < heap_buf[i]);
  /* Duplicate in full heap still returns 1 */
  assert(sj_tagset_add_merged_u32(tagset, 25u) == 1);
  /* New tag in full heap returns 0 (grow via 0x3463f0) */
  assert(sj_tagset_add_merged_u32(tagset, 1234u) == 0);

  /* NULL ptr safety */
  *(uint32_t **)(tagset + 0x30) = NULL;
  assert(sj_tagset_add_merged_u32(tagset, 42u) == 0);
}

static void test_opt68c_setshape_flags(void)
{
  const float pos_zero = +0.0f;
  const float neg_zero = -0.0f;
  const float nan_val = (float)NAN;
  const float pos_inf = (float)INFINITY;
  const float neg_inf = -(float)INFINITY;

  /* mass == +0.0f or -0.0f => sets bit 0, preserves upper 31 bits */
  assert(sj_phys_setshape_fix_flags_r25(0x00000000u, pos_zero) == 0x00000001u);
  assert(sj_phys_setshape_fix_flags_r25(0xdeadbeeeu, pos_zero) == 0xdeadbeefu);
  assert(sj_phys_setshape_fix_flags_r25(0xdeadbeeeu, neg_zero) == 0xdeadbeefu);
  assert(sj_phys_setshape_fix_flags_r25(0x00000005u, pos_zero) == 0x00000005u);

  /* mass != 0 (positive, negative, inf, -inf, NaN) => clears bit 0, preserves rest */
  assert(sj_phys_setshape_fix_flags_r25(0x00000001u, 1.0f) == 0x00000000u);
  assert(sj_phys_setshape_fix_flags_r25(0xdeadbeefu, 50.0f) == 0xdeadbeeeu);
  assert(sj_phys_setshape_fix_flags_r25(0xdeadbeefu, -1.0f) == 0xdeadbeeeu);
  assert(sj_phys_setshape_fix_flags_r25(0xdeadbeefu, pos_inf) == 0xdeadbeeeu);
  assert(sj_phys_setshape_fix_flags_r25(0xdeadbeefu, neg_inf) == 0xdeadbeeeu);
  assert(sj_phys_setshape_fix_flags_r25(0xdeadbeefu, nan_val) == 0xdeadbeeeu);
  assert(sj_phys_setshape_fix_flags_r25(0x00000004u, 10.0f) == 0x00000004u);
}

static void ref_bt_compound_calc_inertia(const float local_min[3],
                                         const float local_max[3],
                                         float margin, float mass,
                                         float out[3])
{
  /* Exact Bullet 2.x btCompoundShape::getAabb(Identity) + calculateLocalInertia */
  float local_half[3], local_center[3], aabb_min[3], aabb_max[3];
  float half_ext[3], lx, ly, lz, m12;
  int i;
  for (i = 0; i < 3; i++) {
    local_half[i]   = 0.5f * (local_max[i] - local_min[i]) + margin;
    local_center[i] = 0.5f * (local_max[i] + local_min[i]);
    aabb_min[i] = local_center[i] - local_half[i];
    aabb_max[i] = local_center[i] + local_half[i];
    half_ext[i] = 0.5f * (aabb_max[i] - aabb_min[i]);
  }
  lx = 2.0f * half_ext[0];
  ly = 2.0f * half_ext[1];
  lz = 2.0f * half_ext[2];
  m12 = mass / 12.0f;
  out[0] = m12 * (ly * ly + lz * lz);
  out[1] = m12 * (lx * lx + lz * lz);
  out[2] = m12 * (lx * lx + ly * ly);
}

static void test_opt68c_compound_inertia(void)
{
  static const struct {
    float mn[3];
    float mx[3];
    float margin;
    float mass;
  } cases[] = {
    { { -0.5f, -1.0f, -0.5f }, { 0.5f,  1.0f,  0.5f }, 0.0f,  50.0f },
    { { -0.5f, -1.0f, -0.5f }, { 0.5f,  1.0f,  0.5f }, 0.04f, 50.0f },
    { {  1.2f, -3.5f,  0.1f }, { 4.8f,  2.1f,  6.7f }, 0.04f, 12.5f },
    { { -2.0f, -2.0f, -2.0f }, { 2.0f,  2.0f,  2.0f }, 0.0f,   0.0f },
    { { -0.25f, 0.0f, -0.25f }, { 0.25f, 1.5f, 0.25f }, 0.02f, 1.0f },
  };
  size_t i;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    float got[4] = { -1.0f, -1.0f, -1.0f, 1234.5f };
    float ref[3] = { 0.0f, 0.0f, 0.0f };
    sj_bt_compound_calc_inertia_r25(cases[i].mn, cases[i].mx,
                                    cases[i].margin, cases[i].mass, got);
    ref_bt_compound_calc_inertia(cases[i].mn, cases[i].mx,
                                 cases[i].margin, cases[i].mass, ref);
    /* Bit-for-bit exact match + padding float got[3] untouched */
    assert(memcmp(got, ref, 3u * sizeof(float)) == 0);
    assert(got[3] == 1234.5f);
  }
}

int main(void)
{
  test_opt68a_vtable_to_tid();
  test_opt68a_sorted_attach_pos();
  test_opt68b_tag_add_cache();
  test_opt68b_tagset_add_merged();
  test_opt68c_setshape_flags();
  test_opt68c_compound_inertia();
  printf("test_dst_opt_linux_r25: ALL PASSED\n");
  return 0;
}
