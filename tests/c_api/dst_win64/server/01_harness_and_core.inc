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

