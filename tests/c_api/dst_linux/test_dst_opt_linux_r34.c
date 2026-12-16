/*
** Round 34B (Opts 75A..D) unit tests for Linux server C++ engine opts.
** Compiled with -DSTARVEJIT_OPT_UNIT_TEST under ASan + UBSan + LSan.
*/

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sj_dst_opt_linux.h"

static int g_fail = 0;

#define CHECK(cond, msg) do { \
  if (!(cond)) { \
    fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
    g_fail++; \
  } \
} while (0)

/* 1. Opt 75A: Padding-indexed dense SjEntNetCache, SetPristine clean skip,
      Replica3+0x18c generation stamp, and GCstr-aware flat hash cache. */
static void test_opt75a_padding_and_hash_cache(void)
{
  uint8_t ent_a[0x200];
  uint8_t ent_b[0x200];
  SjEntNetCache cache_a;
  SjEntNetCache cache_b;
  void *dense[4];

  memset(ent_a, 0, sizeof(ent_a));
  memset(ent_b, 0, sizeof(ent_b));
  memset(&cache_a, 0, sizeof(cache_a));
  memset(&cache_b, 0, sizeof(cache_b));
  cache_a.ent = ent_a;
  cache_b.ent = ent_b;
  dense[0] = &cache_a;
  dense[1] = &cache_b;
  dense[2] = NULL;
  dense[3] = NULL;

  /* 0 index -> NULL */
  CHECK(sj_ent_dense_pad_get_r34(ent_a, dense, 2u) == NULL, "pad_idx 0 -> NULL");
  /* Valid 1-based index -> exact match */
  *(uint32_t *)(ent_a + 0x1fc) = 1u;
  *(uint32_t *)(ent_b + 0x1fc) = 2u;
  CHECK(sj_ent_dense_pad_get_r34(ent_a, dense, 2u) == &cache_a, "pad_idx 1 -> cache_a");
  CHECK(sj_ent_dense_pad_get_r34(ent_b, dense, 2u) == &cache_b, "pad_idx 2 -> cache_b");
  /* Out-of-bounds or mismatched c->ent -> safe NULL */
  *(uint32_t *)(ent_b + 0x1fc) = 1u; /* points to cache_a whose ent == ent_a != ent_b */
  CHECK(sj_ent_dense_pad_get_r34(ent_b, dense, 2u) == NULL, "mismatched ent -> NULL");
  *(uint32_t *)(ent_b + 0x1fc) = 99u;
  CHECK(sj_ent_dense_pad_get_r34(ent_b, dense, 2u) == NULL, "oob pad_idx -> NULL");
  CHECK(sj_ent_dense_pad_get_r34(NULL, dense, 2u) == NULL, "NULL ent -> NULL");

  /* SetPristine clean skip */
  CHECK(sj_set_pristine_can_skip_nv_r34(0ULL, 0x02u, 0x02u) == 1, "0 nodes -> skip");
  CHECK(sj_set_pristine_can_skip_nv_r34(12ULL, 0x00u, 0x00u) == 1, "clean e[1a8]==e[1a9]==0 -> skip");
  CHECK(sj_set_pristine_can_skip_nv_r34(12ULL, 0x02u, 0x00u) == 0, "ever_dirty!=0 -> must clear");
  CHECK(sj_set_pristine_can_skip_nv_r34(12ULL, 0x00u, 0x02u) == 0, "cur_dirty!=0 -> must clear");

  /* Replica3+0x18c generation stamp */
  {
    uint8_t rep[0x190];
    memset(rep, 0, sizeof(rep));
    CHECK(sj_rm_gen_stamp_is_present_r34(rep, 1u) == 0, "fresh rep gen 0 != 1");
    *(uint32_t *)(rep + 0x18c) = 1u;
    CHECK(sj_rm_gen_stamp_is_present_r34(rep, 1u) == 1, "stamped rep gen 1 == 1");
    CHECK(sj_rm_gen_stamp_is_present_r34(rep, 2u) == 0, "after clear gen 1 != 2");
    CHECK(sj_rm_gen_stamp_is_present_r34(rep, 0u) == 0, "cur_gen 0 always false");
    CHECK(sj_rm_gen_stamp_is_present_r34(NULL, 1u) == 0, "NULL rep always false");
  }

  /* GCstr-aware flat hash cache (exact parity, GC reuse safety, embedded NUL, long string) */
  {
    SjGcstrHashSlotR34 *cache = (SjGcstrHashSlotR34 *)calloc(
        SJ_GCSTR_HASH_CACHE_SIZE_R34, sizeof(SjGcstrHashSlotR34));
    const char *s1 = "idle_loop";
    const char *s2 = "Idle_Loop";
    const char *s3 = "override_symbol_longer_than_44_bytes_0123456789_xyz";
    char reuse_buf[16];
    uint32_t h1, h2, h3, hr1, hr2;

    CHECK(cache != NULL, "alloc gcstr hash cache");
    h1 = sj_gcstr_hash_cache_lookup_r34(cache, s1, 0x12345u, (uint32_t)strlen(s1), s1);
    CHECK(h1 == sj_string_hash_fast(s1), "miss computes exact Klei hash");
    CHECK(sj_gcstr_hash_cache_lookup_r34(cache, s1, 0x12345u, (uint32_t)strlen(s1), s1) == h1,
          "hit returns exact Klei hash");
    h2 = sj_gcstr_hash_cache_lookup_r34(cache, s2, 0x54321u, (uint32_t)strlen(s2), s2);
    CHECK(h2 == h1, "case-insensitive Klei hash parity");

    /* Simulate GC freeing & reallocating a different string at the exact same address/hash/len */
    memcpy(reuse_buf, "alpha", 6u);
    hr1 = sj_gcstr_hash_cache_lookup_r34(cache, reuse_buf, 0x777u, 5u, reuse_buf);
    CHECK(hr1 == sj_string_hash_fast("alpha"), "reuse_buf alpha");
    memcpy(reuse_buf, "omega", 6u);
    hr2 = sj_gcstr_hash_cache_lookup_r34(cache, reuse_buf, 0x777u, 5u, reuse_buf);
    CHECK(hr2 == sj_string_hash_fast("omega") && hr2 != hr1, "GC reuse detected via memcmp");

    /* Long string (> 44B) bypasses cache safely */
    h3 = sj_gcstr_hash_cache_lookup_r34(cache, s3, 0x999u, (uint32_t)strlen(s3), s3);
    CHECK(h3 == sj_string_hash_fast(s3), "long string exact Klei hash");

    /* Empty / NULL safety */
    CHECK(sj_gcstr_hash_cache_lookup_r34(cache, s1, 0u, 0u, "") == 0u, "empty string -> 0");
    CHECK(sj_gcstr_hash_cache_lookup_r34(cache, NULL, 0u, 0u, NULL) == 0u, "NULL string -> 0");

    /* Verify sj_cstr_hash_cached strcmp upgrade handles GC reuse safely */
    {
      SjCstrHashSlot *ccache = (SjCstrHashSlot *)calloc(
          SJ_CSTR_HASH_CACHE_SIZE, sizeof(SjCstrHashSlot));
      char cbuf[32];
      uint32_t ch1, ch2;
      CHECK(ccache != NULL, "alloc cstr hash cache");
      strcpy(cbuf, "player_ghost");
      ch1 = sj_cstr_hash_cached(ccache, cbuf);
      CHECK(ch1 == sj_string_hash_fast("player_ghost"), "cstr cache miss");
      CHECK(sj_cstr_hash_cached(ccache, cbuf) == ch1, "cstr cache hit");
      strcpy(cbuf, "ab"); /* shorter string at exact same address! */
      ch2 = sj_cstr_hash_cached(ccache, cbuf);
      CHECK(ch2 == sj_string_hash_fast("ab") && ch2 != ch1, "cstr cache shorter reuse ASan-safe");
      free(ccache);
    }

    free(cache);
  }
}

/* 2. Opt 75B: Monotonic tag bloom, per-cell pos epoch hash, and O(K) PostUpdate gate. */
static void test_opt75b_findents_and_postupdate(void)
{
  uint64_t added = 0ULL;
  uint64_t epoch = 1ULL;
  uint32_t tags[12];
  int flushes = 0;
  int i;

  for (i = 0; i < 12; i++)
    tags[i] = sj_string_hash_fast("tag_base") + (uint32_t)(i * 2654435761u + 17u);

  /* First tag sets <=2 bits, must NOT flush global epoch */
  CHECK(sj_fe_bloom_add_tag_r34(&added, &epoch, tags[0]) == 0, "1st add_tag no flush");
  CHECK(epoch == 1ULL && added != 0ULL, "1st add_tag records bloom bits");

  /* Verify eff_bloom is a valid superset for must/oneof/cant */
  {
    uint64_t ent_bloom = sj_fe_tag_bloom_hash_r31(tags[1]);
    uint64_t eff = sj_fe_bloom_eff_r34(ent_bloom, added);
    uint64_t m0 = sj_fe_tag_bloom_hash_r31(tags[0]);
    uint64_t m1 = sj_fe_tag_bloom_hash_r31(tags[1]);
    CHECK((eff & m0) == m0, "eff_bloom contains newly added tag bits");
    CHECK((eff & m1) == m1, "eff_bloom preserves original tag bits");
    CHECK(sj_fe_bloom_may_match_r31(eff, m0, 0ULL, 0u) == 1, "must matches eff_bloom");
    /* cant check: (eff & m0) != 0 means "run exact check", NEVER auto-reject! */
    CHECK((eff & m0) != 0ULL, "cant sees added bloom -> triggers exact etags check");
  }

  /* Adding enough distinct tags eventually triggers popcount >= 8 flush */
  for (i = 1; i < 12; i++)
    flushes += sj_fe_bloom_add_tag_r34(&added, &epoch, tags[i]);
  CHECK(flushes >= 1 && epoch == (uint64_t)(1 + flushes),
        "popcount >= 8 flushes added_bloom and bumps global epoch");
  CHECK(__builtin_popcountll(added) < 8, "post-flush added_bloom stays < 8 bits");

  /* Per-cell pos epoch index bounds & distribution */
  {
    uint32_t idx_a = sj_fe_pos_epoch_idx_r34(0, 0);
    uint32_t idx_b = sj_fe_pos_epoch_idx_r34(1, 0);
    uint32_t idx_c = sj_fe_pos_epoch_idx_r34(-3, 7);
    CHECK(idx_a < 256u && idx_b < 256u && idx_c < 256u, "pos epoch idx in [0..255]");
    CHECK(idx_a != idx_b && idx_b != idx_c, "distinct cells hash to distinct epoch buckets");
  }

  /* O(K) filtered PostUpdateComponents gate */
  CHECK(sj_postupdate_should_use_ent_driven_r34(10u, 500u, 1, 2) == 1, "small filter -> O(K)");
  CHECK(sj_postupdate_should_use_ent_driven_r34(250u, 500u, 1, 2) == 0, "fcnt*2 == total -> pool");
  CHECK(sj_postupdate_should_use_ent_driven_r34(300u, 500u, 1, 2) == 0, "large filter -> pool");
  CHECK(sj_postupdate_should_use_ent_driven_r34(10u, 500u, 0, 2) == 0, "unknown pool -> pool");
  CHECK(sj_postupdate_should_use_ent_driven_r34(10u, 500u, 1, 0) == 0, "0 active pools -> skip");
  CHECK(sj_postupdate_should_use_ent_driven_r34(0u, 500u, 1, 2) == 0, "empty filter -> 0");
}

/* 3. Opt 75C: RM3 OnUserReplicaPreSerializeTick dirty-only reset + deref removal + overflow. */
static void test_opt75c_rm3_preser_dirty(void)
{
  uint8_t reps[6][0x180];
  void *all_reps[6];
  void *dirty_buf[3];
  SjRm3PreSerDirtyR34 st;
  int i;

  for (i = 0; i < 6; i++) {
    memset(reps[i], 0, sizeof(reps[i]));
    all_reps[i] = reps[i];
  }
  st.items = dirty_buf;
  st.cnt = 0u;
  st.cap = 3u;
  st.any_set = 0;
  st.overflow = 0;

  /* 0 dirty -> O(1) instant return */
  CHECK(sj_rm3_preser_drain_r34(&st, all_reps, 6u) == 0u, "clean tick clears 0");

  /* 2 dirty replicas -> clears ONLY those 2, leaves others untouched */
  reps[1][0x178] = 1u;
  reps[4][0x178] = 1u;
  sj_rm3_preser_record_r34(&st, reps[1]);
  sj_rm3_preser_record_r34(&st, reps[4]);
  CHECK(st.cnt == 2u && st.any_set == 1 && st.overflow == 0, "recorded 2 dirty reps");
  CHECK(sj_rm3_preser_drain_r34(&st, all_reps, 6u) == 2u, "drained exact 2 dirty reps");
  CHECK(reps[1][0x178] == 0u && reps[4][0x178] == 0u, "cleared dirty flags");
  CHECK(st.cnt == 0u && st.any_set == 0 && st.overflow == 0, "state reset after drain");

  /* Dereference removal prevents touching freed pointer */
  reps[0][0x178] = 1u;
  reps[2][0x178] = 1u;
  sj_rm3_preser_record_r34(&st, reps[0]);
  sj_rm3_preser_record_r34(&st, reps[2]);
  sj_rm3_preser_remove_r34(&st, reps[0]);
  CHECK(st.cnt == 1u && st.items[0] == reps[2], "swap-removed dereferenced rep[0]");
  CHECK(sj_rm3_preser_drain_r34(&st, all_reps, 6u) == 1u, "drained only surviving rep[2]");
  CHECK(reps[2][0x178] == 0u && reps[0][0x178] == 1u, "removed rep[0] never touched");
  reps[0][0x178] = 0u;

  /* Overflow falls back cleanly to full all_reps scan */
  for (i = 0; i < 6; i++) {
    reps[i][0x178] = 1u;
    sj_rm3_preser_record_r34(&st, reps[i]);
  }
  CHECK(st.overflow == 1 && st.any_set == 1, "overflow flag set at > cap");
  CHECK(sj_rm3_preser_drain_r34(&st, all_reps, 6u) == 6u, "overflow drains all 6 reps");
  for (i = 0; i < 6; i++)
    CHECK(reps[i][0x178] == 0u, "all reps cleared on overflow");
  CHECK(st.cnt == 0u && st.any_set == 0 && st.overflow == 0, "state reset after overflow");
}

/* 4. Opt 75D: Sim:GetRealTime exact arithmetic, Pathfinder NUM2 pack, KleiMalloc gate. */
static void test_opt75d_wave12_and_kleimalloc(void)
{
  double out[2] = { 0.0, 0.0 };

  /* Sim:GetRealTime matches (int)((float)ticks / 1e6f) * 1000 */
  CHECK(sj_sim_realtime_ms_r34(0LL) == 0.0, "0 ticks -> 0 ms");
  CHECK(sj_sim_realtime_ms_r34(999999LL) == 0.0, "0.999999s -> trunc 0 ms");
  CHECK(sj_sim_realtime_ms_r34(1000000LL) == 1000.0, "1.0s -> 1000 ms");
  CHECK(sj_sim_realtime_ms_r34(12345678LL) == 12000.0, "12.345s -> 12000 ms");

  /* Pathfinder:GetPathTileIndexFromPoint NUM2 pack */
  sj_pf_tile_index_pack_r34(-42, 1024, out);
  CHECK(out[0] == -42.0 && out[1] == 1024.0, "pf tile index pack exact");

  /* KleiMalloc fast-tail flag gate */
  CHECK(sj_klei_malloc_can_fast_r34(0u) == 1, "tracker off -> fast malloc/free");
  CHECK(sj_klei_malloc_can_fast_r34(1u) == 0, "tracker on -> fallback KleiMalloc");
}

int main(void)
{
  test_opt75a_padding_and_hash_cache();
  test_opt75b_findents_and_postupdate();
  test_opt75c_rm3_preser_dirty();
  test_opt75d_wave12_and_kleimalloc();
  if (g_fail) {
    fprintf(stderr, "test_dst_opt_linux_r34: %d failures\n", g_fail);
    return 1;
  }
  printf("test_dst_opt_linux_r34: ALL 4 SUITES PASSED\n");
  return 0;
}
