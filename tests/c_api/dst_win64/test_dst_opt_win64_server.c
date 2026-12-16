/*
** StarveJIT Win64 DST Dedicated Server Optimization Unit Tests
**
** Cross-compiled with x86_64-w64-mingw32-gcc and executed under Proton Wine,
** linking directly against lib/libstarvejit_win64.a and sj_dst_opt_win64_server.c
** (compiled with -DSTARVEJIT_WIN64_SRV_UNIT_TEST).
*/

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "lj_obj.h"
#include "sj_dst_opt_win64_server.h"

static int g_tests_run = 0;
static int g_tests_failed = 0;

#define CHECK(cond, msg) do {                                                \
  g_tests_run++;                                                             \
  if (!(cond)) {                                                             \
    fprintf(stderr, "  [FAIL] %s (line %d): %s\n", __func__, __LINE__, msg); \
    g_tests_failed++;                                                        \
  }                                                                          \
} while (0)

/* --- Test 1: MSVC x64 Struct Layout Proofs ------------------------------- */

static void test_msvc_layouts(void)
{
  printf("[1] Testing MSVC x64 struct layouts...\n");
  CHECK(sizeof(SjMsvcPtrVec) == 32, "SjMsvcPtrVec == 32B");
  CHECK(offsetof(SjMsvcPtrVec, begin) == 8, "SjMsvcPtrVec::begin == +0x08");
  CHECK(offsetof(SjMsvcPtrVec, end) == 16, "SjMsvcPtrVec::end == +0x10");
  CHECK(sizeof(SjMsvcSpatialCell) == 40, "SjMsvcSpatialCell == 40B");
  CHECK(offsetof(SjMsvcSpatialCell, ents) == 8, "SjMsvcSpatialCell::ents == +0x08");
  CHECK(sizeof(SjZStreamWin64) == 0x58, "SjZStreamWin64 == 0x58B (Win64 LLP64)");
  CHECK(offsetof(SjZStreamWin64, next_out) == 0x10, "z_stream::next_out == +0x10");
  CHECK(offsetof(SjZStreamWin64, state) == 0x28, "z_stream::state == +0x28");
  CHECK(offsetof(SjZStreamWin64, zalloc) == 0x30, "z_stream::zalloc == +0x30");
  CHECK(offsetof(SjZStreamWin64, zfree) == 0x38, "z_stream::zfree == +0x38");
}

/* --- Test 2: Bullet O(degree) Adjacency Index Stress --------------------- */

static uint32_t xorshift32(uint32_t *st)
{
  uint32_t x = *st;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  *st = x;
  return x;
}

static void test_bullet_adj(void)
{
  typedef struct Pair { int32_t u0, u1; } Pair;
  Pair pairs[512];
  int32_t npairs = 0;
  SjSrvBtAdj adj;
  uint32_t rng = 0x12345678U;
  int step;

  printf("[2] Testing Bullet O(degree) adjacency index (2000 random ops)...\n");
  sj_srv_adj_init(&adj);

  for (step = 0; step < 2000; step++) {
    uint32_t r = xorshift32(&rng);
    if (npairs == 0 || (npairs < 400 && (r % 3) != 0)) {
      int32_t u0 = (int32_t)(xorshift32(&rng) % 64) + 1;
      int32_t u1 = (int32_t)(xorshift32(&rng) % 64) + 1;
      pairs[npairs].u0 = u0;
      pairs[npairs].u1 = u1;
      CHECK(sj_srv_adj_insert_pair(&adj, npairs, u0, u1) == 1, "insert_pair");
      npairs++;
    } else {
      int32_t idx = (int32_t)(xorshift32(&rng) % (uint32_t)npairs);
      int32_t last = npairs - 1;
      Pair rem = pairs[idx];
      Pair lst = pairs[last];
      sj_srv_adj_remove_swap(&adj, idx, last, rem.u0, rem.u1, lst.u0, lst.u1);
      if (idx != last)
        pairs[idx] = lst;
      npairs--;
    }

    if ((step % 50) == 0 || step == 1999) {
      int32_t uid;
      CHECK(adj.tracked_size == npairs, "tracked_size matches npairs");
      for (uid = 1; uid <= 64; uid++) {
        int oracle_deg = 0, adj_deg = 0;
        int32_t i, node;
        for (i = 0; i < npairs; i++) {
          if (pairs[i].u0 == uid) oracle_deg++;
          if (pairs[i].u1 == uid) oracle_deg++;
        }
        node = sj_srv_adj_head(&adj, uid);
        while (node != -1) {
          int32_t pi = node >> 1;
          int endb = node & 1;
          CHECK(pi >= 0 && pi < npairs, "node pair idx in bounds");
          CHECK((endb == 0 ? pairs[pi].u0 : pairs[pi].u1) == uid, "node uid matches");
          adj_deg++;
          node = adj.links[node].next;
          if (adj_deg > 1000) break;
        }
        CHECK(adj_deg == oracle_deg, "adjacency degree matches brute-force oracle");
      }
    }
  }

  sj_srv_adj_free(&adj);
}

/* --- Test 3: Bullet Substep Clamp & 16B-Aligned Multi-Class Slab --------- */

static void test_bullet_substeps_and_slab(void)
{
  float lt = 0.25f;
  void *ptrs[128];
  int i;

  printf("[3] Testing Bullet substep clamp & 16B-aligned multi-class slab...\n");
  CHECK(sj_srv_bt_clamp_step_params(10, 1.0f / 30.0f, 1, &lt) == 1, "clamp maxSubSteps=1");
  CHECK(fabsf(lt - (1.0f / 30.0f)) < 1e-6f, "clamp localTime <= fixedTimeStep");

  CHECK(sj_srv_bt_slab_class(32, 16) == 0, "32B -> class 0 (64B)");
  CHECK(sj_srv_bt_slab_class(64, 16) == 0, "64B -> class 0 (64B)");
  CHECK(sj_srv_bt_slab_class(65, 16) == 1, "65B -> class 1 (128B)");
  CHECK(sj_srv_bt_slab_class(200, 32) == 2, "200B -> class 2 (256B)");
  CHECK(sj_srv_bt_slab_class(512, 64) == 3, "512B -> class 3 (512B)");
  CHECK(sj_srv_bt_slab_class(513, 16) == -1, "513B -> fallback");
  CHECK(sj_srv_bt_slab_class(64, 128) == -1, "align 128 -> fallback");

  for (i = 0; i < 128; i++) {
    size_t sz = (size_t)((i % 4) == 0 ? 48 : (i % 4) == 1 ? 112 : (i % 4) == 2 ? 240 : 480);
    ptrs[i] = sj_srv_bt_slab_alloc(sz, 16);
    CHECK(ptrs[i] != NULL, "slab alloc non-NULL");
    CHECK((((uintptr_t)ptrs[i]) & 63U) == 0, "slab slot is 64B aligned");
    memset(ptrs[i], (int)(i & 0xff), sz);
  }
  for (i = 0; i < 128; i += 2)
    sj_srv_bt_slab_free(ptrs[i]);
  /* Reallocate freed slots and verify LIFO reuse */
  for (i = 0; i < 128; i += 2) {
    size_t sz = (size_t)((i % 4) == 0 ? 48 : (i % 4) == 1 ? 112 : (i % 4) == 2 ? 240 : 480);
    ptrs[i] = sj_srv_bt_slab_alloc(sz, 16);
    CHECK(ptrs[i] != NULL && (((uintptr_t)ptrs[i]) & 15U) == 0, "slab realloc aligned");
  }
  for (i = 0; i < 128; i++)
    sj_srv_bt_slab_free(ptrs[i]);

  /* Large (>512B) fallback allocation & free */
  {
    void *big = sj_srv_bt_slab_alloc(2048, 16);
    CHECK(big != NULL && (((uintptr_t)big) & 15U) == 0, "large fallback alloc");
    sj_srv_bt_slab_free(big);
    sj_srv_bt_slab_free(NULL);
  }
}

/* --- Test 4: SSE2 Matrix4x4 Multiply & Transpose ------------------------- */

static void ref_mat4_mul(float out[16], const float a[16], const float b[16])
{
  float tmp[16];
  int i, j, k;
  for (i = 0; i < 4; i++) {
    for (j = 0; j < 4; j++) {
      float s = 0.0f;
      for (k = 0; k < 4; k++)
        s += a[i * 4 + k] * b[k * 4 + j];
      tmp[i * 4 + j] = s;
    }
  }
  memcpy(out, tmp, sizeof(tmp));
}

static void test_mat4_sse2(void)
{
  float a[16], b[16], ref[16], got[16];
  float unaligned_buf[20];
  float *ua = unaligned_buf + 1; /* intentionally unaligned */
  int i;

  printf("[4] Testing SSE2 Matrix4x4::Multiply & Transpose (aliasing + unaligned)...\n");
  for (i = 0; i < 16; i++) {
    a[i] = (float)(i + 1) * 0.5f - 3.0f;
    b[i] = (float)(16 - i) * 0.25f + 1.0f;
  }

  ref_mat4_mul(ref, a, b);
  sj_srv_mat4_mul(got, a, b);
  for (i = 0; i < 16; i++)
    CHECK(fabsf(got[i] - ref[i]) < 1e-5f, "mat4_mul matches scalar");

  /* out == a aliasing on unaligned pointer */
  memcpy(ua, a, sizeof(a));
  sj_srv_mat4_mul(ua, ua, b);
  for (i = 0; i < 16; i++)
    CHECK(fabsf(ua[i] - ref[i]) < 1e-5f, "mat4_mul out==a unaligned");

  /* out == a == b aliasing */
  ref_mat4_mul(ref, a, a);
  memcpy(got, a, sizeof(a));
  sj_srv_mat4_mul(got, got, got);
  for (i = 0; i < 16; i++)
    CHECK(fabsf(got[i] - ref[i]) < 1e-5f, "mat4_mul out==a==b");

  /* Transpose in-place */
  memcpy(got, a, sizeof(a));
  sj_srv_mat4_transpose(got, got);
  for (i = 0; i < 16; i++) {
    int r = i / 4, c = i % 4;
    CHECK(got[r * 4 + c] == a[c * 4 + r], "mat4_transpose in-place exact");
  }
}

/* --- Test 5: Inline ASCII Klei StringHash -------------------------------- */

static uint32_t ref_klei_hash(const char *s)
{
  uint32_t h = 0;
  while (*s) {
    int c = tolower((unsigned char)*s++);
    h = h * 0x1003fU + (uint32_t)c;
  }
  return h;
}

static void test_string_hash(void)
{
  static const char *const samples[] = {
    "", "INLIMBO", "inlimbo", "Player", "FX", "NOCLICK",
    "scripts/main.lua", "scripts/prefabs/wilson.lua", "idle_loop", "AaZz09_-"
  };
  size_t i;

  printf("[5] Testing inline ASCII Klei StringHash...\n");
  CHECK(sj_srv_string_hash("CLASSIFIED") == 0x321a0c13U, "CLASSIFIED exact hash 0x321a0c13");
  CHECK(sj_srv_string_hash("classified") == 0x321a0c13U, "classified case-insensitive match");
  CHECK(sj_srv_string_hash("INLIMBO") == 0x51c00138U, "INLIMBO exact hash 0x51c00138");
  for (i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
    uint32_t h1 = sj_srv_string_hash(samples[i]);
    uint32_t h2 = sj_srv_string_hash_len(samples[i], strlen(samples[i]));
    uint32_t hr = ref_klei_hash(samples[i]);
    CHECK(h1 == hr && h2 == hr, "StringHash matches CRT tolower reference");
  }
  CHECK(sj_srv_string_hash_len("CLASSIFIED_extra", 10) == 0x321a0c13U, "StringHash_len prefix");
}

/* --- Test 6 & 7: Entity GUID, SpatialCell (40B), and TagSet BSearch ------ */

static void test_bsearch_kernels(void)
{
  uint8_t fake_ents[16][32];
  uint8_t *ptrs[16];
  SjMsvcSpatialCell cells[6];
  uint32_t tags[5] = { 10, 42, 100, 0x321a0c13U, 0x99999999U };
  int i;

  printf("[6] Testing GetEntityByGUID, 40B SpatialCell, and cTagSet binary search...\n");
  for (i = 0; i < 16; i++) {
    memset(fake_ents[i], 0, sizeof(fake_ents[i]));
    *(uint32_t *)(fake_ents[i] + 0x08) = (uint32_t)(100 + i * 7);
    ptrs[i] = fake_ents[i];
  }
  CHECK(sj_srv_search_entity_vec(ptrs, ptrs + 16, 100) == ptrs[0], "GUID first");
  CHECK(sj_srv_search_entity_vec(ptrs, ptrs + 16, 100 + 15 * 7) == ptrs[15], "GUID last");
  CHECK(sj_srv_search_entity_vec(ptrs, ptrs + 16, 100 + 8 * 7) == ptrs[8], "GUID mid");
  CHECK(sj_srv_search_entity_vec(ptrs, ptrs + 16, 101) == NULL, "GUID missing");
  CHECK(sj_srv_search_entity_vec(ptrs, ptrs, 100) == NULL, "GUID empty");

  memset(cells, 0, sizeof(cells));
  cells[0].cx = -2; cells[0].cz = -1;
  cells[1].cx = -2; cells[1].cz =  3;
  cells[2].cx =  0; cells[2].cz =  0;
  cells[3].cx =  0; cells[3].cz =  5;
  cells[4].cx =  4; cells[4].cz = -3;
  cells[5].cx =  4; cells[5].cz =  2;

  CHECK(sj_srv_spatial_find_cell(cells, cells + 6, -2, -1) == &cells[0], "cell (-2,-1)");
  CHECK(sj_srv_spatial_find_cell(cells, cells + 6,  0,  5) == &cells[3], "cell (0,5)");
  CHECK(sj_srv_spatial_find_cell(cells, cells + 6,  4,  2) == &cells[5], "cell (4,2)");
  CHECK(sj_srv_spatial_find_cell(cells, cells + 6,  0,  1) == NULL, "cell (0,1) miss");
  CHECK(sj_srv_spatial_find_cell(cells, cells + 6, -5,  0) == NULL, "cell (-5,0) miss");

  CHECK(sj_srv_tagset_has_tag(tags, 5, 10) == 1, "tag first");
  CHECK(sj_srv_tagset_has_tag(tags, 5, 0x321a0c13U) == 1, "tag INLIMBO");
  CHECK(sj_srv_tagset_has_tag(tags, 5, 0x99999999U) == 1, "tag last");
  CHECK(sj_srv_tagset_has_tag(tags, 5, 43) == 0, "tag missing");
  CHECK(sj_srv_tagset_has_tag(tags, 0, 10) == 0, "tag empty");
}

/* --- Test 8: Win32 Mmap ZIP Index (Synthetic + Real DST scripts.zip) ----- */

static void wr16le(uint8_t *p, uint16_t v)
{
  p[0] = (uint8_t)(v & 0xff);
  p[1] = (uint8_t)((v >> 8) & 0xff);
}

static void wr32le(uint8_t *p, uint32_t v)
{
  p[0] = (uint8_t)(v & 0xff);
  p[1] = (uint8_t)((v >> 8) & 0xff);
  p[2] = (uint8_t)((v >> 16) & 0xff);
  p[3] = (uint8_t)((v >> 24) & 0xff);
}

static void test_win32_zip_index(void)
{
  /* Build minimal valid 1-entry STORED ZIP in memory */
  uint8_t zipbuf[256];
  const char *fname = "scripts/hello.lua";
  const char *payload = "return 42\n";
  uint16_t nlen = (uint16_t)strlen(fname);
  uint32_t plen = (uint32_t)strlen(payload);
  size_t off = 0, cd_off, cd_sz;
  SjWinZipIndex idx;
  const SjWinZipEntry *e;
  const uint8_t *slice = NULL;
  uint32_t csz = 0;

  printf("[7] Testing Win32 mmap ZIP EOCD/CD parser (synthetic + real scripts.zip)...\n");
  memset(zipbuf, 0, sizeof(zipbuf));
  /* Local File Header */
  wr32le(zipbuf + off, 0x04034b50U);
  wr16le(zipbuf + off + 8, 0); /* STORED */
  wr32le(zipbuf + off + 18, plen);
  wr32le(zipbuf + off + 22, plen);
  wr16le(zipbuf + off + 26, nlen);
  memcpy(zipbuf + off + 30, fname, nlen);
  memcpy(zipbuf + off + 30 + nlen, payload, plen);
  off += 30 + nlen + plen;

  /* Central Directory Header */
  cd_off = off;
  wr32le(zipbuf + off, 0x02014b50U);
  wr16le(zipbuf + off + 10, 0); /* STORED */
  wr32le(zipbuf + off + 20, plen);
  wr32le(zipbuf + off + 24, plen);
  wr16le(zipbuf + off + 28, nlen);
  wr32le(zipbuf + off + 42, 0); /* local header off = 0 */
  memcpy(zipbuf + off + 46, fname, nlen);
  off += 46 + nlen;
  cd_sz = off - cd_off;

  /* EOCD */
  wr32le(zipbuf + off, 0x06054b50U);
  wr16le(zipbuf + off + 8, 1);
  wr16le(zipbuf + off + 10, 1);
  wr32le(zipbuf + off + 12, (uint32_t)cd_sz);
  wr32le(zipbuf + off + 16, (uint32_t)cd_off);
  off += 22;

  CHECK(sj_srv_zip_parse(&idx, zipbuf, off) == 1, "parse synthetic ZIP");
  CHECK(idx.count == 1, "synthetic ZIP count == 1");
  e = sj_srv_zip_find(&idx, "SCRIPTS\\HELLO.LUA");
  CHECK(e != NULL, "case-insensitive & backslash normalized lookup");
  CHECK(sj_srv_zip_get_data_slice(&idx, e, &slice, &csz) == 1, "get data slice");
  CHECK(csz == plen && memcmp(slice, payload, plen) == 0, "slice matches payload");
  CHECK(sj_srv_zip_find(&idx, "scripts/nope.lua") == NULL, "missing entry returns NULL");
  sj_srv_zip_free(&idx);

  /* Corrupt/truncated rejection */
  CHECK(sj_srv_zip_parse(&idx, zipbuf, 10) == 0, "reject truncated ZIP");

  /* Live read-only Win32 CreateFileMappingA/MapViewOfFile on real DST scripts.zip! */
  {
    const char *real_zip = getenv("STARVEJIT_DST_WIN64_SCRIPTS_ZIP");
    HANDLE hf = (real_zip && real_zip[0])
                    ? CreateFileA(real_zip, GENERIC_READ, FILE_SHARE_READ,
                                  NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL)
                    : INVALID_HANDLE_VALUE;
    if (hf != INVALID_HANDLE_VALUE) {
      LARGE_INTEGER fsz;
      HANDLE hm;
      const uint8_t *view;
      CHECK(GetFileSizeEx(hf, &fsz) && fsz.QuadPart > 100000, "real scripts.zip size > 100KB");
      hm = CreateFileMappingA(hf, NULL, PAGE_READONLY, 0, 0, NULL);
      CHECK(hm != NULL, "CreateFileMappingA succeeded on real scripts.zip");
      view = hm ? (const uint8_t *)MapViewOfFile(hm, FILE_MAP_READ, 0, 0, 0) : NULL;
      CHECK(view != NULL, "MapViewOfFile succeeded on real scripts.zip");
      if (view) {
        SjWinZipIndex ridx;
        const SjWinZipEntry *main_e;
        const uint8_t *sptr = NULL;
        uint32_t ssz = 0;
        CHECK(sj_srv_zip_parse(&ridx, view, (size_t)fsz.QuadPart) == 1,
              "parsed real DST scripts.zip EOCD/CD");
        CHECK(ridx.count > 1000, "real scripts.zip has >1000 entries");
        main_e = sj_srv_zip_find(&ridx, "scripts/main.lua");
        CHECK(main_e != NULL && main_e->uncomp_size > 1000, "found scripts/main.lua in real scripts.zip");
        CHECK(main_e && sj_srv_zip_get_data_slice(&ridx, main_e, &sptr, &ssz) == 1 && ssz > 100,
              "extracted scripts/main.lua compressed slice");
        printf("    (Real scripts.zip: %u entries indexed via Win32 mmap; scripts/main.lua comp=%u uncomp=%u method=%u)\n",
               ridx.count, main_e ? main_e->comp_size : 0,
               main_e ? main_e->uncomp_size : 0, main_e ? main_e->method : 0);
        sj_srv_zip_free(&ridx);
        UnmapViewOfFile(view);
      }
      if (hm) CloseHandle(hm);
      CloseHandle(hf);
    } else {
      printf("    (Skipped real scripts.zip check: file not accessible via Z:\\ in Wine)\n");
    }
  }
}

/* --- Test 9: LIVE StarveJIT Win64 Tier-2 JIT Direct-Bridge Execution ----- */

static int g_fallback_calls = 0;
static const char *g_mock_tag_ent  = "Entity";
static const char *g_mock_tag_tr   = "Transform";
static const char *g_mock_tag_phys = "Physics";
static const char *g_mock_tag_anim = "AnimState";

static int mock_ent_isvalid_fb(lua_State *L)
{
  void **ud = (void **)lua_touserdata(L, 1);
  g_fallback_calls++;
  lua_pushboolean(L, sj_srv_dir_ent_is_valid(ud[0]));
  return 1;
}

static int mock_ent_getguid_fb(lua_State *L)
{
  void **ud = (void **)lua_touserdata(L, 1);
  double out[3] = {0};
  int32_t rc = sj_srv_dir_ent_get_guid(ud[0], out);
  g_fallback_calls++;
  if (rc > 0) lua_pushnumber(L, out[0]);
  else lua_pushnil(L);
  return 1;
}

static int mock_ent_hastag_fb(lua_State *L)
{
  void **ud = (void **)lua_touserdata(L, 1);
  uint32_t h = (lua_type(L, 2) == LUA_TSTRING)
                 ? sj_srv_string_hash(lua_tostring(L, 2))
                 : (uint32_t)lua_tonumber(L, 2);
  g_fallback_calls++;
  lua_pushboolean(L, sj_srv_dir_ent_has_tag(ud[0], h));
  return 1;
}

static int mock_tr_getscale_fb(lua_State *L)
{
  void **ud = (void **)lua_touserdata(L, 1);
  double out[3] = {0};
  int32_t rc = sj_srv_dir_tr_get_scale(ud[0], out);
  g_fallback_calls++;
  if (rc < 0) return 0;
  lua_pushnumber(L, out[0]);
  lua_pushnumber(L, out[1]);
  lua_pushnumber(L, out[2]);
  return 3;
}

static int mock_phys_getmvel_fb(lua_State *L)
{
  void **ud = (void **)lua_touserdata(L, 1);
  double out[3] = {0};
  int32_t rc = sj_srv_dir_phys_get_motor_vel(ud[0], out);
  g_fallback_calls++;
  if (rc < 0) return 0;
  lua_pushnumber(L, out[0]);
  lua_pushnumber(L, out[1]);
  lua_pushnumber(L, out[2]);
  return 3;
}

static int mock_anim_iscur_fb(lua_State *L)
{
  void **ud = (void **)lua_touserdata(L, 1);
  uint32_t h = sj_srv_string_hash(lua_tostring(L, 2));
  int32_t rc = sj_srv_dir_anim_is_cur(ud[0], h);
  g_fallback_calls++;
  if (rc < 0) return 0;
  lua_pushboolean(L, rc);
  return 1;
}

static void push_mock_luna_ud(lua_State *L, const char *mt_name, void *proxy, const void *tag)
{
  uint8_t *ud = (uint8_t *)lua_newuserdata(L, 0x18);
  memset(ud, 0, 0x18);
  *(void **)(ud + 0x00) = proxy;
  *(const void **)(ud + 0x08) = tag;
  luaL_getmetatable(L, mt_name);
  lua_setmetatable(L, -2);
}

static void test_live_win64_direct_bridge_jit(void)
{
  lua_State *L;
  uint8_t sim[0x100];
  uint8_t ent[0x240];
  uint8_t tr_comp[0x100];
  uint8_t phys_comp[0x100];
  uint8_t anim_comp[0x140];
  uint8_t ent_proxy[0x20];
  uint8_t tr_proxy[0x24];
  uint8_t phys_proxy[0x24];
  uint8_t anim_proxy[0x24];
  uint32_t ent_tags[3];
  int rc;
  int fb_before;

  printf("[8] Testing LIVE StarveJIT Win64 Tier-2 JIT Direct-Bridge (IR_CALLXS Win64 ABI)...\n");

  memset(sim, 0, sizeof(sim));
  memset(ent, 0, sizeof(ent));
  memset(tr_comp, 0, sizeof(tr_comp));
  memset(phys_comp, 0, sizeof(phys_comp));
  memset(anim_comp, 0, sizeof(anim_comp));
  memset(ent_proxy, 0, sizeof(ent_proxy));
  memset(tr_proxy, 0, sizeof(tr_proxy));
  memset(phys_proxy, 0, sizeof(phys_proxy));
  memset(anim_proxy, 0, sizeof(anim_proxy));

  *(uint32_t *)(sim + 0x80) = 5; /* sim_gen = 5 */
  *(uint32_t *)(ent + 0x08) = 12345; /* guid */
  ent[0x1c4] = 0; /* awake */
  ent[0x20c] = 0; /* not retired */
  ent_tags[0] = sj_srv_string_hash("character");
  ent_tags[1] = sj_srv_string_hash("player");
  ent_tags[2] = sj_srv_string_hash("wolfgang");
  /* Sort tags ascending */
  if (ent_tags[0] > ent_tags[1]) { uint32_t t = ent_tags[0]; ent_tags[0] = ent_tags[1]; ent_tags[1] = t; }
  if (ent_tags[1] > ent_tags[2]) { uint32_t t = ent_tags[1]; ent_tags[1] = ent_tags[2]; ent_tags[2] = t; }
  if (ent_tags[0] > ent_tags[1]) { uint32_t t = ent_tags[0]; ent_tags[0] = ent_tags[1]; ent_tags[1] = t; }
  *(uint32_t **)(ent + 0x150 + 0x30) = ent_tags;
  *(uint32_t *)(ent + 0x150 + 0x40) = 3;

  *(void **)(ent_proxy + 0x00) = ent;
  *(void **)(ent_proxy + 0x08) = sim;
  *(uint32_t *)(ent_proxy + 0x10) = 12345;
  *(uint32_t *)(ent_proxy + 0x14) = 5;

  *(void **)(tr_comp + 0x18) = ent;
  *(float *)(tr_comp + 0x70) = 1.5f;
  *(float *)(tr_comp + 0x74) = 2.0f;
  *(float *)(tr_comp + 0x78) = 2.5f;
  *(void **)(tr_proxy + 0x08) = tr_comp;
  *(void **)(tr_proxy + 0x10) = sim;
  *(uint32_t *)(tr_proxy + 0x18) = 12345;
  *(uint32_t *)(tr_proxy + 0x1c) = 5;

  *(void **)(phys_comp + 0x18) = ent;
  *(float *)(phys_comp + 0x54) = 3.0f;
  *(float *)(phys_comp + 0x58) = -1.0f;
  *(float *)(phys_comp + 0x5c) = 4.0f;
  *(void **)(phys_proxy + 0x08) = phys_comp;
  *(void **)(phys_proxy + 0x10) = sim;
  *(uint32_t *)(phys_proxy + 0x18) = 12345;
  *(uint32_t *)(phys_proxy + 0x1c) = 5;

  *(void **)(anim_comp + 0x18) = ent;
  *(uint32_t *)(anim_comp + 0x30) = sj_srv_string_hash("idle_loop");
  *(int32_t *)(anim_comp + 0x118) = 2;
  *(void **)(anim_proxy + 0x08) = anim_comp;
  *(void **)(anim_proxy + 0x10) = sim;
  *(uint32_t *)(anim_proxy + 0x18) = 12345;
  *(uint32_t *)(anim_proxy + 0x1c) = 5;

  L = luaL_newstate();
  CHECK(L != NULL, "luaL_newstate succeeded under Wine");
  luaL_openlibs(L);

  /* Create metatables & bind methods */
  luaL_newmetatable(L, "Entity");
  lua_pushvalue(L, -1); lua_setfield(L, -2, "__index");
  lua_pushcfunction(L, mock_ent_isvalid_fb); lua_setfield(L, -2, "IsValid");
  lua_pushcfunction(L, mock_ent_getguid_fb); lua_setfield(L, -2, "GetGUID");
  lua_pushcfunction(L, mock_ent_hastag_fb);  lua_setfield(L, -2, "HasTag");
  lua_pop(L, 1);

  luaL_newmetatable(L, "Transform");
  lua_pushvalue(L, -1); lua_setfield(L, -2, "__index");
  lua_pushcfunction(L, mock_tr_getscale_fb); lua_setfield(L, -2, "GetScale");
  lua_pop(L, 1);

  luaL_newmetatable(L, "Physics");
  lua_pushvalue(L, -1); lua_setfield(L, -2, "__index");
  lua_pushcfunction(L, mock_phys_getmvel_fb); lua_setfield(L, -2, "GetMotorVel");
  lua_pop(L, 1);

  luaL_newmetatable(L, "AnimState");
  lua_pushvalue(L, -1); lua_setfield(L, -2, "__index");
  lua_pushcfunction(L, mock_anim_iscur_fb); lua_setfield(L, -2, "IsCurrentAnimation");
  lua_pop(L, 1);

  /* Register our real Win64 Direct-Bridge leaves into StarveJIT! */
  {
    SJDirectCFuncDesc d;

    memset(&d, 0, sizeof(d));
    d.lua_cfunc = mock_ent_isvalid_fb; d.native_fn = (void *)sj_srv_dir_ent_is_valid;
    d.nlua_args = 1; d.nnative_args = 1; d.arg_kinds[0] = SJ_DARG_SELF_THIS;
    d.ret_kind = SJ_DRET_BOOL; d.flags = SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ;
    d.ud_mt_name = "Entity"; d.min_ud_len = 0x18; d.tag_ofs = 8; d.this_ofs = 0;
    d.expected_tag = (void *)&g_mock_tag_ent;
    CHECK(starvejit_register_direct_cfunc(L, &d) == 0, "register Entity:IsValid");

    memset(&d, 0, sizeof(d));
    d.lua_cfunc = mock_ent_getguid_fb; d.native_fn = (void *)sj_srv_dir_ent_get_guid;
    d.nlua_args = 1; d.nnative_args = 2;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS; d.arg_kinds[1] = SJ_DARG_OUT3_PTR;
    d.ret_kind = SJ_DRET_OPT_NUM; d.flags = SJ_DCALL_PURE_READ;
    d.ud_mt_name = "Entity"; d.min_ud_len = 0x18; d.tag_ofs = 8; d.this_ofs = 0;
    d.expected_tag = (void *)&g_mock_tag_ent;
    CHECK(starvejit_register_direct_cfunc(L, &d) == 0, "register Entity:GetGUID");

    memset(&d, 0, sizeof(d));
    d.lua_cfunc = mock_ent_hastag_fb; d.native_fn = (void *)sj_srv_dir_ent_has_tag;
    d.nlua_args = 2; d.nnative_args = 2;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS; d.arg_kinds[1] = SJ_DARG_NUM_OR_STRHASH;
    d.ret_kind = SJ_DRET_BOOL; d.flags = SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ;
    d.ud_mt_name = "Entity"; d.min_ud_len = 0x18; d.tag_ofs = 8; d.this_ofs = 0;
    d.expected_tag = (void *)&g_mock_tag_ent; d.str_hash_fn = sj_srv_string_hash_len;
    CHECK(starvejit_register_direct_cfunc(L, &d) == 0, "register Entity:HasTag");

    memset(&d, 0, sizeof(d));
    d.lua_cfunc = mock_tr_getscale_fb; d.native_fn = (void *)sj_srv_dir_tr_get_scale;
    d.nlua_args = 1; d.nnative_args = 2;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS; d.arg_kinds[1] = SJ_DARG_OUT3_PTR;
    d.ret_kind = SJ_DRET_NUM3; d.flags = SJ_DCALL_PURE_READ;
    d.ud_mt_name = "Transform"; d.min_ud_len = 0x18; d.tag_ofs = 8; d.this_ofs = 0;
    d.expected_tag = (void *)&g_mock_tag_tr;
    CHECK(starvejit_register_direct_cfunc(L, &d) == 0, "register Transform:GetScale");

    memset(&d, 0, sizeof(d));
    d.lua_cfunc = mock_phys_getmvel_fb; d.native_fn = (void *)sj_srv_dir_phys_get_motor_vel;
    d.nlua_args = 1; d.nnative_args = 2;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS; d.arg_kinds[1] = SJ_DARG_OUT3_PTR;
    d.ret_kind = SJ_DRET_NUM3; d.flags = SJ_DCALL_PURE_READ;
    d.ud_mt_name = "Physics"; d.min_ud_len = 0x18; d.tag_ofs = 8; d.this_ofs = 0;
    d.expected_tag = (void *)&g_mock_tag_phys;
    CHECK(starvejit_register_direct_cfunc(L, &d) == 0, "register Physics:GetMotorVel");

    memset(&d, 0, sizeof(d));
    d.lua_cfunc = mock_anim_iscur_fb; d.native_fn = (void *)sj_srv_dir_anim_is_cur;
    d.nlua_args = 2; d.nnative_args = 2;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS; d.arg_kinds[1] = SJ_DARG_STR_HASH;
    d.ret_kind = SJ_DRET_BOOL; d.flags = SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ;
    d.ud_mt_name = "AnimState"; d.min_ud_len = 0x18; d.tag_ofs = 8; d.this_ofs = 0;
    d.expected_tag = (void *)&g_mock_tag_anim; d.str_hash_fn = sj_srv_string_hash_len;
    CHECK(starvejit_register_direct_cfunc(L, &d) == 0, "register AnimState:IsCurrentAnimation");
  }

  push_mock_luna_ud(L, "Entity",    ent_proxy,  &g_mock_tag_ent);  lua_setglobal(L, "E");
  push_mock_luna_ud(L, "Transform", tr_proxy,   &g_mock_tag_tr);   lua_setglobal(L, "T");
  push_mock_luna_ud(L, "Physics",   phys_proxy, &g_mock_tag_phys); lua_setglobal(L, "P");
  push_mock_luna_ud(L, "AnimState", anim_proxy, &g_mock_tag_anim); lua_setglobal(L, "A");

  /* Warmup + hot JIT trace execution (1000 iterations) */
  g_fallback_calls = 0;
  rc = luaL_dostring(L,
    "local sum = 0\n"
    "for i = 1, 1000 do\n"
    "  if E:IsValid() and E:HasTag('player') and not E:HasTag('monster') then\n"
    "    local g = E:GetGUID()\n"
    "    local sx, sy, sz = T:GetScale()\n"
    "    local vx, vy, vz = P:GetMotorVel()\n"
    "    local anim_ok = A:IsCurrentAnimation('IDLE_LOOP') and 1 or 0\n"
    "    sum = sum + g + sx + sy + sz + vx + vy + vz + anim_ok\n"
    "  end\n"
    "end\n"
    "RESULT = sum\n");
  CHECK(rc == 0, "JIT Direct-Bridge Lua loop ran with rc==0");
  if (rc != 0)
    fprintf(stderr, "    Lua err: %s\n", lua_tostring(L, -1));
  lua_getglobal(L, "RESULT");
  /* Per iter: 12345 + (1.5+2.0+2.5=6) + (3-1+4=6) + 1 = 12358; * 1000 = 12358000 */
  CHECK(fabs(lua_tonumber(L, -1) - 12358000.0) < 1e-3, "JIT Direct-Bridge sum == 12358000");
  lua_pop(L, 1);

  /* Verify the trace actually compiled & bypassed C fallbacks!
     6000 calls total; Tier-2 compiles after ~56 iters -> fallbacks should be << 1000! */
  fb_before = g_fallback_calls;
  printf("    (Direct-Bridge 6000 calls: only %d interpreter fallback calls -> %.1f%% JIT-bypassed!)\n",
         fb_before, 100.0 * (6000.0 - (double)fb_before) / 6000.0);
  CHECK(fb_before < 1000, "Win64 Tier-2 JIT compiled Direct-Bridge IR_CALLXS trace!");

  /* Now test generation invalidation & clean deopt! */
  *(uint32_t *)(ent + 0x08) = 99999; /* entity slot recycled to new guid */
  *(uint32_t *)(sim + 0x80) = 6;     /* sim_gen bumped -> proxy invalidates */
  rc = luaL_dostring(L,
    "local v = E:IsValid()\n"
    "local g = E:GetGUID()\n"
    "local sx = T:GetScale()\n"
    "INVALID_OK = (v == false) and (g == nil) and (sx == nil)\n");
  CHECK(rc == 0, "Post-invalidation check ran cleanly");
  lua_getglobal(L, "INVALID_OK");
  CHECK(lua_toboolean(L, -1) == 1, "Generation invalidation + clean deopt returned exact nil/false");
  lua_pop(L, 1);

  lua_close(L);
}

/* =========================================================================
** [9] Opt 64A: Mandatory Zero-Lua-Reentry Leaf-Safety Guards
** ========================================================================= */
static void test_opt64a_leaf_guards(void)
{
  printf("[9] Testing Opt 64A zero-Lua-reentry leaf-safety guards...\n");
  /* Small move (<= 1.0f), no phys -> SAFE */
  CHECK(sj_srv_dir_setpos_is_leaf_safe(1, 1, 0, 0.5f, 0.0f, 0.5f, 0, 0, 1, 0) == 1,
        "setpos small delta <= 1.0 safe");
  /* Large move (> 1.0f) when registered & sleep on -> UNSAFE */
  CHECK(sj_srv_dir_setpos_is_leaf_safe(1, 1, 0, 1.1f, 0.0f, 0.0f, 0, 0, 1, 0) == 0,
        "setpos delta > 1.0 unsafe");
  /* NaN delta -> UNSAFE */
  CHECK(sj_srv_dir_setpos_is_leaf_safe(1, 1, 0, 0.0f / 0.0f, 0.0f, 0.0f, 0, 0, 1, 0) == 0,
        "setpos NaN unsafe");
  /* Has parent when registered & sleep on -> UNSAFE */
  CHECK(sj_srv_dir_setpos_is_leaf_safe(1, 1, 1, 0.0f, 0.0f, 0.0f, 0, 0, 1, 0) == 0,
        "setpos has_parent unsafe");
  /* Sleep off -> large move SAFE if no phys sleep risk */
  CHECK(sj_srv_dir_setpos_is_leaf_safe(1, 0, 1, 99.0f, 0.0f, 0.0f, 0, 0, 1, 0) == 1,
        "setpos sleep_off safe");
  /* Physics in bullet, !want_active, body_flag0 -> UNSAFE (OnPhysicsSleep) */
  CHECK(sj_srv_dir_setpos_is_leaf_safe(0, 0, 0, 0.0f, 0.0f, 0.0f, 1, 1, 0, 1) == 0,
        "setpos phys sleep trigger unsafe");
  /* Physics in bullet, want_active=1 -> SAFE */
  CHECK(sj_srv_dir_setpos_is_leaf_safe(0, 0, 0, 0.0f, 0.0f, 0.0f, 1, 1, 1, 1) == 1,
        "setpos phys want_active safe");

  /* Physics velocity/damping waker guard */
  CHECK(sj_srv_phys_vel_is_leaf_safe(0, 0) == 1, "phys vel no waker safe");
  CHECK(sj_srv_phys_vel_is_leaf_safe(1, 0) == 1, "phys vel waker disabled safe");
  CHECK(sj_srv_phys_vel_is_leaf_safe(1, 1) == 0, "phys vel waker enabled unsafe");
}

/* =========================================================================
** [10] Opt 12: cAnimManager Self-Verifying O(1) FindBuild & FindAnim Caches
** ========================================================================= */
static void test_anim_manager_caches(void)
{
  SjMsvcBuildEntry builds[3];
  SjMsvcAnimEntry  anims[2];
  SjMsvcBankEntry  banks[2];
  int dummy_mgr = 0, hit = 0;
  void *bptr;
  const SjMsvcAnimEntry *ae;

  printf("[10] Testing Opt 12 cAnimManager self-verifying O(1) index caches...\n");
  sj_srv_anim_cache_reset();

  memset(builds, 0, sizeof(builds));
  builds[0].hash = 0x100u; builds[0].build_ptr = (void *)(uintptr_t)0x1111;
  builds[1].hash = 0x200u; builds[1].build_ptr = (void *)(uintptr_t)0x2222;
  builds[2].hash = 0x300u; builds[2].build_ptr = (void *)(uintptr_t)0x3333;

  bptr = sj_srv_anim_cache_lookup_build(&dummy_mgr, builds, builds + 3, 0x200u, &hit);
  CHECK(hit == 0 && bptr == NULL, "FindBuild cold miss");
  sj_srv_anim_cache_store_build(&dummy_mgr, builds, builds + 3, 0x200u, 1);
  bptr = sj_srv_anim_cache_lookup_build(&dummy_mgr, builds, builds + 3, 0x200u, &hit);
  CHECK(hit == 1 && bptr == (void *)(uintptr_t)0x2222, "FindBuild warm O(1) hit");
  /* Vector shrink/realloc self-verifies and invalidates cleanly */
  bptr = sj_srv_anim_cache_lookup_build(&dummy_mgr, builds, builds + 2, 0x200u, &hit);
  CHECK(hit == 0 && bptr == NULL, "FindBuild end-pointer change auto-invalidates");

  memset(anims, 0, sizeof(anims));
  anims[0].hash = 0xaaaa0001u;
  anims[1].hash = 0xbbbb0002u;
  memset(banks, 0, sizeof(banks));
  banks[0].hash = 0x10u; banks[0].anim_beg = anims; banks[0].anim_end = anims + 2;
  banks[1].hash = 0x20u; banks[1].anim_beg = anims; banks[1].anim_end = anims + 1;

  ae = sj_srv_anim_cache_lookup_anim(&dummy_mgr, banks, banks + 2, 0x10u, 0xbbbb0002u, &hit);
  CHECK(hit == 0 && ae == NULL, "FindAnim cold miss");
  sj_srv_anim_cache_store_anim(&dummy_mgr, banks, banks + 2, 0x10u, 0xbbbb0002u, 0, 1);
  ae = sj_srv_anim_cache_lookup_anim(&dummy_mgr, banks, banks + 2, 0x10u, 0xbbbb0002u, &hit);
  CHECK(hit == 1 && ae == &anims[1], "FindAnim warm O(1) hit");
  /* Mutate inner anim_end -> self-verifies out-of-bounds cleanly */
  banks[0].anim_end = anims + 1;
  ae = sj_srv_anim_cache_lookup_anim(&dummy_mgr, banks, banks + 2, 0x10u, 0xbbbb0002u, &hit);
  CHECK(hit == 0 && ae == NULL, "FindAnim inner vector shrink auto-invalidates");
}

/* =========================================================================
** [11] Opt 13: Multi-Tag Match & Pathfinder Flag Parser Kernels
** ========================================================================= */
static void test_multitag_and_pf_flags(void)
{
  const uint32_t tags[4] = { 10u, 20u, 30u, 40u };
  const uint32_t q_hit_any[2] = { 99u, 30u };
  const uint32_t q_hit_all[2] = { 10u, 40u };
  const uint32_t q_miss[2]    = { 15u, 25u };
  uint8_t pf[6] = {0, 0, 0, 0, 0, 0};

  printf("[11] Testing Opt 13 multi-tag & Pathfinder::IsClear flag kernels...\n");
  CHECK(sj_srv_tagset_match_multi(tags, 4, q_hit_any, 2, 0) == 1, "HasAnyTag match");
  CHECK(sj_srv_tagset_match_multi(tags, 4, q_miss, 2, 0) == 0, "HasAnyTag miss");
  CHECK(sj_srv_tagset_match_multi(tags, 4, q_hit_all, 2, 1) == 1, "HasAllTags match");
  CHECK(sj_srv_tagset_match_multi(tags, 4, q_hit_any, 2, 1) == 0, "HasAllTags partial miss");
  /* Exact DST semantics: 0 query args returns false for BOTH HasAnyTag and HasAllTags */
  CHECK(sj_srv_tagset_match_multi(tags, 4, q_hit_all, 0, 0) == 0, "HasAnyTag empty -> 0");
  CHECK(sj_srv_tagset_match_multi(tags, 4, q_hit_all, 0, 1) == 0, "HasAllTags empty -> 0");

  CHECK(sj_srv_pf_apply_flag_hash(pf, sj_srv_string_hash("ignorecreep"), 1) == 1 && pf[0] == 1, "pf ignorecreep");
  CHECK(sj_srv_pf_apply_flag_hash(pf, sj_srv_string_hash("ignorewalls"), 1) == 1 && pf[1] == 1, "pf ignorewalls");
  CHECK(sj_srv_pf_apply_flag_hash(pf, sj_srv_string_hash("allowocean"), 1) == 1 && pf[2] == 1, "pf allowocean");
  CHECK(sj_srv_pf_apply_flag_hash(pf, 0x9390a778u, 1) == 1 && pf[3] == 1, "pf flag[3] (0x9390a778)");
  CHECK(sj_srv_pf_apply_flag_hash(pf, sj_srv_string_hash("ignoreland"), 1) == 1 && pf[4] == 1, "pf ignoreland");
  CHECK(sj_srv_pf_apply_flag_hash(pf, 0x5784f61fu, 1) == 1 && pf[5] == 1, "pf flag[5] (0x5784f61f)");
  CHECK(sj_srv_pf_apply_flag_hash(pf, sj_srv_string_hash("unknown_flag"), 1) == 0, "pf unknown flag ignored");
}

/* =========================================================================
** [12] Opt 14: RM3 11-Class Clean-Entity & SendSerializeIfChanged Kernels
** ========================================================================= */
static void test_rm3_clean_kernels(void)
{
  /* Construct a synthetic image buffer to simulate exe_base + vtable RVAs */
  static uint8_t fake_img[0x460000];
  uintptr_t base = (uintptr_t)fake_img;
  uint8_t comp[0x200];
  uint8_t snd_vec[0x20];
  void *getnet_this = (void *)(base + 0x22b070UL);

  printf("[12] Testing Opt 14 RM3 11-class clean-entity & SendSerializeIfChanged kernels...\n");
  memset(fake_img, 0, sizeof(fake_img));

  /* Populate +0x80 (slot 16) = GetNetworkInterface_This for networked vtables */
  {
    static const uintptr_t net_vts[] = {
      0x44d8f0UL, 0x44db30UL, 0x44e7a0UL, 0x44e970UL, 0x453eb0UL,
      0x454390UL, 0x454930UL, 0x454db0UL, 0x455780UL, 0x455c00UL, 0x457410UL
    };
    size_t i;
    for (i = 0; i < sizeof(net_vts) / sizeof(net_vts[0]); i++)
      *(void **)(fake_img + net_vts[i] + 0x80) = getnet_this;
  }

  /* Transform (0x453eb0): dirty u16 @ +0x1ba */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + 0x453eb0UL);
  CHECK(sj_srv_rm3_comp_is_clean(comp, base) == 1, "RM3 Transform clean");
  *(uint16_t *)(comp + 0x1ba) = 2;
  CHECK(sj_srv_rm3_comp_is_clean(comp, base) == 0, "RM3 Transform dirty");

  /* AnimState (0x454930): dirty u32 @ +0xa0 */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + 0x454930UL);
  CHECK(sj_srv_rm3_comp_is_clean(comp, base) == 1, "RM3 AnimState clean");
  *(uint32_t *)(comp + 0xa0) = 1;
  CHECK(sj_srv_rm3_comp_is_clean(comp, base) == 0, "RM3 AnimState dirty");

  /* Physics (0x454db0): dirty u16 @ +0xb4 */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + 0x454db0UL);
  CHECK(sj_srv_rm3_comp_is_clean(comp, base) == 1, "RM3 Physics clean");
  *(uint16_t *)(comp + 0xb4) = 4;
  CHECK(sj_srv_rm3_comp_is_clean(comp, base) == 0, "RM3 Physics dirty");

  /* SoundEmitter (0x454390): pending vec empty & +0x7b==0 */
  memset(comp, 0, sizeof(comp));
  memset(snd_vec, 0, sizeof(snd_vec));
  *(void **)comp = (void *)(base + 0x454390UL);
  *(void **)(comp + 0x80) = snd_vec;
  CHECK(sj_srv_rm3_comp_is_clean(comp, base) == 1, "RM3 SoundEmitter clean");
  comp[0x7b] = 1;
  CHECK(sj_srv_rm3_comp_is_clean(comp, base) == 0, "RM3 SoundEmitter dirty flag");
  comp[0x7b] = 0;
  *(void **)(snd_vec + 0x10) = (void *)(uintptr_t)0x100;
  CHECK(sj_srv_rm3_comp_is_clean(comp, base) == 0, "RM3 SoundEmitter pending sounds dirty");

  /* Non-networked component -> clean */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + 0x440000UL); /* slot +0x80 == NULL != getnet_this */
  CHECK(sj_srv_rm3_comp_is_clean(comp, base) == 1, "RM3 non-networked comp always clean");

  /* SendSerializeIfChanged decision kernel */
  CHECK(sj_srv_rm3_send_serialize_decide(1, 1, 0, 0, 0, 0, 2, 0, 0) == 1, "RM3 mode=2 bs=0 -> fast ret 1");
  CHECK(sj_srv_rm3_send_serialize_decide(1, 1, 0, 0, 0, 0, 0, 0, 1) == 2, "RM3 mode=0 bs=0 clean -> set 2 & ret 1");
  CHECK(sj_srv_rm3_send_serialize_decide(1, 1, 0, 0, 0, 0, 0, 0, 0) == 0, "RM3 dirty -> stock");
  CHECK(sj_srv_rm3_send_serialize_decide(1, 1, 1, 0, 0, 0, 2, 0, 1) == 0, "RM3 force_send -> stock");
  CHECK(sj_srv_rm3_send_serialize_decide(1, 1, 0, 1, 0, 0, 0, 0, 1) == 0, "RM3 initial -> stock");
}

/* =========================================================================
** [13] Opt 16: Scalar NetVar Apply & Value Direct-Bridge Kernels
** ========================================================================= */
static void test_netvar_fast_kernels(void)
{
  uint8_t nv[0x50];
  double out = 0.0;

  printf("[13] Testing Opt 16 scalar NetVar apply & Direct-Bridge value kernels...\n");
  memset(nv, 0, sizeof(nv));
  /* set(3.5f) from 0.0f -> dirty=1 */
  CHECK(sj_srv_nv_apply_f32(nv, 3.5f, 0) == 1, "net_float set changed -> mark dirty");
  CHECK(sj_srv_dir_nv_float_val(nv, &out) == 1 && fabs(out - 3.5) < 1e-6, "net_float value == 3.5");
  /* set(3.5f) unchanged, flags=0 -> dirty=0 */
  CHECK(sj_srv_nv_apply_f32(nv, 3.5f, 0) == 0, "net_float set unchanged -> skip dirty");
  /* set_local(7.25f) -> sets flags |= 0x0c, returns 0 */
  CHECK(sj_srv_nv_apply_f32(nv, 7.25f, 1) == 0 && (nv[0x08] & 0x0cu) == 0x0cu,
        "net_float set_local sets 0x0c");
  /* Subsequent set(7.25f) sees local-dirty bit 0x04 -> MUST mark dirty! */
  CHECK(sj_srv_nv_apply_f32(nv, 7.25f, 0) == 1, "net_float set after set_local marks dirty");
  /* When flags == 0x0b, set_local preserves 0x0b */
  nv[0x08] = 0x0bu;
  CHECK(sj_srv_nv_apply_f32(nv, 1.0f, 1) == 0 && nv[0x08] == 0x0bu,
        "net_float set_local preserves 0x0b");

  /* u8 / bool / u16 / u32 */
  memset(nv, 0, sizeof(nv));
  CHECK(sj_srv_nv_apply_u8(nv, 42, 0) == 1 && sj_srv_dir_nv_u8_val(nv, &out) == 1 && out == 42.0,
        "net_byte set & value");
  CHECK(sj_srv_nv_apply_u8(nv, 42, 0) == 0, "net_byte unchanged skip");
  CHECK(sj_srv_dir_nv_bool_val(nv) == 1, "net_bool non-zero -> true");
  CHECK(sj_srv_nv_apply_u8(nv, 0, 0) == 1 && sj_srv_dir_nv_bool_val(nv) == 0, "net_bool false");
  memset(nv, 0, sizeof(nv));
  CHECK(sj_srv_nv_apply_u16(nv, 65000u, 0) == 1 && *(uint16_t *)(nv + 0x40) == 65000u, "net_ushortint set");
  memset(nv, 0, sizeof(nv));
  CHECK(sj_srv_nv_apply_u32(nv, 0xdeadbeefu, 0) == 1 && *(uint32_t *)(nv + 0x40) == 0xdeadbeefu, "net_uint set");
}

/* =========================================================================
** [14] Opt 14 v3: RM3 Inlined PostSerialize, Uses32BitSize, & Len Header
** ========================================================================= */
static void test_rm3_v3_kernels(void)
{
  static uint8_t fake_img[0x460000];
  uintptr_t base = (uintptr_t)fake_img;
  uint8_t comp[0x200];
  uint8_t bs_buf[16];
  static const uintptr_t all_vtbls[] = {
    0x44d8f0UL, 0x44d9b0UL, 0x44db30UL, 0x44e7a0UL, 0x44e970UL, 0x453eb0UL,
    0x454390UL, 0x454930UL, 0x454db0UL, 0x455780UL, 0x455c00UL, 0x457410UL
  };
  size_t i;

  printf("[14] Testing Opt 14 v3 RM3 PostSerialize, Uses32BitSize, & length headers...\n");
  memset(fake_img, 0, sizeof(fake_img));
  for (i = 0; i < sizeof(all_vtbls) / sizeof(all_vtbls[0]); i++) {
    *(void **)(fake_img + all_vtbls[i] + 0x80) = (void *)(base + 0x22b070UL);
    *(void **)(fake_img + all_vtbls[i] + 0x90) =
        (all_vtbls[i] == 0x457410UL) ? (void *)(base + 0x37b600UL)
                                     : (void *)(base + 0x033b90UL);
  }
  /* Non-networked component vtable at 0x440000 */
  *(void **)(fake_img + 0x440000UL + 0x80) = (void *)(base + 0x30e690UL);

  /* Uses32BitSize check */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + 0x453eb0UL);
  CHECK(sj_srv_rm3_comp_uses_u32_size(comp, base) == 0, "RM3 v3 Transform uses 16-bit len");
  *(void **)comp = (void *)(base + 0x457410UL);
  CHECK(sj_srv_rm3_comp_uses_u32_size(comp, base) == 1, "RM3 v3 MapExplorer uses 32-bit len");
  *(void **)comp = (void *)(base + 0x440000UL);
  CHECK(sj_srv_rm3_comp_uses_u32_size(comp, base) == -1, "RM3 v3 unknown uses -1");

  /* Non-networked PostSerialize -> inline skip */
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1, "RM3 v3 non-net PostSer inline");

  /* Transform PostSerialize: p30==NULL inline, p30!=NULL fallback */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + 0x453eb0UL);
  *(uint16_t *)(comp + 0x1b8) = 0x0001u;
  *(uint16_t *)(comp + 0x1ba) = 0xffffu;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1, "RM3 v3 Transform PostSer inline");
  CHECK(*(uint16_t *)(comp + 0x1b8) == 0xef9fu && *(uint16_t *)(comp + 0x1ba) == 0u,
        "RM3 v3 Transform PostSer mask exact");
  *(void **)(comp + 0x30) = (void *)(uintptr_t)0x1234;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 0, "RM3 v3 Transform p30!=NULL fallback");

  /* AnimState PostSerialize */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + 0x454930UL);
  *(uint32_t *)(comp + 0x90) = 1u; /* != 2 -> sets bit 4 when r&4==0 and comp[0x99]==0 */
  *(uint32_t *)(comp + 0x9c) = 0x00000000u;
  *(uint32_t *)(comp + 0xa0) = 0x61010021u;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1, "RM3 v3 AnimState PostSer inline");
  CHECK(*(uint32_t *)(comp + 0x9c) == 0x61010025u && *(uint32_t *)(comp + 0xa0) == 0u,
        "RM3 v3 AnimState PostSer exact bits");

  /* Physics PostSerialize */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + 0x454db0UL);
  *(uint16_t *)(comp + 0xb2) = 0x0401u;
  *(uint16_t *)(comp + 0xb4) = 0x0403u;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1, "RM3 v3 Physics PostSer inline");
  CHECK(*(uint16_t *)(comp + 0xb2) == 0x0002u && *(uint16_t *)(comp + 0xb4) == 0u,
        "RM3 v3 Physics PostSer exact bits");

  /* SoundEmitter PostSerialize (MSVC offsets 0x7b/0x7a!) */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + 0x454390UL);
  comp[0x7a] = 0x03u;
  comp[0x7b] = 0xffu;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1, "RM3 v3 SoundEmitter PostSer inline");
  CHECK(comp[0x7a] == 0x01u && comp[0x7b] == 0u, "RM3 v3 SoundEmitter MSVC 0x7a/0x7b exact");

  /* DynShadow / MiniMap / Light / LightWatcher / Follower / MapExplorer / ShardClient */
  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + 0x44d8f0UL);
  comp[0x29] = 0x01u; comp[0x2a] = 0x05u;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1 && comp[0x29] == 0x04u && comp[0x2a] == 0u,
        "RM3 v3 DynShadow PostSer exact");

  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + 0x44e970UL);
  comp[0x39] = 0x02u; comp[0x3a] = 0x07u;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1 && comp[0x39] == 0x05u && comp[0x3a] == 0u,
        "RM3 v3 MiniMap PostSer exact");

  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + 0x44e7a0UL);
  comp[0x37] = 0x41u; comp[0x38] = 0x47u;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1 && comp[0x37] == 0x06u && comp[0x38] == 0u,
        "RM3 v3 Light PostSer exact");

  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + 0x455c00UL);
  comp[0x4c] = 0x01u; comp[0x4d] = 0x06u;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1 && comp[0x4c] == 0x07u && comp[0x4d] == 0u,
        "RM3 v3 LightWatcher PostSer exact");

  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + 0x44db30UL);
  comp[0x20] = 0x03u;
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1 && comp[0x20] == 0x01u,
        "RM3 v3 Follower PostSer exact");

  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + 0x457410UL);
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 1, "RM3 v3 MapExplorer PostSer noop");

  memset(comp, 0, sizeof(comp));
  *(void **)comp = (void *)(base + 0x455780UL);
  CHECK(sj_srv_rm3_comp_postser_inline(comp, base) == 0, "RM3 v3 ShardClient fallback");

  /* BitStream length header writer (16-bit & 32-bit, BE & LE) */
  memset(bs_buf, 0, sizeof(bs_buf));
  sj_srv_rm3_bs_write_len_hdr(bs_buf, 0u, 0x1234u, 0, 0); /* BE 16 */
  CHECK(bs_buf[0] == 0x12u && bs_buf[1] == 0x34u, "RM3 v3 len16 BE");
  sj_srv_rm3_bs_write_len_hdr(bs_buf, 16u, 0x1234u, 0, 1); /* LE 16 */
  CHECK(bs_buf[2] == 0x34u && bs_buf[3] == 0x12u, "RM3 v3 len16 LE");
  sj_srv_rm3_bs_write_len_hdr(bs_buf, 32u, 0x12345678u, 1, 0); /* BE 32 */
  CHECK(bs_buf[4] == 0x12u && bs_buf[5] == 0x34u && bs_buf[6] == 0x56u && bs_buf[7] == 0x78u,
        "RM3 v3 len32 BE");
  sj_srv_rm3_bs_write_len_hdr(bs_buf, 64u, 0x12345678u, 1, 1); /* LE 32 */
  CHECK(bs_buf[8] == 0x78u && bs_buf[9] == 0x56u && bs_buf[10] == 0x34u && bs_buf[11] == 0x12u,
        "RM3 v3 len32 LE");
}

/* =========================================================================
** [15] Opt 17: Bullet Step Pipeline Fast (bullet-step-fast) Kernels
** ========================================================================= */
static void test_bullet_step_fast_kernels(void)
{
  SjSrvBtDampCache cache;
  uint8_t body[0x200];
  uint8_t out_tr[0x40];
  SjSrvBtUfElem elems[64], tmp[64];
  int32_t counts[64];
  uint32_t seed = 0x9e3779b9u;
  int trial, i;

  printf("[15] Testing Opt 17 Bullet Step Pipeline Fast (damping, predictInt, sortIslands)...\n");
  memset(&cache, 0, sizeof(cache));
  CHECK(sj_srv_bt_damping_factor_cached(&cache, 0.0f, 1.0f / 30.0f) == 1.0f, "bt damp=0 -> 1.0f");
  {
    float dt = 1.0f / 30.0f;
    float d1 = 0.25f;
    float ref = powf(1.0f - d1, dt);
    float f1 = sj_srv_bt_damping_factor_cached(&cache, d1, dt);
    float f2 = sj_srv_bt_damping_factor_cached(&cache, d1, dt);
    CHECK(memcmp(&f1, &ref, 4) == 0 && memcmp(&f2, &ref, 4) == 0,
          "bt damping cache bit-exact match (miss & hit)");
  }

  /* MSVC btRigidBody::predictIntegratedTransform zero-angVel fast path */
  memset(body, 0, sizeof(body));
  memset(out_tr, 0xaa, sizeof(out_tr));
  /* 3x3 identity basis at +0x10..+0x38, origin at +0x40..+0x48 */
  *(float *)(body + 0x10) = 1.0f;
  *(float *)(body + 0x24) = 2.0f;
  *(float *)(body + 0x38) = 3.0f;
  *(float *)(body + 0x40) = 10.0f;
  *(float *)(body + 0x44) = 20.0f;
  *(float *)(body + 0x48) = 30.0f;
  *(float *)(body + 0x160) = 6.0f;
  *(float *)(body + 0x164) = -3.0f;
  *(float *)(body + 0x168) = 12.0f;
  *(float *)(body + 0x170) = -0.0f; /* negative zero must still take fast path! */
  CHECK(sj_srv_bt_predict_integrated_zero_angvel(body, 0.5f, out_tr) == 1,
        "bt predictIntegrated zero-angVel fast path");
  CHECK(*(float *)(out_tr + 0x00) == 1.0f && *(float *)(out_tr + 0x14) == 2.0f &&
        *(float *)(out_tr + 0x28) == 3.0f &&
        fabsf(*(float *)(out_tr + 0x30) - 13.0f) < 1e-6f &&
        fabsf(*(float *)(out_tr + 0x34) - 18.5f) < 1e-6f &&
        fabsf(*(float *)(out_tr + 0x38) - 36.0f) < 1e-6f,
        "bt predictIntegrated MSVC offsets exact");
  /* In-place aliasing safety: out_tr == body + 0x10 */
  CHECK(sj_srv_bt_predict_integrated_zero_angvel(body, 0.5f, body + 0x10) == 1 &&
        fabsf(*(float *)(body + 0x40) - 13.0f) < 1e-6f,
        "bt predictIntegrated aliasing safe");
  /* Non-zero angular velocity -> bailout to stock */
  *(float *)(body + 0x174) = 0.01f;
  CHECK(sj_srv_bt_predict_integrated_zero_angvel(body, 0.5f, out_tr) == 0,
        "bt predictIntegrated nonzero angVel bails out");

  /* O(N) UnionFind::sortIslands: already-sorted + 500 random graphs + OOB bailout */
  for (i = 0; i < 16; i++) { elems[i].m_id = i; elems[i].m_sz = i; }
  CHECK(sj_srv_bt_uf_sort_islands_kernel(elems, 16, NULL, NULL) == 1,
        "bt UF already-sorted needs no scratch buffers");

  for (trial = 0; trial < 500; trial++) {
    int n = 2 + (int)(trial % 63);
    int64_t sum_sz_before = 0, sum_sz_after = 0;
    for (i = 0; i < n; i++) {
      seed = seed * 1664525u + 1013904223u;
      /* Valid DAG parent (parent <= i guarantees cycle-free roots) */
      elems[i].m_id = (i == 0) ? 0 : (int32_t)(seed % (uint32_t)(i + 1));
      elems[i].m_sz = i * 7 + 3;
      sum_sz_before += elems[i].m_sz;
    }
    CHECK(sj_srv_bt_uf_sort_islands_kernel(elems, n, counts, tmp) == 1,
          "bt UF random sort ok");
    for (i = 0; i < n; i++) {
      sum_sz_after += elems[i].m_sz;
      if (i > 0)
        CHECK(elems[i - 1].m_id <= elems[i].m_id, "bt UF sorted non-decreasing");
    }
    CHECK(sum_sz_before == sum_sz_after, "bt UF element payload preserved");
  }

  /* Out-of-bounds parent -> safe fallback (0) */
  elems[0].m_id = 999;
  CHECK(sj_srv_bt_uf_sort_islands_kernel(elems, 4, counts, tmp) == 0,
        "bt UF OOB parent returns 0");
}

/* =========================================================================
** [16] Opt 18: Bullet Integration & Activation Fast (bt-integ-fast) Kernels
** ========================================================================= */
static void test_bt_integ_fast_kernels(void)
{
  uint8_t body[0x240];

  printf("[16] Testing Opt 18 bt-integ-fast (integrateTransforms, updateInertiaTensor, updateActivationState)...\n");

  /* 18A: Fused zero-angVel/no-CCD integrateTransforms + proceedToTransform */
  memset(body, 0, sizeof(body));
  *(float *)(body + 0x10) = 1.0f;
  *(float *)(body + 0x24) = 1.0f;
  *(float *)(body + 0x38) = 1.0f;
  *(float *)(body + 0x40) = 5.0f;
  *(float *)(body + 0x44) = -2.0f;
  *(float *)(body + 0x48) = 10.0f;
  *(float *)(body + 0x160) = 4.0f;
  *(float *)(body + 0x164) = 6.0f;
  *(float *)(body + 0x168) = -8.0f;
  *(float *)(body + 0x170) = -0.0f; /* negative zero -> fast path */
  CHECK(sj_srv_bt_integrate_body_zero_angvel(body, 0.25f, 1) == 1,
        "bt-integ zero-angVel fast path");
  CHECK(fabsf(*(float *)(body + 0x40) - 6.0f) < 1e-6f &&
        fabsf(*(float *)(body + 0x44) - (-0.5f)) < 1e-6f &&
        fabsf(*(float *)(body + 0x48) - 8.0f) < 1e-6f &&
        fabsf(*(float *)(body + 0x80) - 6.0f) < 1e-6f &&
        fabsf(*(float *)(body + 0x84) - (-0.5f)) < 1e-6f &&
        fabsf(*(float *)(body + 0x88) - 8.0f) < 1e-6f &&
        *(float *)(body + 0x50) == 1.0f && *(float *)(body + 0x64) == 1.0f &&
        *(float *)(body + 0x78) == 1.0f &&
        *(float *)(body + 0x90) == 4.0f && *(float *)(body + 0x94) == 6.0f &&
        *(float *)(body + 0x98) == -8.0f,
        "bt-integ MSVC proceedToTransform offsets exact");
  /* CCD active -> bailout */
  *(float *)(body + 0x120) = 0.5f;
  CHECK(sj_srv_bt_integrate_body_zero_angvel(body, 0.25f, 1) == 0,
        "bt-integ CCD active bails out");
  CHECK(sj_srv_bt_integrate_body_zero_angvel(body, 0.25f, 0) == 1,
        "bt-integ CCD disabled takes fast path");
  /* Static/kinematic flag -> bailout */
  *(uint32_t *)(body + 0xe8) = 1u;
  CHECK(sj_srv_bt_integrate_body_zero_angvel(body, 0.25f, 0) == 0,
        "bt-integ static body bails out");
  *(uint32_t *)(body + 0xe8) = 0u;
  /* Non-zero angVel -> bailout */
  *(float *)(body + 0x178) = 0.1f;
  CHECK(sj_srv_bt_integrate_body_zero_angvel(body, 0.25f, 0) == 0,
        "bt-integ nonzero angVel bails out");

  /* 18B: btRigidBody::updateInertiaTensor identity-basis fast path */
  memset(body, 0xaa, sizeof(body));
  memset(body + 0x10, 0, 48u);
  *(float *)(body + 0x10) = 1.0f;
  *(float *)(body + 0x24) = 1.0f;
  *(float *)(body + 0x38) = 1.0f;
  *(float *)(body + 0x14) = -0.0f; /* -0.0f off-diag still identity */
  *(float *)(body + 0x1c0) = 0.5f;
  *(float *)(body + 0x1c4) = 1.25f;
  *(float *)(body + 0x1c8) = 2.0f;
  CHECK(sj_srv_bt_update_inertia_tensor_fast(body) == 1,
        "bt updateInertiaTensor identity fast path");
  CHECK(*(float *)(body + 0x130) == 0.5f && *(float *)(body + 0x134) == 0.0f &&
        *(float *)(body + 0x144) == 1.25f && *(float *)(body + 0x158) == 2.0f &&
        *(float *)(body + 0x154) == 0.0f,
        "bt updateInertiaTensor MSVC +0x130/+0x144/+0x158 exact");
  /* Non-identity basis -> bailout */
  *(float *)(body + 0x14) = 0.001f;
  CHECK(sj_srv_bt_update_inertia_tensor_fast(body) == 0,
        "bt updateInertiaTensor non-identity bails out");
  /* NaN invInertiaLocal -> bailout */
  *(float *)(body + 0x14) = 0.0f;
  *(float *)(body + 0x1c0) = 0.0f / 0.0f;
  CHECK(sj_srv_bt_update_inertia_tensor_fast(body) == 0,
        "bt updateInertiaTensor NaN inertia bails out");

  /* 18C: btDiscreteDynamicsWorld::updateActivationState */
  memset(body, 0, sizeof(body));
  *(int32_t *)(body + 0xf4) = 1; /* ACTIVE_TAG */
  *(float *)(body + 0x20c) = 0.8f; /* lin sleep thresh */
  *(float *)(body + 0x210) = 1.0f; /* ang sleep thresh */
  *(float *)(body + 0x160) = 0.1f; /* slow -> accumulate deactivationTime */
  *(float *)(body + 0xf8) = 1.9f;
  sj_srv_bt_update_activation_body(body, 0.2f, 0, 2.0f);
  CHECK(fabsf(*(float *)(body + 0xf8) - 2.1f) < 1e-6f &&
        *(int32_t *)(body + 0xf4) == 3, /* WANTS_DEACTIVATION */
        "bt updateActivation slow body -> WANTS_DEACTIVATION");
  /* Fast body resets deactivationTime -> ACTIVE_TAG (1) */
  *(float *)(body + 0x160) = 5.0f;
  sj_srv_bt_update_activation_body(body, 0.2f, 0, 2.0f);
  CHECK(*(float *)(body + 0xf8) == 0.0f && *(int32_t *)(body + 0xf4) == 1,
        "bt updateActivation fast body resets to ACTIVE_TAG");
  /* ISLAND_SLEEPING (2) increments +0x128 by 2 and zeroes linVel+angVel (32B @ +0x160) */
  *(int32_t *)(body + 0xf4) = 2;
  *(int32_t *)(body + 0x128) = 10;
  *(float *)(body + 0x160) = 3.0f;
  *(float *)(body + 0x170) = 4.0f;
  sj_srv_bt_update_activation_body(body, 0.2f, 0, 2.0f);
  CHECK(*(int32_t *)(body + 0x128) == 12 &&
        *(float *)(body + 0x160) == 0.0f && *(float *)(body + 0x170) == 0.0f,
        "bt updateActivation sleeping zeros velocities & bumps counter");
  /* DISABLE_DEACTIVATION (4) is never modified */
  *(int32_t *)(body + 0xf4) = 4;
  sj_srv_bt_update_activation_body(body, 0.2f, 0, 2.0f);
  CHECK(*(int32_t *)(body + 0xf4) == 4, "bt updateActivation preserves state 4");
}

/* =========================================================================
** [17] Opt 19: Physics SetShape & Compound Inertia Fast (phys-setshape-fast)
** ========================================================================= */
static void test_phys_setshape_fast_kernels(void)
{
  const float mn[3] = { -0.5f, 0.0f, -0.5f };
  const float mx[3] = {  0.5f, 2.0f,  0.5f };
  float out[3] = { 0.0f, 0.0f, 0.0f };
  float nan_v = 0.0f / 0.0f;

  printf("[17] Testing Opt 19 phys-setshape-fast (CF_STATIC_OBJECT & compound inertia)...\n");
  CHECK(sj_srv_phys_setshape_fix_flags(0x10u, 0.0f) == 0x11u, "SetShape mass==0 sets bit 0");
  CHECK(sj_srv_phys_setshape_fix_flags(0x10u, -0.0f) == 0x11u, "SetShape mass==-0 sets bit 0");
  CHECK(sj_srv_phys_setshape_fix_flags(0x11u, 10.0f) == 0x10u, "SetShape mass>0 clears bit 0");
  CHECK(sj_srv_phys_setshape_fix_flags(0x11u, nan_v) == 0x10u, "SetShape NaN clears bit 0");

  /* Box [-0.5..0.5, 0..2, -0.5..0.5] + margin 0 -> sizes (1, 2, 1), mass 12:
     m/12 = 1 -> Ix = 4+1 = 5, Iy = 1+1 = 2, Iz = 1+4 = 5 */
  sj_srv_bt_compound_calc_inertia(mn, mx, 0.0f, 12.0f, out);
  CHECK(fabsf(out[0] - 5.0f) < 1e-6f && fabsf(out[1] - 2.0f) < 1e-6f &&
        fabsf(out[2] - 5.0f) < 1e-6f,
        "btCompoundShape calcLocalInertia zero margin exact");
  /* With margin 0.5 -> sizes (2, 3, 2), mass 12 -> Ix=9+4=13, Iy=4+4=8, Iz=4+9=13 */
  sj_srv_bt_compound_calc_inertia(mn, mx, 0.5f, 12.0f, out);
  CHECK(fabsf(out[0] - 13.0f) < 1e-5f && fabsf(out[1] - 8.0f) < 1e-5f &&
        fabsf(out[2] - 13.0f) < 1e-5f,
        "btCompoundShape calcLocalInertia with margin exact");
}

/* =========================================================================
** [18] Opt 8 v4: Single-Pass SSE2 FindEntities Tag Matcher vs Scalar Ref
** ========================================================================= */
static int ref_match_tags_scalar(const uint32_t *etags, uint32_t ecnt,
                                 const uint32_t *must, uint32_t n_must,
                                 const uint32_t *cant, uint32_t n_cant,
                                 const uint32_t *oneof, uint32_t n_oneof)
{
  uint32_t j;
  for (j = 0; j < n_cant; j++)
    if (sj_srv_tagset_has_tag(etags, ecnt, cant[j])) return 0;
  for (j = 0; j < n_must; j++)
    if (!sj_srv_tagset_has_tag(etags, ecnt, must[j])) return 0;
  if (n_oneof > 0u) {
    for (j = 0; j < n_oneof; j++)
      if (sj_srv_tagset_has_tag(etags, ecnt, oneof[j])) return 1;
    return 0;
  }
  return 1;
}

static void test_find_ent_sse2_tag_matcher(void)
{
  uint32_t seed = 0x12345678u;
  int trial;

  printf("[18] Testing Opt 8 v4 FindEntities single-pass SSE2 tag matcher (500 random trials)...\n");

  /* Edge cases: empty etags, exact 4/8/12/15 chunks, large fallback (>8 cant) */
  {
    const uint32_t e0[1] = { 1u };
    const uint32_t q1[1] = { 1u };
    const uint32_t big_cant[10] = { 10, 20, 30, 40, 50, 60, 70, 80, 90, 100 };
    const uint32_t e_hit[5] = { 5, 15, 25, 90, 95 };
    const uint32_t e_ok[5]  = { 5, 15, 25, 85, 95 };
    CHECK(sj_srv_find_ent_match_tags_sse2(e0, 0, NULL, 0, NULL, 0, NULL, 0) == 1, "sse2 empty all");
    CHECK(sj_srv_find_ent_match_tags_sse2(e0, 0, q1, 1, NULL, 0, NULL, 0) == 0, "sse2 empty must");
    CHECK(sj_srv_find_ent_match_tags_sse2(e0, 0, NULL, 0, NULL, 0, q1, 1) == 0, "sse2 empty oneof");
    CHECK(sj_srv_find_ent_match_tags_sse2(e0, 0, NULL, 0, q1, 1, NULL, 0) == 1, "sse2 empty cant");
    CHECK(sj_srv_find_ent_match_tags_sse2(e_hit, 5, NULL, 0, big_cant, 10, NULL, 0) == 0, "sse2 large cant hit");
    CHECK(sj_srv_find_ent_match_tags_sse2(e_ok, 5, NULL, 0, big_cant, 10, NULL, 0) == 1, "sse2 large cant miss");
  }

  for (trial = 0; trial < 500; trial++) {
    uint32_t etags[24], must[6], cant[10], oneof[6];
    uint32_t ecnt, n_must, n_cant, n_oneof, i, k;
    int got, ref;

    seed = seed * 1664525u + 1013904223u; ecnt = seed % 20u;
    seed = seed * 1664525u + 1013904223u; n_must = seed % 6u;
    seed = seed * 1664525u + 1013904223u; n_cant = seed % 10u;
    seed = seed * 1664525u + 1013904223u; n_oneof = seed % 6u;

    /* Generate strictly sorted etags from pool [1..32] */
    {
      uint32_t cur = 1u;
      uint32_t actual = 0u;
      for (i = 0; i < ecnt && cur <= 32u; i++) {
        seed = seed * 1664525u + 1013904223u;
        cur += 1u + (seed % 3u);
        if (cur <= 32u)
          etags[actual++] = cur;
      }
      ecnt = actual;
    }
    for (k = 0; k < n_must; k++)  { seed = seed * 1664525u + 1013904223u; must[k]  = 1u + (seed % 32u); }
    for (k = 0; k < n_cant; k++)  { seed = seed * 1664525u + 1013904223u; cant[k]  = 1u + (seed % 32u); }
    for (k = 0; k < n_oneof; k++) { seed = seed * 1664525u + 1013904223u; oneof[k] = 1u + (seed % 32u); }

    got = sj_srv_find_ent_match_tags_sse2(etags, ecnt, must, n_must, cant, n_cant, oneof, n_oneof);
    ref = ref_match_tags_scalar(etags, ecnt, must, n_must, cant, n_cant, oneof, n_oneof);
    CHECK(got == ref, "sse2 tag matcher matches scalar reference");
  }
}

/* =========================================================================
** [19] Opt 9 v3 & Opt 10 v5: Luna MT-Node & Direct-Bridge Wave 5 Guards
** ========================================================================= */
static void test_wave5_luna_and_db_guards(void)
{
  int dummy_reg = 0, dummy_node = 0, dummy_str = 0, dummy_mt = 0, dummy_other = 0;
  int dummy_ent = 0, dummy_parent = 0, dummy_other_p = 0;

  printf("[19] Testing Opt 9 v3 & Opt 10 v5 Luna MT-Node & Direct-Bridge Wave 5 guards...\n");

  /* Mutation/rehash-safe cached registry MT Node* validator */
  CHECK(sj_srv_luna_cached_mt_valid(&dummy_reg, &dummy_reg, 63u, 63u,
                                    &dummy_node, &dummy_str, &dummy_str,
                                    1, &dummy_mt, &dummy_mt) == 1,
        "luna cached MT node valid");
  CHECK(sj_srv_luna_cached_mt_valid(&dummy_reg, &dummy_other, 63u, 63u,
                                    &dummy_node, &dummy_str, &dummy_str,
                                    1, &dummy_mt, &dummy_mt) == 0,
        "luna cached MT node rejects different registry");
  CHECK(sj_srv_luna_cached_mt_valid(&dummy_reg, &dummy_reg, 127u, 63u,
                                    &dummy_node, &dummy_str, &dummy_str,
                                    1, &dummy_mt, &dummy_mt) == 0,
        "luna cached MT node rejects rehashed hmask");
  CHECK(sj_srv_luna_cached_mt_valid(&dummy_reg, &dummy_reg, 63u, 63u,
                                    &dummy_node, &dummy_other, &dummy_str,
                                    1, &dummy_mt, &dummy_mt) == 0,
        "luna cached MT node rejects key mismatch");
  CHECK(sj_srv_luna_cached_mt_valid(&dummy_reg, &dummy_reg, 63u, 63u,
                                    &dummy_node, &dummy_str, &dummy_str,
                                    1, &dummy_other, &dummy_mt) == 0,
        "luna cached MT node rejects mutated MT value");

  /* Entity:Retire Lua-reentry guard */
  CHECK(sj_srv_ent_retire_is_nonreentrant(NULL, &dummy_ent, &dummy_ent,
                                          &dummy_ent, &dummy_ent) == 1,
        "ent retire leaf nonreentrant");
  CHECK(sj_srv_ent_retire_is_nonreentrant(&dummy_ent, &dummy_ent, &dummy_ent,
                                          &dummy_ent, &dummy_ent) == 0,
        "ent retire with netcomp bails out");
  CHECK(sj_srv_ent_retire_is_nonreentrant(NULL, &dummy_ent, &dummy_parent,
                                          &dummy_ent, &dummy_ent) == 0,
        "ent retire with children bails out");
  CHECK(sj_srv_ent_retire_is_nonreentrant(NULL, &dummy_ent, &dummy_ent,
                                          &dummy_ent, &dummy_parent) == 0,
        "ent retire with followers bails out");

  /* Entity:SetParent pre-flush guard */
  CHECK(sj_srv_setparent_decide(&dummy_ent, &dummy_parent, &dummy_parent, 0u) == 0,
        "setparent same parent is no-op");
  CHECK(sj_srv_setparent_decide(&dummy_ent, NULL, &dummy_parent, 0u) == -1,
        "setparent post-flush bails out (sleep/wake safety)");
  CHECK(sj_srv_setparent_decide(&dummy_ent, NULL, &dummy_ent, 1u) == -1,
        "setparent self-cycle bails out");
  CHECK(sj_srv_setparent_decide(&dummy_ent, NULL, &dummy_parent, 1u) == 1,
        "setparent pre-flush attach allowed");
  CHECK(sj_srv_setparent_decide(&dummy_ent, &dummy_parent, &dummy_other_p, 1u) == 1,
        "setparent pre-flush reparent allowed");

  /* Sim:CreateEntity zero-throw precheck */
  CHECK(sj_srv_createent_precheck(1, 0, 42u, 1, 1, 1) == 1, "createent precheck pass");
  CHECK(sj_srv_createent_precheck(1, 1, 42u, 1, 1, 1) == 0, "createent rejects Ents metatable");
  CHECK(sj_srv_createent_precheck(1, 0, 42u, 0, 1, 1) == 0, "createent rejects rehash required");
  CHECK(sj_srv_createent_precheck(1, 0, 0x80000001u, 1, 1, 1) == 0, "createent rejects >INT32_MAX guid");
}

/* =========================================================================
** [20] Opt 14 v4: RM3 Full Pipeline (PostSer Clean Skip, SerializeTags, BS Copy)
** ========================================================================= */
static void test_rm3_v4_full_pipeline_kernels(void)
{
  uint8_t buf[128], src[32], dst[32];
  uint32_t bp, d_used, d_roff, s_roff;
  const uint32_t cur_tags[3]  = { 0x11223344u, 0x55667788u, 0x99aabbccu };
  const uint32_t prev_tags[2] = { 0x11223344u, 0x99aabbccu };

  printf("[20] Testing Opt 14 v4 RM3 Full Pipeline (PostSer skip, SerializeTags, BS copy)...\n");

  /* 14D: PostSerialize clean-skip + Win64 NetVar 0x1c1=0x02 re-arm guards */
  CHECK(sj_srv_rm3_postser_can_skip_clean(2u, 0u, 0u, 0u) == 1, "RM3 v4 clean PostSer skip");
  CHECK(sj_srv_rm3_postser_can_skip_clean(1u, 0u, 0u, 0u) == 0, "RM3 v4 initial mode no skip");
  CHECK(sj_srv_rm3_postser_can_skip_clean(2u, 16u, 0u, 0u) == 0, "RM3 v4 non-zero bits no skip");
  CHECK(sj_srv_rm3_postser_can_skip_clean(2u, 0u, 1u, 0u) == 0, "RM3 v4 dirty tags no skip");
  CHECK(sj_srv_rm3_postser_can_skip_clean(2u, 0u, 0u, 1u) == 0, "RM3 v4 dirty netvars no skip");

  /* Regression: Win64 stock cEntity keeps ent[0x1c1]=0x02 armed; entities with
     nv_count > 0 must NOT skip Serialize or PostSerialize while bit 0x02 is set,
     while entities with nv_count == 0 or bit 0x02 cleared (0x00) may fast-path
     (and PostSerialize must always re-arm ent[0x1c1]=0x02). */
  CHECK(sj_srv_rm3_ent_header_is_clean(0u, 0x02u, 0ULL) == 1, "RM3 hdr clean: armed 0x02 + 0 netvars");
  CHECK(sj_srv_rm3_ent_header_is_clean(0u, 0x02u, 42ULL) == 0, "RM3 hdr NOT clean: armed 0x02 + player_classified netvars");
  CHECK(sj_srv_rm3_ent_header_is_clean(0u, 0x00u, 42ULL) == 1, "RM3 hdr clean: 0x00 after clean netvar scan");
  CHECK(sj_srv_rm3_ent_header_is_clean(0u, 0x04u, 0ULL) == 0, "RM3 hdr NOT clean: non-netvar flag 0x04");
  CHECK(sj_srv_rm3_ent_header_is_clean(1u, 0x00u, 0ULL) == 0, "RM3 hdr NOT clean: dirty tags");
  CHECK(sj_srv_rm3_ent_postser_rearm_only(0u, 0x00u, 42ULL) == 1, "RM3 postser rearm-only: 0x00 with netvars");
  CHECK(sj_srv_rm3_ent_postser_rearm_only(0u, 0x02u, 0ULL) == 1, "RM3 postser rearm-only: 0x02 with 0 netvars");
  CHECK(sj_srv_rm3_ent_postser_rearm_only(0u, 0x02u, 42ULL) == 0, "RM3 postser MUST run stock: 0x02 with netvars");
  CHECK(sj_srv_rm3_ent_postser_rearm_only(0u, 0x01u, 0ULL) == 0, "RM3 postser MUST run stock: bit 0x01 set");
  CHECK(sj_srv_rm3_ent_postser_rearm_only(0u, 0x04u, 0ULL) == 0, "RM3 postser MUST run stock: bit 0x04 set");
  CHECK(sj_srv_rm3_ent_postser_rearm_only(1u, 0x00u, 0ULL) == 0, "RM3 postser MUST run stock: dirty tags");

  /* 14F: Zero-alloc bit-exact cEntity::SerializeTags encoder */
  memset(buf, 0xff, sizeof(buf));
  bp = 0u;
  CHECK(sj_srv_ent_serialize_tags_encode(cur_tags, 3, prev_tags, 2, 1,
                                         0u, 0u, 0u, 0, buf, sizeof(buf)*8u, &bp) == 0 &&
        bp == 3u && (buf[0] & 0xe0u) == 0u,
        "RM3 v4 SerializeTags clean -> 3 zero bits");

  /* Full dump (byte-aligned, host LE -> BE wire) */
  memset(buf, 0, sizeof(buf));
  bp = 0u;
  CHECK(sj_srv_ent_serialize_tags_encode(cur_tags, 3, NULL, 0, 0,
                                         1u, 1u, 1u, 0, buf, sizeof(buf)*8u, &bp) == 1 &&
        bp == 8u + 3u * 32u &&
        buf[0] == (uint8_t)(0xc0u | 3u) &&
        buf[1] == 0x11u && buf[2] == 0x22u && buf[3] == 0x33u && buf[4] == 0x44u &&
        buf[9] == 0x99u && buf[12] == 0xccu,
        "RM3 v4 SerializeTags full dump BE wire exact");

  /* Incremental diff: cur={1,2,3}, prev={1,3} -> emits added {2} first, then common {1,3}! */
  memset(buf, 0, sizeof(buf));
  bp = 3u; /* test unaligned bit offset! */
  CHECK(sj_srv_ent_serialize_tags_encode(cur_tags, 3, prev_tags, 2, 1,
                                         1u, 1u, 0u, 1, buf, sizeof(buf)*8u, &bp) == 1 &&
        bp == 3u + 8u + 3u * 32u,
        "RM3 v4 SerializeTags unaligned incremental diff ok");

  /* Empty cur with non-empty prev -> (0, 1) */
  memset(buf, 0, sizeof(buf));
  bp = 0u;
  CHECK(sj_srv_ent_serialize_tags_encode(NULL, 0, prev_tags, 2, 1,
                                         1u, 1u, 0u, 0, buf, sizeof(buf)*8u, &bp) == 1 &&
        bp == 2u && (buf[0] & 0xc0u) == 0x40u,
        "RM3 v4 SerializeTags cleared -> bits 01");

  /* >63 tags -> -1 fallback */
  bp = 0u;
  CHECK(sj_srv_ent_serialize_tags_encode(cur_tags, 64, NULL, 0, 0,
                                         1u, 1u, 1u, 0, buf, sizeof(buf)*8u, &bp) == -1,
        "RM3 v4 SerializeTags >63 bails out");

  /* 14G: Fast BitStream::Write(BitStream*) byte-aligned copy + tail mask */
  memset(src, 0, sizeof(src));
  memset(dst, 0xaa, sizeof(dst));
  src[0] = 0x12u; src[1] = 0x34u; src[2] = 0xffu; /* 19 bits -> last byte masked to 0xe0! */
  d_used = 0u; d_roff = 0u; s_roff = 0u;
  CHECK(sj_srv_bs_fast_copy_reset(dst, sizeof(dst)*8u, &d_used, &d_roff,
                                  src, 19u, &s_roff) == 1 &&
        d_used == 19u && s_roff == 19u &&
        dst[0] == 0x12u && dst[1] == 0x34u && dst[2] == 0xe0u,
        "RM3 v4 BitStream fast copy + unaligned tail mask exact");
  /* Non-empty dst -> reject (fallback to stock) */
  CHECK(sj_srv_bs_fast_copy_reset(dst, sizeof(dst)*8u, &d_used, &d_roff,
                                  src, 19u, &s_roff) == 0,
        "RM3 v4 BitStream fast copy rejects non-zero dst/src offsets");
}

/* =========================================================================
** [21] Opt 20: Bullet Physics Wave 5 (bt-phys-w5) Kernels
** ========================================================================= */
static void test_bt_phys_w5_kernels(void)
{
  SjSrvBtDampCache dc;
  uint8_t body[0x240];
  uint8_t ent[0x240];
  uint32_t tags_ok[2] = { 0x11111111u, 0x22222222u };
  uint32_t tags_pw[2] = { 0x11111111u, 0x383225a1u }; /* PLATFORM_WALK */
  const float a_min[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
  const float a_max[4] = { 2.0f, 2.0f, 2.0f, 0.0f };
  const float b_min[4] = { 1.5f, 1.5f, 1.5f, 0.0f };
  const float b_max[4] = { 3.0f, 3.0f, 3.0f, 0.0f };
  const float c_min[4] = { 2.1f, 0.0f, 0.0f, 0.0f };
  const float c_max[4] = { 4.0f, 2.0f, 2.0f, 0.0f };
  float nan_box[4];

  printf("[21] Testing Opt 20 bt-phys-w5 (predictUncon, UpdateEntityPos, btDbvt SSE2)...\n");

  /* 20A: predictUnconstrainedMotion */
  memset(&dc, 0, sizeof(dc));
  memset(body, 0, sizeof(body));
  *(float *)(body + 0x10) = 1.0f;
  *(float *)(body + 0x24) = 1.0f;
  *(float *)(body + 0x38) = 1.0f;
  *(float *)(body + 0x40) = 1.0f;
  *(float *)(body + 0x44) = 2.0f;
  *(float *)(body + 0x48) = 3.0f;
  *(float *)(body + 0x160) = 10.0f;
  *(float *)(body + 0x164) = 0.0f;
  *(float *)(body + 0x168) = -4.0f;
  *(float *)(body + 0x1f0) = 0.0f; /* lin_damp = 0 -> skip powf */
  *(float *)(body + 0x1f4) = 0.2f; /* ang_damp */
  CHECK(sj_srv_bt_predict_unconstrained_body(body, 0.5f, &dc) == 1,
        "bt-phys-w5 predictUncon zero-damp fast path");
  CHECK(fabsf(*(float *)(body + 0x80) - 6.0f) < 1e-6f &&
        fabsf(*(float *)(body + 0x84) - 2.0f) < 1e-6f &&
        fabsf(*(float *)(body + 0x88) - 1.0f) < 1e-6f,
        "bt-phys-w5 predictUncon MSVC +0x50/+0x80 exact");
  /* Non-zero lin_damp uses powf cache */
  *(float *)(body + 0x1f0) = 0.5f;
  *(float *)(body + 0x160) = 4.0f;
  CHECK(sj_srv_bt_predict_unconstrained_body(body, 1.0f, &dc) == 1 &&
        fabsf(*(float *)(body + 0x160) - 2.0f) < 1e-6f &&
        fabsf(*(float *)(body + 0x80) - 3.0f) < 1e-6f,
        "bt-phys-w5 predictUncon cached damping exact");
  /* additionalDamping (+0x1f8) -> bailout */
  body[0x1f8] = 1u;
  CHECK(sj_srv_bt_predict_unconstrained_body(body, 0.5f, &dc) == 0,
        "bt-phys-w5 additionalDamping bails out");

  /* 20B: UpdateEntityPosition guard */
  memset(ent, 0, sizeof(ent));
  *(const uint32_t **)(ent + 0x180) = tags_ok;
  *(uint32_t *)(ent + 0x190) = 2u;
  CHECK(sj_srv_em_update_pos_can_fast(ent, 1u, 0.5f, 0.0f, 0.5f) == 1,
        "UpdateEntPos clean root entity fast");
  CHECK(sj_srv_em_update_pos_can_fast(ent, 1u, 2.0f, 0.0f, 0.0f) == 0,
        "UpdateEntPos >1.0 dist with wake-blast bails out");
  CHECK(sj_srv_em_update_pos_can_fast(ent, 0u, 2.0f, 0.0f, 0.0f) == 1,
        "UpdateEntPos >1.0 dist without wake-blast allowed");
  *(const uint32_t **)(ent + 0x180) = tags_pw;
  CHECK(sj_srv_em_update_pos_can_fast(ent, 0u, 0.1f, 0.0f, 0.0f) == 0,
        "UpdateEntPos PLATFORM_WALK tag bails out");
  *(const uint32_t **)(ent + 0x180) = tags_ok;
  *(void **)(ent + 0x90) = (void *)(uintptr_t)0x1000; /* non-empty children */
  CHECK(sj_srv_em_update_pos_can_fast(ent, 0u, 0.1f, 0.0f, 0.0f) == 0,
        "UpdateEntPos with children bails out");

  /* 20C: btDbvt SSE2 AABB overlap + NaN + branchless next_idx */
  CHECK(sj_srv_bt_dbvt_aabb_overlap_sse2(a_min, a_max, b_min, b_max) == 1,
        "btDbvt SSE2 overlapping AABBs -> 1");
  CHECK(sj_srv_bt_dbvt_aabb_overlap_sse2(a_min, a_max, c_min, c_max) == 0,
        "btDbvt SSE2 separated AABBs -> 0");
  nan_box[0] = 0.0f / 0.0f; nan_box[1] = 0.0f; nan_box[2] = 0.0f; nan_box[3] = 0.0f;
  CHECK(sj_srv_bt_dbvt_aabb_overlap_sse2(a_min, a_max, nan_box, b_max) == 0,
        "btDbvt SSE2 NaN AABB -> 0 (matches comiss; jb)");
  CHECK(sj_srv_bt_dbvt_next_idx(0, 5) == 1 &&
        sj_srv_bt_dbvt_next_idx(4, 5) == 0 &&
        sj_srv_bt_dbvt_next_idx(0, 0) == 0,
        "btDbvt branchless next_idx exact");
}

/* =========================================================================
** [22] Opt 21: Physics In-Place Collision Mask/Group Update (phys-mask-inplace)
** ========================================================================= */
static void test_opt21_phys_mask_inplace(void)
{
  int clr = -1, add = -1;
  uint8_t proxies[5][0x60];
  uint8_t leaves[5][0x40];
  uint8_t inodes[3][0x40];
  void *out[8];
  int i, r;

  printf("[22] Opt 21: phys-mask-inplace (pair match, plan, SSE2 collideTV)\n");
  CHECK(sj_srv_phys_mask_pair_matches(0x0001, 0x0002, 0x0002, 0x0001) == 1,
        "pair_matches symmetric hit");
  CHECK(sj_srv_phys_mask_pair_matches(0x0001, 0x0002, 0x0002, 0x0004) == 0,
        "pair_matches one-way miss");
  CHECK(sj_srv_phys_mask_pair_matches((int16_t)0x8000u, (int16_t)0x8000u,
                                      (int16_t)0x8000u, (int16_t)0x8000u) == 1,
        "pair_matches high-bit unsigned mask");
  CHECK(sj_srv_phys_mask_pair_matches(0, (int16_t)0xffffu, (int16_t)0xffffu, (int16_t)0xffffu) == 0,
        "pair_matches zero group");

  CHECK(sj_srv_phys_mask_inplace_plan(0x0003, 0x00ff, 0x0003, 0x00ff, &clr, &add) == 0 &&
        clr == 0 && add == 0, "inplace_plan unchanged no-op");
  CHECK(sj_srv_phys_mask_inplace_plan(0x0003, 0x00ff, 0x0003, 0x000f, &clr, &add) == 1 &&
        clr == 1 && add == 0, "inplace_plan mask clear only");
  CHECK(sj_srv_phys_mask_inplace_plan(0x0003, 0x000f, 0x0003, 0x00ff, &clr, &add) == 1 &&
        clr == 0 && add == 1, "inplace_plan mask add only");
  CHECK(sj_srv_phys_mask_inplace_plan(0x0001, 0x0003, 0x0002, 0x0005, &clr, &add) == 1 &&
        clr == 1 && add == 1, "inplace_plan mixed clear+add");

  /* Synthetic btDbvt tree: 5 proxies, root = inodes[0] -> (inodes[1], inodes[2]) */
  memset(proxies, 0, sizeof(proxies));
  memset(leaves, 0, sizeof(leaves));
  memset(inodes, 0, sizeof(inodes));
  for (i = 0; i < 5; i++) {
    *(uint16_t *)(proxies[i] + 0x08) = (uint16_t)(1u << (i < 4 ? 0 : 1)); /* p0..p3 grp=1, p4 grp=2 */
    *(uint16_t *)(proxies[i] + 0x0a) = (uint16_t)(i == 3 ? 0x0004u : 0x0003u); /* p3 mask=4 (no match) */
    *(int32_t *)(proxies[i] + 0x18) = 100 + i;
    *(void **)(leaves[i] + 0x28) = proxies[i];
    *(void **)(leaves[i] + 0x30) = NULL;
  }
  /* p0: [0,0,0]..[2,2,2] (self), p1: [1,1,1]..[3,3,3] (overlap+match),
     p2: [2,2,2]..[4,4,4] (touching+match), p3: [0,0,0]..[2,2,2] (overlap+filter-miss),
     p4: [10,10,10]..[12,12,12] (disjoint). */
  {
    const float mins[5][4] = {
      {0,0,0,0}, {1,1,1,0}, {2,2,2,0}, {0,0,0,0}, {10,10,10,0}
    };
    const float maxs[5][4] = {
      {2,2,2,0}, {3,3,3,0}, {4,4,4,0}, {2,2,2,0}, {12,12,12,0}
    };
    for (i = 0; i < 5; i++) {
      memcpy(leaves[i] + 0x00, mins[i], 16);
      memcpy(leaves[i] + 0x10, maxs[i], 16);
    }
    /* inodes[1] wraps leaves[0], leaves[1]; inodes[2] wraps leaves[2], inodes[3] -> wait 2 children each */
    {
      const float rmin[4] = {0,0,0,0}, rmax[4] = {12,12,12,0};
      const float lmin[4] = {0,0,0,0}, lmax[4] = {4,4,4,0};
      const float mmin[4] = {0,0,0,0}, mmax[4] = {12,12,12,0};
      memcpy(inodes[0] + 0x00, rmin, 16); memcpy(inodes[0] + 0x10, rmax, 16);
      *(void **)(inodes[0] + 0x28) = inodes[1]; *(void **)(inodes[0] + 0x30) = inodes[2];
      memcpy(inodes[1] + 0x00, lmin, 16); memcpy(inodes[1] + 0x10, lmax, 16);
      *(void **)(inodes[1] + 0x28) = leaves[0]; *(void **)(inodes[1] + 0x30) = leaves[1];
      memcpy(inodes[2] + 0x00, mmin, 16); memcpy(inodes[2] + 0x10, mmax, 16);
      *(void **)(inodes[2] + 0x28) = leaves[2]; *(void **)(inodes[2] + 0x30) = leaves[3];
    }
  }
  r = sj_srv_bt_dbvt_collide_tv_sse2(inodes[0], proxies[0], leaves[0],
                                     (const float *)(leaves[0] + 0x00),
                                     (const float *)(leaves[0] + 0x10),
                                     INT32_MAX, 1, out, 8);
  CHECK(r == 2, "collide_tv_sse2 finds p1 + touching p2 (skips self p0 and filtered p3)");
  CHECK((out[0] == proxies[2] && out[1] == proxies[1]) ||
        (out[0] == proxies[1] && out[1] == proxies[2]),
        "collide_tv_sse2 returns exact matching proxies");

  /* Without filter check, p3 is also included */
  r = sj_srv_bt_dbvt_collide_tv_sse2(inodes[0], proxies[0], leaves[0],
                                     (const float *)(leaves[0] + 0x00),
                                     (const float *)(leaves[0] + 0x10),
                                     INT32_MAX, 0, out, 8);
  CHECK(r == 3, "collide_tv_sse2 check_filter=0 returns p1,p2,p3");

  /* prev_gid dedup: if prev_gid == 100 and self_uid == 100, skip uid > 100 (since self <= other) */
  r = sj_srv_bt_dbvt_collide_tv_sse2(inodes[0], proxies[0], leaves[0],
                                     (const float *)(leaves[0] + 0x00),
                                     (const float *)(leaves[0] + 0x10),
                                     100, 1, out, 8);
  CHECK(r == 0, "collide_tv_sse2 prev_gid dedup suppresses new-vs-new duplicates");

  /* max_out overflow returns -1 */
  r = sj_srv_bt_dbvt_collide_tv_sse2(inodes[0], proxies[0], leaves[0],
                                     (const float *)(leaves[0] + 0x00),
                                     (const float *)(leaves[0] + 0x10),
                                     INT32_MAX, 1, out, 1);
  CHECK(r == -1, "collide_tv_sse2 max_out overflow returns -1");
}

/* =========================================================================
** [23] Opt 22: Bullet SynchronizeMotionStates Fast (bt-sync-motion-fast)
** ========================================================================= */
static void test_opt22_bt_sync_motion_fast(void)
{
  const float p0[3] = { 1.5f, 0.0f, -3.25f };
  const float p_negz[3] = { 1.5f, -0.0f, -3.25f };
  uint8_t tr[0x200];
  float old_w[3] = { 0, 0, 0 };
  float new_pos[3] = { 10.0f, 2.0f, -5.0f };
  int dummy = 0;

  printf("[23] Opt 22: bt-sync-motion-fast (stationary skip + affine translate-only)\n");
  CHECK(sj_srv_bt_sync_motion_can_skip_pos(1.5f, 0.0f, -3.25f, p0, p0, 0u, NULL, NULL, NULL) == 1,
        "sync_motion_can_skip bit-exact match");
  CHECK(sj_srv_bt_sync_motion_can_skip_pos(1.5f, -0.0f, -3.25f, p0, p0, 0u, NULL, NULL, NULL) == 0,
        "sync_motion_can_skip distinguishes -0.0f from +0.0f");
  CHECK(sj_srv_bt_sync_motion_can_skip_pos(1.5f, 0.0f, -3.25f, p_negz, p0, 0u, NULL, NULL, NULL) == 0,
        "sync_motion_can_skip detects local!=world");
  CHECK(sj_srv_bt_sync_motion_can_skip_pos(1.5f, 0.0f, -3.25f, p0, p0, 1u, NULL, NULL, NULL) == 0,
        "sync_motion_can_skip rejects dirty_flags != 0");
  CHECK(sj_srv_bt_sync_motion_can_skip_pos(1.5f, 0.0f, -3.25f, p0, p0, 0u, &dummy, NULL, NULL) == 0,
        "sync_motion_can_skip rejects non-NULL parent");
  CHECK(sj_srv_bt_sync_motion_can_skip_pos(1.5f, 0.0f, -3.25f, p0, p0, 0u, NULL, &dummy, &dummy + 1) == 0,
        "sync_motion_can_skip rejects non-empty platform children");

  /* Initialize rotated+scaled affine M_local (+0x90) and M_inv_local (+0xd0):
     A = diag(2, 4, 0.5) * RotY(90deg) = [[0, 0, 2], [0, 4, 0], [-0.5, 0, 0]],
     A^-1 = [[0, 0, -2], [0, 0.25, 0], [0.5, 0, 0]]. */
  memset(tr, 0, sizeof(tr));
  *(float *)(tr + 0x38) = 1.0f; *(float *)(tr + 0x3c) = 2.0f; *(float *)(tr + 0x40) = 3.0f;
  *(float *)(tr + 0x50) = 1.0f; *(float *)(tr + 0x54) = 2.0f; *(float *)(tr + 0x58) = 3.0f;
  {
    float lmat[16] = {
      0.0f, 0.0f, 2.0f, 1.0f,
      0.0f, 4.0f, 0.0f, 2.0f,
     -0.5f, 0.0f, 0.0f, 3.0f,
      0.0f, 0.0f, 0.0f, 1.0f
    };
    float imat[16] = {
      0.0f, 0.0f, -2.0f,  6.0f,
      0.0f, 0.25f, 0.0f, -0.5f,
      0.5f, 0.0f,  0.0f, -0.5f,
      0.0f, 0.0f,  0.0f,  1.0f
    };
    memcpy(tr + 0x90, lmat, 64);
    memcpy(tr + 0xd0, imat, 64);
  }
  CHECK(sj_srv_bt_transform_translate_only(tr, new_pos, old_w) == 1,
        "transform_translate_only succeeds on valid affine matrix");
  CHECK(old_w[0] == 1.0f && old_w[1] == 2.0f && old_w[2] == 3.0f,
        "transform_translate_only returns exact old_wpos");
  /* x changed (1->10 -> bit 2), y unchanged (2->2 -> no bit 4), z changed (3->-5 -> bit 8), plus bit 1 */
  CHECK(*(uint16_t *)(tr + 0x1ba) == (0x02u | 0x08u | 0x01u),
        "transform_translate_only exact dirty flags");
  CHECK(memcmp(tr + 0x90, tr + 0x110, 64) == 0 && memcmp(tr + 0xd0, tr + 0x150, 64) == 0,
        "transform_translate_only copies local->world and inv_local->inv_world");
  /* Verify M_local * M_inv_local == Identity (to 1e-5) */
  {
    float prod[16];
    int r, c, ok_id = 1;
    sj_srv_mat4_mul(prod, (const float *)(tr + 0x90), (const float *)(tr + 0xd0));
    for (r = 0; r < 4; r++) {
      for (c = 0; c < 4; c++) {
        float want = (r == c) ? 1.0f : 0.0f;
        if (fabsf(prod[r * 4 + c] - want) > 1e-5f) ok_id = 0;
      }
    }
    CHECK(ok_id, "transform_translate_only M * M^-1 == Identity after translation");
  }
  /* Reject NaN & non-affine bottom row */
  {
    float nan_pos[3] = { 0.0f / 0.0f, 0.0f, 0.0f };
    CHECK(sj_srv_bt_transform_translate_only(tr, nan_pos, old_w) == 0,
          "transform_translate_only rejects NaN");
    ((float *)(tr + 0x90))[15] = 0.0f;
    CHECK(sj_srv_bt_transform_translate_only(tr, new_pos, old_w) == 0,
          "transform_translate_only rejects non-affine bottom row");
  }
}

/* =========================================================================
** [24] Opt 23: ReplicaManager3::SetVisibilityMask Fast (rm3-vismask-fast)
** ========================================================================= */
static void test_opt23_rm3_vismask_fast(void)
{
  uint32_t sizes[64];
  int rem = 0, ins = 0, sk = 0, tot;

  printf("[24] Opt 23: rm3-vismask-fast (ctzll plan + empty-list elision)\n");
  memset(sizes, 0, sizeof(sizes));

  /* Zero changed bits */
  tot = sj_srv_rm3_vismask_plan(0xffffffffffffffffULL, 0ULL, sizes, &rem, &ins, &sk);
  CHECK(tot == 0 && rem == 0 && ins == 0 && sk == 0, "vismask_plan zero changed bits");

  /* 1-client spawn: new_mask = ~0ULL, changed = ~1ULL, all 63 other slots empty -> 0 calls, 63 skipped! */
  sizes[0] = 5u;
  tot = sj_srv_rm3_vismask_plan(~0ULL, ~1ULL, sizes, &rem, &ins, &sk);
  CHECK(tot == 0 && rem == 0 && ins == 0 && sk == 63,
        "vismask_plan 1-client spawn skips all 63 empty slots");

  /* Mixed: bits 0, 5, 63 changed.
     bit 0: new=1, size=5 -> remove
     bit 5: new=1, size=0 -> skipped empty
     bit 63: new=0, size=0 -> insert */
  {
    uint64_t chg = (1ULL << 0) | (1ULL << 5) | (1ULL << 63);
    uint64_t nm  = (1ULL << 0) | (1ULL << 5);
    tot = sj_srv_rm3_vismask_plan(nm, chg, sizes, &rem, &ins, &sk);
    CHECK(tot == 2 && rem == 1 && ins == 1 && sk == 1,
          "vismask_plan mixed remove + skip + high-bit-63 insert");
  }
}

/* =========================================================================
** [25] Opt 7 v2 & Opt 8 v5: SpatialHash 64-slot Cell Cache & LSD Radix Sort
** ========================================================================= */
static int cmp_find_ent_qsort(const void *a, const void *b)
{
  const SjSrvFindEntItem *x = (const SjSrvFindEntItem *)a;
  const SjSrvFindEntItem *y = (const SjSrvFindEntItem *)b;
  if (x->dist2 < y->dist2) return -1;
  if (x->dist2 > y->dist2) return 1;
  return 0;
}

static void test_opt7_v2_and_opt8_v5_spatial_radix(void)
{
  SjSrvShCellHt64 ht;
  SjMsvcSpatialCell cells[16];
  int dummy_sh = 0;
  int i, t;
  uint32_t rng = 0x12345678u;

  printf("[25] Opt 7 v2 & Opt 8 v5: SpatialHash 64-slot cache + LSD radix sort\n");
  memset(&ht, 0, sizeof(ht));
  memset(cells, 0, sizeof(cells));
  for (i = 0; i < 16; i++) {
    cells[i].cx = (i / 4) - 2;
    cells[i].cz = (i % 4) - 2;
  }
  /* Cold miss -> populates cache, second lookup hits cache, missing cell returns NULL */
  for (i = 0; i < 16; i++) {
    const SjMsvcSpatialCell *c1 = sj_srv_sh_cell_ht64_find(&ht, &dummy_sh, cells, cells + 16,
                                                           cells[i].cx, cells[i].cz);
    const SjMsvcSpatialCell *c2 = sj_srv_sh_cell_ht64_find(&ht, &dummy_sh, cells, cells + 16,
                                                           cells[i].cx, cells[i].cz);
    CHECK(c1 == &cells[i] && c2 == &cells[i], "sh_cell_ht64 exact lookup (cold+warm)");
  }
  CHECK(sj_srv_sh_cell_ht64_find(&ht, &dummy_sh, cells, cells + 16, 99, 99) == NULL,
        "sh_cell_ht64 missing cell returns NULL");
  CHECK(sj_srv_sh_cell_ht64_find(&ht, &dummy_sh, cells, cells, 0, 0) == NULL,
        "sh_cell_ht64 empty range returns NULL");
  /* Reallocation / sh pointer change invalidates stale slot cleanly */
  {
    SjMsvcSpatialCell cells2[4];
    memset(cells2, 0, sizeof(cells2));
    cells2[0].cx = -2; cells2[0].cz = -2;
    cells2[1].cx = 0;  cells2[1].cz = 0;
    CHECK(sj_srv_sh_cell_ht64_find(&ht, &dummy_sh, cells2, cells2 + 2, -2, -2) == &cells2[0],
          "sh_cell_ht64 handles vector reallocation cleanly");
  }

  /* 100 randomized LSD radix sort trials across sizes including >1024 heap path & -0.0f */
  {
    const size_t sizes_tbl[] = { 0, 1, 2, 17, 24, 48, 128, 513, 1100 };
    int all_ok = 1;
    for (t = 0; t < 100 && all_ok; t++) {
      size_t n = sizes_tbl[t % (sizeof(sizes_tbl) / sizeof(sizes_tbl[0]))];
      SjSrvFindEntItem *a = n ? (SjSrvFindEntItem *)malloc(n * sizeof(*a)) : NULL;
      SjSrvFindEntItem *b = n ? (SjSrvFindEntItem *)malloc(n * sizeof(*b)) : NULL;
      size_t k;
      for (k = 0; k < n; k++) {
        rng = rng * 1664525u + 1013904223u;
        float d;
        if ((rng & 31u) == 0u) d = -0.0f;
        else if ((rng & 31u) == 1u) d = 0.0f;
        else if ((rng & 31u) == 2u) d = 16.0f; /* duplicates */
        else d = (float)(rng & 0xffffu) * 0.0625f;
        a[k].dist2 = d;
        a[k].guid = (uint32_t)(k + 1u);
        b[k] = a[k];
      }
      sj_srv_find_ent_radix_sort(a, n);
      if (n > 1u) qsort(b, n, sizeof(*b), cmp_find_ent_qsort);
      for (k = 0; k < n; k++) {
        if (a[k].dist2 != b[k].dist2) { all_ok = 0; break; }
      }
      free(a);
      free(b);
    }
    CHECK(all_ok, "find_ent_radix_sort matches qsort across 100 trials (0..1100, -0.0f, dups)");
  }
}

/* =========================================================================
** [26] Opt 9 v4 & Opt 10 v6: Wave 6 Direct-Bridge & TValue Pure Kernels
** ========================================================================= */
static void test_wave6_direct_and_tvalue_kernels(void)
{
  int e1 = 1, e2 = 2;
  printf("[26] Opt 9 v4 & Opt 10 v6: SetParent v2, SpawnPrefab args, toarrayornil\n");

  /* SetParent v2 post-flush decision kernel */
  CHECK(sj_srv_setparent_decide_v2(NULL, NULL, &e2, 0, 0, 0, 0, 0) == 0,
        "setparent_v2 NULL ent no-op");
  CHECK(sj_srv_setparent_decide_v2(&e1, &e2, &e2, 0, 1, 1, 1, 1) == 0,
        "setparent_v2 same parent no-op");
  CHECK(sj_srv_setparent_decide_v2(&e1, NULL, &e1, 1, 0, 0, 0, 0) == -1,
        "setparent_v2 self-parent bails");
  CHECK(sj_srv_setparent_decide_v2(&e1, NULL, &e2, 1, 1, 1, 1, 1) == 1,
        "setparent_v2 pre-flush allowed");
  CHECK(sj_srv_setparent_decide_v2(&e1, NULL, &e2, 0, 0, 1, 1, 1) == 1,
        "setparent_v2 post-flush outside SpatialHash allowed");
  CHECK(sj_srv_setparent_decide_v2(&e1, NULL, &e2, 0, 1, 0, 0, 0) == 1,
        "setparent_v2 post-flush in SH non-sleepable/awake/childless allowed");
  CHECK(sj_srv_setparent_decide_v2(&e1, NULL, &e2, 0, 1, 1, 0, 0) == -1,
        "setparent_v2 post-flush can_sleep=1 bails");
  CHECK(sj_srv_setparent_decide_v2(&e1, NULL, &e2, 0, 1, 0, 1, 0) == -1,
        "setparent_v2 post-flush is_sleeping=1 bails");
  CHECK(sj_srv_setparent_decide_v2(&e1, NULL, &e2, 0, 1, 0, 0, 1) == -1,
        "setparent_v2 post-flush has_children=1 bails");

  /* SimProxy::SpawnPrefab nil-tail arg validator */
  CHECK(sj_srv_sim_spawnprefab_args_ok(1, 1, 1, 0) == 1, "spawnprefab 1-arg str ok");
  CHECK(sj_srv_sim_spawnprefab_args_ok(5, 1, 1, 0) == 1, "spawnprefab 5-arg nil-tail ok");
  CHECK(sj_srv_sim_spawnprefab_args_ok(2, 1, 0, 0) == 0, "spawnprefab non-nil tail rejected");
  CHECK(sj_srv_sim_spawnprefab_args_ok(1, 0, 1, 0) == 0, "spawnprefab non-str arg0 rejected");
  CHECK(sj_srv_sim_spawnprefab_args_ok(1, 1, 1, 2) == 0, "spawnprefab shutdown state=2 rejected");
  CHECK(sj_srv_sim_spawnprefab_args_ok(0, 1, 1, 0) == 0 &&
        sj_srv_sim_spawnprefab_args_ok(6, 1, 1, 0) == 0, "spawnprefab out-of-range nargs rejected");

  /* toarrayornil trailing-nil trim length */
  {
    const uint8_t all_nil[4] = { 1, 1, 1, 1 };
    const uint8_t trail_nil[5] = { 0, 1, 0, 1, 1 };
    const uint8_t no_nil[3] = { 0, 0, 0 };
    CHECK(sj_srv_toarrayornil_trim_len(NULL, 3) == 0, "toarrayornil NULL -> 0");
    CHECK(sj_srv_toarrayornil_trim_len(all_nil, 4) == 0, "toarrayornil all nil -> 0");
    CHECK(sj_srv_toarrayornil_trim_len(trail_nil, 5) == 3,
          "toarrayornil trims trailing nils, preserves interior nil");
    CHECK(sj_srv_toarrayornil_trim_len(no_nil, 3) == 3, "toarrayornil no nils -> 3");
  }
}

/* =========================================================================
** [27] Opt 24 (Opt 74E-1): Map Tile Pack + Live Win64 JIT SJ_DRET_NUM2
** ========================================================================= */
static int g_w7_num2_fallbacks = 0;

static int32_t w7_mock_tile_coords_leaf(void *proxy, double x, double z, double *out)
{
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!map) return -1;
  sj_srv_map_tile_coords_pack((float)(x * 0.25 + 1.5), (float)(z * 0.25 - 2.0), out);
  return 0;
}

static int32_t w7_mock_tile_xy_leaf(void *proxy, double x, double z, double *out)
{
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  int32_t tx, ty;
  if (!map) return -1;
  tx = (int32_t)floor(x * 0.25);
  ty = (int32_t)floor(z * 0.25);
  sj_srv_map_tile_xy_pack(tx, ty, out);
  return 0;
}

static int w7_mock_map_thunk(lua_State *L)
{
  void *reg = lua_touserdata(L, lua_upvalueindex(1));
  uint8_t *ud = (uint8_t *)lua_touserdata(L, 1);
  double x = luaL_checknumber(L, 2);
  double z = luaL_checknumber(L, 4);
  double out[2];
  void *proxy = ud ? *(void **)ud : NULL;
  g_w7_num2_fallbacks++;
  if (!proxy || !*(void **)((uint8_t *)proxy + 0x08)) {
    lua_pushnumber(L, -999.0);
    lua_pushnumber(L, -999.0);
    return 2;
  }
  if ((uintptr_t)reg == 0x7401u) {
    sj_srv_map_tile_coords_pack((float)(x * 0.25 + 1.5), (float)(z * 0.25 - 2.0), out);
  } else {
    sj_srv_map_tile_xy_pack((int32_t)floor(x * 0.25), (int32_t)floor(z * 0.25), out);
  }
  lua_pushnumber(L, out[0]);
  lua_pushnumber(L, out[1]);
  return 2;
}

static void test_opt24_map_num2_direct_bridge(void)
{
  double out[2];
  printf("[27] Opt 24 (Opt 74E-1): Map tile pack + live Win64 JIT SJ_DRET_NUM2\n");

  sj_srv_map_tile_coords_pack(12.5f, -7.25f, out);
  CHECK(out[0] == 12.5 && out[1] == -7.25, "map_tile_coords_pack exact float->double");
  sj_srv_map_tile_coords_pack(0.0f, 0.0f, out);
  CHECK(out[0] == 0.0 && out[1] == 0.0, "map_tile_coords_pack zero");
  sj_srv_map_tile_xy_pack(-42, 137, out);
  CHECK(out[0] == -42.0 && out[1] == 137.0, "map_tile_xy_pack exact int32->double");

#ifdef STARVEJIT_HAS_R32_BRIDGE_HELPERS
  {
    lua_State *L = luaL_newstate();
    static uint8_t fake_map[64];
    static uint8_t fake_proxy[32];
    static uint8_t fake_tag[8];
    uint8_t *ud;
    SJDirectCFuncDesc d;
    int rc;

    CHECK(L != NULL, "luaL_newstate for SJ_DRET_NUM2 test");
    luaL_openlibs(L);
    memset(fake_map, 0, sizeof(fake_map));
    memset(fake_proxy, 0, sizeof(fake_proxy));
    *(void **)(fake_proxy + 0x08) = fake_map;

    /* Create Map metatable in registry with GetTileCoordsAtPoint & GetTileXYAtPoint */
    luaL_newmetatable(L, "MapW7");
    lua_pushvalue(L, -1);
    lua_setfield(L, -2, "__index");
    lua_pushlightuserdata(L, (void *)(uintptr_t)0x7401u);
    lua_pushcclosure(L, w7_mock_map_thunk, 1);
    lua_setfield(L, -2, "GetTileCoordsAtPoint");
    lua_pushlightuserdata(L, (void *)(uintptr_t)0x7402u);
    lua_pushcclosure(L, w7_mock_map_thunk, 1);
    lua_setfield(L, -2, "GetTileXYAtPoint");
    lua_pop(L, 1);

    /* Register both SJ_DRET_NUM2 leaves with arg_lua_pos = {1, 2, 4, 0} */
    memset(&d, 0, sizeof(d));
    d.lua_cfunc        = w7_mock_map_thunk;
    d.match_uv0_lud    = 1;
    d.expected_uv0_lud = (void *)(uintptr_t)0x7401u;
    d.native_fn        = (void *)w7_mock_tile_coords_leaf;
    d.nlua_args        = 4;
    d.nnative_args     = 4;
    d.arg_kinds[0]     = SJ_DARG_SELF_THIS;
    d.arg_kinds[1]     = SJ_DARG_NUM;
    d.arg_kinds[2]     = SJ_DARG_NUM;
    d.arg_kinds[3]     = SJ_DARG_OUT3_PTR;
    d.arg_lua_pos[0]   = 1;
    d.arg_lua_pos[1]   = 2;
    d.arg_lua_pos[2]   = 4;
    d.arg_lua_pos[3]   = 0;
    d.ret_kind         = SJ_DRET_NUM2;
    d.flags            = SJ_DCALL_PURE_READ | SJ_DCALL_NO_TAB_MUT;
    d.ud_mt_name       = "MapW7";
    d.min_ud_len       = 0x18;
    d.tag_ofs          = 0x08;
    d.this_ofs         = 0x00;
    d.expected_tag     = fake_tag;
    CHECK(starvejit_register_direct_cfunc(L, &d) == 0,
          "register SJ_DRET_NUM2 GetTileCoordsAtPoint");

    d.expected_uv0_lud = (void *)(uintptr_t)0x7402u;
    d.native_fn        = (void *)w7_mock_tile_xy_leaf;
    CHECK(starvejit_register_direct_cfunc(L, &d) == 0,
          "register SJ_DRET_NUM2 GetTileXYAtPoint");

    /* Create MapW7 userdata global M */
    ud = (uint8_t *)lua_newuserdata(L, 0x18);
    memset(ud, 0, 0x18);
    *(void **)(ud + 0x00) = fake_proxy;
    *(void **)(ud + 0x08) = fake_tag;
    luaL_getmetatable(L, "MapW7");
    lua_setmetatable(L, -2);
    lua_setglobal(L, "M");

    g_w7_num2_fallbacks = 0;
    rc = luaL_dostring(L,
      "local s = 0\n"
      "for i = 1, 1000 do\n"
      "  local cx, cz = M:GetTileCoordsAtPoint(i * 4, 99999, i * -8)\n"
      "  local tx, ty = M:GetTileXYAtPoint(i * 4, -77777, i * -8)\n"
      "  s = s + cx + cz + tx + ty\n"
      "end\n"
      "W7_SUM = s\n");
    CHECK(rc == 0, "SJ_DRET_NUM2 JIT loop ran cleanly");
    if (rc != 0) fprintf(stderr, "    Lua err: %s\n", lua_tostring(L, -1));
    lua_getglobal(L, "W7_SUM");
    /* Per iter i:
       cx = i + 1.5, cz = -2*i - 2.0 -> cx+cz = -i - 0.5
       tx = i, ty = -2*i             -> tx+ty = -i
       total per iter = -2*i - 0.5; sum_{i=1..1000} = -2*(500500) - 500 = -1001500.0 */
    CHECK(fabs(lua_tonumber(L, -1) - (-1001500.0)) < 1e-3,
          "SJ_DRET_NUM2 returned exact 2-number results (arg_lua_pos skips y)");
    lua_pop(L, 1);
    printf("    (SJ_DRET_NUM2 2000 calls: only %d interpreter fallback calls -> %.1f%% JIT-bypassed!)\n",
           g_w7_num2_fallbacks, 100.0 * (2000.0 - (double)g_w7_num2_fallbacks) / 2000.0);
    CHECK(g_w7_num2_fallbacks < 300, "Win64 Tier-2 JIT compiled SJ_DRET_NUM2 trace!");

    /* Test clean deopt when map == NULL (leaf returns -1 -> falls back to C thunk) */
    *(void **)(fake_proxy + 0x08) = NULL;
    rc = luaL_dostring(L,
      "local a, b = M:GetTileCoordsAtPoint(4, 0, 8)\n"
      "local c, d = M:GetTileXYAtPoint(4, 0, 8)\n"
      "W7_DEOPT_OK = (a == -999 and b == -999 and c == -999 and d == -999)\n");
    CHECK(rc == 0, "SJ_DRET_NUM2 deopt ran cleanly");
    lua_getglobal(L, "W7_DEOPT_OK");
    CHECK(lua_toboolean(L, -1) == 1, "SJ_DRET_NUM2 deopt fell back cleanly on NULL map");
    lua_pop(L, 1);

    lua_close(L);
  }
#endif
}

/* =========================================================================
** [28] Opt 25 (Opt 74B-1): Classified-Child Passthrough
** ========================================================================= */
static void test_opt25_classified_child_passthrough(void)
{
  static uint8_t parent[0x240];
  static uint8_t ch1[0x240], ch2[0x240], ch3[0x240];
  static uint8_t dummy_obj[16];
  uint8_t *kids[3];
  uint32_t ok_tags[2] = { 0x11111111u, 0x22222222u };
  uint32_t bad_tags[2] = { 0x11111111u, 0x383225a1u }; /* platform_walk */

  printf("[28] Opt 25 (Opt 74B-1): Classified-child passthrough kernel\n");
  memset(parent, 0, sizeof(parent));
  memset(ch1, 0, sizeof(ch1));
  memset(ch2, 0, sizeof(ch2));
  memset(ch3, 0, sizeof(ch3));

  /* NULL ent -> 0 */
  CHECK(sj_srv_ent_children_all_classified(NULL) == 0, "NULL ent rejected");

  /* Empty children -> 1 */
  CHECK(sj_srv_ent_children_all_classified(parent) == 1, "childless ent passes");

  /* 3 pure classified children (no transform, no light, no grandchildren, no platform_walk) -> 1 */
  *(uint32_t **)(ch1 + 0x180) = ok_tags;
  *(uint32_t *)(ch1 + 0x190)  = 2u;
  kids[0] = ch1; kids[1] = ch2; kids[2] = ch3;
  *(uint8_t ***)(parent + 0x88) = &kids[0];
  *(uint8_t ***)(parent + 0x90) = &kids[3];
  CHECK(sj_srv_ent_children_all_classified(parent) == 1,
        "3 classified children (with benign tags) pass");

  /* Child inlimbo / pending (+0x20c != 0) -> 0 */
  ch2[0x20c] = 1;
  CHECK(sj_srv_ent_children_all_classified(parent) == 0, "child inlimbo (+0x20c) rejected");
  ch2[0x20c] = 0;

  /* Child has mTransform (+0x1d8 != NULL) -> 0 */
  *(void **)(ch2 + 0x1d8) = dummy_obj;
  CHECK(sj_srv_ent_children_all_classified(parent) == 0, "child with mTransform (+0x1d8) rejected");
  *(void **)(ch2 + 0x1d8) = NULL;

  /* Child has mLight/mSceneNode (+0x1e8 != NULL) -> 0 */
  *(void **)(ch2 + 0x1e8) = dummy_obj;
  CHECK(sj_srv_ent_children_all_classified(parent) == 0, "child with mLight (+0x1e8) rejected");
  *(void **)(ch2 + 0x1e8) = NULL;

  /* Child has grandchildren (+0x88 != +0x90) -> 0 */
  *(void **)(ch3 + 0x88) = &kids[0];
  *(void **)(ch3 + 0x90) = &kids[1];
  CHECK(sj_srv_ent_children_all_classified(parent) == 0, "child with grandchildren rejected");
  *(void **)(ch3 + 0x88) = NULL;
  *(void **)(ch3 + 0x90) = NULL;

  /* Child has platform children (+0xb0 != +0xb8) -> 0 */
  *(void **)(ch3 + 0xb0) = &kids[0];
  *(void **)(ch3 + 0xb8) = &kids[1];
  CHECK(sj_srv_ent_children_all_classified(parent) == 0, "child with platform children rejected");
  *(void **)(ch3 + 0xb0) = NULL;
  *(void **)(ch3 + 0xb8) = NULL;

  /* Child has platform_walk tag (0x383225a1) -> 0 */
  *(uint32_t **)(ch1 + 0x180) = bad_tags;
  *(uint32_t *)(ch1 + 0x190)  = 2u;
  CHECK(sj_srv_ent_children_all_classified(parent) == 0, "child with platform_walk tag rejected");
  *(uint32_t **)(ch1 + 0x180) = ok_tags;

  /* NULL child pointer in vector -> 0 */
  kids[1] = NULL;
  CHECK(sj_srv_ent_children_all_classified(parent) == 0, "NULL child pointer rejected");
}

/* =========================================================================
** [29] Opt 26 (Opt 74D-2): 64-bit Tag Bloom + 32B Packed Cell Snapshot Cache
** ========================================================================= */
static void test_opt26_findents_v5_bloom_and_cell_snap(void)
{
  uint32_t rng = 0x74d2beefu;
  int trial, fn_cnt = 0;

  printf("[29] Opt 26 (Opt 74D-2): 64-bit tag Bloom + 32B SoA cell snapshot cache\n");

  /* 1. Bloom hash non-zero & ZERO false negatives across 500 randomized tag sets */
  for (trial = 0; trial < 500; trial++) {
    uint32_t etags[16], qmust[4], qoneof[4];
    uint32_t ne = (xorshift32(&rng) % 12u) + 1u;
    uint32_t nm = xorshift32(&rng) % 3u;
    uint32_t no = xorshift32(&rng) % 3u;
    uint32_t i, j;
    uint64_t ebloom, mmask, omask;
    int exact_ok = 1;

    for (i = 0; i < ne; i++) etags[i] = (xorshift32(&rng) % 40u) + 100u;
    /* Sort & deduplicate etags to match cTagSet invariant */
    for (i = 0; i < ne; i++) {
      for (j = i + 1; j < ne; j++) {
        if (etags[j] < etags[i]) {
          uint32_t tmp = etags[i]; etags[i] = etags[j]; etags[j] = tmp;
        }
      }
    }
    for (i = 0; i < nm; i++) qmust[i]  = (xorshift32(&rng) % 40u) + 100u;
    for (i = 0; i < no; i++) qoneof[i] = (xorshift32(&rng) % 40u) + 100u;

    for (i = 0; i < nm; i++) {
      if (!sj_srv_tagset_has_tag(etags, ne, qmust[i])) { exact_ok = 0; break; }
    }
    if (exact_ok && no > 0u) {
      int any = 0;
      for (i = 0; i < no; i++) {
        if (sj_srv_tagset_has_tag(etags, ne, qoneof[i])) { any = 1; break; }
      }
      if (!any) exact_ok = 0;
    }

    ebloom = sj_srv_fe_tags_bloom_mask(etags, ne);
    mmask  = sj_srv_fe_tags_bloom_mask(qmust, nm);
    omask  = sj_srv_fe_tags_bloom_mask(qoneof, no);
    if (exact_ok && !sj_srv_fe_bloom_may_match(ebloom, mmask, omask, no))
      fn_cnt++;
  }
  CHECK(sj_srv_fe_tag_bloom_hash(0u) != 0ULL && sj_srv_fe_tag_bloom_hash(0xdeadbeefu) != 0ULL,
        "tag_bloom_hash always sets >= 1 bit");
  CHECK(fn_cnt == 0, "Bloom filter has ZERO false negatives across 500 random trials");

  /* 2. End-to-end 32B SoA cell snapshot cache (>= 8 ents/cell): cold populate, warm hit, epoch invalidate */
  {
    static uint8_t ents[10][0x240];
    uint32_t t1[2] = { 10u, 20u };       /* matches must={10}, oneof={20,99} */
    uint32_t t2[2] = { 10u, 30u };       /* fails cant={30} */
    uint32_t t3[1] = { 10u };            /* fails oneof={20,99} */
    uint32_t t4[2] = { 10u, 99u };       /* initially inlimbo=1 -> skipped */
    uint32_t t_far[2] = { 10u, 20u };    /* out of radius */
    void *c0_ents[10];
    SjMsvcSpatialCell cells[1];
    SjSrvFindEntItem out[16];
    uint32_t must[1]  = { 10u };
    uint32_t cant[1]  = { 30u };
    uint32_t oneof[2] = { 20u, 99u };
    size_t n_cold, n_warm, n_after;
    int i;

    memset(ents, 0, sizeof(ents));
    for (i = 0; i < 10; i++) {
      *(uint32_t *)(ents[i] + 0x08) = (uint32_t)(101 + i);
      c0_ents[i] = ents[i];
    }
    /* ents[0] (guid 101): matches all */
    *(uint32_t **)(ents[0] + 0x180) = t1; *(uint32_t *)(ents[0] + 0x190) = 2u;
    *(float *)(ents[0] + 0x200) = 1.0f; *(float *)(ents[0] + 0x204) = 0.0f; *(float *)(ents[0] + 0x208) = 2.0f;
    /* ents[1] (guid 102): fails cant={30} */
    *(uint32_t **)(ents[1] + 0x180) = t2; *(uint32_t *)(ents[1] + 0x190) = 2u;
    *(float *)(ents[1] + 0x200) = 1.5f; *(float *)(ents[1] + 0x204) = 0.0f; *(float *)(ents[1] + 0x208) = 1.5f;
    /* ents[2] (guid 103): fails oneof={20,99} */
    *(uint32_t **)(ents[2] + 0x180) = t3; *(uint32_t *)(ents[2] + 0x190) = 1u;
    *(float *)(ents[2] + 0x200) = 2.0f; *(float *)(ents[2] + 0x204) = 0.0f; *(float *)(ents[2] + 0x208) = 1.0f;
    /* ents[3] (guid 104): inlimbo=1 initially */
    *(uint32_t **)(ents[3] + 0x180) = t4; *(uint32_t *)(ents[3] + 0x190) = 2u;
    *(float *)(ents[3] + 0x200) = 3.0f; *(float *)(ents[3] + 0x204) = 0.0f; *(float *)(ents[3] + 0x208) = 1.0f;
    ents[3][0x20c] = 1;
    /* ents[4..9]: out of radius (x=40.0f) so cell has 10 >= 8 ents -> triggers 32B SoA snapshot cache */
    for (i = 4; i < 10; i++) {
      *(uint32_t **)(ents[i] + 0x180) = t_far; *(uint32_t *)(ents[i] + 0x190) = 2u;
      *(float *)(ents[i] + 0x200) = 40.0f + (float)i;
      *(float *)(ents[i] + 0x204) = 0.0f;
      *(float *)(ents[i] + 0x208) = 1.0f;
    }

    memset(cells, 0, sizeof(cells));
    cells[0].cx = 0; cells[0].cz = 0;
    cells[0].ents.begin = &c0_ents[0];
    cells[0].ents.end   = &c0_ents[10];

    sj_srv_fe_cell_snap_invalidate();
    n_cold = sj_srv_fe_scan_cells_raw(cells, cells + 1, 8.0f, 2.0f, 0.0f, 2.0f, 6.0f,
                                      must, 1, cant, 1, oneof, 2, out, 16);
    CHECK(n_cold == 1u && out[0].guid == 101u,
          "fe_scan_cells_raw cold scan populates 32B SoA snap & returns exact guid=101");

    n_warm = sj_srv_fe_scan_cells_raw(cells, cells + 1, 8.0f, 2.0f, 0.0f, 2.0f, 6.0f,
                                      must, 1, cant, 1, oneof, 2, out, 16);
    CHECK(n_warm == 1u && out[0].guid == 101u,
          "fe_scan_cells_raw warm 32B SoA snapshot cache hit matches cold scan");

    /* Mutate ents[3] out of limbo and ents[0] out of radius (+0x200), then bump epoch via invalidate */
    ents[3][0x20c] = 0;
    *(float *)(ents[0] + 0x200) = 500.0f;
    sj_srv_fe_cell_snap_invalidate();
    n_after = sj_srv_fe_scan_cells_raw(cells, cells + 1, 8.0f, 2.0f, 0.0f, 2.0f, 6.0f,
                                       must, 1, cant, 1, oneof, 2, out, 16);
    CHECK(n_after == 1u && out[0].guid == 104u,
          "fe_cell_snap_invalidate refreshes mutated pos/inlimbo immediately");
  }
}

/* =========================================================================
** [30] Opt 28 (Opt 74E-2/3): No-Bailout Rehash Precheck + Live VM Refill
** ========================================================================= */
static void test_opt28_rehash_and_idle_prefault(void)
{
  int need_rehash = -1;
  printf("[30] Opt 28 (Opt 74E-2/3): No-bailout rehash precheck + idle pre-fault reserve\n");

  /* Pure precheck kernel tests */
  CHECK(sj_srv_addcomp_precheck_v2(1, 0, 1, 1, 1, 1, 1, &need_rehash) == 1 && need_rehash == 0,
        "addcomp_v2 norehash hit -> ok, need_rehash=0");
  CHECK(sj_srv_addcomp_precheck_v2(1, 0, 1, 0, 1, 1, 1, &need_rehash) == 1 && need_rehash == 1,
        "addcomp_v2 nothrow rehash allowed -> ok, need_rehash=1");
  CHECK(sj_srv_addcomp_precheck_v2(1, 0, 1, 0, 0, 1, 1, &need_rehash) == 0,
        "addcomp_v2 rehash disallowed -> bail");
  CHECK(sj_srv_addcomp_precheck_v2(0, 0, 1, 1, 1, 1, 1, &need_rehash) == 0,
        "addcomp_v2 bad ents -> bail");
  CHECK(sj_srv_addcomp_precheck_v2(1, 1, 1, 1, 1, 1, 1, &need_rehash) == 0,
        "addcomp_v2 ents has metatable -> bail");
  CHECK(sj_srv_addcomp_precheck_v2(1, 0, 0, 1, 1, 1, 1, &need_rehash) == 0,
        "addcomp_v2 bad inst -> bail");
  CHECK(sj_srv_addcomp_precheck_v2(1, 0, 1, 1, 1, 0, 1, &need_rehash) == 0,
        "addcomp_v2 bad mt_ref -> bail");
  CHECK(sj_srv_addcomp_precheck_v2(1, 0, 1, 1, 1, 1, 0, &need_rehash) == 0,
        "addcomp_v2 bad mgr_cache -> bail");

  /* Idle-frame pre-fault gate tests */
  CHECK(sj_srv_idle_prefault_should_run(0, 1000000ULL, 100u, 1, 12000000ULL, 8u) == 0,
        "idle_prefault disabled -> 0");
  CHECK(sj_srv_idle_prefault_should_run(1, 1000000ULL, 0u, 0, 12000000ULL, 8u) == 1,
        "idle_prefault first idle frame (!init_done) runs immediately -> 1");
  CHECK(sj_srv_idle_prefault_should_run(1, 15000000ULL, 0u, 0, 12000000ULL, 8u) == 0,
        "idle_prefault hot frame even when !init_done -> 0");
  CHECK(sj_srv_idle_prefault_should_run(1, 15000000ULL, 100u, 1, 12000000ULL, 8u) == 0,
        "idle_prefault hot frame (>= 12ms) -> 0");
  CHECK(sj_srv_idle_prefault_should_run(1, 3000000ULL, 7u, 1, 12000000ULL, 8u) == 0,
        "idle_prefault below cadence -> 0");
  CHECK(sj_srv_idle_prefault_should_run(1, 3000000ULL, 8u, 1, 12000000ULL, 8u) == 1,
        "idle_prefault idle frame & cadence met -> 1");

#ifdef STARVEJIT_HAS_R32_BRIDGE_HELPERS
  /* Live Win64 StarveJIT VM verification of starvejit_tab_setstr_udata_nothrow & starvejit_prefault_reserve */
  {
    lua_State *L = luaL_newstate();
    int i, all_ok = 1;
    size_t prefaulted;
    CHECK(L != NULL, "luaL_newstate for live R32 VM helpers");
    luaL_openlibs(L);

    lua_newtable(L); /* stack[1] = fresh empty table (forces multiple hash rehashes!) */
    void *tab_ptr = (void *)tabV(L->top - 1);
    for (i = 0; i < 64; i++) {
      char kbuf[32];
      uint32_t *ud;
      int rc_set;
      snprintf(kbuf, sizeof(kbuf), "Comp_%02d", i);
      lua_pushstring(L, kbuf);
      ud = (uint32_t *)lua_newuserdata(L, sizeof(uint32_t));
      *ud = (uint32_t)(0x5500u + (uint32_t)i);
      rc_set = starvejit_tab_setstr_udata_nothrow(
          L, tab_ptr, (void *)strV(L->top - 2), (void *)udataV(L->top - 1));
      lua_pop(L, 2);
      if (rc_set != 1) { all_ok = 0; break; }
    }
    CHECK(all_ok, "live starvejit_tab_setstr_udata_nothrow inserted 64 keys across rehashes");
    /* Verify every single key reads back the exact userdata value via Lua API */
    for (i = 0; i < 64 && all_ok; i++) {
      char kbuf[32];
      uint32_t *ud;
      snprintf(kbuf, sizeof(kbuf), "Comp_%02d", i);
      lua_getfield(L, -1, kbuf);
      ud = (uint32_t *)lua_touserdata(L, -1);
      if (!ud || *ud != (uint32_t)(0x5500u + (uint32_t)i)) all_ok = 0;
      lua_pop(L, 1);
    }
    CHECK(all_ok, "all 64 rehashed keys read back exact userdata values");
    lua_pop(L, 1);

    /* Verify live starvejit_prefault_reserve(L, 256 KB) on Win64 */
    prefaulted = starvejit_prefault_reserve(L, 256u * 1024u);
    CHECK(prefaulted <= 256u * 1024u + 65536u,
          "live starvejit_prefault_reserve(L, 256KB) completed cleanly on Win64");

    lua_close(L);
  }
#endif
}

/* =========================================================================
** [31] Opt 29 (Opt 75B-1): FindEntities v5.5 Monotonic Bloom & Per-Cell Epoch
** ========================================================================= */
static void test_opt29_findents_v55_monotonic_and_pos_epoch(void)
{
  static uint8_t c0_storage[10][0x240];
  static uint8_t c1_storage[10][0x240];
  void *c0_ptrs[10], *c1_ptrs[10];
  uint32_t t_base[2] = { 100u, 200u };
  uint32_t t_mut[3]  = { 100u, 200u, 300u };
  uint32_t t_cant[2] = { 100u, 400u };
  SjMsvcSpatialCell cells[2];
  SjSrvFindEntItem out[16];
  uint32_t must_100[1] = { 100u };
  uint32_t must_300[1] = { 300u };
  uint32_t cant_400[1] = { 400u };
  uint64_t ep0, ep1;
  uint32_t pe_c0_0, pe_c1_0;
  size_t n;
  int i;

  printf("[31] Opt 29 (Opt 75B-1): FindEntities v5.5 monotonic bloom & per-cell pos epoch\n");
  memset(c0_storage, 0, sizeof(c0_storage));
  memset(c1_storage, 0, sizeof(c1_storage));
  for (i = 0; i < 10; i++) {
    *(uint32_t *)(c0_storage[i] + 0x08) = (uint32_t)(1000 + i);
    *(uint32_t **)(c0_storage[i] + 0x180) = t_base;
    *(uint32_t *)(c0_storage[i] + 0x190) = 2u;
    *(float *)(c0_storage[i] + 0x200) = 2.0f + (float)i * 0.1f;
    *(float *)(c0_storage[i] + 0x204) = 0.0f;
    *(float *)(c0_storage[i] + 0x208) = 2.0f;
    c0_ptrs[i] = c0_storage[i];

    *(uint32_t *)(c1_storage[i] + 0x08) = (uint32_t)(2000 + i);
    *(uint32_t **)(c1_storage[i] + 0x180) = t_base;
    *(uint32_t *)(c1_storage[i] + 0x190) = 2u;
    *(float *)(c1_storage[i] + 0x200) = 50.0f + (float)i * 0.1f;
    *(float *)(c1_storage[i] + 0x204) = 0.0f;
    *(float *)(c1_storage[i] + 0x208) = 2.0f;
    c1_ptrs[i] = c1_storage[i];
  }
  memset(cells, 0, sizeof(cells));
  cells[0].cx = 0; cells[0].cz = 0; cells[0].ents.begin = c0_ptrs; cells[0].ents.end = c0_ptrs + 10;
  cells[1].cx = 6; cells[1].cz = 0; cells[1].ents.begin = c1_ptrs; cells[1].ents.end = c1_ptrs + 10;

  sj_srv_fe_cell_snap_invalidate();
  /* Populate cold snapshot for cell 0 */
  n = sj_srv_fe_scan_cells_raw(cells, cells + 2, 8.0f, 2.0f, 0.0f, 2.0f, 4.0f,
                               must_100, 1, NULL, 0, NULL, 0, out, 16);
  CHECK(n == 10u, "v5.5 cold scan finds all 10 ents in cell (0,0)");
  ep0 = sj_srv_fe_get_cell_epoch();

  /* 1. RemoveTag NEVER bumps cell_epoch, yet exact etags filter immediately reflects removal! */
  *(uint32_t *)(c0_storage[0] + 0x190) = 0u; /* remove tag 100 from ent 1000 */
  sj_srv_fe_on_remove_tag();
  CHECK(sj_srv_fe_get_cell_epoch() == ep0 && sj_srv_fe_get_added_bloom() == 0ULL,
        "v5.5 RemoveTag does NOT bump cell_epoch or added_bloom");
  n = sj_srv_fe_scan_cells_raw(cells, cells + 2, 8.0f, 2.0f, 0.0f, 2.0f, 4.0f,
                               must_100, 1, NULL, 0, NULL, 0, out, 16);
  CHECK(n == 9u, "v5.5 warm snapshot hit immediately excludes tag-removed ent (0 FP)");
  *(uint32_t *)(c0_storage[0] + 0x190) = 2u; /* restore */

  /* 2. AddTag ORs into added_bloom without bumping cell_epoch, warm hit finds new tag! */
  *(uint32_t **)(c0_storage[1] + 0x180) = t_mut;
  *(uint32_t *)(c0_storage[1] + 0x190)  = 3u;
  sj_srv_fe_on_add_tag(300u);
  CHECK(sj_srv_fe_get_cell_epoch() == ep0 && sj_srv_fe_get_added_bloom() != 0ULL,
        "v5.5 single AddTag updates added_bloom without bumping cell_epoch");
  n = sj_srv_fe_scan_cells_raw(cells, cells + 2, 8.0f, 2.0f, 0.0f, 2.0f, 4.0f,
                               must_300, 1, NULL, 0, NULL, 0, out, 16);
  CHECK(n == 1u && out[0].guid == 1001u,
        "v5.5 warm snapshot hit finds newly added tag via eff_bloom (0 FN)");

  /* 3. cant tag in added_bloom MUST NOT reject unrelated entities lacking cant tag! */
  *(uint32_t **)(c0_storage[2] + 0x180) = t_cant;
  *(uint32_t *)(c0_storage[2] + 0x190)  = 2u;
  sj_srv_fe_on_add_tag(400u);
  n = sj_srv_fe_scan_cells_raw(cells, cells + 2, 8.0f, 2.0f, 0.0f, 2.0f, 4.0f,
                               must_100, 1, cant_400, 1, NULL, 0, out, 16);
  CHECK(n == 9u, "v5.5 cant tag in added_bloom excludes ONLY ent 1002, never unrelated ents");

  /* 4. Adding tags until popcount(added_bloom) >= 8 bumps cell_epoch & clears added_bloom */
  ep1 = sj_srv_fe_get_cell_epoch();
  for (i = 0; i < 16 && sj_srv_fe_get_cell_epoch() == ep1; i++)
    sj_srv_fe_on_add_tag((uint32_t)(5000u + i * 7919u));
  CHECK(sj_srv_fe_get_cell_epoch() > ep1 && sj_srv_fe_get_added_bloom() == 0ULL,
        "v5.5 popcount(added_bloom) >= 8 flushes cell_epoch & resets added_bloom");

  /* 5. Per-cell position epoch: moving inside cell (0,0) bumps ONLY cell (0,0), not (6,0) or global epoch */
  sj_srv_fe_cell_snap_invalidate();
  (void)sj_srv_fe_scan_cells_raw(cells, cells + 2, 8.0f, 2.0f, 0.0f, 2.0f, 4.0f,
                                 must_100, 1, NULL, 0, NULL, 0, out, 16);
  ep0 = sj_srv_fe_get_cell_epoch();
  pe_c0_0 = sj_srv_fe_get_pos_epoch(0, 0);
  pe_c1_0 = sj_srv_fe_get_pos_epoch(6, 0);
  *(float *)(c0_storage[0] + 0x200) = 100.0f; /* move ent 1000 out of query radius */
  sj_srv_fe_on_pos_change(2.0f, 2.0f, 3.0f, 2.5f, 8.0f);
  CHECK(sj_srv_fe_get_cell_epoch() == ep0, "v5.5 pos_change does NOT bump global cell_epoch");
  CHECK(sj_srv_fe_get_pos_epoch(0, 0) == pe_c0_0 + 1u, "v5.5 pos_change bumps moved cell (0,0) pos_epoch");
  CHECK(sj_srv_fe_get_pos_epoch(6, 0) == pe_c1_0, "v5.5 pos_change leaves distant cell (6,0) pos_epoch untouched");
  n = sj_srv_fe_scan_cells_raw(cells, cells + 2, 8.0f, 2.0f, 0.0f, 2.0f, 4.0f,
                               must_100, 1, NULL, 0, NULL, 0, out, 16);
  CHECK(n == 9u, "v5.5 per-cell pos_epoch invalidates moved cell snapshot immediately");
}

/* =========================================================================
** [32] Opt 30 (Opt 75B-2): PostUpdateComponents O(K) Entity-Driven Gate
** ========================================================================= */
static void w8_dummy_noop_pu(void *c)  { (void)c; }
static void w8_dummy_se_pu(void *c)    { (void)c; }
static void w8_dummy_fol_pu(void *c)   { (void)c; }
static void w8_dummy_other_pu(void *c) { (void)c; }

static void test_opt30_postupdate_entity_driven(void)
{
  void *noop_vtbl[6]  = { NULL, NULL, NULL, NULL, (void *)w8_dummy_noop_pu,  NULL };
  void *se_vtbl[6]    = { NULL, NULL, NULL, NULL, (void *)w8_dummy_se_pu,    NULL };
  void *fol_vtbl[6]   = { NULL, NULL, NULL, NULL, (void *)w8_dummy_fol_pu,   NULL };
  void *other_vtbl[6] = { NULL, NULL, NULL, NULL, (void *)w8_dummy_other_pu, NULL };
  void *noop_comp  = (void *)noop_vtbl;
  void *se_comp    = (void *)se_vtbl;
  void *fol_comp   = (void *)fol_vtbl;
  void *other_comp = (void *)other_vtbl;
  void *se_arr[100], *fol_arr[50], *noop_arr[200], *other_arr[10];
  uint8_t pool_se[0x60], pool_fol[0x60], pool_noop[0x60], pool_other[0x60];
  const uint8_t *pools[4];
  const void *targets[2] = { NULL, NULL };
  int nt = 0, i;

  printf("[32] Opt 30 (Opt 75B-2): PostUpdateComponents O(K) entity-driven gate\n");
  for (i = 0; i < 100; i++) se_arr[i]    = &se_comp;
  for (i = 0; i < 50;  i++) fol_arr[i]   = &fol_comp;
  for (i = 0; i < 200; i++) noop_arr[i]  = &noop_comp;
  for (i = 0; i < 10;  i++) other_arr[i] = &other_comp;

  memset(pool_se, 0, sizeof(pool_se));
  *(void ***)(pool_se + 0x10) = se_arr;     *(void ***)(pool_se + 0x18) = se_arr + 100;
  memset(pool_fol, 0, sizeof(pool_fol));
  *(void ***)(pool_fol + 0x10) = fol_arr;   *(void ***)(pool_fol + 0x18) = fol_arr + 50;
  memset(pool_noop, 0, sizeof(pool_noop));
  *(void ***)(pool_noop + 0x10) = noop_arr; *(void ***)(pool_noop + 0x18) = noop_arr + 200;
  memset(pool_other, 0, sizeof(pool_other));
  *(void ***)(pool_other + 0x10) = other_arr; *(void ***)(pool_other + 0x18) = other_arr + 10;

  /* 1. SoundEmitter + Noop + Follower, small fcnt=4 (4*8=32 < 150) -> allowed in exact order */
  pools[0] = pool_se; pools[1] = pool_noop; pools[2] = pool_fol;
  CHECK(sj_srv_pu_can_use_entity_driven(pools, pools + 3, 4u, (void *)w8_dummy_noop_pu,
                                        se_vtbl, fol_vtbl, targets, &nt) == 1 &&
        nt == 2 && targets[0] == se_vtbl && targets[1] == fol_vtbl,
        "pu_entity_driven accepts SE+Noop+Follower for small filter in exact order");

  /* 2. Reversed pool order preserves Follower-before-SE order */
  pools[0] = pool_fol; pools[1] = pool_se;
  CHECK(sj_srv_pu_can_use_entity_driven(pools, pools + 2, 4u, (void *)w8_dummy_noop_pu,
                                        se_vtbl, fol_vtbl, targets, &nt) == 1 &&
        nt == 2 && targets[0] == fol_vtbl && targets[1] == se_vtbl,
        "pu_entity_driven preserves reversed Follower-then-SE pool order");

  /* 3. Large filter (20*8=160 >= 150) -> clean fallback */
  CHECK(sj_srv_pu_can_use_entity_driven(pools, pools + 2, 20u, (void *)w8_dummy_noop_pu,
                                        se_vtbl, fol_vtbl, targets, &nt) == 0,
        "pu_entity_driven rejects large filter (>= total/8)");

  /* 4. Split active-list pool (pool[0x50] == 1) -> clean fallback */
  pool_se[0x50] = 1u;
  *(void ***)(pool_se + 0x30) = se_arr; *(void ***)(pool_se + 0x38) = se_arr + 100;
  CHECK(sj_srv_pu_can_use_entity_driven(pools, pools + 2, 4u, (void *)w8_dummy_noop_pu,
                                        se_vtbl, fol_vtbl, targets, &nt) == 0,
        "pu_entity_driven falls back cleanly on active-list-filtered pool");
  pool_se[0x50] = 0u;

  /* 5. Unexpected non-noop component pool -> clean fallback */
  pools[0] = pool_se; pools[1] = pool_other; pools[2] = pool_fol;
  CHECK(sj_srv_pu_can_use_entity_driven(pools, pools + 3, 4u, (void *)w8_dummy_noop_pu,
                                        se_vtbl, fol_vtbl, targets, &nt) == 0,
        "pu_entity_driven falls back cleanly on unexpected non-noop component");

  /* 6. Only noop pools -> 0 */
  pools[0] = pool_noop;
  CHECK(sj_srv_pu_can_use_entity_driven(pools, pools + 1, 1u, (void *)w8_dummy_noop_pu,
                                        se_vtbl, fol_vtbl, targets, &nt) == 0,
        "pu_entity_driven returns 0 when all pools are noop");
}

/* =========================================================================
** [33] Opt 31 (Opt 75C): RM3::Update Dirty-Only alreadyPreSerialized Reset
** ========================================================================= */
static void test_opt31_rm3_preser_dirty_reset(void)
{
  static SjSrvRm3PreSerState st;
  static uint8_t reps[4][0x180];
  void *all_ptrs[4] = { reps[0], reps[1], reps[2], reps[3] };
  int rc, i;

  printf("[33] Opt 31 (Opt 75C): RM3::Update dirty-only alreadyPreSerialized reset\n");
  memset(&st, 0, sizeof(st));
  memset(reps, 0, sizeof(reps));

  /* 1. Idle tick -> O(1) instant skip (rc==0) */
  reps[3][0x178] = 1u;
  rc = sj_srv_rm3_preser_reset_tick(&st, all_ptrs, 4u);
  CHECK(rc == 0 && reps[3][0x178] == 1u, "preser_reset idle tick skips in O(1)");
  reps[3][0x178] = 0u;

  /* 2. Dirty-only clear + Dereference UAF safety */
  reps[0][0x178] = 1u; reps[1][0x178] = 1u; reps[2][0x178] = 1u;
  sj_srv_rm3_preser_mark_dirty(&st, reps[0]);
  sj_srv_rm3_preser_mark_dirty(&st, reps[1]);
  sj_srv_rm3_preser_mark_dirty(&st, reps[2]);
  sj_srv_rm3_preser_on_deref(&st, reps[1]); /* Dereference reps[1] before Update! */
  rc = sj_srv_rm3_preser_reset_tick(&st, all_ptrs, 4u);
  CHECK(rc == 1, "preser_reset takes O(D) dirty-only fast path");
  CHECK(reps[0][0x178] == 0u && reps[2][0x178] == 0u,
        "preser_reset cleared live dirty replicas [0x178]");
  CHECK(reps[1][0x178] == 1u,
        "preser_reset did NOT touch dereferenced replica (zero UAF!)");
  CHECK(sj_srv_rm3_preser_reset_tick(&st, all_ptrs, 4u) == 0,
        "preser_reset next idle tick skips in O(1)");

  /* 3. Overflow (>4096) triggers stock fallback clear & clean state reset */
  reps[0][0x178] = 1u; reps[1][0x178] = 1u; reps[2][0x178] = 1u; reps[3][0x178] = 1u;
  for (i = 0; i < (int)SJ_SRV_RM3_PRESER_MAX + 5; i++)
    sj_srv_rm3_preser_mark_dirty(&st, reps[i & 3]);
  CHECK(st.overflow == 1u, "preser_mark_dirty sets overflow beyond 4096");
  rc = sj_srv_rm3_preser_reset_tick(&st, all_ptrs, 4u);
  CHECK(rc == 2 && st.overflow == 0u && st.any_serialized == 0u && st.count == 0u,
        "preser_reset falls back to stock clear on overflow & resets state");
  CHECK(reps[0][0x178] == 0u && reps[1][0x178] == 0u &&
        reps[2][0x178] == 0u && reps[3][0x178] == 0u,
        "preser_reset stock fallback cleared all replicas");
}

/* =========================================================================
** [34] Opt 32 (Wave 12): GCstr Flat Hash Cache, RGBA Pack, & Live JIT Leaves
** ========================================================================= */
static int g_w8_db_fallbacks = 0;
static uint16_t g_w8_local_cmask = 0u;

static int32_t w8_mock_map_get_size_leaf(void *proxy, double *out)
{
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  uint8_t *grid = map ? *(uint8_t **)(map + 0x1a0) : NULL;
  if (!grid) return -1;
  sj_srv_map_size_pack(*(const int32_t *)(grid + 0x10),
                       *(const int32_t *)(grid + 0x14), out);
  return 0;
}

static double w8_mock_sim_realtime_leaf(void *proxy)
{
  (void)proxy;
  return 42000.0;
}

static int32_t w8_mock_phys_clr_lcmask_leaf(void *proxy)
{
  (void)proxy;
  g_w8_local_cmask = 0xffffu;
  return 0;
}

static int w8_mock_thunk(lua_State *L)
{
  uintptr_t id = (uintptr_t)lua_touserdata(L, lua_upvalueindex(1));
  g_w8_db_fallbacks++;
  if (id == 0x8001u) {
    lua_pushnumber(L, 425.0);
    lua_pushnumber(L, 425.0);
    return 2;
  } else if (id == 0x8002u) {
    lua_pushnumber(L, 42000.0);
    return 1;
  } else {
    g_w8_local_cmask = 0xffffu;
    return 0;
  }
}

static void test_opt32_wave12_hash_rgba_and_jit(void)
{
  double out[2];
  int hit = 0, i, all_ok = 1;
  uint32_t h1, h2, h3;

  printf("[34] Opt 32 (Wave 12): GCstr flat hash cache, RGBA pack, & live JIT leaves\n");

  /* 1. GCstr-aware 1024-slot flat Klei hash cache (hit, miss, ABA/collision safety, >48B bypass) */
  sj_srv_gcstr_hcache_reset();
  h1 = sj_srv_gcstr_klei_hash_raw(0x12345678u, "FX_Monster_Tag", 14u, &hit);
  CHECK(hit == 0 && h1 == sj_srv_string_hash_len("FX_Monster_Tag", 14u),
        "gcstr_hcache cold miss returns exact Klei hash");
  h2 = sj_srv_gcstr_klei_hash_raw(0x12345678u, "FX_Monster_Tag", 14u, &hit);
  CHECK(hit == 1 && h2 == h1, "gcstr_hcache warm hit returns identical Klei hash");
  /* Exact slot collision (same lj_hash & 1023, different content) must NOT return stale hash! */
  h3 = sj_srv_gcstr_klei_hash_raw(0x12345678u, "Other_Tag_Same", 14u, &hit);
  CHECK(hit == 0 && h3 == sj_srv_string_hash_len("Other_Tag_Same", 14u) && h3 != h1,
        "gcstr_hcache memcmp rejects same-hash/same-len collision (GC-ABA safe)");
  /* >48B string bypasses cache cleanly */
  {
    const char *long_s = "a_very_long_string_exceeding_forty_eight_characters_in_length_12345";
    uint32_t hl = sj_srv_gcstr_klei_hash_raw(0x99u, long_s, (uint32_t)strlen(long_s), &hit);
    CHECK(hit == 0 && hl == sj_srv_string_hash(long_s),
          "gcstr_hcache >48B bypasses cache with exact Klei hash");
  }
  /* 200 strings roundtrip */
  for (i = 0; i < 200; i++) {
    char buf[32];
    uint32_t ljh = (uint32_t)(i * 2654435761u);
    int h_c = 0, h_w = 0;
    uint32_t a, b, ref;
    snprintf(buf, sizeof(buf), "Tag_%03d_Upper", i);
    ref = sj_srv_string_hash(buf);
    a = sj_srv_gcstr_klei_hash_raw(ljh, buf, (uint32_t)strlen(buf), &h_c);
    b = sj_srv_gcstr_klei_hash_raw(ljh, buf, (uint32_t)strlen(buf), &h_w);
    if (a != ref || b != ref || h_w != 1) { all_ok = 0; break; }
  }
  CHECK(all_ok, "gcstr_hcache 200-string cold+warm roundtrip matches Klei StringHash");

  /* 2. Bit-exact cColour::cColour (0x01bf80) RGBA float->uint32 packing */
  CHECK(sj_srv_pack_rgba_f4(0.0f, 0.0f, 0.0f, 0.0f) == 0x00000000u, "pack_rgba (0,0,0,0)");
  CHECK(sj_srv_pack_rgba_f4(1.0f, 1.0f, 1.0f, 1.0f) == 0xffffffffu, "pack_rgba (1,1,1,1)");
  /* 0.5*255+0.5 = 128 -> 0x80; 0.25*255+0.5 = 64.25 -> 0x40; 0.75*255+0.5 = 191.75 -> 0xbf */
  CHECK(sj_srv_pack_rgba_f4(0.5f, 0.25f, 0.75f, 1.0f) == 0xffbf4080u, "pack_rgba (0.5,0.25,0.75,1.0)");
  CHECK(sj_srv_pack_rgba_f4(-0.5f, 2.5f, -0.0f, 0.0f / 0.0f) == 0xff00ff00u,
        "pack_rgba clamps negative->0, >1->255, NaN->255 (exact comiss match)");

  /* 3. Map size pack */
  sj_srv_map_size_pack(425, 425, out);
  CHECK(out[0] == 425.0 && out[1] == 425.0, "map_size_pack exact");

#ifdef STARVEJIT_HAS_R32_BRIDGE_HELPERS
  /* 4. Live Win64 StarveJIT Tier-2 JIT test for 1-arg SJ_DRET_NUM2 + SJ_DRET_NUM + SJ_DRET_VOID */
  {
    lua_State *L = luaL_newstate();
    static uint8_t fake_grid[32];
    static uint8_t fake_map[0x1c0];
    static uint8_t fake_proxy[32];
    static uint8_t fake_tag[8];
    uint8_t *ud;
    SJDirectCFuncDesc d;
    int rc;

    CHECK(L != NULL, "luaL_newstate for Wave 8 live JIT test");
    luaL_openlibs(L);
    memset(fake_grid, 0, sizeof(fake_grid));
    memset(fake_map, 0, sizeof(fake_map));
    memset(fake_proxy, 0, sizeof(fake_proxy));
    *(int32_t *)(fake_grid + 0x10) = 425;
    *(int32_t *)(fake_grid + 0x14) = 425;
    *(void **)(fake_map + 0x1a0)   = fake_grid;
    *(void **)(fake_proxy + 0x08)  = fake_map;

    luaL_newmetatable(L, "ObjW8");
    lua_pushvalue(L, -1); lua_setfield(L, -2, "__index");
    lua_pushlightuserdata(L, (void *)(uintptr_t)0x8001u); lua_pushcclosure(L, w8_mock_thunk, 1);
    lua_setfield(L, -2, "GetSize");
    lua_pushlightuserdata(L, (void *)(uintptr_t)0x8002u); lua_pushcclosure(L, w8_mock_thunk, 1);
    lua_setfield(L, -2, "GetRealTime");
    lua_pushlightuserdata(L, (void *)(uintptr_t)0x8003u); lua_pushcclosure(L, w8_mock_thunk, 1);
    lua_setfield(L, -2, "ClearLocalCollisionMask");
    lua_pop(L, 1);

    memset(&d, 0, sizeof(d));
    d.lua_cfunc        = w8_mock_thunk;
    d.match_uv0_lud    = 1;
    d.expected_uv0_lud = (void *)(uintptr_t)0x8001u;
    d.native_fn        = (void *)w8_mock_map_get_size_leaf;
    d.nlua_args        = 1;
    d.nnative_args     = 2;
    d.arg_kinds[0]     = SJ_DARG_SELF_THIS;
    d.arg_kinds[1]     = SJ_DARG_OUT3_PTR;
    d.ret_kind         = SJ_DRET_NUM2;
    d.flags            = SJ_DCALL_PURE_READ | SJ_DCALL_NO_TAB_MUT;
    d.ud_mt_name       = "ObjW8";
    d.min_ud_len       = 0x18;
    d.tag_ofs          = 0x08;
    d.this_ofs         = 0x00;
    d.expected_tag     = fake_tag;
    CHECK(starvejit_register_direct_cfunc(L, &d) == 0, "register 1-arg SJ_DRET_NUM2 Map:GetSize");

    d.expected_uv0_lud = (void *)(uintptr_t)0x8002u;
    d.native_fn        = (void *)w8_mock_sim_realtime_leaf;
    d.nnative_args     = 1;
    d.arg_kinds[1]     = 0;
    d.ret_kind         = SJ_DRET_NUM;
    CHECK(starvejit_register_direct_cfunc(L, &d) == 0, "register SJ_DRET_NUM Sim:GetRealTime");

    d.expected_uv0_lud = (void *)(uintptr_t)0x8003u;
    d.native_fn        = (void *)w8_mock_phys_clr_lcmask_leaf;
    d.ret_kind         = SJ_DRET_VOID;
    d.flags            = SJ_DCALL_NO_TAB_MUT;
    CHECK(starvejit_register_direct_cfunc(L, &d) == 0, "register SJ_DRET_VOID ClearLocalCollisionMask");

    ud = (uint8_t *)lua_newuserdata(L, 0x18);
    memset(ud, 0, 0x18);
    *(void **)(ud + 0x00) = fake_proxy;
    *(void **)(ud + 0x08) = fake_tag;
    luaL_getmetatable(L, "ObjW8");
    lua_setmetatable(L, -2);
    lua_setglobal(L, "O8");

    g_w8_db_fallbacks = 0;
    g_w8_local_cmask = 0u;
    rc = luaL_dostring(L,
      "local s = 0\n"
      "for i = 1, 1000 do\n"
      "  local w, h = O8:GetSize()\n"
      "  local rt = O8:GetRealTime()\n"
      "  O8:ClearLocalCollisionMask()\n"
      "  s = s + w + h + rt\n"
      "end\n"
      "W8_SUM = s\n");
    CHECK(rc == 0, "Wave 8 Direct-Bridge JIT loop ran cleanly");
    lua_getglobal(L, "W8_SUM");
    CHECK(fabs(lua_tonumber(L, -1) - 42850000.0) < 1e-3 && g_w8_local_cmask == 0xffffu,
          "Wave 8 Direct-Bridge exact results (GetSize + GetRealTime + ClearLocalCollisionMask)");
    lua_pop(L, 1);
    printf("    (Wave 8 Direct-Bridge 3000 calls: only %d interpreter fallback calls -> %.1f%% JIT-bypassed!)\n",
           g_w8_db_fallbacks, 100.0 * (3000.0 - (double)g_w8_db_fallbacks) / 3000.0);
    CHECK(g_w8_db_fallbacks < 400, "Win64 Tier-2 JIT compiled Wave 8 Direct-Bridge trace!");
    lua_close(L);
  }
#endif
}

/* --- Test 35: STARVEJIT-N (Follower::SetOffset ABI) & STARVEJIT-G (Opt 64A
   Physics UpdateActiveState Zero-Lua-Reentry + Teleport !isfinite) ---------- */

static void   *g_sb_fol_comp = NULL;
static float   g_sb_fol_v[3] = { 0.0f, 0.0f, 0.0f };
static int     g_sb_fol_calls = 0;

static void sb_mock_fol_set_offset(void *comp, const float v[3])
{
  g_sb_fol_calls++;
  g_sb_fol_comp = comp;
  g_sb_fol_v[0] = v[0];
  g_sb_fol_v[1] = v[1];
  g_sb_fol_v[2] = v[2];
}

static int   g_sb_tp_pos_calls = 0;
static int   g_sb_tp_clr_calls = 0;
static float g_sb_tp_last_pos[3] = { 0.0f, 0.0f, 0.0f };

static void sb_mock_phys_set_pos(void *comp, const float pos[3], uint8_t flag)
{
  (void)comp;
  (void)flag;
  g_sb_tp_pos_calls++;
  g_sb_tp_last_pos[0] = pos[0];
  g_sb_tp_last_pos[1] = pos[1];
  g_sb_tp_last_pos[2] = pos[2];
}

static void sb_mock_phys_clr_hist(void *comp)
{
  (void)comp;
  g_sb_tp_clr_calls++;
}

static int     g_sb_orig_upd_calls = 0;
static uint8_t g_sb_orig_upd_last_notify = 0xffu;
static int     g_sb_orig_upd_lua_wakes = 0;
static int     g_sb_orig_upd_lua_sleeps = 0;
static uint8_t g_sb_fake_bp_handle[64];
static uint8_t g_sb_new_body_storage[0x120];
static int     g_sb_set_active_calls = 0;
static int     g_sb_set_dontrem_calls = 0;
static int     g_sb_set_shape_calls = 0;
static int32_t g_sb_last_shape_type = -1;
static float   g_sb_last_shape_r = 0.0f;
static float   g_sb_last_shape_h = 0.0f;

/* Simulates Klei cPhysicsComponent::UpdateActiveState (srv 0x09a040 / cli 0x0a5850) */
static void sb_mock_orig_update_active(void *comp_v, uint8_t notify_lua)
{
  uint8_t *comp = (uint8_t *)comp_v;
  uint8_t *body = *(uint8_t **)(comp + 0x78);
  int want;
  g_sb_orig_upd_calls++;
  g_sb_orig_upd_last_notify = notify_lua;
  if (!body) return;
  want = sj_srv_phys_should_be_active(comp);
  if (want) {
    if (*(void **)(body + 0xc8) != NULL) return;
    *(void **)(body + 0xc8) = g_sb_fake_bp_handle;
    if (notify_lua) g_sb_orig_upd_lua_wakes++;
  } else {
    if (*(void **)(body + 0xc8) == NULL) return;
    *(void **)(body + 0xc8) = NULL;
    if (notify_lua) g_sb_orig_upd_lua_sleeps++;
  }
}

/* Simulates Klei cPhysicsComponent::SetActive (srv 0x09a480 / cli 0x0a5cc0) */
static void sb_mock_phys_set_active(void *comp_v, uint8_t en)
{
  uint8_t *comp = (uint8_t *)comp_v;
  g_sb_set_active_calls++;
  if (comp[0xa4] == en) return;
  comp[0xa4] = en;
  sj_srv_ut_call_phys_update_active_hook(comp, 1u);
}

/* Simulates Klei cPhysicsComponent::SetDontRemoveOnSleep (srv 0x09a4b0 / cli 0x0a5cf0) */
static void sb_mock_phys_set_dontrem(void *comp_v, uint8_t en)
{
  uint8_t *comp = (uint8_t *)comp_v;
  g_sb_set_dontrem_calls++;
  comp[0xa5] = en;
  sj_srv_ut_call_phys_update_active_hook(comp, 1u);
}

/* Simulates Klei cPhysicsComponent::SetShape (srv 0x09b610 / cli 0x0a6f50) */
static void sb_mock_phys_set_shape(void *comp_v, int32_t shape_type, float r, float h)
{
  uint8_t *comp = (uint8_t *)comp_v;
  uint8_t *old_body = *(uint8_t **)(comp + 0x78);
  uint8_t notify_lua = (!old_body || *(void **)(old_body + 0xc8) != NULL) ? 1u : 0u;
  g_sb_set_shape_calls++;
  g_sb_last_shape_type = shape_type;
  g_sb_last_shape_r = r;
  g_sb_last_shape_h = h;
  memset(g_sb_new_body_storage, 0, sizeof(g_sb_new_body_storage));
  *(void **)(comp + 0x78) = g_sb_new_body_storage; /* new body has bpHandle == NULL */
  sj_srv_ut_call_phys_update_active_hook(comp, notify_lua);
}

static int g_sb_jit_interp_fallbacks = 0;

static int sb_mock_jit_thunk(lua_State *L)
{
  g_sb_jit_interp_fallbacks++;
  (void)L;
  return 0;
}

static void test_stream_b_follower_abi_and_phys_opt64a(void)
{
  SjSrvUtPhysMockFns mf;
  uint8_t proxy[0x30], comp[0x100], tr[0x80], ent[0x200], sim[0x100], em[0x280], body[0x120];
  uint8_t parent_dummy[0x40];

  printf("[35] Testing STARVEJIT-N (Follower::SetOffset ABI) & STARVEJIT-G (Opt 64A Physics)...\n");

  memset(&mf, 0, sizeof(mf));
  mf.fol_set_offset          = sb_mock_fol_set_offset;
  mf.phys_set_pos            = sb_mock_phys_set_pos;
  mf.phys_clr_hist           = sb_mock_phys_clr_hist;
  mf.phys_set_active         = sb_mock_phys_set_active;
  mf.phys_set_dontrem        = sb_mock_phys_set_dontrem;
  mf.phys_set_shape          = sb_mock_phys_set_shape;
  mf.phys_orig_update_active = sb_mock_orig_update_active;
  mf.update_active_hooked    = 1;
  sj_srv_ut_setup_phys_mocks(&mf);

  memset(proxy, 0, sizeof(proxy));
  memset(comp, 0, sizeof(comp));
  memset(tr, 0, sizeof(tr));
  memset(ent, 0, sizeof(ent));
  memset(sim, 0, sizeof(sim));
  memset(em, 0, sizeof(em));
  memset(body, 0, sizeof(body));
  *(void **)(proxy + 0x08) = comp;

  /* --- 35A: STARVEJIT-N Follower::SetOffset const float v[3] pointer ABI --- */
  g_sb_fol_calls = 0;
  g_sb_fol_comp = NULL;
  CHECK(sj_srv_ut_dir_fol_set_offset(proxy, 1.5, -2.25, 3.75) == 0,
        "Follower::SetOffset returns 0");
  CHECK(g_sb_fol_calls == 1 && g_sb_fol_comp == (void *)comp,
        "Follower::SetOffset passes comp in RCX");
  CHECK(g_sb_fol_v[0] == 1.5f && g_sb_fol_v[1] == -2.25f && g_sb_fol_v[2] == 3.75f,
        "Follower::SetOffset passes const float v[3] via RDX with exact values");

  /* --- 35B: STARVEJIT-G Physics::Teleport !isfinite guard --- */
  *(void **)(comp + 0x28) = tr;
  *(void **)(tr + 0x18)   = ent;
  *(void **)(ent + 0xf0)  = sim;
  *(void **)(sim + 0x78)  = em;
  ent[0x1c9] = 1;  /* registered */
  em[0x268]  = 1;  /* sleep enabled */
  *(float *)(tr + 0x38) = 10.0f;
  *(float *)(tr + 0x3c) = 0.0f;
  *(float *)(tr + 0x40) = 20.0f;
  *(float *)(tr + 0x50) = 10.0f;
  *(float *)(tr + 0x54) = 0.0f;
  *(float *)(tr + 0x58) = 20.0f;

  g_sb_tp_pos_calls = 0;
  g_sb_tp_clr_calls = 0;
  CHECK(sj_srv_ut_dir_phys_teleport(proxy, 10.25, 0.0, 20.25) == 0,
        "Teleport finite small delta succeeds");
  CHECK(g_sb_tp_pos_calls == 1 && g_sb_tp_clr_calls == 1 &&
        g_sb_tp_last_pos[0] == 10.25f && g_sb_tp_last_pos[2] == 20.25f,
        "Teleport invokes SetPos + ClearHistory with exact coords");

  /* Non-finite coordinates MUST deopt cleanly even when em_sleep_on == 0 */
  em[0x268] = 0;
  {
    double nan_v = 0.0 / 0.0;
    double pinf_v = 1.0 / 0.0;
    double ninf_v = -1.0 / 0.0;
    CHECK(sj_srv_ut_dir_phys_teleport(proxy, nan_v, 0.0, 0.0) == -1, "Teleport NaN x -> -1");
    CHECK(sj_srv_ut_dir_phys_teleport(proxy, 0.0, pinf_v, 0.0) == -1, "Teleport +Inf y -> -1");
    CHECK(sj_srv_ut_dir_phys_teleport(proxy, 0.0, 0.0, ninf_v) == -1, "Teleport -Inf z -> -1");
    CHECK(sj_srv_ut_dir_phys_teleport(proxy, 1e300, 0.0, 0.0) == -1,
          "Teleport double overflowing float to +Inf -> -1");
    CHECK(g_sb_tp_pos_calls == 1 && g_sb_tp_clr_calls == 1,
          "Non-finite Teleport never invokes C++ SetPos/ClearHistory");
  }

  /* --- 35C: Exhaustive sj_srv_phys_direct_action_decide truth table (32 cases) --- */
  {
    int hb, iw, wa, nl, ws;
    for (hb = 0; hb <= 1; hb++)
      for (iw = 0; iw <= 1; iw++)
        for (wa = 0; wa <= 1; wa++)
          for (nl = 0; nl <= 1; nl++)
            for (ws = 0; ws <= 1; ws++) {
              int got = sj_srv_phys_direct_action_decide(hb, iw, wa, nl, ws);
              int exp;
              if (!hb) exp = 0;
              else if (wa) exp = (iw || !nl) ? 0 : (ws ? 1 : -1);
              else         exp = (!iw || !nl) ? 0 : -1;
              CHECK(got == exp, "sj_srv_phys_direct_action_decide exhaustive truth table");
            }
  }

  /* --- 35D: Win64 MSVC struct offset predicate proofs (should_be_active / is_in_world_now) --- */
  memset(comp, 0, sizeof(comp));
  memset(ent, 0, sizeof(ent));
  memset(body, 0, sizeof(body));
  *(void **)(comp + 0x18) = ent;
  *(void **)(comp + 0x78) = body;
  comp[0xa4] = 1; /* m_active = true */
  CHECK(sj_srv_phys_should_be_active(comp) == 1, "active awake root entity -> active");
  CHECK(sj_srv_phys_is_in_world_now(comp) == 0, "bpHandle NULL -> not in world");
  *(void **)(body + 0xc8) = g_sb_fake_bp_handle;
  CHECK(sj_srv_phys_is_in_world_now(comp) == 1, "body+0xc8 non-NULL -> in world");
  comp[0xa4] = 0;
  CHECK(sj_srv_phys_should_be_active(comp) == 0, "comp+0xa4==0 -> inactive");
  comp[0xa4] = 1;
  ent[0x1c4] = 1; /* sleeping */
  CHECK(sj_srv_phys_should_be_active(comp) == 0, "ent+0x1c4!=0 & ref==0 & dontrem==0 -> inactive");
  comp[0xa5] = 1; /* dontRemoveOnSleep */
  CHECK(sj_srv_phys_should_be_active(comp) == 1, "comp+0xa5!=0 overrides sleep");
  comp[0xa5] = 0;
  *(uint16_t *)(comp + 0xa6) = 1; /* keepActiveRefCount > 0 */
  CHECK(sj_srv_phys_should_be_active(comp) == 1, "comp+0xa6>0 overrides sleep");
  *(void **)(ent + 0xa0) = parent_dummy; /* m_parent != NULL */
  CHECK(sj_srv_phys_should_be_active(comp) == 0, "ent+0xa0!=NULL forces inactive");
  *(void **)(ent + 0xa0) = NULL;
  ent[0x1c4] = 0;
  *(uint16_t *)(comp + 0xa6) = 0;

  /* --- 35E: sj_srv_pw_ro_chain_decide_step kernel --- */
  CHECK(sj_srv_pw_ro_chain_decide_step(1, 0, 0, 0, 6) == 0, "has_key -> fallback");
  CHECK(sj_srv_pw_ro_chain_decide_step(0, 0, 0, 0, 6) == 1, "no mt -> nil proven");
  CHECK(sj_srv_pw_ro_chain_decide_step(0, 1, 0, 0, 6) == 1, "mt without __index -> nil proven");
  CHECK(sj_srv_pw_ro_chain_decide_step(0, 1, 1, 0, 6) == 2, "table __index -> step 2");
  CHECK(sj_srv_pw_ro_chain_decide_step(0, 1, 2, 0, 6) == 3, "Class(props) __index -> step 3");
  CHECK(sj_srv_pw_ro_chain_decide_step(0, 1, 3, 0, 6) == 0, "unknown fn __index -> fallback");
  CHECK(sj_srv_pw_ro_chain_decide_step(0, 1, 1, 5, 6) == 0, "depth limit -> fallback");

  /* --- 35F: End-to-End Opt 64A / Opt 64A-Fix with Real LuaJIT lua_State --- */
  {
    lua_State *L = luaL_newstate();
    const char *mf_src =
      "Ents = {}\n"
      "function OnPhysicsWake(guid)\n"
      "  local inst = Ents[guid]\n"
      "  if inst then\n"
      "    if inst.OnPhysicsWake then inst:OnPhysicsWake() end\n"
      "    for k, v in pairs(inst.components) do\n"
      "      if v.OnPhysicsWake then v:OnPhysicsWake() end\n"
      "    end\n"
      "  end\n"
      "end\n";
    /* Put __index at EXACT line 28 matching scripts/class.lua:28! */
    const char *cls_src =
      "\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n"
      "local function __index(t, k)\n"
      "  local p = rawget(t, '_')[k]\n"
      "  if p ~= nil then return p[1] end\n"
      "  return getmetatable(t)[k]\n"
      "end\n"
      "function MakePropComp(base_methods, props)\n"
      "  local mt = base_methods or {}\n"
      "  mt.__index = __index\n"
      "  return setmetatable({ _ = props or {} }, mt)\n"
      "end\n";
    int rc;

    CHECK(L != NULL, "luaL_newstate succeeded");
    luaL_openlibs(L);
    rc = luaL_loadbuffer(L, mf_src, strlen(mf_src), "@scripts/mainfunctions.lua");
    CHECK(rc == 0 && lua_pcall(L, 0, 0, 0) == 0, "loaded mock mainfunctions.lua");
    rc = luaL_loadbuffer(L, cls_src, strlen(cls_src), "@scripts/class.lua");
    CHECK(rc == 0 && lua_pcall(L, 0, 0, 0) == 0, "loaded mock class.lua (line 28 __index)");

    /* Wire ent -> sim -> L (Win64 offsets: ent+0xf0 = sim, sim+0xb0 = L, ent+0x08 = guid) */
    *(void **)(ent + 0xf0) = sim;
    *(void **)(sim + 0xb0) = L;
    *(uint32_t *)(ent + 0x08) = 1001u;
    *(void **)(comp + 0x18) = ent;
    *(void **)(comp + 0x78) = body;
    *(void **)(body + 0xc8) = NULL;
    comp[0xa4] = 1;
    comp[0xa5] = 0;
    *(uint16_t *)(comp + 0xa6) = 0;
    ent[0x1c4] = 0;
    *(void **)(ent + 0xa0) = NULL;

    /* Before first normal UpdateActiveState, g_srv_pw_ro_L is NULL -> wake_skip == 0 -> SetSphere deopts (-1) */
    g_sb_set_shape_calls = 0;
    *(void **)(comp + 0x78) = NULL;
    CHECK(sj_srv_ut_dir_phys_set_sphere(proxy, 1.0) == -1 && g_sb_set_shape_calls == 0,
          "Cold state before pinning deopts SetSphere cleanly");

    /* Create entity 1001 with plain + Class(props) components (none defining OnPhysicsWake) */
    CHECK(luaL_dostring(L,
      "local BaseMT = {}; BaseMT.__index = BaseMT\n"
      "local PlainComp = setmetatable({}, BaseMT)\n"
      "local PropComp  = MakePropComp({ foo = 1 }, { bar = { 42 } })\n"
      "Ents[1001] = { components = { plain = PlainComp, prop = PropComp } }\n"
      "Ents[1002] = { components = {}, OnPhysicsWake = function() end }\n"
      "local WakeMT = { OnPhysicsWake = function() end }; WakeMT.__index = WakeMT\n"
      "Ents[1003] = { components = { w = setmetatable({}, WakeMT) } }\n"
      "Ents[1004] = { components = { p = MakePropComp({ OnPhysicsWake = function() end }, {}) } }\n"
      "Ents[1005] = { components = { p = MakePropComp({}, { OnPhysicsWake = { function() end } }) } }\n"
      "local CustomMT = { __index = function() return nil end }\n"
      "Ents[1006] = { components = { c = setmetatable({}, CustomMT) } }\n") == 0,
      "populated test entities in Ents");

    /* Trigger ONE normal (non-Direct-Bridge) UpdateActiveState -> pins g_srv_pw_ro_* & class_idx
       AND proves Opt 20A skips OnPhysicsWake on entity 1001! */
    *(void **)(comp + 0x78) = body;
    *(void **)(body + 0xc8) = NULL;
    g_sb_orig_upd_calls = 0;
    g_sb_orig_upd_lua_wakes = 0;
    sj_srv_ut_call_phys_update_active_hook(comp, 1u);
    CHECK(g_sb_orig_upd_calls == 1 && g_sb_orig_upd_last_notify == 0u && g_sb_orig_upd_lua_wakes == 0,
          "Normal wake pins g_srv_pw_ro_* + class_idx and suppresses no-op OnPhysicsWake");
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 1,
          "Read-only proof succeeds for entity 1001 (plain + Class(props) components)");

    /* Now test ALL 5 Physics Direct-Bridge methods on proven-safe entity 1001! */
    /* 1) SetSphere / SetCapsule / SetCylinder stay 100% on Direct-Bridge with notify_lua=0 */
    g_sb_set_shape_calls = 0;
    g_sb_orig_upd_lua_wakes = 0;
    CHECK(sj_srv_ut_dir_phys_set_sphere(proxy, 0.5) == 0 && g_sb_set_shape_calls == 1 &&
          g_sb_last_shape_type == 2 && g_sb_last_shape_r == 0.5f && g_sb_orig_upd_lua_wakes == 0,
          "SetSphere succeeds on IR_CALLXS with zero Lua re-entry");
    CHECK(sj_srv_ut_dir_phys_set_capsule(proxy, 0.75, 1.5) == 0 && g_sb_set_shape_calls == 2 &&
          g_sb_last_shape_type == 1 && g_sb_last_shape_r == 0.75f && g_sb_last_shape_h == 1.5f &&
          g_sb_orig_upd_lua_wakes == 0,
          "SetCapsule succeeds on IR_CALLXS with zero Lua re-entry");
    CHECK(sj_srv_ut_dir_phys_set_cylinder(proxy, 1.25, 2.0) == 0 && g_sb_set_shape_calls == 3 &&
          g_sb_last_shape_type == 3 && g_sb_last_shape_r == 1.25f && g_sb_last_shape_h == 2.0f &&
          g_sb_orig_upd_lua_wakes == 0,
          "SetCylinder succeeds on IR_CALLXS with zero Lua re-entry");

    /* 2) SetActive(true) when already active (comp[0xa4]==1) -> immediate no-op without calling C++ */
    g_sb_set_active_calls = 0;
    CHECK(sj_srv_ut_dir_phys_set_active(proxy, 1) == 0 && g_sb_set_active_calls == 0,
          "SetActive unchanged flag is zero-cost no-op");

    /* 3) SetActive(false) while in_world -> sleep transition -> MUST deopt (-1) for OnPhysicsSleep! */
    CHECK(sj_srv_ut_dir_phys_set_active(proxy, 0) == -1 && g_sb_set_active_calls == 0,
          "SetActive(false) in_world deopts for OnPhysicsSleep");

    /* 4) SetActive(true) transitioning inactive->active on proven-safe entity 1001 -> stays fast (0)! */
    comp[0xa4] = 0;
    *(void **)(*(uint8_t **)(comp + 0x78) + 0xc8) = NULL;
    g_sb_orig_upd_lua_wakes = 0;
    CHECK(sj_srv_ut_dir_phys_set_active(proxy, 1) == 0 && g_sb_set_active_calls == 1 &&
          g_sb_orig_upd_lua_wakes == 0 && sj_srv_phys_is_in_world_now(comp) == 1,
          "SetActive(true) wake on proven-safe entity stays on IR_CALLXS with notify_lua=0");

    /* 5) SetDontRemoveOnSleep(true) waking a sleeping entity -> stays fast (0) on safe entity 1001 */
    ent[0x1c4] = 1; /* sleeping */
    comp[0xa5] = 0;
    *(void **)(*(uint8_t **)(comp + 0x78) + 0xc8) = NULL;
    g_sb_set_dontrem_calls = 0;
    g_sb_orig_upd_lua_wakes = 0;
    CHECK(sj_srv_ut_dir_phys_set_dontrem(proxy, 1) == 0 && g_sb_set_dontrem_calls == 1 &&
          g_sb_orig_upd_lua_wakes == 0 && sj_srv_phys_is_in_world_now(comp) == 1,
          "SetDontRemoveOnSleep(true) wake on proven-safe entity stays on IR_CALLXS");

    /* SetDontRemoveOnSleep(false) sleeping an active sleeping-ent -> deopts (-1) for OnPhysicsSleep */
    CHECK(sj_srv_ut_dir_phys_set_dontrem(proxy, 0) == -1 && g_sb_set_dontrem_calls == 1,
          "SetDontRemoveOnSleep(false) sleep transition deopts (-1)");
    ent[0x1c4] = 0;
    comp[0xa5] = 0;

    /* 6) SetActive & SetDontRemoveOnSleep with body == NULL -> always safe direct C++ call */
    *(void **)(comp + 0x78) = NULL;
    comp[0xa4] = 0;
    g_sb_set_active_calls = 0;
    g_sb_set_dontrem_calls = 0;
    CHECK(sj_srv_ut_dir_phys_set_active(proxy, 1) == 0 && g_sb_set_active_calls == 1,
          "SetActive with body==NULL calls C++ directly");
    CHECK(sj_srv_ut_dir_phys_set_dontrem(proxy, 1) == 0 && g_sb_set_dontrem_calls == 1,
          "SetDontRemoveOnSleep with body==NULL calls C++ directly");

    /* 7) Entities 1002..1006 MUST ALL fail wake-skip and deopt (-1) cleanly! */
    *(void **)(comp + 0x78) = body;
    *(void **)(body + 0xc8) = NULL;
    comp[0xa4] = 1;
    *(uint32_t *)(ent + 0x08) = 1002u; /* inst.OnPhysicsWake */
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 0, "inst.OnPhysicsWake blocks skip");
    *(void **)(comp + 0x78) = NULL; /* notify_lua = 1 */
    CHECK(sj_srv_ut_dir_phys_set_sphere(proxy, 1.0) == -1, "SetSphere deopts for inst.OnPhysicsWake");

    *(uint32_t *)(ent + 0x08) = 1003u; /* component __index table OnPhysicsWake */
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 0, "comp MT OnPhysicsWake blocks skip");
    CHECK(sj_srv_ut_dir_phys_set_capsule(proxy, 1.0, 2.0) == -1, "SetCapsule deopts for comp MT OnPhysicsWake");

    *(uint32_t *)(ent + 0x08) = 1004u; /* Class(props) base MT OnPhysicsWake */
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 0, "Class(props) MT OnPhysicsWake blocks skip");
    CHECK(sj_srv_ut_dir_phys_set_cylinder(proxy, 1.0, 2.0) == -1, "SetCylinder deopts for Class(props) MT");

    *(uint32_t *)(ent + 0x08) = 1005u; /* Class(props) _["OnPhysicsWake"] */
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 0, "Class(props) _ prop OnPhysicsWake blocks skip");

    *(uint32_t *)(ent + 0x08) = 1006u; /* unknown custom fn __index */
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 0, "unknown fn __index blocks skip");

    /* 8) SetShape with old_body != NULL && old_body->bp == NULL -> notify_lua=0 -> stays fast EVEN on 1002! */
    *(uint32_t *)(ent + 0x08) = 1002u;
    *(void **)(comp + 0x78) = body;
    *(void **)(body + 0xc8) = NULL;
    g_sb_set_shape_calls = 0;
    g_sb_orig_upd_lua_wakes = 0;
    CHECK(sj_srv_ut_dir_phys_set_sphere(proxy, 2.0) == 0 && g_sb_set_shape_calls == 1 &&
          g_sb_orig_upd_lua_wakes == 0,
          "SetShape with old_body->bp==NULL has notify_lua=0 -> stays fast even if OnPhysicsWake defined");

    /* 9) Ents[guid] == nil -> proven no-op -> stays fast! */
    *(uint32_t *)(ent + 0x08) = 9999u;
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 1, "Ents[guid]==nil is proven no-op");

    /* 10) Mod dynamically overrides _G.OnPhysicsWake -> immediately detected! */
    *(uint32_t *)(ent + 0x08) = 1001u;
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 1, "entity 1001 skip before mod hook");
    CHECK(luaL_dostring(L, "local orig = OnPhysicsWake; OnPhysicsWake = function(g) return orig(g) end") == 0,
          "mod hooks _G.OnPhysicsWake");
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 0,
          "Mod hook on _G.OnPhysicsWake immediately disables skip");

    /* Restore stock OnPhysicsWake & verify mod hooking _G.Ents metatable disables skip */
    CHECK(luaL_dostring(L, "local _, orig = debug.getupvalue(OnPhysicsWake, 1); OnPhysicsWake = orig") == 0,
          "restored stock OnPhysicsWake");
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 1, "restored stock re-enables skip");
    CHECK(luaL_dostring(L, "setmetatable(Ents, { __index = function() end })") == 0,
          "mod attaches metatable to Ents");
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 0,
          "Ents metatable immediately disables skip");
    CHECK(luaL_dostring(L, "setmetatable(Ents, nil)") == 0, "cleared Ents metatable");
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 1, "skip active again");

    /* 11) Fail-closed when UpdateActiveState is NOT hooked */
    mf.update_active_hooked = 0;
    sj_srv_ut_setup_phys_mocks(&mf);
    comp[0xa4] = 0;
    *(void **)(comp + 0x78) = body;
    *(void **)(body + 0xc8) = NULL;
    CHECK(sj_srv_ut_dir_phys_set_active(proxy, 0) == 0,
          "SetActive unchanged still no-ops even if UpdateActiveState unhooked");
    CHECK(sj_srv_ut_dir_phys_set_active(proxy, 1) == -1,
          "SetActive changing flag with body!=NULL fails closed (-1) if unhooked");
    CHECK(sj_srv_ut_dir_phys_set_dontrem(proxy, 1) == -1,
          "SetDontRemoveOnSleep with body!=NULL fails closed (-1) if unhooked");
    CHECK(sj_srv_ut_dir_phys_set_sphere(proxy, 1.0) == -1,
          "SetSphere fails closed (-1) if UpdateActiveState unhooked");

    /* 12) Live Tier-2 JIT IR_CALLXS proof with SetSphere + Follower:SetOffset! */
#ifdef STARVEJIT_HAS_DIRECT_CFUNC
    {
      SJDirectCFuncDesc d;
      uint8_t *ud;
      void *fake_tag = (void *)(uintptr_t)0x5b5b5b5bu;

      mf.update_active_hooked = 1;
      sj_srv_ut_setup_phys_mocks(&mf);
      comp[0xa4] = 1;
      *(void **)(comp + 0x78) = body;
      *(void **)(body + 0xc8) = NULL;
      sj_srv_ut_call_phys_update_active_hook(comp, 1u); /* re-pin L */
      CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 1, "re-pinned L for JIT test");

      luaL_newmetatable(L, "SBPhys");
      lua_pushvalue(L, -1); lua_setfield(L, -2, "__index");
      lua_pushlightuserdata(L, (void *)(uintptr_t)0x9001u); lua_pushcclosure(L, sb_mock_jit_thunk, 1);
      lua_setfield(L, -2, "SetSphere");
      lua_pushlightuserdata(L, (void *)(uintptr_t)0x9002u); lua_pushcclosure(L, sb_mock_jit_thunk, 1);
      lua_setfield(L, -2, "SetOffset");
      lua_pop(L, 1);

      memset(&d, 0, sizeof(d));
      d.lua_cfunc        = sb_mock_jit_thunk;
      d.match_uv0_lud    = 1;
      d.expected_uv0_lud = (void *)(uintptr_t)0x9001u;
      d.native_fn        = (void *)sj_srv_ut_dir_phys_set_sphere;
      d.nlua_args        = 2;
      d.nnative_args     = 2;
      d.arg_kinds[0]     = SJ_DARG_SELF_THIS;
      d.arg_kinds[1]     = SJ_DARG_NUM;
      d.ret_kind         = SJ_DRET_VOID;
      d.ud_mt_name       = "SBPhys";
      d.min_ud_len       = 0x18;
      d.tag_ofs          = 0x08;
      d.this_ofs         = 0x00;
      d.expected_tag     = fake_tag;
      CHECK(starvejit_register_direct_cfunc(L, &d) == 0, "registered SetSphere Direct-Bridge");

      d.expected_uv0_lud = (void *)(uintptr_t)0x9002u;
      d.native_fn        = (void *)sj_srv_ut_dir_fol_set_offset;
      d.nlua_args        = 4;
      d.nnative_args     = 4;
      d.arg_kinds[1]     = SJ_DARG_NUM;
      d.arg_kinds[2]     = SJ_DARG_NUM;
      d.arg_kinds[3]     = SJ_DARG_NUM;
      CHECK(starvejit_register_direct_cfunc(L, &d) == 0, "registered SetOffset Direct-Bridge");

      ud = (uint8_t *)lua_newuserdata(L, 0x18);
      memset(ud, 0, 0x18);
      *(void **)(ud + 0x00) = proxy;
      *(void **)(ud + 0x08) = fake_tag;
      luaL_getmetatable(L, "SBPhys");
      lua_setmetatable(L, -2);
      lua_setglobal(L, "SBP");

      g_sb_jit_interp_fallbacks = 0;
      g_sb_set_shape_calls = 0;
      g_sb_fol_calls = 0;
      g_sb_orig_upd_lua_wakes = 0;
      CHECK(luaL_dostring(L,
        "for i = 1, 1000 do\n"
        "  SBP:SetSphere(0.5)\n"
        "  SBP:SetOffset(1.0, 2.0, 3.0)\n"
        "end\n") == 0,
        "1000-iter SetSphere + SetOffset JIT loop ran cleanly");
      CHECK(g_sb_jit_interp_fallbacks < 400 && g_sb_set_shape_calls > 600 &&
            g_sb_fol_calls > 600 && g_sb_orig_upd_lua_wakes == 0,
            "Tier-2 JIT stayed on IR_CALLXS for SetSphere & SetOffset with zero Lua re-entry!");
      CHECK(g_sb_fol_v[0] == 1.0f && g_sb_fol_v[1] == 2.0f && g_sb_fol_v[2] == 3.0f,
            "JIT-compiled SetOffset delivered exact v[3] via RDX!");

      /* Mid-session: attach inst.OnPhysicsWake -> MUST cleanly deopt to interpreter fallback! */
      g_sb_jit_interp_fallbacks = 0;
      g_sb_set_shape_calls = 0;
      CHECK(luaL_dostring(L,
        "Ents[1001].OnPhysicsWake = function() end\n"
        "for i = 1, 20 do\n"
        "  SBP:SetSphere(0.75)\n"
        "end\n") == 0,
        "Post-hook SetSphere deopt loop ran cleanly");
      CHECK(g_sb_jit_interp_fallbacks == 20 && g_sb_set_shape_calls == 0,
            "All 20 SetSphere calls deopted cleanly once inst.OnPhysicsWake was attached!");
    }
#endif

    /* 13) ABA safety: sj_dst_opt_win64_server_on_lua_close clears g_srv_pw_ro_* */
    sj_dst_opt_win64_server_on_lua_close(L);
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 0,
          "on_lua_close clears g_srv_pw_ro_* for ABA safety");
    lua_close(L);
  }

  sj_srv_ut_setup_phys_mocks(NULL);
}

/* Extra SJShape unit-test shims exported by sj_dst_opt_win64_server.c under STARVEJIT_WIN64_SRV_UNIT_TEST */
cTValue *sj_srv_ut_tab_getstr_fast(const GCtab *t, const GCstr *key);
int      sj_srv_ut_fe_parse_tag_tv(const TValue *tv, uint32_t *out, int max_n);
int      sj_srv_ut_pf_parse_flags_tab(const GCtab *t, uint8_t flags[6]);

static void test_sjshape_opt64a_and_table_helpers(void)
{
  printf("[36] Testing real SJShape tables in Opt 64A, getstr_fast, PF flags & FindEntities...\n");
  uint8_t sim[0x200], ent[0x200], comp[0x100], body[0x120];
  uint8_t proxy[0x30];
  SjSrvUtPhysMockFns mf;
  lua_State *L;

  memset(sim, 0, sizeof(sim));
  memset(ent, 0, sizeof(ent));
  memset(comp, 0, sizeof(comp));
  memset(body, 0, sizeof(body));
  memset(proxy, 0, sizeof(proxy));
  *(void **)(proxy + 0x08) = comp;

  memset(&mf, 0, sizeof(mf));
  mf.fol_set_offset          = sb_mock_fol_set_offset;
  mf.phys_set_pos            = sb_mock_phys_set_pos;
  mf.phys_clr_hist           = sb_mock_phys_clr_hist;
  mf.phys_set_active         = sb_mock_phys_set_active;
  mf.phys_set_dontrem        = sb_mock_phys_set_dontrem;
  mf.phys_set_shape          = sb_mock_phys_set_shape;
  mf.phys_orig_update_active = sb_mock_orig_update_active;
  mf.update_active_hooked    = 1;
  sj_srv_ut_setup_phys_mocks(&mf);

  _putenv("STARVEJIT_TNEW_PRESIZE=1");
  _putenv("STARVEJIT_SHAPE=1");
  _putenv("STARVEJIT_NO_SHAPE=0");
  L = luaL_newstate();
  _putenv("STARVEJIT_TNEW_PRESIZE=");
  _putenv("STARVEJIT_SHAPE=");
  _putenv("STARVEJIT_NO_SHAPE=");
  CHECK(L != NULL, "luaL_newstate succeeded for SJShape test");
  luaL_openlibs(L);

  {
    const char *mf_src =
      "Ents = {}\n"
      "function OnPhysicsWake(guid)\n"
      "  local inst = Ents[guid]\n"
      "  if inst then\n"
      "    if inst.OnPhysicsWake then inst:OnPhysicsWake() end\n"
      "    for k, v in pairs(inst.components) do\n"
      "      if v.OnPhysicsWake then v:OnPhysicsWake() end\n"
      "    end\n"
      "  end\n"
      "end\n";
    const char *cls_src =
      "\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n"
      "local function __index(t, k)\n"
      "  local p = rawget(t, '_')[k]\n"
      "  if p ~= nil then return p[1] end\n"
      "  return getmetatable(t)[k]\n"
      "end\n"
      "function MakePropCompShaped(base_methods, has_wake)\n"
      "  local mt = base_methods or {}\n"
      "  mt.__index = __index\n"
      "  local u = {}\n"
      "  u.bar = { 42 }\n"
      "  if has_wake then u.OnPhysicsWake = { function() end } end\n"
      "  local c = {}\n"
      "  c._ = u\n"
      "  return setmetatable(c, mt)\n"
      "end\n";
    int rc;

    rc = luaL_loadbuffer(L, mf_src, strlen(mf_src), "@scripts/mainfunctions.lua");
    CHECK(rc == 0 && lua_pcall(L, 0, 0, 0) == 0, "loaded mainfunctions.lua");
    rc = luaL_loadbuffer(L, cls_src, strlen(cls_src), "@scripts/class.lua");
    CHECK(rc == 0 && lua_pcall(L, 0, 0, 0) == 0, "loaded class.lua");

    /* Build genuine SJShape tables for inst, inst.components, component instances,
       Class(props) "_" backing tables, Pathfinder flags, and string-key tag tables! */
    CHECK(luaL_dostring(L,
      "local SafeMT = { dummy = 1 }; SafeMT.__index = SafeMT\n"
      "local WakeMT = { OnPhysicsWake = function() end }; WakeMT.__index = WakeMT\n"
      "local function mk_safe_comp()\n"
      "  local t = {}; t.a = 1; t.b = 2\n"
      "  return setmetatable(t, SafeMT)\n"
      "end\n"
      "local function mk_mt_wake_comp()\n"
      "  local t = {}; t.a = 1; t.b = 2\n"
      "  return setmetatable(t, WakeMT)\n"
      "end\n"
      "local function mk_own_wake_comp()\n"
      "  local t = {}; t.a = 1; t.OnPhysicsWake = function() end\n"
      "  return setmetatable(t, SafeMT)\n"
      "end\n"
      "local function mk_comps(c1, c2)\n"
      "  local t = {}; t.locomotor = c1; t.combat = c2; return t\n"
      "end\n"
      "local function mk_inst(cs, wake_fn)\n"
      "  local t = {}; t.components = cs; t.prefab = 'beefalo'\n"
      "  if wake_fn then t.OnPhysicsWake = wake_fn end\n"
      "  return t\n"
      "end\n"
      "local function mk_pf_flags(iw, ao, ic)\n"
      "  local t = {}; t.ignorewalls = iw; t.allowocean = ao; t.ignorecreep = ic; return t\n"
      "end\n"
      "local function mk_pf_bad()\n"
      "  local t = {}; t.ignorewalls = 123; return t\n"
      "end\n"
      "local function mk_str_tags()\n"
      "  local t = {}; t.tag1 = 'FX'; t.tag2 = 'INLIMBO'; return t\n"
      "end\n"
      "for i = 1, 16 do\n"
      "  mk_safe_comp(); mk_mt_wake_comp(); mk_own_wake_comp()\n"
      "  MakePropCompShaped({ foo = 1 }, false)\n"
      "  MakePropCompShaped({ foo = 1 }, true)\n"
      "  mk_comps(mk_safe_comp(), mk_safe_comp())\n"
      "  mk_inst(mk_comps(mk_safe_comp(), mk_safe_comp()), nil)\n"
      "  mk_pf_flags(true, true, false)\n"
      "  mk_pf_bad()\n"
      "  mk_str_tags()\n"
      "end\n"
      "-- Entity 2001: shaped inst + shaped inst.components + shaped safe plain & prop comps\n"
      "SH_SAFE_COMP = mk_safe_comp()\n"
      "SH_PROP_SAFE = MakePropCompShaped({ foo = 1 }, false)\n"
      "SH_COMPS_SAFE = mk_comps(SH_SAFE_COMP, SH_PROP_SAFE)\n"
      "Ents[2001] = mk_inst(SH_COMPS_SAFE, nil)\n"
      "-- Entity 2002: shaped inst.components containing a component whose MT has OnPhysicsWake\n"
      "SH_COMPS_MT_WAKE = mk_comps(mk_safe_comp(), mk_mt_wake_comp())\n"
      "Ents[2002] = mk_inst(SH_COMPS_MT_WAKE, nil)\n"
      "-- Entity 2003: shaped component instance with OWN OnPhysicsWake field\n"
      "SH_OWN_WAKE_COMP = mk_own_wake_comp()\n"
      "Ents[2003] = mk_inst(mk_comps(mk_safe_comp(), SH_OWN_WAKE_COMP), nil)\n"
      "-- Entity 2004: shaped Class(props) '_' backing table defining OnPhysicsWake\n"
      "SH_PROP_WAKE = MakePropCompShaped({ foo = 1 }, true)\n"
      "SH_UNDER_WAKE = rawget(SH_PROP_WAKE, '_')\n"
      "Ents[2004] = mk_inst(mk_comps(mk_safe_comp(), SH_PROP_WAKE), nil)\n"
      "-- Entity 2005: shaped inst with OWN inst.OnPhysicsWake\n"
      "Ents[2005] = mk_inst(mk_comps(mk_safe_comp(), mk_safe_comp()), function() end)\n"
      "-- Shaped Pathfinder flags & shaped tag table\n"
      "SH_PF_FLAGS = mk_pf_flags(true, true, false)\n"
      "SH_PF_FLAGS_DEL = mk_pf_flags(true, true, true)\n"
      "SH_PF_FLAGS_DEL.allowocean = nil\n"
      "SH_PF_BAD = mk_pf_bad()\n"
      "SH_STR_TAGS = mk_str_tags()\n"
      "SH_GETSTR_TAB = mk_pf_flags(true, false, true)\n"
      "SH_GETSTR_TAB.allowocean = nil\n") == 0,
      "created real SJShape test entities and tables");

#if defined(STARVEJIT) && LJ_GC64
    /* Explicitly assert the tables really ARE SJShape tables! */
    {
      const char *shaped_globals[] = {
        "SH_SAFE_COMP", "SH_COMPS_SAFE", "SH_COMPS_MT_WAKE",
        "SH_OWN_WAKE_COMP", "SH_UNDER_WAKE", "SH_PF_FLAGS",
        "SH_PF_BAD", "SH_STR_TAGS", "SH_GETSTR_TAB"
      };
      size_t gi;
      for (gi = 0; gi < sizeof(shaped_globals) / sizeof(shaped_globals[0]); gi++) {
        lua_getglobal(L, shaped_globals[gi]);
        CHECK(tvistab(L->top - 1) && sj_tab_is_shaped(tabV(L->top - 1)),
              "test table is genuinely SJShape-backed");
        lua_pop(L, 1);
      }
      lua_getglobal(L, "Ents");
      lua_rawgeti(L, -1, 2001);
      CHECK(tvistab(L->top - 1) && sj_tab_is_shaped(tabV(L->top - 1)),
            "Ents[2001] inst is genuinely SJShape-backed");
      lua_pop(L, 2);
    }

    /* 1) Direct sj_srv_lj_tab_getstr_fast on real SJShape table */
    {
      const GCtab *st;
      const GCstr *k_iw, *k_ao, *k_miss;
      cTValue *v;
      lua_getglobal(L, "SH_GETSTR_TAB");
      st = tabV(L->top - 1);
      lua_pushliteral(L, "ignorewalls"); k_iw = strV(L->top - 1);
      lua_pushliteral(L, "allowocean");  k_ao = strV(L->top - 1);
      lua_pushliteral(L, "nonexistent"); k_miss = strV(L->top - 1);

      v = sj_srv_ut_tab_getstr_fast(st, k_iw);
      CHECK(v != NULL && tvistrue(v), "getstr_fast finds existing key on SJShape table");
      v = sj_srv_ut_tab_getstr_fast(st, k_ao);
      CHECK(v != NULL && tvisnil(v), "getstr_fast sees nil-deleted slot on SJShape table");
      v = sj_srv_ut_tab_getstr_fast(st, k_miss);
      CHECK(v == NULL, "getstr_fast returns NULL for absent key on SJShape table");
      lua_pop(L, 4);
    }

    /* 2) Opt 64A / UpdateActiveState on shaped inst, shaped inst.components,
          shaped component instances & shaped Class(props) "_" tables! */
    *(void **)(ent + 0xf0) = sim;
    *(void **)(sim + 0xb0) = L;
    *(void **)(comp + 0x18) = ent;
    *(void **)(comp + 0x78) = body;
    *(void **)(body + 0xc8) = NULL;
    comp[0xa4] = 1;
    comp[0xa5] = 0;
    *(uint16_t *)(comp + 0xa6) = 0;
    ent[0x1c4] = 0;
    *(void **)(ent + 0xa0) = NULL;

    /* Trigger initial normal wake on entity 2001 (shaped inst + shaped comps + shaped prop comp):
       pins L + discovers class.lua:28 __index INSIDE shaped comps, and skips no-op wake! */
    *(uint32_t *)(ent + 0x08) = 2001u;
    g_sb_orig_upd_calls = 0;
    g_sb_orig_upd_lua_wakes = 0;
    sj_srv_ut_call_phys_update_active_hook(comp, 1u);
    CHECK(g_sb_orig_upd_calls == 1 && g_sb_orig_upd_last_notify == 0u && g_sb_orig_upd_lua_wakes == 0,
          "Shaped safe entity 2001 pins class_idx and suppresses no-op OnPhysicsWake");
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 1,
          "Read-only proof succeeds for shaped safe entity 2001");
    *(void **)(comp + 0x78) = NULL; /* notify_lua = 1 on SetSphere */
    g_sb_set_shape_calls = 0;
    g_sb_orig_upd_lua_wakes = 0;
    CHECK(sj_srv_ut_dir_phys_set_sphere(proxy, 0.5) == 0 && g_sb_set_shape_calls == 1 &&
          g_sb_orig_upd_lua_wakes == 0,
          "SetSphere stays fast on shaped safe entity 2001 with zero Lua re-entry");

    /* Entities 2002..2005 MUST ALL block skip and deopt (-1) cleanly! */
    *(void **)(comp + 0x78) = body;
    *(void **)(body + 0xc8) = NULL;
    *(uint32_t *)(ent + 0x08) = 2002u; /* shaped inst.components -> WakeMT component */
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 0,
          "Shaped inst.components with WakeMT component MUST NOT skip OnPhysicsWake");
    g_sb_orig_upd_lua_wakes = 0;
    sj_srv_ut_call_phys_update_active_hook(comp, 1u);
    CHECK(g_sb_orig_upd_lua_wakes == 1,
          "UpdateActiveState forwards notify_lua=1 for shaped inst.components WakeMT");
    *(void **)(comp + 0x78) = NULL;
    CHECK(sj_srv_ut_dir_phys_set_sphere(proxy, 1.0) == -1 && g_sb_set_shape_calls == 1,
          "SetSphere deopts (-1) for shaped inst.components WakeMT");

    *(uint32_t *)(ent + 0x08) = 2003u; /* shaped component instance with OWN OnPhysicsWake */
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 0,
          "Shaped component instance with own OnPhysicsWake MUST NOT skip");
    CHECK(sj_srv_ut_dir_phys_set_sphere(proxy, 1.0) == -1 && g_sb_set_shape_calls == 1,
          "SetSphere deopts (-1) for shaped component own OnPhysicsWake");

    *(uint32_t *)(ent + 0x08) = 2004u; /* shaped Class(props) "_" table with OnPhysicsWake */
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 0,
          "Shaped Class(props) '_' table with OnPhysicsWake MUST NOT skip");
    CHECK(sj_srv_ut_dir_phys_set_sphere(proxy, 1.0) == -1 && g_sb_set_shape_calls == 1,
          "SetSphere deopts (-1) for shaped Class(props) '_' OnPhysicsWake");

    *(uint32_t *)(ent + 0x08) = 2005u; /* shaped inst with OWN inst.OnPhysicsWake */
    CHECK(sj_srv_ut_phys_can_skip_wake_readonly(comp) == 0,
          "Shaped inst with own OnPhysicsWake MUST NOT skip");
    CHECK(sj_srv_ut_dir_phys_set_sphere(proxy, 1.0) == -1 && g_sb_set_shape_calls == 1,
          "SetSphere deopts (-1) for shaped inst own OnPhysicsWake");

    /* 3) Pathfinder:IsClear flags table parser on real SJShape tables */
    {
      uint8_t flags[6];
      memset(flags, 0, sizeof(flags));
      lua_getglobal(L, "SH_PF_FLAGS");
      CHECK(sj_srv_ut_pf_parse_flags_tab(tabV(L->top - 1), flags) == 1,
            "pf_parse_flags_tab parses shaped flags table");
      CHECK(flags[0] == 0 && flags[1] == 1 && flags[2] == 1 &&
            flags[3] == 0 && flags[4] == 0 && flags[5] == 0,
            "pf_parse_flags_tab extracts exact ignorewalls=1, allowocean=1, ignorecreep=0 from SJShape");
      lua_pop(L, 1);

      memset(flags, 0, sizeof(flags));
      lua_getglobal(L, "SH_PF_FLAGS_DEL");
      CHECK(sj_srv_ut_pf_parse_flags_tab(tabV(L->top - 1), flags) == 1,
            "pf_parse_flags_tab handles nil-deleted slot in shaped flags table");
      CHECK(flags[0] == 1 && flags[1] == 1 && flags[2] == 0,
            "nil-deleted allowocean stays 0 while ignorecreep=1, ignorewalls=1");
      lua_pop(L, 1);

      memset(flags, 0, sizeof(flags));
      lua_getglobal(L, "SH_PF_BAD");
      CHECK(sj_srv_ut_pf_parse_flags_tab(tabV(L->top - 1), flags) == 0,
            "pf_parse_flags_tab rejects non-bool value in shaped flags table (falls back to stock)");
      lua_pop(L, 1);
    }

    /* 4) FindEntities tag table parser refuses shaped string-keyed table (safe stock fallback) */
    {
      uint32_t out[8];
      lua_getglobal(L, "SH_STR_TAGS");
      CHECK(sj_srv_ut_fe_parse_tag_tv(L->top - 1, out, 8) == -1,
            "fe_parse_tag_tv returns -1 (stock fallback) for shaped string-keyed table");
      lua_pop(L, 1);
    }
#endif

    sj_dst_opt_win64_server_on_lua_close(L);
  }
  lua_close(L);
  sj_srv_ut_setup_phys_mocks(NULL);
}

/* Extra unit-test shims exported by sj_dst_opt_win64_server.c (STARVEJIT-N / STARVEJIT-31) */
typedef struct SjUtMsvcHashedString {
  uint32_t    hash;
  uint32_t    pad04;
  const char *debug_str;
} SjUtMsvcHashedString;

extern int sj_srv_dir_setpos_is_leaf_safe_v2(int ent_registered, int em_sleep_on,
                                             int has_parent, int has_platform_children,
                                             float dx, float dy, float dz,
                                             int has_phys, int phys_in_bullet,
                                             int phys_want_active, int phys_body_flag0);
extern int sj_srv_ent_retire_is_nonreentrant_v2(const void *netcomp,
                                                const void *ch_beg,
                                                const void *ch_end,
                                                const void *fl_beg,
                                                const void *fl_end,
                                                int has_phys_waker);
extern int sj_srv_setparent_decide_v3(const void *ent,
                                      const void *cur_parent,
                                      const void *new_parent,
                                      uint8_t is_retired,
                                      int has_platform,
                                      int has_platform_children,
                                      uint8_t in_spatial_hash,
                                      int em_sleep_on,
                                      uint8_t can_sleep,
                                      uint8_t is_sleeping,
                                      int has_children,
                                      int same_spawn_tick);
extern void    sj_srv_ut_set_fol_stop_mock(void *fn_fol_stop);
extern int32_t sj_srv_ut_dir_fol_stop(void *proxy);
extern void    sj_srv_ut_set_ent_mocks(void *fn_tr_set_pos,
                                       void *fn_ent_retire,
                                       void *fn_ent_set_parent);
extern int32_t sj_srv_ut_dir_tr_set_pos(void *proxy, double x, double y, double z);
extern int32_t sj_srv_ut_dir_ent_retire(void *proxy);
extern int32_t sj_srv_ut_dir_ent_set_parent(void *self_proxy, void *parent_proxy);
extern int     sj_srv_ut_ent_has_phys_waker(const uint8_t *ent);
extern int     sj_srv_ut_pw_ro_is_inited(const lua_State *L);
extern int     sj_srv_dir_setrot_is_leaf_safe(int has_platform_children,
                                              int has_phys,
                                              int phys_vel_safe);
extern void    sj_srv_ut_set_v117_mocks(void *fn_anim_set_haunted,
                                        void *fn_tr_set_rot,
                                        void *fn_tr_set_facingmodel);
extern int32_t sj_srv_ut_dir_anim_set_haunted(void *proxy, int32_t b);
extern int32_t sj_srv_ut_dir_tr_set_rot(void *proxy, double deg);
extern int32_t sj_srv_ut_dir_tr_set_facing_model(void *proxy, int32_t mode);

/* --- Mock callbacks for STARVEJIT-N & STARVEJIT-31 --- */
static int      g_s31_fol_stop_calls = 0;
static void    *g_s31_fol_stop_comp  = NULL;
static uint32_t g_s31_fol_stop_guid  = 0xffffffffu;
static const SjUtMsvcHashedString *g_s31_fol_stop_sym = NULL;
static uint32_t g_s31_fol_stop_sym_hash = 0xffffffffu;
static uint32_t g_s31_fol_stop_sym_pad  = 0xffffffffu;
static const char *g_s31_fol_stop_sym_str = NULL;
static const float *g_s31_fol_stop_off_ptr = NULL;
static float    g_s31_fol_stop_off[3] = { -1.0f, -1.0f, -1.0f };
static uint8_t  g_s31_fol_stop_b1 = 0xffu;
static uint8_t  g_s31_fol_stop_b2 = 0xffu;
static uint16_t g_s31_fol_stop_u16 = 0xffffu;

static void s31_mock_fol_stop(void *comp, uint32_t guid,
                              const SjUtMsvcHashedString *sym,
                              const float off[3],
                              uint8_t b1, uint8_t b2, uint16_t u16)
{
  g_s31_fol_stop_calls++;
  g_s31_fol_stop_comp = comp;
  g_s31_fol_stop_guid = guid;
  g_s31_fol_stop_sym  = sym;
  if (sym) {
    g_s31_fol_stop_sym_hash = sym->hash;
    g_s31_fol_stop_sym_pad  = sym->pad04;
    g_s31_fol_stop_sym_str  = sym->debug_str;
  }
  g_s31_fol_stop_off_ptr = off;
  if (off) {
    g_s31_fol_stop_off[0] = off[0];
    g_s31_fol_stop_off[1] = off[1];
    g_s31_fol_stop_off[2] = off[2];
  }
  g_s31_fol_stop_b1  = b1;
  g_s31_fol_stop_b2  = b2;
  g_s31_fol_stop_u16 = u16;
}

static int g_s31_tr_setpos_calls = 0;
static int g_s31_ent_retire_calls = 0;
static int g_s31_ent_setparent_calls = 0;

static void s31_mock_tr_set_pos(void *comp, const float pos[3])
{
  (void)comp; (void)pos;
  g_s31_tr_setpos_calls++;
}

static void s31_mock_ent_retire(void *ent)
{
  (void)ent;
  g_s31_ent_retire_calls++;
}

static void s31_mock_ent_set_parent(void *ent, void *parent, uint8_t keep_world)
{
  (void)ent; (void)parent; (void)keep_world;
  g_s31_ent_setparent_calls++;
}

typedef struct S31FakeComp {
  void   **vtbl;
  uint32_t type_id;
} S31FakeComp;

static uint32_t s31_fake_comp_get_tid(void *self)
{
  return ((const S31FakeComp *)self)->type_id;
}

static void test_starvejit_n_fol_stop_and_starvejit_31_guards(void)
{
  SjSrvUtPhysMockFns mf;
  void *fake_vtbl[8];
  S31FakeComp c_low, c_mid, c_waker, c_hi;
  void *comp_arr[4];
  uint8_t proxy[0x30], parent_proxy[0x30], comp[0x100], tr[0x80];
  uint8_t ent[0x240], parent_ent[0x240], child_ent[0x240];
  uint8_t sim[0x100], em[0x280], gs[0x40], body[0x120];
  void *plat_kids[2];
  void *ent_kids[2];
  void *grand_kids[2];

  printf("[37] Testing STARVEJIT-N (7-arg Follower::StopFollowing) & STARVEJIT-31 Direct-Bridge guards...\n");

  memset(&mf, 0, sizeof(mf));
  mf.phys_set_pos            = sb_mock_phys_set_pos;
  mf.phys_clr_hist           = sb_mock_phys_clr_hist;
  mf.phys_orig_update_active = sb_mock_orig_update_active;
  mf.update_active_hooked    = 1;
  sj_srv_ut_setup_phys_mocks(&mf);
  sj_srv_ut_set_fol_stop_mock((void *)s31_mock_fol_stop);
  sj_srv_ut_set_ent_mocks((void *)s31_mock_tr_set_pos,
                          (void *)s31_mock_ent_retire,
                          (void *)s31_mock_ent_set_parent);

  /* --- 37A: STARVEJIT-N 7-arg Follower::StopFollowing ABI --- */
  memset(proxy, 0, sizeof(proxy));
  memset(comp, 0, sizeof(comp));
  *(void **)(proxy + 0x08) = comp;
  g_s31_fol_stop_calls = 0;
  CHECK(sj_srv_ut_dir_fol_stop(proxy) == 0, "Follower::StopFollowing returns 0");
  CHECK(g_s31_fol_stop_calls == 1, "Follower::StopFollowing invokes FollowSymbol once");
  CHECK(g_s31_fol_stop_comp == (void *)comp, "arg1 comp matches");
  CHECK(g_s31_fol_stop_guid == 0u, "arg2 guid == 0");
  CHECK(g_s31_fol_stop_sym != NULL &&
        g_s31_fol_stop_sym_hash == 0u &&
        g_s31_fol_stop_sym_pad == 0u &&
        g_s31_fol_stop_sym_str != NULL &&
        g_s31_fol_stop_sym_str[0] == '\0',
        "arg3 empty HashedString layout {0, 0, \"\"} verified");
  CHECK(g_s31_fol_stop_off_ptr != NULL &&
        g_s31_fol_stop_off[0] == 0.0f &&
        g_s31_fol_stop_off[1] == 0.0f &&
        g_s31_fol_stop_off[2] == 0.0f,
        "arg4 Vector3::ZERO {0,0,0} pointer verified");
  CHECK(g_s31_fol_stop_b1 == 0u && g_s31_fol_stop_b2 == 0u && g_s31_fol_stop_u16 == 0u,
        "args 5..7 trailing flags (0, 0, 0) verified");
  *(void **)(proxy + 0x08) = NULL;
  CHECK(sj_srv_ut_dir_fol_stop(proxy) == -1 && g_s31_fol_stop_calls == 1,
        "Follower::StopFollowing NULL comp returns -1 without calling FollowSymbol");

  /* Live JIT IR_CALLXS 7-arg Follower:StopFollowing test (matches STARVEJIT-N trace path) */
  {
    lua_State *L = luaL_newstate();
    CHECK(L != NULL, "luaL_newstate for StopFollowing IR_CALLXS test");
    if (L) {
      SJDirectCFuncDesc d;
      uint8_t *ud;
      void *fake_tag = (void *)(uintptr_t)0x31317777ULL;
      *(void **)(proxy + 0x08) = comp;
      luaL_openlibs(L);
      luaL_newmetatable(L, "S31Fol");
      lua_pushvalue(L, -1);
      lua_setfield(L, -2, "__index");
      lua_pushlightuserdata(L, (void *)(uintptr_t)0x9301u);
      lua_pushcclosure(L, sb_mock_jit_thunk, 1);
      lua_setfield(L, -2, "StopFollowing");
      lua_pop(L, 1);

      memset(&d, 0, sizeof(d));
      d.lua_cfunc        = sb_mock_jit_thunk;
      d.match_uv0_lud    = 1;
      d.expected_uv0_lud = (void *)(uintptr_t)0x9301u;
      d.native_fn        = (void *)sj_srv_ut_dir_fol_stop;
      d.nlua_args        = 1;
      d.nnative_args     = 1;
      d.arg_kinds[0]     = SJ_DARG_SELF_THIS;
      d.ret_kind         = SJ_DRET_VOID;
      d.ud_mt_name       = "S31Fol";
      d.min_ud_len       = 0x18;
      d.tag_ofs          = 0x08;
      d.this_ofs         = 0x00;
      d.expected_tag     = fake_tag;
      CHECK(starvejit_register_direct_cfunc(L, &d) == 0, "registered StopFollowing Direct-Bridge");

      ud = (uint8_t *)lua_newuserdata(L, 0x18);
      memset(ud, 0, 0x18);
      *(void **)(ud + 0x00) = proxy;
      *(void **)(ud + 0x08) = fake_tag;
      luaL_getmetatable(L, "S31Fol");
      lua_setmetatable(L, -2);
      lua_setglobal(L, "S31F");

      g_sb_jit_interp_fallbacks = 0;
      g_s31_fol_stop_calls = 0;
      g_s31_fol_stop_guid = 0xffffffffu;
      g_s31_fol_stop_b1 = 0xffu;
      g_s31_fol_stop_b2 = 0xffu;
      g_s31_fol_stop_u16 = 0xffffu;
      CHECK(luaL_dostring(L,
        "for i = 1, 1000 do\n"
        "  S31F:StopFollowing()\n"
        "end\n") == 0,
        "1000-iter JIT StopFollowing loop ran cleanly");
      CHECK(g_s31_fol_stop_calls > 600 && g_sb_jit_interp_fallbacks < 400,
            "Tier-2 JIT compiled StopFollowing via IR_CALLXS");
      CHECK(g_s31_fol_stop_comp == (void *)comp &&
            g_s31_fol_stop_guid == 0u &&
            g_s31_fol_stop_sym != NULL &&
            g_s31_fol_stop_sym_hash == 0u &&
            g_s31_fol_stop_sym_pad == 0u &&
            g_s31_fol_stop_sym_str != NULL &&
            g_s31_fol_stop_sym_str[0] == '\0' &&
            g_s31_fol_stop_off_ptr != NULL &&
            g_s31_fol_stop_off[0] == 0.0f &&
            g_s31_fol_stop_off[1] == 0.0f &&
            g_s31_fol_stop_off[2] == 0.0f &&
            g_s31_fol_stop_b1 == 0u &&
            g_s31_fol_stop_b2 == 0u &&
            g_s31_fol_stop_u16 == 0u,
            "JIT-compiled StopFollowing delivered all 7 valid FollowSymbol arguments");
      lua_close(L);
    }
  }

  /* --- 37B: STARVEJIT-31 Bug A — Retire cPhysicsWaker guard --- */
  memset(fake_vtbl, 0, sizeof(fake_vtbl));
  fake_vtbl[6] = (void *)s31_fake_comp_get_tid; /* MSVC vtable+0x30 */
  c_low.vtbl   = fake_vtbl; c_low.type_id   = 0x10000000u;
  c_mid.vtbl   = fake_vtbl; c_mid.type_id   = 0x248c82c6u;
  c_waker.vtbl = fake_vtbl; c_waker.type_id = 0x248c82c7u; /* cPhysicsWaker */
  c_hi.vtbl    = fake_vtbl; c_hi.type_id    = 0x248c82c8u;

  CHECK(sj_srv_ent_retire_is_nonreentrant_v2(NULL, NULL, NULL, NULL, NULL, 0) == 1,
        "retire_v2 clean without waker -> 1");
  CHECK(sj_srv_ent_retire_is_nonreentrant_v2(NULL, NULL, NULL, NULL, NULL, 1) == 0,
        "retire_v2 with cPhysicsWaker -> 0");

  memset(ent, 0, sizeof(ent));
  memset(sim, 0, sizeof(sim));
  memset(gs, 0, sizeof(gs));
  *(void **)(sim + 0xb8) = gs;
  *(int32_t *)(gs + 0x20) = 1; /* running (not state==2) */
  *(void **)(proxy + 0x00) = ent;
  *(void **)(proxy + 0x08) = sim;
  *(uint32_t *)(proxy + 0x10) = 42u;
  *(uint32_t *)(proxy + 0x14) = 1u;
  *(uint32_t *)(ent + 0x08) = 42u;
  *(uint32_t *)(sim + 0x80) = 1u;

  /* Empty component array -> no waker -> direct retire succeeds */
  CHECK(sj_srv_ut_ent_has_phys_waker(ent) == 0, "empty mComponents -> no waker");
  g_s31_ent_retire_calls = 0;
  CHECK(sj_srv_ut_dir_ent_retire(proxy) == 0 && g_s31_ent_retire_calls == 1,
        "Retire clean entity succeeds");

  /* Sorted components without cPhysicsWaker -> no waker */
  comp_arr[0] = &c_low; comp_arr[1] = &c_mid; comp_arr[2] = &c_hi;
  *(void **)(ent + 0x100) = &comp_arr[0];
  *(void **)(ent + 0x108) = &comp_arr[3];
  CHECK(sj_srv_ut_ent_has_phys_waker(ent) == 0, "sorted mComponents without 0x248c82c7 -> 0");
  CHECK(sj_srv_ut_dir_ent_retire(proxy) == 0 && g_s31_ent_retire_calls == 2,
        "Retire entity without cPhysicsWaker succeeds");

  /* cPhysicsWaker present (at start, middle, end) -> MUST bail out (-1)! */
  comp_arr[0] = &c_waker;
  *(void **)(ent + 0x100) = &comp_arr[0];
  *(void **)(ent + 0x108) = &comp_arr[1];
  CHECK(sj_srv_ut_ent_has_phys_waker(ent) == 1, "single cPhysicsWaker detected");
  CHECK(sj_srv_ut_dir_ent_retire(proxy) == -1 && g_s31_ent_retire_calls == 2,
        "Retire with cPhysicsWaker bails out (-1)");

  comp_arr[0] = &c_low; comp_arr[1] = &c_mid; comp_arr[2] = &c_waker; comp_arr[3] = &c_hi;
  *(void **)(ent + 0x100) = &comp_arr[0];
  *(void **)(ent + 0x108) = &comp_arr[4];
  CHECK(sj_srv_ut_ent_has_phys_waker(ent) == 1, "mid cPhysicsWaker detected via bsearch");
  CHECK(sj_srv_ut_dir_ent_retire(proxy) == -1 && g_s31_ent_retire_calls == 2,
        "Retire with mid cPhysicsWaker bails out (-1)");

  /* --- 37C: STARVEJIT-31 Bug B — SetPosition / Teleport platform children guard --- */
  CHECK(sj_srv_dir_setpos_is_leaf_safe_v2(0, 0, 0, 1, 0.0f, 0.0f, 0.0f, 0, 0, 1, 0) == 0,
        "setpos_v2 platform children -> 0 even when unregistered & zero delta");
  CHECK(sj_srv_dir_setpos_is_leaf_safe_v2(1, 1, 0, 0, 0.1f, 0.0f, 0.1f, 0, 0, 1, 0) == 1,
        "setpos_v2 no platform children & small delta -> 1");

  memset(proxy, 0, sizeof(proxy));
  memset(tr, 0, sizeof(tr));
  memset(comp, 0, sizeof(comp));
  memset(ent, 0, sizeof(ent));
  memset(child_ent, 0, sizeof(child_ent));
  memset(sim, 0, sizeof(sim));
  memset(em, 0, sizeof(em));
  *(void **)(tr + 0x18) = ent;
  *(void **)(comp + 0x28) = tr;
  *(void **)(ent + 0xf0) = sim;
  *(void **)(sim + 0x78) = em;
  ent[0x1c9] = 1; /* registered */
  em[0x268]  = 0; /* sleep disabled: platform children STILL trigger OnPhysicsSleep! */
  *(float *)(tr + 0x38) = 1.0f;
  *(float *)(tr + 0x50) = 1.0f;

  /* Transform:SetPosition with platform children (+0xb0 != +0xb8) -> MUST bail (-1) */
  plat_kids[0] = child_ent;
  *(void **)(ent + 0xb0) = &plat_kids[0];
  *(void **)(ent + 0xb8) = &plat_kids[1];
  *(void **)(proxy + 0x08) = tr;
  g_s31_tr_setpos_calls = 0;
  CHECK(sj_srv_ut_dir_tr_set_pos(proxy, 1.05, 0.0, 0.0) == -1 && g_s31_tr_setpos_calls == 0,
        "Transform:SetPosition bails out when ent+0xb0 != ent+0xb8 (platform children)");

  /* Physics:Teleport with platform children -> MUST bail (-1) */
  *(void **)(proxy + 0x08) = comp;
  g_sb_tp_pos_calls = 0; g_sb_tp_clr_calls = 0;
  CHECK(sj_srv_ut_dir_phys_teleport(proxy, 1.05, 0.0, 0.0) == -1 &&
        g_sb_tp_pos_calls == 0 && g_sb_tp_clr_calls == 0,
        "Physics:Teleport bails out when ent+0xb0 != ent+0xb8 (platform children)");

  /* Clear platform children -> both succeed! */
  *(void **)(ent + 0xb8) = *(void **)(ent + 0xb0);
  *(void **)(proxy + 0x08) = tr;
  CHECK(sj_srv_ut_dir_tr_set_pos(proxy, 1.05, 0.0, 0.0) == 0 && g_s31_tr_setpos_calls == 1,
        "Transform:SetPosition succeeds when platform children empty");
  *(void **)(proxy + 0x08) = comp;
  CHECK(sj_srv_ut_dir_phys_teleport(proxy, 1.05, 0.0, 0.0) == 0 &&
        g_sb_tp_pos_calls == 1 && g_sb_tp_clr_calls == 1,
        "Physics:Teleport succeeds when platform children empty");

  /* Leaf child (no platform children, no grandchildren) -> still fast (0)! */
  ent_kids[0] = child_ent;
  *(void **)(ent + 0x88) = &ent_kids[0];
  *(void **)(ent + 0x90) = &ent_kids[1];
  *(void **)(proxy + 0x08) = tr;
  CHECK(sj_srv_ut_dir_tr_set_pos(proxy, 1.05, 0.0, 0.0) == 0 && g_s31_tr_setpos_calls == 2,
        "Transform:SetPosition with normal leaf child still takes direct path");

  /* Direct child with platform children -> MUST bail (-1)! */
  *(void **)(child_ent + 0xb0) = &plat_kids[0];
  *(void **)(child_ent + 0xb8) = &plat_kids[1];
  CHECK(sj_srv_ut_dir_tr_set_pos(proxy, 1.05, 0.0, 0.0) == -1 && g_s31_tr_setpos_calls == 2,
        "Transform:SetPosition bails when direct child has platform children");
  *(void **)(child_ent + 0xb8) = *(void **)(child_ent + 0xb0);

  /* Direct child with grandchildren -> conservative bail (-1) */
  grand_kids[0] = parent_ent;
  *(void **)(child_ent + 0x88) = &grand_kids[0];
  *(void **)(child_ent + 0x90) = &grand_kids[1];
  CHECK(sj_srv_ut_dir_tr_set_pos(proxy, 1.05, 0.0, 0.0) == -1 && g_s31_tr_setpos_calls == 2,
        "Transform:SetPosition bails when child subtree has grandchildren");

  /* --- 37D: STARVEJIT-31 Bug C — SetParent all 4 misses --- */
  CHECK(sj_srv_setparent_decide_v3(NULL, NULL, parent_ent, 0, 0, 0, 0, 1, 0, 0, 0, 0) == 0,
        "setparent_v3 NULL ent -> 0");
  CHECK(sj_srv_setparent_decide_v3(ent, parent_ent, parent_ent, 1, 1, 1, 1, 1, 1, 1, 1, 1) == 0,
        "setparent_v3 same parent -> 0 no-op");
  CHECK(sj_srv_setparent_decide_v3(ent, NULL, ent, 0, 0, 0, 0, 0, 0, 0, 0, 0) == -1,
        "setparent_v3 self-parent -> -1");
  CHECK(sj_srv_setparent_decide_v3(ent, NULL, parent_ent, 1, 0, 0, 0, 0, 0, 0, 0, 0) == -1,
        "setparent_v3 mRetired != 0 -> -1 (NEVER treated as in_pending_add)");
  CHECK(sj_srv_setparent_decide_v3(ent, NULL, parent_ent, 0, 1, 0, 0, 0, 0, 0, 0, 0) == -1,
        "setparent_v3 has_platform != 0 -> -1");
  CHECK(sj_srv_setparent_decide_v3(ent, NULL, parent_ent, 0, 0, 1, 0, 0, 0, 0, 0, 0) == -1,
        "setparent_v3 has_platform_children != 0 -> -1");
  CHECK(sj_srv_setparent_decide_v3(ent, NULL, parent_ent, 0, 0, 0, 0, 1, 1, 1, 1, 1) == 1,
        "setparent_v3 unregistered (pre-flush) clean -> 1");
  CHECK(sj_srv_setparent_decide_v3(ent, NULL, parent_ent, 0, 0, 0, 1, 0, 1, 1, 0, 1) == 1,
        "setparent_v3 registered, em_sleep_on==0, no children -> 1");
  CHECK(sj_srv_setparent_decide_v3(ent, NULL, parent_ent, 0, 0, 0, 1, 0, 0, 0, 1, 0) == -1,
        "setparent_v3 registered, has_children -> -1 even if em_sleep_on==0");
  CHECK(sj_srv_setparent_decide_v3(ent, NULL, parent_ent, 0, 0, 0, 1, 1, 0, 0, 0, 1) == -1,
        "setparent_v3 same_spawn_tick == 1 -> -1 (OnEntityWake hazard!)");
  CHECK(sj_srv_setparent_decide_v3(ent, NULL, parent_ent, 0, 0, 0, 1, 1, 0, 0, 0, 0) == 1,
        "setparent_v3 awake leaf, !can_sleep, spawn_tick != current_tick -> 1");
  CHECK(sj_srv_setparent_decide_v3(ent, NULL, parent_ent, 0, 0, 0, 1, 1, 1, 0, 0, 0) == -1,
        "setparent_v3 can_sleep==1 -> -1");
  CHECK(sj_srv_setparent_decide_v3(ent, NULL, parent_ent, 0, 0, 0, 1, 1, 0, 1, 0, 0) == -1,
        "setparent_v3 is_sleeping==1 -> -1");

  /* End-to-end Win64 struct offset verification for sj_srv_ut_dir_ent_set_parent */
  memset(ent, 0, sizeof(ent));
  memset(parent_ent, 0, sizeof(parent_ent));
  memset(sim, 0, sizeof(sim));
  memset(em, 0, sizeof(em));
  memset(proxy, 0, sizeof(proxy));
  memset(parent_proxy, 0, sizeof(parent_proxy));
  *(void **)(ent + 0xf0) = sim;
  *(void **)(sim + 0x78) = em;
  *(uint32_t *)(sim + 0x80) = 100u; /* current_tick */
  *(uint32_t *)(ent + 0x12c) = 99u; /* spawn_tick != current_tick */
  *(uint32_t *)(ent + 0x08) = 10u;
  *(uint32_t *)(parent_ent + 0x08) = 20u;
  *(void **)(proxy + 0x00) = ent;
  *(void **)(proxy + 0x08) = sim;
  *(uint32_t *)(proxy + 0x10) = 10u;
  *(uint32_t *)(proxy + 0x14) = 100u;
  *(void **)(parent_proxy + 0x00) = parent_ent;
  *(void **)(parent_proxy + 0x08) = sim;
  *(uint32_t *)(parent_proxy + 0x10) = 20u;
  *(uint32_t *)(parent_proxy + 0x14) = 100u;
  ent[0x1c9] = 1; /* in_spatial_hash */
  em[0x268]  = 1; /* sleep enabled */

  g_s31_ent_setparent_calls = 0;
  /* Miss 1: ent+0xc8 != NULL (on platform) -> bail (-1) */
  *(void **)(ent + 0xc8) = child_ent;
  CHECK(sj_srv_ut_dir_ent_set_parent(proxy, parent_proxy) == -1 && g_s31_ent_setparent_calls == 0,
        "SetParent bails when ent+0xc8 != NULL (mPlatform)");
  *(void **)(ent + 0xc8) = NULL;

  /* Miss 2: ent+0xb0 != ent+0xb8 (platform children) -> bail (-1) */
  *(void **)(ent + 0xb0) = &plat_kids[0];
  *(void **)(ent + 0xb8) = &plat_kids[1];
  CHECK(sj_srv_ut_dir_ent_set_parent(proxy, parent_proxy) == -1 && g_s31_ent_setparent_calls == 0,
        "SetParent bails when ent+0xb0 != ent+0xb8 (mPlatformChildren)");
  *(void **)(ent + 0xb8) = *(void **)(ent + 0xb0);

  /* Miss 3: ent[0x20c] != 0 (mRetired) -> MUST bail (-1), NOT fast-path! */
  ent[0x20c] = 1;
  CHECK(sj_srv_ut_dir_ent_set_parent(proxy, parent_proxy) == -1 && g_s31_ent_setparent_calls == 0,
        "SetParent bails when ent[0x20c] != 0 (mRetired)");
  ent[0x20c] = 0;

  /* Miss 4: ent+0x12c == sim+0x80 (spawn_tick == current_tick) -> bail (-1) */
  *(uint32_t *)(ent + 0x12c) = 100u;
  CHECK(sj_srv_ut_dir_ent_set_parent(proxy, parent_proxy) == -1 && g_s31_ent_setparent_calls == 0,
        "SetParent bails when spawn_tick (+0x12c) == sim->current_tick (+0x80)");
  *(uint32_t *)(ent + 0x12c) = 99u;

  /* Clean awake non-sleeping leaf on different tick -> direct call succeeds! */
  CHECK(sj_srv_ut_dir_ent_set_parent(proxy, parent_proxy) == 0 && g_s31_ent_setparent_calls == 1,
        "SetParent succeeds when all 4 Win64 guards satisfied");

  /* --- 37E: STARVEJIT-31 Bug D — sj_srv_phys_update_active_hook !luaSJ_in_jit(L) --- */
  {
    lua_State *L = luaL_newstate();
    CHECK(L != NULL, "luaL_newstate for luaSJ_in_jit hook test");
    if (L) {
      luaL_openlibs(L);
      CHECK(luaL_dostring(L,
        "Ents = { [77] = { components = {} } }\n"
        "function OnPhysicsWake(guid) end\n") == 0,
        "setup minimal Lua env for UpdateActiveState hook test");
      /* Set source of OnPhysicsWake to mainfunctions.lua via starvejit_setfuncsource */
      lua_getglobal(L, "OnPhysicsWake");
      starvejit_setfuncsource(L, -1, "scripts/mainfunctions.lua");
      lua_pop(L, 1);

      memset(comp, 0, sizeof(comp));
      memset(ent, 0, sizeof(ent));
      memset(sim, 0, sizeof(sim));
      memset(body, 0, sizeof(body));
      *(void **)(comp + 0x18) = ent;
      *(void **)(comp + 0x78) = body;
      comp[0xa4] = 1; /* active */
      *(uint32_t *)(ent + 0x08) = 77u;
      *(void **)(ent + 0xf0) = sim;
      *(void **)(sim + 0xb0) = L;

      CHECK(luaSJ_in_jit(L) == 0, "luaSJ_in_jit(L) == 0 outside JIT");
      /* Simulate live JIT trace on C stack (tvref(G(L)->jit_base) != NULL) */
      setmref(G(L)->jit_base, L->base);
      CHECK(luaSJ_in_jit(L) == 1, "luaSJ_in_jit(L) == 1 when jit_base != NULL");
      sj_srv_ut_call_phys_update_active_hook(comp, 1u);
      CHECK(sj_srv_ut_pw_ro_is_inited(L) == 0,
            "UpdateActiveState hook skips sj_srv_pw_ro_try_init while luaSJ_in_jit(L) == 1");
      setmref(G(L)->jit_base, NULL);
      *(void **)(body + 0xc8) = NULL; /* reset in_bullet set by sb_mock_orig_update_active */
      CHECK(luaSJ_in_jit(L) == 0, "luaSJ_in_jit(L) == 0 after clearing jit_base");
      sj_srv_ut_call_phys_update_active_hook(comp, 1u);
      CHECK(sj_srv_ut_pw_ro_is_inited(L) == 1,
            "UpdateActiveState hook initializes pw_ro normally when luaSJ_in_jit(L) == 0");

      sj_dst_opt_win64_server_on_lua_close(L);
      lua_close(L);
    }
  }

  sj_srv_ut_setup_phys_mocks(NULL);
}

/* --- [38] v1.1.7 Verifier #3 fixes: SetHaunted float ABI + SetRotation/SetFacingModel guards --- */
static int     g_v117_haunted_calls = 0;
static void   *g_v117_haunted_comp  = NULL;
static float   g_v117_haunted_val   = -99.0f;

static void v117_mock_anim_set_haunted(void *comp, float v)
{
  g_v117_haunted_calls++;
  g_v117_haunted_comp = comp;
  g_v117_haunted_val  = v;
}

static int     g_v117_setrot_calls = 0;
static void   *g_v117_setrot_comp  = NULL;
static float   g_v117_setrot_deg   = -999.0f;
static uint8_t g_v117_setrot_u1    = 0xffu;
static uint8_t g_v117_setrot_u2    = 0xffu;

static void v117_mock_tr_set_rot(void *comp, float deg, uint8_t u1, uint8_t u2)
{
  g_v117_setrot_calls++;
  g_v117_setrot_comp = comp;
  g_v117_setrot_deg  = deg;
  g_v117_setrot_u1   = u1;
  g_v117_setrot_u2   = u2;
}

static int     g_v117_setfacing_calls = 0;
static void   *g_v117_setfacing_comp  = NULL;
static int32_t g_v117_setfacing_mode  = -1;
static uint8_t g_v117_setfacing_ovr   = 0xffu;

static void v117_mock_tr_set_facingmodel(void *comp, int32_t mode, uint8_t is_ovr)
{
  g_v117_setfacing_calls++;
  g_v117_setfacing_comp = comp;
  g_v117_setfacing_mode = mode;
  g_v117_setfacing_ovr  = is_ovr;
}

static void test_v117_verifier3_abi_and_reentry_fixes(void)
{
  SjSrvUtPhysMockFns mf;
  uint8_t proxy[0x30], comp[0x200], tr[0x200], phys[0x100], waker[0x80];
  uint8_t ent[0x240], child_ent[0x240];
  void *plat_kids[2];
  uint32_t fbits = 0;

  printf("[38] Testing v1.1.7 Verifier #3 fixes (AnimState:SetHaunted xmm1 float ABI, SetRotation & SetFacingModel guards)...\n");

  memset(&mf, 0, sizeof(mf));
  sj_srv_ut_setup_phys_mocks(&mf);
  sj_srv_ut_set_v117_mocks((void *)v117_mock_anim_set_haunted,
                           (void *)v117_mock_tr_set_rot,
                           (void *)v117_mock_tr_set_facingmodel);

  /* --- 38A: AnimState:SetHaunted float xmm1 ABI (srv 0x091820 / cli 0x09cbd0) --- */
  memset(proxy, 0, sizeof(proxy));
  memset(comp, 0, sizeof(comp));
  *(void **)(proxy + 0x08) = comp;

  g_v117_haunted_calls = 0;
  g_v117_haunted_val = -99.0f;
  CHECK(sj_srv_ut_dir_anim_set_haunted(proxy, 1) == 0 && g_v117_haunted_calls == 1,
        "SetHaunted(true) calls mock once");
  memcpy(&fbits, &g_v117_haunted_val, 4);
  CHECK(g_v117_haunted_comp == (void *)comp && fbits == 0x3f800000u,
        "SetHaunted(1) passes exact float 1.0f in xmm1");

  g_v117_haunted_val = -99.0f;
  CHECK(sj_srv_ut_dir_anim_set_haunted(proxy, 0) == 0 && g_v117_haunted_calls == 2,
        "SetHaunted(false) calls mock once");
  memcpy(&fbits, &g_v117_haunted_val, 4);
  CHECK(g_v117_haunted_comp == (void *)comp && fbits == 0x00000000u,
        "SetHaunted(0) passes exact float 0.0f in xmm1");

  g_v117_haunted_val = -99.0f;
  CHECK(sj_srv_ut_dir_anim_set_haunted(proxy, 7) == 0 && g_v117_haunted_calls == 3,
        "SetHaunted(nonzero) calls mock once");
  memcpy(&fbits, &g_v117_haunted_val, 4);
  CHECK(fbits == 0x3f800000u, "SetHaunted(7) normalizes to exact float 1.0f");

  *(void **)(proxy + 0x08) = NULL;
  CHECK(sj_srv_ut_dir_anim_set_haunted(proxy, 1) == -1 && g_v117_haunted_calls == 3,
        "SetHaunted NULL comp bails out (-1) without calling engine");

  /* --- 38B: Transform:SetRotation leaf-safety kernel & Win64 struct offsets --- */
  CHECK(sj_srv_dir_setrot_is_leaf_safe(0, 0, 1) == 1, "setrot kernel: safe no-phys -> 1");
  CHECK(sj_srv_dir_setrot_is_leaf_safe(0, 1, 1) == 1, "setrot kernel: safe phys -> 1");
  CHECK(sj_srv_dir_setrot_is_leaf_safe(1, 0, 1) == 0, "setrot kernel: platform children -> 0");
  CHECK(sj_srv_dir_setrot_is_leaf_safe(0, 1, 0) == 0, "setrot kernel: enabled phys waker -> 0");
  CHECK(sj_srv_dir_setrot_is_leaf_safe(1, 1, 0) == 0, "setrot kernel: both hazards -> 0");

  memset(proxy, 0, sizeof(proxy));
  memset(tr, 0, sizeof(tr));
  memset(phys, 0, sizeof(phys));
  memset(waker, 0, sizeof(waker));
  memset(ent, 0, sizeof(ent));
  memset(child_ent, 0, sizeof(child_ent));
  *(void **)(proxy + 0x08) = tr;
  *(void **)(tr + 0x18) = ent;

  /* Safe entity without physics */
  g_v117_setrot_calls = 0;
  CHECK(sj_srv_ut_dir_tr_set_rot(proxy, 90.0) == 0 && g_v117_setrot_calls == 1 &&
        g_v117_setrot_comp == (void *)tr && g_v117_setrot_deg == 90.0f &&
        g_v117_setrot_u1 == 1u && g_v117_setrot_u2 == 1u,
        "SetRotation safe entity (no phys) succeeds");

  /* Safe entity with physics & NULL waker */
  *(void **)(tr + 0x28) = phys;
  CHECK(sj_srv_ut_dir_tr_set_rot(proxy, 45.0) == 0 && g_v117_setrot_calls == 2,
        "SetRotation safe entity (phys, no waker) succeeds");

  /* Safe entity with physics & disabled waker (waker[0x50] == 0) */
  *(void **)(phys + 0x20) = waker;
  waker[0x50] = 0u;
  CHECK(sj_srv_ut_dir_tr_set_rot(proxy, 180.0) == 0 && g_v117_setrot_calls == 3,
        "SetRotation safe entity (phys, disabled waker) succeeds");

  /* Enabled cPhysicsWaker (waker[0x50] == 1) -> MUST bail (-1)! */
  waker[0x50] = 1u;
  CHECK(sj_srv_ut_dir_tr_set_rot(proxy, 270.0) == -1 && g_v117_setrot_calls == 3,
        "SetRotation with enabled cPhysicsWaker (waker+0x50!=0) bails out (-1)");
  waker[0x50] = 0u;

  /* Platform children non-empty (ent+0xb0 != ent+0xb8) -> MUST bail (-1)! */
  plat_kids[0] = child_ent;
  *(void **)(ent + 0xb0) = &plat_kids[0];
  *(void **)(ent + 0xb8) = &plat_kids[1];
  CHECK(sj_srv_ut_dir_tr_set_rot(proxy, 15.0) == -1 && g_v117_setrot_calls == 3,
        "SetRotation with mPlatformChildren (ent+0xb0!=ent+0xb8) bails out (-1)");
  *(void **)(ent + 0xb8) = *(void **)(ent + 0xb0);

  /* NULL ent (tr+0x18 == NULL) -> MUST bail (-1)! */
  *(void **)(tr + 0x18) = NULL;
  CHECK(sj_srv_ut_dir_tr_set_rot(proxy, 15.0) == -1 && g_v117_setrot_calls == 3,
        "SetRotation with NULL ent bails out (-1)");
  *(void **)(tr + 0x18) = ent;

  /* --- 38C: Transform:SetFacingModel fast unchanged no-op + SetRotation guards --- */
  *(int32_t *)(tr + 0x194) = 1; /* FourFaced */
  g_v117_setfacing_calls = 0;

  /* Unchanged facing model -> fast no-op (0) WITHOUT calling engine, even on a boat/waker! */
  *(void **)(ent + 0xb0) = &plat_kids[0];
  *(void **)(ent + 0xb8) = &plat_kids[1];
  waker[0x50] = 1u;
  CHECK(sj_srv_ut_dir_tr_set_facing_model(proxy, 1) == 0 && g_v117_setfacing_calls == 0,
        "SetFacingModel unchanged mode (+0x194 == mode) is fast no-op even with hazards");

  /* Changed facing model with mPlatformChildren -> MUST bail (-1)! */
  waker[0x50] = 0u;
  CHECK(sj_srv_ut_dir_tr_set_facing_model(proxy, 3) == -1 && g_v117_setfacing_calls == 0,
        "SetFacingModel changed mode with mPlatformChildren bails out (-1)");
  *(void **)(ent + 0xb8) = *(void **)(ent + 0xb0);

  /* Changed facing model with enabled cPhysicsWaker -> MUST bail (-1)! */
  waker[0x50] = 1u;
  CHECK(sj_srv_ut_dir_tr_set_facing_model(proxy, 3) == -1 && g_v117_setfacing_calls == 0,
        "SetFacingModel changed mode with enabled cPhysicsWaker bails out (-1)");
  waker[0x50] = 0u;

  /* Changed facing model on safe entity -> succeeds (0), calls engine with (tr, 3, 0) */
  CHECK(sj_srv_ut_dir_tr_set_facing_model(proxy, 3) == 0 && g_v117_setfacing_calls == 1 &&
        g_v117_setfacing_comp == (void *)tr && g_v117_setfacing_mode == 3 &&
        g_v117_setfacing_ovr == 0u,
        "SetFacingModel changed mode on safe entity succeeds");

  sj_srv_ut_setup_phys_mocks(NULL);
}

/* --- [39] Wave 12: STARVEJIT-63 SetPosition mWorldPos + STARVEJIT-2R Retire/Opt30 guards --- */
extern int  sj_srv_ut_setpos_safe(const uint8_t *tr, const uint8_t *phys,
                                  float nx, float ny, float nz);
extern void sj_srv_ut_setup_luna_ent_retire(void *tag_ptr, const void *reg_ptr,
                                            void *fn_ent_retire,
                                            lua_CFunction fallback_orig);
extern int  sj_srv_ut_luna_thunk0(lua_State *L);
extern void sj_srv_ut_call_post_update_components(void *mgr,
                                                  const SjMsvcPtrVec *filter,
                                                  void *noop_fn,
                                                  void *se_vtbl,
                                                  void *fol_vtbl);

typedef struct W12LunaReg {
  const char *name;
  void       *mfunc;
  void       *pad;
} W12LunaReg;

static int        g_w12_retire_calls = 0;
static void      *g_w12_retire_last_ent = NULL;
static int        g_w12_fallback_calls = 0;
static lua_State *g_w12_grow_L = NULL;
static int        g_w12_saw_self_rooted = 0;
static int        g_w12_se_pu_calls = 0;
static void      *g_w12_se_pu_last_comp = NULL;

static void w12_mock_ent_retire(void *ent)
{
  g_w12_retire_calls++;
  g_w12_retire_last_ent = ent;
  if (g_w12_grow_L) {
    /* Verify self userdata is still rooted (top >= 1) and force Lua stack reallocation! */
    if (lua_gettop(g_w12_grow_L) >= 1 && lua_isuserdata(g_w12_grow_L, 1))
      g_w12_saw_self_rooted = 1;
    (void)lua_checkstack(g_w12_grow_L, 2000);
  }
}

static int w12_mock_luna_fallback(lua_State *L)
{
  (void)L;
  g_w12_fallback_calls++;
  return 0;
}

static void w12_mock_noop_pu(void *c) { (void)c; }
static void w12_mock_se_pu(void *c)
{
  g_w12_se_pu_calls++;
  g_w12_se_pu_last_comp = c;
}
static void w12_mock_fol_pu(void *c) { (void)c; }

static void test_wave12_setpos_mworldpos_and_retire_uaf(void)
{
  SjSrvUtPhysMockFns mf;
  uint8_t proxy[0x30], tr[0x200], phys_comp[0x100], ent[0x240], sim[0x100], em[0x280], gs[0x40];

  printf("[39] Testing Wave 12 fixes (STARVEJIT-63 mWorldPos + STARVEJIT-2R Retire/Opt30)...\n");

  memset(&mf, 0, sizeof(mf));
  mf.phys_set_pos  = sb_mock_phys_set_pos;
  mf.phys_clr_hist = sb_mock_phys_clr_hist;
  sj_srv_ut_setup_phys_mocks(&mf);
  sj_srv_ut_set_ent_mocks((void *)s31_mock_tr_set_pos, (void *)w12_mock_ent_retire, NULL);

  /* --- 39A: STARVEJIT-63 Live Bug #1 — mWorldPos (+0x50..0x58) vs mLocalPos (+0x38..0x40) --- */
  memset(proxy, 0, sizeof(proxy));
  memset(tr, 0, sizeof(tr));
  memset(phys_comp, 0, sizeof(phys_comp));
  memset(ent, 0, sizeof(ent));
  memset(sim, 0, sizeof(sim));
  memset(em, 0, sizeof(em));
  *(void **)(tr + 0x18) = ent;
  *(void **)(phys_comp + 0x28) = tr;
  *(void **)(ent + 0xf0) = sim;
  *(void **)(sim + 0x78) = em;
  ent[0x1c9] = 1u; /* registered in SpatialHash */
  em[0x268]  = 1u; /* sleep checks enabled */
  /* Divergent mLocalPos (10, 0, 20) vs mWorldPos (100, 0, 200) */
  *(float *)(tr + 0x38) = 10.0f;  *(float *)(tr + 0x3c) = 0.0f; *(float *)(tr + 0x40) = 20.0f;
  *(float *)(tr + 0x50) = 100.0f; *(float *)(tr + 0x54) = 0.0f; *(float *)(tr + 0x58) = 200.0f;

  /* Target near mLocalPos (dsq_local=0.02 <= 1.0f) but far from mWorldPos (dsq_world=40482 > 1.0f) -> UNSAFE (0)! */
  CHECK(sj_srv_ut_setpos_safe(tr, NULL, 10.1f, 0.0f, 20.1f) == 0,
        "STARVEJIT-63: setpos_safe rejects dsq_local<=1 when dsq_world>1");
  *(void **)(proxy + 0x08) = tr;
  g_s31_tr_setpos_calls = 0;
  CHECK(sj_srv_ut_dir_tr_set_pos(proxy, 10.1, 0.0, 20.1) == -1 && g_s31_tr_setpos_calls == 0,
        "STARVEJIT-63: Transform:SetPosition bails when dsq_world>1 despite dsq_local<=1");
  *(void **)(proxy + 0x08) = phys_comp;
  g_sb_tp_pos_calls = 0; g_sb_tp_clr_calls = 0;
  CHECK(sj_srv_ut_dir_phys_teleport(proxy, 10.1, 0.0, 20.1) == -1 &&
        g_sb_tp_pos_calls == 0 && g_sb_tp_clr_calls == 0,
        "STARVEJIT-63: Physics:Teleport bails when dsq_world>1 despite dsq_local<=1");

  /* Target near mWorldPos (dsq_world=0.02 <= 1.0f) even though far from mLocalPos -> SAFE (1)! */
  CHECK(sj_srv_ut_setpos_safe(tr, NULL, 100.1f, 0.0f, 200.1f) == 1,
        "STARVEJIT-63: setpos_safe accepts dsq_world<=1 regardless of mLocalPos");
  *(void **)(proxy + 0x08) = tr;
  CHECK(sj_srv_ut_dir_tr_set_pos(proxy, 100.1, 0.0, 200.1) == 0 && g_s31_tr_setpos_calls == 1,
        "STARVEJIT-63: Transform:SetPosition succeeds when dsq_world<=1");
  *(void **)(proxy + 0x08) = phys_comp;
  CHECK(sj_srv_ut_dir_phys_teleport(proxy, 100.1, 0.0, 200.1) == 0 &&
        g_sb_tp_pos_calls == 1 && g_sb_tp_clr_calls == 1,
        "STARVEJIT-63: Physics:Teleport succeeds when dsq_world<=1");

  /* --- 39B: STARVEJIT-2R Direct-Bridge Entity:Retire same-tick stale-proxy guard --- */
  memset(proxy, 0, sizeof(proxy));
  memset(ent, 0, sizeof(ent));
  memset(sim, 0, sizeof(sim));
  memset(gs, 0, sizeof(gs));
  *(void **)(sim + 0xb8) = gs;
  *(int32_t *)(gs + 0x20) = 1;
  *(uint32_t *)(sim + 0x80) = 50u; /* same tick as cached_tick! */
  *(void **)(proxy + 0x00) = ent;
  *(void **)(proxy + 0x08) = sim;
  *(uint32_t *)(proxy + 0x10) = 42u;
  *(uint32_t *)(proxy + 0x14) = 50u;

  /* Freed entity (mGUID == 0xffffffff) on same tick -> MUST NOT call Retire & MUST NULL proxy! */
  *(uint32_t *)(ent + 0x08) = 0xffffffffu;
  g_w12_retire_calls = 0; g_w12_grow_L = NULL;
  CHECK(sj_srv_ut_dir_ent_retire(proxy) == 0 && g_w12_retire_calls == 0 &&
        *(void **)(proxy + 0x00) == NULL,
        "STARVEJIT-2R DB Retire: same-tick freed entity (mGUID=-1) blocked & proxy nulled");

  /* Reused pool slot (mGUID == 99 != expected 42) on same tick -> MUST NOT retire new entity! */
  *(void **)(proxy + 0x00) = ent;
  *(uint32_t *)(ent + 0x08) = 99u;
  CHECK(sj_srv_ut_dir_ent_retire(proxy) == 0 && g_w12_retire_calls == 0 &&
        *(void **)(proxy + 0x00) == NULL,
        "STARVEJIT-2R DB Retire: same-tick slot-reuse GUID mismatch blocked & proxy nulled");

  /* Live entity (mGUID == 42 == expected) -> retires cleanly */
  *(void **)(proxy + 0x00) = ent;
  *(uint32_t *)(ent + 0x08) = 42u;
  CHECK(sj_srv_ut_dir_ent_retire(proxy) == 0 && g_w12_retire_calls == 1 &&
        g_w12_retire_last_ent == (void *)ent,
        "STARVEJIT-2R DB Retire: live entity succeeds");

  /* --- 39C: STARVEJIT-2R Win64 Luna-thunk Entity:Retire (stale, extra args, stack growth) --- */
  {
    lua_State *L = luaL_newstate();
    static int dummy_tag = 0;
    static W12LunaReg fake_reg;
    fake_reg.name  = "Retire";
    fake_reg.mfunc = (void *)(uintptr_t)1;
    fake_reg.pad   = NULL;

    CHECK(L != NULL, "luaL_newstate for Win64 Luna Retire test");
    if (L) {
      uint8_t *ud;
      sj_srv_ut_setup_luna_ent_retire(&dummy_tag, &fake_reg,
                                      (void *)w12_mock_ent_retire,
                                      w12_mock_luna_fallback);
      luaL_newmetatable(L, "Entity");
      lua_pop(L, 1);

      /* Build CClosure (upvalue[0] = lightuserdata &fake_reg) */
      lua_pushlightuserdata(L, &fake_reg);
      lua_pushcclosure(L, sj_srv_ut_luna_thunk0, 1);
      lua_setglobal(L, "test_retire");

      /* Allocate 24B Luna userdata */
      ud = (uint8_t *)lua_newuserdata(L, 0x18u);
      memset(ud, 0, 0x18u);
      *(void **)(ud + 0x00) = proxy;
      *(void **)(ud + 0x08) = &dummy_tag;
      luaL_getmetatable(L, "Entity");
      lua_setmetatable(L, -2);
      lua_setglobal(L, "test_ent");

      /* 1. Same-tick freed entity (mGUID=-1) with 0 extra args -> blocked & nulled */
      *(void **)(proxy + 0x00) = ent;
      *(uint32_t *)(ent + 0x08) = 0xffffffffu;
      g_w12_retire_calls = 0; g_w12_fallback_calls = 0; g_w12_grow_L = NULL;
      lua_getglobal(L, "test_retire");
      lua_getglobal(L, "test_ent");
      lua_call(L, 1, 0);
      CHECK(g_w12_retire_calls == 0 && g_w12_fallback_calls == 0 &&
            *(void **)(proxy + 0x00) == NULL && lua_gettop(L) == 0,
            "STARVEJIT-2R Luna Retire: same-tick freed entity blocked & proxy nulled");

      /* 2. Same-tick freed entity WITH extra args (top > base + 1) -> STILL intercepted & blocked! */
      *(void **)(proxy + 0x00) = ent;
      *(uint32_t *)(ent + 0x08) = 0xffffffffu;
      lua_getglobal(L, "test_retire");
      lua_getglobal(L, "test_ent");
      lua_pushinteger(L, 123);
      lua_pushliteral(L, "extra");
      lua_call(L, 3, 0);
      CHECK(g_w12_retire_calls == 0 && g_w12_fallback_calls == 0 &&
            *(void **)(proxy + 0x00) == NULL && lua_gettop(L) == 0,
            "STARVEJIT-2R Luna Retire: extra-arg stale call intercepted & blocked (no fallthrough)");

      /* 3. Same-tick slot-reuse GUID mismatch -> blocked & proxy nulled */
      *(void **)(proxy + 0x00) = ent;
      *(uint32_t *)(ent + 0x08) = 99u;
      lua_getglobal(L, "test_retire");
      lua_getglobal(L, "test_ent");
      lua_call(L, 1, 0);
      CHECK(g_w12_retire_calls == 0 && g_w12_fallback_calls == 0 &&
            *(void **)(proxy + 0x00) == NULL && lua_gettop(L) == 0,
            "STARVEJIT-2R Luna Retire: same-tick slot-reuse mismatch blocked & proxy nulled");

      /* 4. Live entity WITH extra args + stack reallocation inside fn_ent_retire! */
      *(void **)(proxy + 0x00) = ent;
      *(uint32_t *)(ent + 0x08) = 42u;
      g_w12_grow_L = L; g_w12_saw_self_rooted = 0;
      lua_getglobal(L, "test_retire");
      lua_getglobal(L, "test_ent");
      lua_pushinteger(L, 7);
      lua_call(L, 2, 0);
      g_w12_grow_L = NULL;
      CHECK(g_w12_retire_calls == 1 && g_w12_fallback_calls == 0 &&
            g_w12_retire_last_ent == (void *)ent && g_w12_saw_self_rooted == 1 &&
            lua_gettop(L) == 0,
            "STARVEJIT-2R Luna Retire: live extra-arg call roots self & survives stack growth");

      lua_close(L);
    }
  }

  /* --- 39D: STARVEJIT-2R Opt 30 PostUpdateComponents skips retired/freed filter entry --- */
  {
    void *se_vtbl[6]  = { NULL, NULL, NULL, NULL, (void *)w12_mock_se_pu, NULL };
    void *fol_vtbl[6] = { NULL, NULL, NULL, NULL, (void *)w12_mock_fol_pu, NULL };
    void *se_comp_obj[2] = { se_vtbl, NULL };
    void *se_arr[64];
    uint8_t pool_se[0x60];
    void *pools[1] = { pool_se };
    uint8_t mgr[0x280];
    uint8_t freed_ent[0x240], live_ent[0x240];
    void *live_comps[1] = { se_comp_obj };
    void *filter_ents[2] = { freed_ent, live_ent };
    SjMsvcPtrVec filter_vec;
    int i;

    for (i = 0; i < 64; i++) se_arr[i] = se_comp_obj;
    memset(pool_se, 0, sizeof(pool_se));
    *(void ***)(pool_se + 0x10) = se_arr;
    *(void ***)(pool_se + 0x18) = se_arr + 64;
    memset(mgr, 0, sizeof(mgr));
    *(void ***)(mgr + 0xa0) = pools;
    *(void ***)(mgr + 0xa8) = pools + 1;

    memset(freed_ent, 0, sizeof(freed_ent));
    *(uint32_t *)(freed_ent + 0x08) = 0xffffffffu;
    /* Poison freed_ent+0x100/+0x108 — any dereference would crash immediately! */
    *(uintptr_t *)(freed_ent + 0x100) = (uintptr_t)0xdeadbeefULL;
    *(uintptr_t *)(freed_ent + 0x108) = (uintptr_t)0xdeadbef7ULL;

    memset(live_ent, 0, sizeof(live_ent));
    *(uint32_t *)(live_ent + 0x08) = 55u;
    *(void ***)(live_ent + 0x100) = live_comps;
    *(void ***)(live_ent + 0x108) = live_comps + 1;

    memset(&filter_vec, 0, sizeof(filter_vec));
    filter_vec.begin = filter_ents;
    filter_vec.end   = filter_ents + 2;
    filter_vec.cap   = filter_ents + 2;

    g_w12_se_pu_calls = 0; g_w12_se_pu_last_comp = NULL;
    sj_srv_ut_call_post_update_components(mgr, &filter_vec,
                                          (void *)w12_mock_noop_pu, se_vtbl, fol_vtbl);
    CHECK(g_w12_se_pu_calls == 1 && g_w12_se_pu_last_comp == (void *)se_comp_obj &&
          mgr[0x268] == 1u,
          "STARVEJIT-2R Opt 30: skips mGUID==0xffffffff filter entry & updates live entity");
  }

  sj_srv_ut_setup_phys_mocks(NULL);
}

/* =========================================================================
** [40] Wave 15 Audit P0/P1/P2 Fixes:
**      - DST P0-2: Win64 LunaThunk cached registry Node UAF on lj_tab_resize
**      - A-05: Exact normalized scripts/mainfunctions.lua path verification
**      - A-07 & A-14: FindEntities_Registered re-entrancy & uint32 GUID > INT_MAX
**      - A-08 & A-09: FindEntities nil holes, t[0], 1-entry hash, duplicate musttags
**      - A-12: FindEntities NaN radius & NaN entity/query coords across all 3 paths
** ========================================================================= */
extern int  sj_srv_ut_luna_mt_matches_slot0(lua_State *L, const GCtab *mt);
extern void sj_srv_ut_luna_slot0_poison_reg_node(const void *bad_node);
extern int  sj_srv_ut_source_is_stock_script(const char *src, const char *rel);
extern int  sj_srv_ut_call_find_ents_reg_hook(void *proxy, lua_State *L,
                                              void *mock_em_fereg,
                                              void *mock_orig_fn,
                                              void *mock_vec_reserve,
                                              int preset_in_use);
extern int  sj_srv_ut_fereg_is_in_use(void);

static int g_w15_fereg_orig_calls = 0;
static uint8_t g_w15_fereg_ent_hi[0x40];
static uint8_t g_w15_fereg_ent_lo[0x40];
static void *g_w15_fereg_buf[8];
static int g_w15_fereg_saw_in_use_in_lua = -1;

static void w15_mock_vec_reserve(SjMsvcPtrVec *v, size_t n)
{
  (void)n;
  v->begin = g_w15_fereg_buf;
  v->end   = g_w15_fereg_buf;
  v->cap   = g_w15_fereg_buf + 8;
}

static void w15_mock_em_fereg(void *em, const float pos[3], float radius,
                              uint16_t reg_id, SjMsvcPtrVec *out_vec)
{
  (void)em; (void)pos; (void)radius; (void)reg_id;
  out_vec->begin = g_w15_fereg_buf;
  out_vec->cap   = g_w15_fereg_buf + 8;
  g_w15_fereg_buf[0] = g_w15_fereg_ent_lo;
  g_w15_fereg_buf[1] = g_w15_fereg_ent_hi;
  out_vec->end = g_w15_fereg_buf + 2;
}

static int w15_mock_fereg_orig(void *proxy, lua_State *L)
{
  (void)proxy;
  g_w15_fereg_orig_calls++;
  lua_createtable(L, 0, 0);
  return 1;
}

static int w15_g_index_check_in_use(lua_State *L)
{
  const char *k = lua_tostring(L, 2);
  if (k && strcmp(k, "Ents") == 0) {
    g_w15_fereg_saw_in_use_in_lua = sj_srv_ut_fereg_is_in_use();
    lua_getfield(L, LUA_REGISTRYINDEX, "w15_real_ents");
    return 1;
  }
  return 0;
}

static int w15_fereg_trampoline(lua_State *L)
{
  void *proxy = lua_touserdata(L, lua_upvalueindex(1));
  int preset  = (int)lua_tointeger(L, lua_upvalueindex(2));
  return sj_srv_ut_call_find_ents_reg_hook(proxy, L,
                                           (void *)w15_mock_em_fereg,
                                           (void *)w15_mock_fereg_orig,
                                           (void *)w15_mock_vec_reserve,
                                           preset);
}

static void test_wave15_p0_and_soundness_fixes(void)
{
  printf("[40] Testing Wave 15 P0-2 LunaThunk UAF, FindEntities A-07/A-08/A-09/A-12/A-14, A-05...\n");

  /* 40A: DST P0-2 — Win64 LunaThunk cached registry Node UAF on lj_tab_resize */
  {
    lua_State *L = luaL_newstate();
    CHECK(L != NULL, "luaL_newstate for P0-2 Win64 LunaThunk UAF test");
    if (L) {
      const GCtab *ent_mt, *other_mt;
      int i;
      sj_srv_ut_setup_luna_ent_retire(NULL, NULL, NULL, NULL);
      luaL_newmetatable(L, "Entity");
      ent_mt = tabV(L->top - 1);
      lua_pop(L, 1);

      /* Cold probe populates cached_reg_tab / cached_reg_node / cached_node_idx */
      CHECK(sj_srv_ut_luna_mt_matches_slot0(L, ent_mt) == 1,
            "P0-2 Win64: cold Luna MT match succeeds");
      /* Warm cache hit */
      CHECK(sj_srv_ut_luna_mt_matches_slot0(L, ent_mt) == 1,
            "P0-2 Win64: warm Luna MT match succeeds");

      /* Poison cached_reg_node to unmapped 0xdeadbeef while hmask STILL MATCHES!
         Old code dereferenced cn->key/cn->val before check -> instant SIGSEGV! */
      sj_srv_ut_luna_slot0_poison_reg_node((const void *)(uintptr_t)0xdeadbeefULL);
      CHECK(sj_srv_ut_luna_mt_matches_slot0(L, ent_mt) == 1,
            "P0-2 Win64: poisoned cached_reg_node (same hmask) safely re-probes without UAF");

      /* Force multiple real lj_tab_resize reallocations on LUA_REGISTRYINDEX */
      for (i = 0; i < 600; i++) {
        char kbuf[32];
        snprintf(kbuf, sizeof(kbuf), "w15_reg_grow_%d", i);
        lua_pushinteger(L, i);
        lua_setfield(L, LUA_REGISTRYINDEX, kbuf);
      }
      CHECK(sj_srv_ut_luna_mt_matches_slot0(L, ent_mt) == 1,
            "P0-2 Win64: Luna MT match survives 600-key lj_tab_resize on registry");

      /* Replace registry["Entity"] with a different table -> must return 0 */
      lua_newtable(L);
      other_mt = tabV(L->top - 1);
      lua_setfield(L, LUA_REGISTRYINDEX, "Entity");
      CHECK(sj_srv_ut_luna_mt_matches_slot0(L, ent_mt) == 0,
            "P0-2 Win64: rejects stale MT after registry replacement");
      CHECK(sj_srv_ut_luna_mt_matches_slot0(L, other_mt) == 1,
            "P0-2 Win64: matches newly installed registry MT");

      sj_dst_opt_win64_server_on_lua_close(L);
      lua_close(L);
    }
  }

  /* 40B: A-08 & A-09 — FindEntities nil holes, t[0], 1-entry hash, duplicate musttags */
  {
    lua_State *L = luaL_newstate();
    CHECK(L != NULL, "luaL_newstate for A-08/A-09 FindEntities tag parser tests");
    if (L) {
      uint32_t out[16];
      uint32_t h_tree  = sj_srv_string_hash("tree");
      uint32_t h_stump = sj_srv_string_hash("stump");
      uint32_t h_zero  = sj_srv_string_hash("zero");
      uint32_t h_one   = sj_srv_string_hash("one");
      int n;

      /* Sparse array with nil hole: {[1]="tree", [3]="stump"} must keep BOTH tags! */
      CHECK(luaL_dostring(L,
          "T_HOLE = { 'tree', 'mid', 'stump' }; T_HOLE[2] = nil\n"
          "T_ZERO = { 'one' }\n"
          "T_ZERO_LIT = { [0] = 'zero', [1] = 'one' }\n"
          "T_DUP  = { 'tree', 'tree', 'tree' }\n"
          "T_H1   = { [1000] = 'far' }\n") == 0,
          "A-08/A-09: construct test tag tables");

      lua_getglobal(L, "T_HOLE");
      n = sj_srv_ut_fe_parse_tag_tv(L->top - 1, out, 16);
      CHECK(n == 2 && out[0] == h_tree && out[1] == h_stump,
            "A-08: nil hole continues and preserves tag after hole");
      lua_pop(L, 1);

      /* Populate arrayslot(t, 0) directly (in StarveJIT Lua key 0 goes to hash
         part for PUC-Rio pairs() parity, tested by T_ZERO_LIT below). */
      lua_getglobal(L, "T_ZERO");
      {
        GCtab *tz = tabV(L->top - 1);
        lua_pushliteral(L, "zero");
        tvref(tz->array)[0] = *(L->top - 1);
        lua_pop(L, 1);
      }
      n = sj_srv_ut_fe_parse_tag_tv(L->top - 1, out, 16);
      CHECK(n == 2 && out[0] == h_zero && out[1] == h_one,
            "A-08: visits array[0] as well as array[1..]");
      lua_pop(L, 1);

      lua_getglobal(L, "T_ZERO_LIT");
      n = sj_srv_ut_fe_parse_tag_tv(L->top - 1, out, 16);
      CHECK(n == -1,
            "A-08: literal {[0]=...,[1]=...} with hash entry falls back cleanly to stock");
      lua_pop(L, 1);

      lua_getglobal(L, "T_H1");
      n = sj_srv_ut_fe_parse_tag_tv(L->top - 1, out, 16);
      CHECK(n == -1,
            "A-08: 1-entry hash table (hmask==0, node[0].val!=nil) falls back cleanly to stock");
      lua_pop(L, 1);

      /* Duplicate musttags deduplicated -> matches entity with 1 tag! */
      lua_getglobal(L, "T_DUP");
      n = sj_srv_ut_fe_parse_tag_tv(L->top - 1, out, 16);
      CHECK(n == 1 && out[0] == h_tree,
            "A-09: duplicate musttags {'tree','tree','tree'} deduplicated to 1 hash");
      {
        uint32_t ent_tags[1] = { h_tree };
        CHECK(sj_srv_find_ent_match_tags_sse2(ent_tags, 1u, out, (uint32_t)n,
                                              NULL, 0u, NULL, 0u) == 1,
              "A-09: deduplicated musttags match 1-tag entity");
      }
      lua_pop(L, 1);

      sj_dst_opt_win64_server_on_lua_close(L);
      lua_close(L);
    }
  }

  /* 40C: A-12 — FindEntities NaN radius & NaN coordinate consistency across all 3 paths */
  {
    uint8_t big_ents[10][0x220];
    void *big_ptrs[10];
    uint8_t small_ents[3][0x220];
    void *small_ptrs[3];
    SjMsvcSpatialCell big_cell, small_cell;
    SjSrvFindEntItem out[16];
    float nan_v = 0.0f / 0.0f;
    size_t n_nan_r, n_cold, n_warm, n_uncached, n_nan_qy_cold, n_nan_qy_warm, n_nan_qy_unc;
    int i;

    memset(big_ents, 0, sizeof(big_ents));
    for (i = 0; i < 10; i++) {
      *(uint32_t *)(big_ents[i] + 0x08) = (uint32_t)(5000 + i);
      *(float *)(big_ents[i] + 0x200) = 2.0f;
      *(float *)(big_ents[i] + 0x204) = (i == 0) ? nan_v : 0.0f; /* ent 0 has NaN y! */
      *(float *)(big_ents[i] + 0x208) = 2.0f;
      big_ptrs[i] = big_ents[i];
    }
    memset(&big_cell, 0, sizeof(big_cell));
    big_cell.cx = 0; big_cell.cz = 0;
    big_cell.ents.begin = big_ptrs; big_cell.ents.end = big_ptrs + 10;

    memset(small_ents, 0, sizeof(small_ents));
    for (i = 0; i < 3; i++) {
      *(uint32_t *)(small_ents[i] + 0x08) = (uint32_t)(6000 + i);
      *(float *)(small_ents[i] + 0x200) = 2.0f;
      *(float *)(small_ents[i] + 0x204) = (i == 0) ? nan_v : 0.0f; /* ent 0 has NaN y! */
      *(float *)(small_ents[i] + 0x208) = 2.0f;
      small_ptrs[i] = small_ents[i];
    }
    memset(&small_cell, 0, sizeof(small_cell));
    small_cell.cx = 0; small_cell.cz = 0;
    small_cell.ents.begin = small_ptrs; small_cell.ents.end = small_ptrs + 3;

    sj_srv_fe_cell_snap_invalidate();
    n_nan_r = sj_srv_fe_scan_cells_raw(&big_cell, &big_cell + 1, 8.0f,
                                       2.0f, 0.0f, 2.0f, nan_v,
                                       NULL, 0, NULL, 0, NULL, 0, out, 16);
    CHECK(n_nan_r == 0u, "A-12: NaN radius returns 0 entities");

    /* Cold snapshot build (>=8 ents): excludes ent 0 with NaN y -> 9 */
    n_cold = sj_srv_fe_scan_cells_raw(&big_cell, &big_cell + 1, 8.0f,
                                      2.0f, 0.0f, 2.0f, 5.0f,
                                      NULL, 0, NULL, 0, NULL, 0, out, 16);
    /* Warm snapshot hit (>=8 ents): MUST also exclude ent 0 with NaN y -> 9! */
    n_warm = sj_srv_fe_scan_cells_raw(&big_cell, &big_cell + 1, 8.0f,
                                      2.0f, 0.0f, 2.0f, 5.0f,
                                      NULL, 0, NULL, 0, NULL, 0, out, 16);
    /* Uncached path (<8 ents): MUST also exclude ent 0 with NaN y -> 2! */
    n_uncached = sj_srv_fe_scan_cells_raw(&small_cell, &small_cell + 1, 8.0f,
                                          2.0f, 0.0f, 2.0f, 5.0f,
                                          NULL, 0, NULL, 0, NULL, 0, out, 16);
    CHECK(n_cold == 9u && n_warm == 9u && n_uncached == 2u,
          "A-12: NaN entity coord excluded consistently across cold, warm, and uncached paths");

    /* NaN query Y returns 0 across cold, warm, and uncached paths */
    n_nan_qy_warm = sj_srv_fe_scan_cells_raw(&big_cell, &big_cell + 1, 8.0f,
                                             2.0f, nan_v, 2.0f, 5.0f,
                                             NULL, 0, NULL, 0, NULL, 0, out, 16);
    sj_srv_fe_cell_snap_invalidate();
    n_nan_qy_cold = sj_srv_fe_scan_cells_raw(&big_cell, &big_cell + 1, 8.0f,
                                             2.0f, nan_v, 2.0f, 5.0f,
                                             NULL, 0, NULL, 0, NULL, 0, out, 16);
    n_nan_qy_unc  = sj_srv_fe_scan_cells_raw(&small_cell, &small_cell + 1, 8.0f,
                                             2.0f, nan_v, 2.0f, 5.0f,
                                             NULL, 0, NULL, 0, NULL, 0, out, 16);
    CHECK(n_nan_qy_cold == 0u && n_nan_qy_warm == 0u && n_nan_qy_unc == 0u,
          "A-12: NaN query coord returns 0 across cold, warm, and uncached paths");
  }

  /* 40D: A-05 — Exact normalized scripts/mainfunctions.lua check */
  CHECK(sj_srv_ut_source_is_stock_script("scripts/mainfunctions.lua", "scripts/mainfunctions.lua") == 1,
        "A-05 Win64: exact scripts/mainfunctions.lua accepted");
  CHECK(sj_srv_ut_source_is_stock_script("@scripts/mainfunctions.lua", "scripts/mainfunctions.lua") == 1,
        "A-05 Win64: @scripts/mainfunctions.lua accepted");
  CHECK(sj_srv_ut_source_is_stock_script("@scripts\\mainfunctions.lua", "scripts/mainfunctions.lua") == 1,
        "A-05 Win64: @scripts\\mainfunctions.lua accepted");
  CHECK(sj_srv_ut_source_is_stock_script("@../data/scripts/mainfunctions.lua", "scripts/mainfunctions.lua") == 1,
        "A-05 Win64: @../data/scripts/mainfunctions.lua accepted");
  CHECK(sj_srv_ut_source_is_stock_script("@../mods/workshop-123/scripts/mainfunctions.lua", "scripts/mainfunctions.lua") == 0,
        "A-05 Win64: mod path rejected");
  CHECK(sj_srv_ut_source_is_stock_script("@scripts/mainfunctions.lua.bak", "scripts/mainfunctions.lua") == 0,
        "A-05 Win64: suffix path rejected");
  CHECK(sj_srv_ut_source_is_stock_script("mainfunctions.lua", "scripts/mainfunctions.lua") == 0,
        "A-05 Win64: bare filename without scripts/ rejected");

  /* 40E: A-07 & A-14 — FindEntities_Registered re-entrancy & uint32 GUID > INT_MAX */
  {
    lua_State *L = luaL_newstate();
    CHECK(L != NULL, "luaL_newstate for A-07/A-14 FindEntities_Registered test");
    if (L) {
      uint8_t fake_em[0x10], fake_sim[0x100], fake_proxy[0x20];
      memset(fake_em, 0, sizeof(fake_em));
      memset(fake_sim, 0, sizeof(fake_sim));
      memset(fake_proxy, 0, sizeof(fake_proxy));
      memset(g_w15_fereg_ent_lo, 0, sizeof(g_w15_fereg_ent_lo));
      memset(g_w15_fereg_ent_hi, 0, sizeof(g_w15_fereg_ent_hi));
      *(void **)(fake_sim + 0x78) = fake_em;
      *(void **)(fake_proxy + 0x00) = fake_sim;
      *(uint32_t *)(g_w15_fereg_ent_lo + 0x08) = 42u;
      *(uint32_t *)(g_w15_fereg_ent_hi + 0x08) = 0x80000005u; /* > INT32_MAX! */

      /* Build Ents with both low (42) and high (>INT32_MAX) uint32 GUIDs, served via
         _G.__index so we ALSO verify g_srv_fereg_in_use == 0 BEFORE lua_getfield("Ents")! */
      lua_newtable(L);
      lua_pushliteral(L, "ent_lo");
      lua_rawseti(L, -2, 42);
      lua_pushnumber(L, (lua_Number)0x80000005u);
      lua_pushliteral(L, "ent_hi");
      lua_rawset(L, -3);
      lua_setfield(L, LUA_REGISTRYINDEX, "w15_real_ents");

      lua_newtable(L);
      lua_pushcfunction(L, w15_g_index_check_in_use);
      lua_setfield(L, -2, "__index");
      lua_setmetatable(L, LUA_GLOBALSINDEX);

      /* 1. Normal call: releases g_srv_fereg_in_use BEFORE lua_getfield("Ents") & gathers >INT_MAX GUID */
      g_w15_fereg_orig_calls = 0;
      g_w15_fereg_saw_in_use_in_lua = -1;
      lua_pushlightuserdata(L, fake_proxy);
      lua_pushinteger(L, 0);
      lua_pushcclosure(L, w15_fereg_trampoline, 2);
      lua_pushnumber(L, 0.0);
      lua_pushnumber(L, 0.0);
      lua_pushnumber(L, 0.0);
      lua_pushnumber(L, 10.0);
      lua_pushnumber(L, 1.0);
      lua_call(L, 5, 1);
      CHECK(g_w15_fereg_orig_calls == 0 && g_w15_fereg_saw_in_use_in_lua == 0,
            "A-07: g_srv_fereg_in_use released BEFORE lua_getfield('Ents')");
      lua_rawgeti(L, -1, 1);
      lua_rawgeti(L, -2, 2);
      CHECK(lua_isstring(L, -2) && strcmp(lua_tostring(L, -2), "ent_lo") == 0 &&
            lua_isstring(L, -1) && strcmp(lua_tostring(L, -1), "ent_hi") == 0,
            "A-14: FindEntities_Registered resolves uint32 GUID > INT32_MAX without truncation");
      lua_pop(L, 3);

      /* 2. Re-entrant call while g_srv_fereg_in_use == 1 -> falls back cleanly to orig_fn */
      g_w15_fereg_orig_calls = 0;
      lua_pushlightuserdata(L, fake_proxy);
      lua_pushinteger(L, 1);
      lua_pushcclosure(L, w15_fereg_trampoline, 2);
      lua_pushnumber(L, 0.0);
      lua_pushnumber(L, 0.0);
      lua_pushnumber(L, 0.0);
      lua_pushnumber(L, 10.0);
      lua_pushnumber(L, 1.0);
      lua_call(L, 5, 1);
      CHECK(g_w15_fereg_orig_calls == 1,
            "A-07: re-entrant FindEntities_Registered falls back to orig_fn");
      lua_pop(L, 1);

      sj_dst_opt_win64_server_on_lua_close(L);
      lua_close(L);
    }
  }
}

/* =========================================================================
** [41] Round-2 Codex Track-2A Win64 Regression Tests:
**      - 2A-08: FindEntities_Registered count > 256 heap guids freed on Lua error
**      - 2A-06: Win64 cyclic rawset(comp, "_", comp) terminates cleanly returning 0
**      - 2A-09: NaN coords & +inf radius rejected cleanly in spatial query & cell scan
** ========================================================================= */
extern void sj_srv_ut_fereg_get_alloc_counts(uint64_t *allocs, uint64_t *frees);
extern void sj_srv_ut_call_spatial_query_impl(void *sh, const float *center2,
                                              float radius, void *ctx,
                                              uint8_t (*visitor)(void *, void *),
                                              uint8_t (*cell_circle_fn)(void *, const float *, float, float, float, float, float));
extern void sj_srv_ut_pw_ro_setup_direct(lua_State *L, const GCtab *ents,
                                         const void *stock_fn, const void *class_idx);
extern int  sj_srv_ut_pw_ro_chain_lacks_onpw(const GCtab *t);

static uint8_t g_r2_big_ents[300][0x40];
static void   *g_r2_big_buf[300];

static void r2_mock_vec_reserve_big(SjMsvcPtrVec *v, size_t n)
{
  (void)n;
  v->begin = g_r2_big_buf;
  v->end   = g_r2_big_buf;
  v->cap   = g_r2_big_buf + 300;
}

static void r2_mock_em_fereg_300(void *em, const float pos[3], float radius,
                                 uint16_t reg_id, SjMsvcPtrVec *out_vec)
{
  int i;
  (void)em; (void)pos; (void)radius; (void)reg_id;
  out_vec->begin = g_r2_big_buf;
  out_vec->cap   = g_r2_big_buf + 300;
  for (i = 0; i < 300; i++)
    g_r2_big_buf[i] = g_r2_big_ents[i];
  out_vec->end = g_r2_big_buf + 300;
}

static int r2_fereg_big_trampoline(lua_State *L)
{
  void *proxy = lua_touserdata(L, lua_upvalueindex(1));
  return sj_srv_ut_call_find_ents_reg_hook(proxy, L,
                                           (void *)r2_mock_em_fereg_300,
                                           (void *)w15_mock_fereg_orig,
                                           (void *)r2_mock_vec_reserve_big,
                                           0);
}

static int r2_g_index_throw_on_ents(lua_State *L)
{
  const char *k = lua_tostring(L, 2);
  if (k && strcmp(k, "Ents") == 0)
    return luaL_error(L, "boom_ents_2a08");
  return 0;
}

static int g_r2_sq_vis_calls = 0;
static int g_r2_sq_cc_calls = 0;

static uint8_t r2_mock_sq_visitor(void *ctx, void *ent)
{
  (void)ctx; (void)ent;
  g_r2_sq_vis_calls++;
  return 1u;
}

static uint8_t r2_mock_sq_cell_circle(void *sh, const float *center2, float radius,
                                      float x0, float z0, float x1, float z1)
{
  (void)sh; (void)center2; (void)radius; (void)x0; (void)z0; (void)x1; (void)z1;
  g_r2_sq_cc_calls++;
  return 1u;
}

static void test_round2_track2a_win64(void)
{
  printf("[41] Testing Round-2 Track-2A Win64 fixes (2A-08 leak, 2A-06 cyclic _, 2A-09 NaN/Inf)...\n");

  /* 41A: 2A-08 — FindEntities_Registered count > 256 frees guids on Lua error AND on success */
  {
    lua_State *L = luaL_newstate();
    CHECK(L != NULL, "luaL_newstate for 2A-08 test");
    if (L) {
      uint8_t fake_em[0x10], fake_sim[0x100], fake_proxy[0x20];
      uint64_t a0 = 0, f0 = 0, a1 = 0, f1 = 0, a2 = 0, f2 = 0;
      int i, rc;

      memset(fake_em, 0, sizeof(fake_em));
      memset(fake_sim, 0, sizeof(fake_sim));
      memset(fake_proxy, 0, sizeof(fake_proxy));
      *(void **)(fake_sim + 0x78) = fake_em;
      *(void **)(fake_proxy + 0x00) = fake_sim;

      for (i = 0; i < 300; i++) {
        memset(g_r2_big_ents[i], 0, sizeof(g_r2_big_ents[i]));
        *(uint32_t *)(g_r2_big_ents[i] + 0x08) = (i == 299) ? 0x8000012cu : (uint32_t)(1000 + i);
      }

      /* (1) Throwing _G.__index on "Ents" with count=300 (>256): MUST free guids & propagate error! */
      lua_newtable(L);
      lua_pushcfunction(L, r2_g_index_throw_on_ents);
      lua_setfield(L, -2, "__index");
      lua_setmetatable(L, LUA_GLOBALSINDEX);

      sj_srv_ut_fereg_get_alloc_counts(&a0, &f0);
      lua_pushlightuserdata(L, fake_proxy);
      lua_pushcclosure(L, r2_fereg_big_trampoline, 1);
      lua_pushnumber(L, 0.0);
      lua_pushnumber(L, 0.0);
      lua_pushnumber(L, 0.0);
      lua_pushnumber(L, 10.0);
      lua_pushnumber(L, 1.0);
      rc = lua_pcall(L, 5, 1, 0);
      sj_srv_ut_fereg_get_alloc_counts(&a1, &f1);

      CHECK(rc != 0 && lua_isstring(L, -1) &&
            strstr(lua_tostring(L, -1), "boom_ents_2a08") != NULL,
            "2A-08: Lua error from _G.__index on Ents propagates cleanly");
      CHECK(a1 == a0 + 1u && f1 == f0 + 1u && sj_srv_ut_fereg_is_in_use() == 0,
            "2A-08: heap guids buffer freed on Lua error with zero leak");
      lua_pop(L, 1);

      /* (2) Normal non-throwing Ents with count=300 (>256): returns all 300 entities & frees guids! */
      lua_pushnil(L);
      lua_setmetatable(L, LUA_GLOBALSINDEX);
      lua_newtable(L);
      for (i = 0; i < 299; i++) {
        lua_pushinteger(L, 1000 + i);
        lua_rawseti(L, -2, 1000 + i);
      }
      lua_pushnumber(L, (lua_Number)0x8000012cu);
      lua_pushliteral(L, "ent_high_299");
      lua_rawset(L, -3);
      lua_setglobal(L, "Ents");

      lua_pushlightuserdata(L, fake_proxy);
      lua_pushcclosure(L, r2_fereg_big_trampoline, 1);
      lua_pushnumber(L, 0.0);
      lua_pushnumber(L, 0.0);
      lua_pushnumber(L, 0.0);
      lua_pushnumber(L, 10.0);
      lua_pushnumber(L, 1.0);
      rc = lua_pcall(L, 5, 1, 0);
      sj_srv_ut_fereg_get_alloc_counts(&a2, &f2);

      CHECK(rc == 0 && lua_istable(L, -1) && lua_objlen(L, -1) == 300u,
            "2A-08: count=300 heap path returns full 300-element table via lua_pcall");
      lua_rawgeti(L, -1, 1);
      lua_rawgeti(L, -2, 300);
      CHECK(lua_tointeger(L, -2) == 1000 &&
            lua_isstring(L, -1) && strcmp(lua_tostring(L, -1), "ent_high_299") == 0,
            "2A-08: first and >INT32_MAX last entries intact in heap result table");
      CHECK(a2 == a1 + 1u && f2 == f1 + 1u,
            "2A-08: heap guids buffer freed on normal completion");
      lua_pop(L, 3);

      sj_dst_opt_win64_server_on_lua_close(L);
      lua_close(L);
    }
  }

  /* 41B: 2A-06 — Win64 cyclic rawset(comp, "_", comp) terminates cleanly returning 0 */
  {
    lua_State *L = luaL_newstate();
    CHECK(L != NULL, "luaL_newstate for 2A-06 Win64 test");
    if (L) {
      const GCtab *ents_t, *c_cyc, *c_ok;
      const void *stock_fn, *class_idx;
      luaL_openlibs(L);
      CHECK(luaL_dostring(L,
          "Ents = {}\n"
          "function OnPhysicsWake(guid) end\n"
          "function ClassIndex(t, k) local p = rawget(t, '_')[k]; if p ~= nil then return p[1] end return getmetatable(t)[k] end\n"
          "MT_PROP = { __index = ClassIndex }\n"
          "C_CYC = setmetatable({}, MT_PROP); rawset(C_CYC, '_', C_CYC)\n"
          "C_OK  = setmetatable({ _ = {} }, MT_PROP)\n") == 0,
          "2A-06 Win64: build cyclic and valid Class(props) components");
      lua_getglobal(L, "Ents");          ents_t    = tabV(L->top - 1); lua_pop(L, 1);
      lua_getglobal(L, "OnPhysicsWake"); stock_fn  = (const void *)funcV(L->top - 1); lua_pop(L, 1);
      lua_getglobal(L, "ClassIndex");    class_idx = (const void *)funcV(L->top - 1); lua_pop(L, 1);
      lua_getglobal(L, "C_CYC");         c_cyc     = tabV(L->top - 1); lua_pop(L, 1);
      lua_getglobal(L, "C_OK");          c_ok      = tabV(L->top - 1); lua_pop(L, 1);

      sj_srv_ut_pw_ro_setup_direct(L, ents_t, stock_fn, class_idx);
      CHECK(sj_srv_ut_pw_ro_chain_lacks_onpw(c_cyc) == 0,
            "2A-06 Win64: cyclic rawset(comp, '_', comp) returns 0 without stack overflow");
      CHECK(sj_srv_ut_pw_ro_chain_lacks_onpw(c_ok) == 1,
            "2A-06 Win64: valid plain-table comp._ = {} returns 1");
      sj_srv_ut_pw_ro_setup_direct(NULL, NULL, NULL, NULL);

      sj_dst_opt_win64_server_on_lua_close(L);
      lua_close(L);
    }
  }

  /* 41C: 2A-09 — NaN coords / +inf radius / overflow bounds in spatial query & cell scan */
  {
    uint8_t sh[0x80];
    uint8_t ent[0x220];
    void *ent_ptrs[1];
    SjMsvcSpatialCell cell;
    SjSrvFindEntItem out[8];
    float nan_v = 0.0f / 0.0f;
    float inf_v = 1.0f / 0.0f;
    float c_ok[2]    = { 2.0f, 2.0f };
    float c_nan_x[2] = { nan_v, 2.0f };
    float c_nan_z[2] = { 2.0f, nan_v };
    float c_inf_x[2] = { inf_v, 2.0f };
    float c_huge[2]  = { 1e30f, 0.0f };

    memset(ent, 0, sizeof(ent));
    *(uint32_t *)(ent + 0x08) = 777u;
    *(float *)(ent + 0x200) = 2.0f;
    *(float *)(ent + 0x204) = 0.0f;
    *(float *)(ent + 0x208) = 2.0f;
    ent_ptrs[0] = ent;

    memset(&cell, 0, sizeof(cell));
    cell.cx = 0; cell.cz = 0;
    cell.ents.begin = ent_ptrs;
    cell.ents.end   = ent_ptrs + 1;

    memset(sh, 0, sizeof(sh));
    *(const SjMsvcSpatialCell **)(sh + 0x08) = &cell;
    *(const SjMsvcSpatialCell **)(sh + 0x10) = &cell + 1;
    *(float *)(sh + 0x38) = 8.0f; /* cell_sz */

    /* Primary sj_srv_fe_scan_cells_raw rejects +inf radius, +inf coord, huge overflow, NaN cell_sz */
    sj_srv_fe_cell_snap_invalidate();
    CHECK(sj_srv_fe_scan_cells_raw(&cell, &cell + 1, 8.0f, 2.0f, 0.0f, 2.0f, inf_v,
                                   NULL, 0, NULL, 0, NULL, 0, out, 8) == 0u,
          "2A-09: fe_scan_cells_raw rejects +inf radius");
    CHECK(sj_srv_fe_scan_cells_raw(&cell, &cell + 1, 8.0f, inf_v, 0.0f, 2.0f, 5.0f,
                                   NULL, 0, NULL, 0, NULL, 0, out, 8) == 0u,
          "2A-09: fe_scan_cells_raw rejects +inf qx");
    CHECK(sj_srv_fe_scan_cells_raw(&cell, &cell + 1, 8.0f, 1e30f, 0.0f, 2.0f, 5.0f,
                                   NULL, 0, NULL, 0, NULL, 0, out, 8) == 0u,
          "2A-09: fe_scan_cells_raw rejects out-of-int32 cell coord");
    CHECK(sj_srv_fe_scan_cells_raw(&cell, &cell + 1, inf_v, 2.0f, 0.0f, 2.0f, 5.0f,
                                   NULL, 0, NULL, 0, NULL, 0, out, 8) == 0u,
          "2A-09: fe_scan_cells_raw rejects +inf cell_sz");
    CHECK(sj_srv_fe_scan_cells_raw(&cell, &cell + 1, 8.0f, 2.0f, 0.0f, 2.0f, 5.0f,
                                   NULL, 0, NULL, 0, NULL, 0, out, 8) == 1u,
          "2A-09: fe_scan_cells_raw accepts valid finite query");

    /* Secondary sj_srv_spatial_query_impl rejects NaN/Inf/overflow BEFORE (int32_t)floorf cast */
    g_r2_sq_vis_calls = 0; g_r2_sq_cc_calls = 0;
    sj_srv_ut_call_spatial_query_impl(sh, c_nan_x, 5.0f, NULL, r2_mock_sq_visitor, r2_mock_sq_cell_circle);
    sj_srv_ut_call_spatial_query_impl(sh, c_nan_z, 5.0f, NULL, r2_mock_sq_visitor, r2_mock_sq_cell_circle);
    sj_srv_ut_call_spatial_query_impl(sh, c_ok, nan_v, NULL, r2_mock_sq_visitor, r2_mock_sq_cell_circle);
    sj_srv_ut_call_spatial_query_impl(sh, c_ok, inf_v, NULL, r2_mock_sq_visitor, r2_mock_sq_cell_circle);
    sj_srv_ut_call_spatial_query_impl(sh, c_inf_x, 5.0f, NULL, r2_mock_sq_visitor, r2_mock_sq_cell_circle);
    sj_srv_ut_call_spatial_query_impl(sh, c_huge, 5.0f, NULL, r2_mock_sq_visitor, r2_mock_sq_cell_circle);
    *(float *)(sh + 0x38) = 0.0f;
    sj_srv_ut_call_spatial_query_impl(sh, c_ok, 5.0f, NULL, r2_mock_sq_visitor, r2_mock_sq_cell_circle);
    *(float *)(sh + 0x38) = nan_v;
    sj_srv_ut_call_spatial_query_impl(sh, c_ok, 5.0f, NULL, r2_mock_sq_visitor, r2_mock_sq_cell_circle);
    CHECK(g_r2_sq_vis_calls == 0 && g_r2_sq_cc_calls == 0,
          "2A-09: spatial_query_impl rejects NaN coords, +inf radius, huge coords & bad cell_sz");

    /* Normal finite query visits the entity cleanly */
    *(float *)(sh + 0x38) = 8.0f;
    sj_srv_ut_call_spatial_query_impl(sh, c_ok, 2.0f, NULL, r2_mock_sq_visitor, r2_mock_sq_cell_circle);
    CHECK(g_r2_sq_vis_calls == 1,
          "2A-09: spatial_query_impl visits valid entity on finite query");
  }
}

int main(void)
{
  printf("=== StarveJIT Win64 Dedicated Server Opt Wave 1–8 Unit Tests ===\n");
  test_msvc_layouts();
  test_bullet_adj();
  test_bullet_substeps_and_slab();
  test_mat4_sse2();
  test_string_hash();
  test_bsearch_kernels();
  test_win32_zip_index();
  test_live_win64_direct_bridge_jit();
  test_opt64a_leaf_guards();
  test_anim_manager_caches();
  test_multitag_and_pf_flags();
  test_rm3_clean_kernels();
  test_netvar_fast_kernels();
  test_rm3_v3_kernels();
  test_bullet_step_fast_kernels();
  test_bt_integ_fast_kernels();
  test_phys_setshape_fast_kernels();
  test_find_ent_sse2_tag_matcher();
  test_wave5_luna_and_db_guards();
  test_rm3_v4_full_pipeline_kernels();
  test_bt_phys_w5_kernels();
  test_opt21_phys_mask_inplace();
  test_opt22_bt_sync_motion_fast();
  test_opt23_rm3_vismask_fast();
  test_opt7_v2_and_opt8_v5_spatial_radix();
  test_wave6_direct_and_tvalue_kernels();
  test_opt24_map_num2_direct_bridge();
  test_opt25_classified_child_passthrough();
  test_opt26_findents_v5_bloom_and_cell_snap();
  test_opt28_rehash_and_idle_prefault();
  test_opt29_findents_v55_monotonic_and_pos_epoch();
  test_opt30_postupdate_entity_driven();
  test_opt31_rm3_preser_dirty_reset();
  test_opt32_wave12_hash_rgba_and_jit();
  test_stream_b_follower_abi_and_phys_opt64a();
  test_sjshape_opt64a_and_table_helpers();
  test_starvejit_n_fol_stop_and_starvejit_31_guards();
  test_v117_verifier3_abi_and_reentry_fixes();
  test_wave12_setpos_mworldpos_and_retire_uaf();
  test_wave15_p0_and_soundness_fixes();
  test_round2_track2a_win64();

  printf("\n=== Summary: %d/%d assertions passed (%d failed) ===\n",
         g_tests_run - g_tests_failed, g_tests_run, g_tests_failed);
  return g_tests_failed ? 1 : 0;
}
