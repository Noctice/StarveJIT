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

