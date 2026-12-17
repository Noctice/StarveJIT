/*
** Unit tests for StarveJIT Round 20 Linux DST Server C++ Engine Optimizations
** (Opts 63A-63D):
**   - Opt 63A: Mmap + MADV_WILLNEED ZIP EOCD/CD/LFH parser & FNV-1a lookup
**   - Opt 63B: Scalar NetVar apply (float/u8/i16/u16/i32/u32/bool/hash) &
**              net_string unchanged fast-check
**   - Opt 63D: Full 11-class networked component clean check & PostSerialize
**              no-op check (SoundEmitter, DynamicShadow, ShardClient, AnimState,
**              Transform, Physics, MiniMap, Light, LightWatcher, GroundCreep,
**              MapExplorer)
**
** Build & run under ASan+UBSan+LSan:
**   gcc -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
**     -fno-omit-frame-pointer -DSTARVEJIT=1 -DSTARVEJIT_OPT_UNIT_TEST=1 \
**     -Ivm/src -Idst dst/sj_dst_opt_linux.c tests/c_api/test_dst_opt_linux_r20.c \
**     -lm -lpthread -o /tmp/test_dst_opt_linux_r20 && /tmp/test_dst_opt_linux_r20
*/

#include <assert.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sj_dst_opt_linux.h"

static void wr_le16(uint8_t *p, uint16_t v)
{
  p[0] = (uint8_t)(v & 0xffu);
  p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void wr_le32(uint8_t *p, uint32_t v)
{
  p[0] = (uint8_t)(v & 0xffu);
  p[1] = (uint8_t)((v >> 8) & 0xffu);
  p[2] = (uint8_t)((v >> 16) & 0xffu);
  p[3] = (uint8_t)((v >> 24) & 0xffu);
}

typedef struct TestZipFileSpec {
  const char *name;
  const uint8_t *data;
  uint32_t comp_size;
  uint32_t uncomp_size;
  uint16_t method;
  uint16_t flags;
  uint16_t lfh_extra_len;
} TestZipFileSpec;

static uint8_t *build_synthetic_zip(const TestZipFileSpec *specs, size_t n,
                                    const char *eocd_comment,
                                    size_t *out_len)
{
  size_t cmt_len = eocd_comment ? strlen(eocd_comment) : 0u;
  size_t total = 22u + cmt_len;
  uint32_t *lhdr_offs = (uint32_t *)calloc(n ? n : 1u, sizeof(uint32_t));
  size_t i, cur = 0, cd_off, cd_size;
  uint8_t *buf;

  assert(lhdr_offs != NULL);
  for (i = 0; i < n; i++) {
    size_t nlen = strlen(specs[i].name);
    total += 30u + nlen + specs[i].lfh_extra_len + specs[i].comp_size;
    total += 46u + nlen;
  }
  buf = (uint8_t *)calloc(total, 1u);
  assert(buf != NULL);

  /* Local File Headers + payloads */
  for (i = 0; i < n; i++) {
    size_t nlen = strlen(specs[i].name);
    lhdr_offs[i] = (uint32_t)cur;
    buf[cur + 0] = 0x50u; buf[cur + 1] = 0x4bu;
    buf[cur + 2] = 0x03u; buf[cur + 3] = 0x04u;
    wr_le16(buf + cur + 6u, specs[i].flags);
    wr_le16(buf + cur + 8u, specs[i].method);
    wr_le32(buf + cur + 18u, specs[i].comp_size);
    wr_le32(buf + cur + 22u, specs[i].uncomp_size);
    wr_le16(buf + cur + 26u, (uint16_t)nlen);
    wr_le16(buf + cur + 28u, specs[i].lfh_extra_len);
    memcpy(buf + cur + 30u, specs[i].name, nlen);
    cur += 30u + nlen + specs[i].lfh_extra_len;
    if (specs[i].comp_size > 0u && specs[i].data)
      memcpy(buf + cur, specs[i].data, specs[i].comp_size);
    cur += specs[i].comp_size;
  }

  /* Central Directory */
  cd_off = cur;
  for (i = 0; i < n; i++) {
    size_t nlen = strlen(specs[i].name);
    buf[cur + 0] = 0x50u; buf[cur + 1] = 0x4bu;
    buf[cur + 2] = 0x01u; buf[cur + 3] = 0x02u;
    wr_le16(buf + cur + 8u, specs[i].flags);
    wr_le16(buf + cur + 10u, specs[i].method);
    wr_le32(buf + cur + 20u, specs[i].comp_size);
    wr_le32(buf + cur + 24u, specs[i].uncomp_size);
    wr_le16(buf + cur + 28u, (uint16_t)nlen);
    wr_le16(buf + cur + 30u, 0u);
    wr_le16(buf + cur + 32u, 0u);
    wr_le32(buf + cur + 42u, lhdr_offs[i]);
    memcpy(buf + cur + 46u, specs[i].name, nlen);
    cur += 46u + nlen;
  }
  cd_size = cur - cd_off;

  /* EOCD */
  buf[cur + 0] = 0x50u; buf[cur + 1] = 0x4bu;
  buf[cur + 2] = 0x05u; buf[cur + 3] = 0x06u;
  wr_le16(buf + cur + 4u, 0u);
  wr_le16(buf + cur + 6u, 0u);
  wr_le16(buf + cur + 8u, (uint16_t)n);
  wr_le16(buf + cur + 10u, (uint16_t)n);
  wr_le32(buf + cur + 12u, (uint32_t)cd_size);
  wr_le32(buf + cur + 16u, (uint32_t)cd_off);
  wr_le16(buf + cur + 20u, (uint16_t)cmt_len);
  if (cmt_len > 0u)
    memcpy(buf + cur + 22u, eocd_comment, cmt_len);
  cur += 22u + cmt_len;

  assert(cur == total);
  free(lhdr_offs);
  *out_len = total;
  return buf;
}

static void test_opt63a_mmap_zip_parser(void)
{
  static const uint8_t d_main[] = "return 'hello main'\n";
  static const uint8_t d_defl[] = { 0x03, 0x00, 0xaa, 0xbb, 0xcc };
  static const uint8_t d_dup2[] = "second_copy";
  static const uint8_t d_enc[]  = "secret";
  static const uint8_t d_m9[]   = "deflate64";
  TestZipFileSpec specs[] = {
    { "scripts/main.lua", d_main, sizeof(d_main) - 1u, sizeof(d_main) - 1u, 0u, 0u, 8u },
    { "scripts/hound.lua", d_defl, sizeof(d_defl), 123u, 8u, 0u, 0u },
    { "scripts/empty.lua", NULL, 0u, 0u, 0u, 0u, 4u },
    { "scripts/dup.lua", d_main, 5u, 5u, 0u, 0u, 0u },
    { "scripts/dup.lua", d_dup2, sizeof(d_dup2) - 1u, sizeof(d_dup2) - 1u, 0u, 0u, 0u },
    { "scripts/enc.lua", d_enc, sizeof(d_enc) - 1u, sizeof(d_enc) - 1u, 0u, 0x0001u, 0u },
    { "scripts/badmethod.lua", d_m9, sizeof(d_m9) - 1u, sizeof(d_m9) - 1u, 9u, 0u, 0u },
  };
  size_t zlen = 0;
  uint8_t *zbuf = build_synthetic_zip(specs, sizeof(specs) / sizeof(specs[0]),
                                      "StarveJIT-EOCD-Comment", &zlen);
  SjMmapZipIndex idx;
  const SjMmapZipEntry *e;
  const uint8_t *dp = NULL;
  uint32_t csz = 0u;

  assert(sj_mmap_zip_parse_index(zbuf, zlen, &idx) == 1);
  assert(idx.count == 7u);

  /* STORED entry with non-zero LFH extra field */
  e = sj_mmap_zip_lookup(&idx, "scripts/main.lua", strlen("scripts/main.lua"));
  assert(e != NULL);
  assert(e->method == 0u);
  assert(e->uncomp_size == sizeof(d_main) - 1u);
  assert(sj_mmap_zip_resolve_data(&idx, e, &dp, &csz) == 1);
  assert(csz == sizeof(d_main) - 1u);
  assert(memcmp(dp, d_main, csz) == 0);

  /* DEFLATE entry */
  e = sj_mmap_zip_lookup(&idx, "scripts/hound.lua", strlen("scripts/hound.lua"));
  assert(e != NULL && e->method == 8u && e->uncomp_size == 123u);
  assert(sj_mmap_zip_resolve_data(&idx, e, &dp, &csz) == 1);
  assert(csz == sizeof(d_defl) && memcmp(dp, d_defl, csz) == 0);

  /* Empty STORED entry */
  e = sj_mmap_zip_lookup(&idx, "scripts/empty.lua", strlen("scripts/empty.lua"));
  assert(e != NULL && e->comp_size == 0u && e->uncomp_size == 0u);
  assert(sj_mmap_zip_resolve_data(&idx, e, &dp, &csz) == 1 && csz == 0u);

  /* Duplicate filename -> later entry wins (matches libzip) */
  e = sj_mmap_zip_lookup(&idx, "scripts/dup.lua", strlen("scripts/dup.lua"));
  assert(e != NULL && e->uncomp_size == sizeof(d_dup2) - 1u);
  assert(sj_mmap_zip_resolve_data(&idx, e, &dp, &csz) == 1);
  assert(memcmp(dp, d_dup2, csz) == 0);

  /* Encrypted entry rejected by resolve_data (falls back cleanly to libzip) */
  e = sj_mmap_zip_lookup(&idx, "scripts/enc.lua", strlen("scripts/enc.lua"));
  assert(e != NULL);
  assert(sj_mmap_zip_resolve_data(&idx, e, &dp, &csz) == 0);

  /* Unsupported compression method (9) rejected by resolve_data */
  e = sj_mmap_zip_lookup(&idx, "scripts/badmethod.lua", strlen("scripts/badmethod.lua"));
  assert(e != NULL);
  assert(sj_mmap_zip_resolve_data(&idx, e, &dp, &csz) == 0);

  /* Missing file -> NULL */
  assert(sj_mmap_zip_lookup(&idx, "scripts/nonexistent.lua", 23u) == NULL);
  assert(sj_mmap_zip_lookup(&idx, "", 0u) == NULL);
  assert(sj_mmap_zip_lookup(NULL, "scripts/main.lua", 16u) == NULL);

  /* Corrupt LFH signature -> resolve_data rejects */
  e = sj_mmap_zip_lookup(&idx, "scripts/main.lua", strlen("scripts/main.lua"));
  zbuf[e->lhdr_off] = 0x00u;
  assert(sj_mmap_zip_resolve_data(&idx, e, &dp, &csz) == 0);
  zbuf[e->lhdr_off] = 0x50u;

  sj_mmap_zip_free(&idx);

  /* Corruption / boundary rejections under ASan */
  assert(sj_mmap_zip_parse_index(NULL, 0u, &idx) == 0);
  assert(sj_mmap_zip_parse_index(zbuf, 21u, &idx) == 0);
  assert(sj_mmap_zip_parse_index(zbuf, zlen - 1u, &idx) == 0); /* wrong comment len */

  /* Multi-disk EOCD rejected */
  {
    size_t eocd_off = zlen - 22u - strlen("StarveJIT-EOCD-Comment");
    wr_le16(zbuf + eocd_off + 4u, 1u);
    assert(sj_mmap_zip_parse_index(zbuf, zlen, &idx) == 0);
    wr_le16(zbuf + eocd_off + 4u, 0u);
    /* ZIP64 n_total == 0xffff rejected */
    wr_le16(zbuf + eocd_off + 8u, 0xffffu);
    wr_le16(zbuf + eocd_off + 10u, 0xffffu);
    assert(sj_mmap_zip_parse_index(zbuf, zlen, &idx) == 0);
  }
  free(zbuf);

  /* Real DST scripts.zip read-only verification if present on host */
  {
    const char *real_zip = getenv("STARVEJIT_DST_SCRIPTS_ZIP");
    int fd = (real_zip && real_zip[0]) ? open(real_zip, O_RDONLY) : -1;
    if (fd >= 0) {
      struct stat st;
      if (fstat(fd, &st) == 0 && st.st_size > 22) {
        void *mp = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (mp != MAP_FAILED) {
          SjMmapZipIndex ridx;
          assert(sj_mmap_zip_parse_index((const uint8_t *)mp, (size_t)st.st_size, &ridx) == 1);
          assert(ridx.count > 1000u);
          e = sj_mmap_zip_lookup(&ridx, "scripts/stategraphs/SGhound.lua",
                                 strlen("scripts/stategraphs/SGhound.lua"));
          assert(e != NULL && e->method == 8u && e->uncomp_size > 10000u);
          assert(sj_mmap_zip_resolve_data(&ridx, e, &dp, &csz) == 1 && csz == e->comp_size);
          e = sj_mmap_zip_lookup(&ridx, "scripts/prefabs/inventoryitem_classified.lua",
                                 strlen("scripts/prefabs/inventoryitem_classified.lua"));
          assert(e != NULL && e->method == 8u && e->uncomp_size > 1000u);
          assert(sj_mmap_zip_resolve_data(&ridx, e, &dp, &csz) == 1);
          assert(sj_mmap_zip_lookup(&ridx, "scripts/definitely_does_not_exist.lua", 37u) == NULL);
          printf("  [live scripts.zip verified: %u entries indexed]\n", ridx.count);
          sj_mmap_zip_free(&ridx);
          munmap(mp, (size_t)st.st_size);
        }
      }
      close(fd);
    }
  }
}

static void test_opt63b_nv_scalar_and_string(void)
{
  uint8_t nv[0x50];

  /* float (kind=0): normal change, identical, -0/+0, NaN!=NaN, force bit 0x04 */
  memset(nv, 0, sizeof(nv));
  assert(sj_nv_scalar_apply_num(nv, 0, 0.0) == 0);
  assert(sj_nv_scalar_apply_num(nv, 0, 1.5) == 1);
  assert(*(float *)(nv + 0x38) == 1.5f);
  assert(sj_nv_scalar_apply_num(nv, 0, 1.5) == 0);
  nv[0x08] = 0x04u; /* force bit */
  assert(sj_nv_scalar_apply_num(nv, 0, 1.5) == 1);
  nv[0x08] = 0x00u;
  assert(sj_nv_scalar_apply_num(nv, 0, (double)NAN) == 1);
  assert(sj_nv_scalar_apply_num(nv, 0, (double)NAN) == 1); /* NaN != NaN */

  /* u8 (kind=1): byte / tinybyte / smallbyte */
  memset(nv, 0, sizeof(nv));
  assert(sj_nv_scalar_apply_num(nv, 1, 0.0) == 0);
  assert(sj_nv_scalar_apply_num(nv, 1, 42.9) == 1);
  assert(nv[0x38] == 42u);
  assert(sj_nv_scalar_apply_num(nv, 1, 42.0) == 0);

  /* i16 (kind=2), u16 (kind=3), i32 (kind=4), u32 (kind=5) */
  memset(nv, 0, sizeof(nv));
  assert(sj_nv_scalar_apply_num(nv, 2, -1234.0) == 1);
  assert(*(int16_t *)(nv + 0x38) == -1234);
  assert(sj_nv_scalar_apply_num(nv, 2, -1234.0) == 0);

  memset(nv, 0, sizeof(nv));
  assert(sj_nv_scalar_apply_num(nv, 3, 60000.0) == 1);
  assert(*(uint16_t *)(nv + 0x38) == 60000u);
  assert(sj_nv_scalar_apply_num(nv, 3, 60000.0) == 0);

  memset(nv, 0, sizeof(nv));
  assert(sj_nv_scalar_apply_num(nv, 4, -1000000.0) == 1);
  assert(*(int32_t *)(nv + 0x38) == -1000000);
  assert(sj_nv_scalar_apply_num(nv, 4, -1000000.0) == 0);

  memset(nv, 0, sizeof(nv));
  assert(sj_nv_scalar_apply_num(nv, 5, 3000000000.0) == 1);
  assert(*(uint32_t *)(nv + 0x38) == 3000000000u);
  assert(sj_nv_scalar_apply_num(nv, 5, 3000000000.0) == 0);

  /* invalid kind -> -1 */
  assert(sj_nv_scalar_apply_num(nv, 99, 1.0) == -1);

  /* bool */
  memset(nv, 0, sizeof(nv));
  assert(sj_nv_scalar_apply_bool(nv, 0) == 0);
  assert(sj_nv_scalar_apply_bool(nv, 5) == 1);
  assert(nv[0x38] == 1u);
  assert(sj_nv_scalar_apply_bool(nv, 1) == 0);
  nv[0x08] = 0x04u;
  assert(sj_nv_scalar_apply_bool(nv, 1) == 1);

  /* hash */
  memset(nv, 0, sizeof(nv));
  *(uint32_t *)(nv + 0x3c) = 0xdeadbeefu;
  *(uint64_t *)(nv + 0x40) = 0x12345678ULL;
  assert(sj_nv_scalar_apply_hash(nv, 0u) == 0);
  assert(*(uint32_t *)(nv + 0x3c) == 0xdeadbeefu); /* untouched when unchanged */
  assert(sj_nv_scalar_apply_hash(nv, 0xabcdef01u) == 1);
  assert(*(uint32_t *)(nv + 0x38) == 0xabcdef01u);
  assert(*(uint32_t *)(nv + 0x3c) == 0u);
  assert(*(uint64_t *)(nv + 0x40) == 0ULL);
  assert(sj_nv_scalar_apply_hash(nv, 0xabcdef01u) == 0);

  /* net_string unchanged check */
  {
    uint8_t ss[0x30];
    memset(nv, 0, sizeof(nv));
    memset(ss, 0, sizeof(ss));
    assert(sj_nv_string_is_unchanged(nv, "abc") == 0); /* NULL ss */
    *(void **)(nv + 0x38) = ss;
    assert(sj_nv_string_is_unchanged(nv, "abc") == 0); /* NULL c_str */
    *(const char **)(ss + 0x20) = "wilson";
    assert(sj_nv_string_is_unchanged(nv, "wilson") == 1);
    assert(sj_nv_string_is_unchanged(nv, "wendy") == 0);
    assert(sj_nv_string_is_unchanged(nv, "") == 0);
    *(const char **)(ss + 0x20) = "";
    assert(sj_nv_string_is_unchanged(nv, "") == 1);
  }
}

static void test_opt63d_rm3_full_clean_and_postser(void)
{
  /* Construct a mock PIE address space holding all component vtables at exact RVAs. */
  const uintptr_t base = 0x10000000UL;
  /* Instead of mapping 5MB, allocate a small 0x20000-byte mock region at fake vtbl RVAs
     by placing base = (uintptr_t)arena - 0x516000UL! */
  uint8_t *arena = (uint8_t *)calloc(0x10000u, 1u);
  uintptr_t pie;
  void **v_null, **v_snd, **v_dsh, **v_shd, **v_tr, **v_as, **v_ph, **v_me, **v_unk;
  uint8_t comp_null[0x40], comp_snd[0x100], comp_dsh[0x60], comp_shd[0x60];
  uint8_t comp_tr[0x200], comp_as[0x120], comp_ph[0x100], comp_me[0x200], comp_unk[0x60];
  uint8_t p88_vec[0x18];
  uint8_t ent[0x220];
  void *comp_ptrs[7];

  (void)base;
  assert(arena != NULL);
  pie = (uintptr_t)arena - 0x516000UL;

  /* Wire vtable pointers inside arena */
  v_as   = (void **)(arena + (0x516a98UL - 0x516000UL));
  v_me   = (void **)(arena + (0x516c28UL - 0x516000UL));
  v_snd  = (void **)(arena + (0x5177c8UL - 0x516000UL));
  v_shd  = (void **)(arena + (0x5178a0UL - 0x516000UL));
  v_ph   = (void **)(arena + (0x518408UL - 0x516000UL));
  v_tr   = (void **)(arena + (0x518fe0UL - 0x516000UL));
  v_dsh  = (void **)(arena + (0x51e8b0UL - 0x516000UL));
  v_null = (void **)(arena + (0x51f000UL - 0x516000UL));
  v_unk  = (void **)(arena + (0x51f200UL - 0x516000UL));

  v_null[0x88 / 8] = (void *)(pie + 0x0a4270UL); /* GetNetNull */
  v_as[0x88 / 8]   = (void *)(pie + 0x06ea40UL);
  v_me[0x88 / 8]   = (void *)(pie + 0x06ea40UL);
  v_snd[0x88 / 8]  = (void *)(pie + 0x06ea40UL);
  v_shd[0x88 / 8]  = (void *)(pie + 0x06ea40UL);
  v_ph[0x88 / 8]   = (void *)(pie + 0x06ea40UL);
  v_tr[0x88 / 8]   = (void *)(pie + 0x06ea40UL);
  v_dsh[0x88 / 8]  = (void *)(pie + 0x06ea40UL);
  v_unk[0x88 / 8]  = (void *)(pie + 0x06ea40UL);

  memset(comp_null, 0, sizeof(comp_null)); *(void **)comp_null = v_null;
  memset(comp_snd, 0, sizeof(comp_snd));   *(void **)comp_snd = v_snd;
  memset(comp_dsh, 0, sizeof(comp_dsh));   *(void **)comp_dsh = v_dsh;
  memset(comp_shd, 0, sizeof(comp_shd));   *(void **)comp_shd = v_shd;
  memset(comp_tr, 0, sizeof(comp_tr));     *(void **)comp_tr = v_tr;
  memset(comp_as, 0, sizeof(comp_as));     *(void **)comp_as = v_as;
  memset(comp_ph, 0, sizeof(comp_ph));     *(void **)comp_ph = v_ph;
  memset(comp_me, 0, sizeof(comp_me));     *(void **)comp_me = v_me;
  memset(comp_unk, 0, sizeof(comp_unk));   *(void **)comp_unk = v_unk;

  /* 1. SoundEmitter (0x5177c8) */
  assert(sj_netcomp_comp_is_clean_r20(comp_snd, pie) == 0); /* p88 == NULL -> conservative */
  memset(p88_vec, 0, sizeof(p88_vec));
  *(void **)(p88_vec + 0) = (void *)0x1000UL;
  *(void **)(p88_vec + 8) = (void *)0x1000UL; /* empty */
  *(void **)(comp_snd + 0x88) = p88_vec;
  assert(sj_netcomp_comp_is_clean_r20(comp_snd, pie) == 1);
  assert(sj_netcomp_comp_postser_is_noop_r20(comp_snd, pie) == 1);
  comp_snd[0x83] = 1u;
  assert(sj_netcomp_comp_is_clean_r20(comp_snd, pie) == 0);
  assert(sj_netcomp_comp_postser_is_noop_r20(comp_snd, pie) == 0);
  comp_snd[0x83] = 0u;
  *(void **)(p88_vec + 8) = (void *)0x1010UL; /* non-empty queue */
  assert(sj_netcomp_comp_is_clean_r20(comp_snd, pie) == 0);
  *(void **)(p88_vec + 8) = (void *)0x1000UL;

  /* 2. DynamicShadow (0x51e8b0) */
  assert(sj_netcomp_comp_is_clean_r20(comp_dsh, pie) == 1);
  assert(sj_netcomp_comp_postser_is_noop_r20(comp_dsh, pie) == 1);
  comp_dsh[0x2a] = 2u;
  assert(sj_netcomp_comp_is_clean_r20(comp_dsh, pie) == 0);
  assert(sj_netcomp_comp_postser_is_noop_r20(comp_dsh, pie) == 0);
  comp_dsh[0x2a] = 0u;

  /* 3. ShardClient (0x5178a0) */
  assert(sj_netcomp_comp_is_clean_r20(comp_shd, pie) == 0); /* 0x41==0 mutates 0x41=1 */
  comp_shd[0x41] = 1u;
  assert(sj_netcomp_comp_is_clean_r20(comp_shd, pie) == 1);
  comp_shd[0x40] = 1u;
  assert(sj_netcomp_comp_is_clean_r20(comp_shd, pie) == 0);
  comp_shd[0x40] = 0u;
  assert(sj_netcomp_comp_postser_is_noop_r20(comp_shd, pie) == 0); /* always stock */

  /* 4. AnimState PostSerialize no-op exact bit logic */
  *(uint32_t *)(comp_as + 0xa0) = 0u;
  *(uint32_t *)(comp_as + 0x9c) = 0u;
  comp_as[0x99] = 0u;
  *(uint32_t *)(comp_as + 0x90) = 0u;
  assert(sj_netcomp_comp_postser_is_noop_r20(comp_as, pie) == 0); /* would OR 4 into 0x9c */
  *(uint32_t *)(comp_as + 0x9c) = 4u;
  assert(sj_netcomp_comp_postser_is_noop_r20(comp_as, pie) == 1);
  *(uint32_t *)(comp_as + 0x9c) = 0u;
  *(uint32_t *)(comp_as + 0x90) = 2u;
  assert(sj_netcomp_comp_postser_is_noop_r20(comp_as, pie) == 1);
  *(uint32_t *)(comp_as + 0xa0) = 1u;
  assert(sj_netcomp_comp_postser_is_noop_r20(comp_as, pie) == 0);
  *(uint32_t *)(comp_as + 0xa0) = 0u;

  /* 5. Transform PostSerialize no-op (p30==NULL && +0x1ba==0) */
  assert(sj_netcomp_comp_postser_is_noop_r20(comp_tr, pie) == 1);
  *(void **)(comp_tr + 0x30) = (void *)0x2000UL;
  assert(sj_netcomp_comp_postser_is_noop_r20(comp_tr, pie) == 0);
  *(void **)(comp_tr + 0x30) = NULL;
  *(uint16_t *)(comp_tr + 0x1ba) = 1u;
  assert(sj_netcomp_comp_postser_is_noop_r20(comp_tr, pie) == 0);
  *(uint16_t *)(comp_tr + 0x1ba) = 0u;

  /* 6. MapExplorer, NULL component, unknown component */
  assert(sj_netcomp_comp_postser_is_noop_r20(comp_me, pie) == 1);
  assert(sj_netcomp_comp_postser_is_noop_r20(comp_null, pie) == 1);
  assert(sj_netcomp_comp_is_clean_r20(comp_null, pie) == 1);
  assert(sj_netcomp_comp_is_clean_r20(comp_unk, pie) == 0);
  assert(sj_netcomp_comp_postser_is_noop_r20(comp_unk, pie) == 0);

  /* 7. Realistic full DST mob entity (Transform + AnimState + Physics + SoundEmitter + DynamicShadow + Null) */
  memset(ent, 0, sizeof(ent));
  comp_ptrs[0] = comp_tr;
  comp_ptrs[1] = comp_as;
  comp_ptrs[2] = comp_ph;
  comp_ptrs[3] = comp_snd;
  comp_ptrs[4] = comp_dsh;
  comp_ptrs[5] = comp_null;
  *(void ***)(ent + 0xd0) = &comp_ptrs[0];
  *(void ***)(ent + 0xd8) = &comp_ptrs[6];
  assert(sj_netcomp_entity_is_clean_r19(ent, pie) == 1);

  /* Dirty SoundEmitter breaks entity cleanliness */
  comp_snd[0x83] = 2u;
  assert(sj_netcomp_entity_is_clean_r19(ent, pie) == 0);
  comp_snd[0x83] = 0u;
  assert(sj_netcomp_entity_is_clean_r19(ent, pie) == 1);

  /* Dirty DynamicShadow breaks entity cleanliness */
  comp_dsh[0x2a] = 1u;
  assert(sj_netcomp_entity_is_clean_r19(ent, pie) == 0);
  comp_dsh[0x2a] = 0u;
  assert(sj_netcomp_entity_is_clean_r19(ent, pie) == 1);

  /* Unknown component conservatively marks entity dirty */
  comp_ptrs[6] = comp_unk;
  *(void ***)(ent + 0xd8) = &comp_ptrs[7];
  assert(sj_netcomp_entity_is_clean_r19(ent, pie) == 0);

  free(arena);
}

int main(void)
{
  test_opt63a_mmap_zip_parser();
  printf("  [PASS] test_opt63a_mmap_zip_parser\n");
  test_opt63b_nv_scalar_and_string();
  printf("  [PASS] test_opt63b_nv_scalar_and_string\n");
  test_opt63d_rm3_full_clean_and_postser();
  printf("  [PASS] test_opt63d_rm3_full_clean_and_postser\n");
  printf("ALL Round 20 Linux DST opt tests PASSED!\n");
  return 0;
}
