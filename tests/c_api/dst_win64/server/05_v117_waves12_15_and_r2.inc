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

/* =========================================================================
** [42] Round-3 Codex DST Engine Win64 Regression Tests:
**      - P1-8 + P2-15/17: Non-table _G.Ents never crashes FindEntities or
**        FindEntities_Registered (stack & heap >256/>512 paths) and frees
**        heap buffers cleanly on Lua error.
**      - P1-9: sj_srv_spatial_query_impl huge finite radius (1e6f) scans
**        occupied cells directly (instantaneous, exact cell filtering & early
**        visitor stop, zero 250B-iteration freeze).
**      - P2-18: setfenv(OnPhysicsWake, custom_env) rejected in RO wake skip.
** ========================================================================= */
extern int sj_srv_ut_call_find_entities_fast(void *sim_proxy, lua_State *L);

static int r3_fe_fast_trampoline(lua_State *L)
{
  void *sim_proxy = lua_touserdata(L, lua_upvalueindex(1));
  return sj_srv_ut_call_find_entities_fast(sim_proxy, L);
}

static void r3_mock_em_fereg_empty(void *em, const float pos[3], float radius,
                                   uint16_t reg_id, SjMsvcPtrVec *out_vec)
{
  (void)em; (void)pos; (void)radius; (void)reg_id;
  out_vec->begin = g_w15_fereg_buf;
  out_vec->end   = g_w15_fereg_buf;
  out_vec->cap   = g_w15_fereg_buf + 8;
}

static int r3_fereg_empty_trampoline(lua_State *L)
{
  void *proxy = lua_touserdata(L, lua_upvalueindex(1));
  return sj_srv_ut_call_find_ents_reg_hook(proxy, L,
                                           (void *)r3_mock_em_fereg_empty,
                                           (void *)w15_mock_fereg_orig,
                                           (void *)w15_mock_vec_reserve,
                                           0);
}

static int g_r3_sq_vis_count = 0;
static void *g_r3_sq_last_ent = NULL;
static int g_r3_sq_stop_after = 0;

static uint8_t r3_mock_sq_visitor_record(void *ctx, void *ent)
{
  (void)ctx;
  g_r3_sq_vis_count++;
  g_r3_sq_last_ent = ent;
  if (g_r3_sq_stop_after > 0 && g_r3_sq_vis_count >= g_r3_sq_stop_after)
    return 0u;
  return 1u;
}

static void test_round3_dst_engine_win64(void)
{
  printf("[42] Testing Round-3 Win64 fixes (P1-8 non-table Ents, P1-9 huge finite radius, P2-18 setfenv)...\n");

  /* 42A: P1-8 + P2-15/P2-17 — Non-table _G.Ents in FindEntities & FindEntities_Registered */
  {
    lua_State *L = luaL_newstate();
    CHECK(L != NULL, "luaL_newstate for P1-8 Win64 test");
    if (L) {
      uint8_t fake_em[0x240], fake_sim[0x100], fake_proxy[0x20], fake_sh[0x80];
      uint8_t single_ent[0x220];
      static void *big_fe_ptrs[2100];
      SjMsvcSpatialCell cell;
      uint64_t a0 = 0, f0 = 0, a1 = 0, f1 = 0;
      int i, rc;

      memset(fake_em, 0, sizeof(fake_em));
      memset(fake_sim, 0, sizeof(fake_sim));
      memset(fake_proxy, 0, sizeof(fake_proxy));
      memset(fake_sh, 0, sizeof(fake_sh));
      memset(single_ent, 0, sizeof(single_ent));
      *(uint32_t *)(single_ent + 0x08) = 8000u;
      *(float *)(single_ent + 0x200) = 1.0f;
      *(float *)(single_ent + 0x204) = 0.0f;
      *(float *)(single_ent + 0x208) = 1.0f;
      for (i = 0; i < 2100; i++)
        big_fe_ptrs[i] = single_ent;
      memset(&cell, 0, sizeof(cell));
      cell.cx = 0; cell.cz = 0;
      cell.ents.begin = big_fe_ptrs;
      cell.ents.end   = big_fe_ptrs + 1; /* start with 1 entity (stack path) */

      *(const SjMsvcSpatialCell **)(fake_sh + 0x08) = &cell;
      *(const SjMsvcSpatialCell **)(fake_sh + 0x10) = &cell + 1;
      *(float *)(fake_sh + 0x38) = 8.0f;
      *(void **)(fake_em + 0x208) = fake_sh;
      *(void **)(fake_sim + 0x78) = fake_em;
      *(void **)(fake_proxy + 0x00) = fake_sim;

      /* (1) FindEntities_Registered stack path (count=2) with Ents=nil, false, 42 -> Lua error, zero crash! */
      lua_pushnil(L);
      lua_setglobal(L, "Ents");
      lua_pushlightuserdata(L, fake_proxy);
      lua_pushinteger(L, 0);
      lua_pushcclosure(L, w15_fereg_trampoline, 2);
      lua_pushnumber(L, 0.0); lua_pushnumber(L, 0.0); lua_pushnumber(L, 0.0);
      lua_pushnumber(L, 10.0); lua_pushnumber(L, 1.0);
      rc = lua_pcall(L, 5, 1, 0);
      CHECK(rc != 0 && lua_isstring(L, -1) &&
            strstr(lua_tostring(L, -1), "Ents") != NULL &&
            sj_srv_ut_fereg_is_in_use() == 0,
            "P1-8: FindEntities_Registered (stack, Ents=nil) raises Lua error without crashing");
      lua_pop(L, 1);

      lua_pushboolean(L, 0);
      lua_setglobal(L, "Ents");
      lua_pushlightuserdata(L, fake_proxy);
      lua_pushinteger(L, 0);
      lua_pushcclosure(L, w15_fereg_trampoline, 2);
      lua_pushnumber(L, 0.0); lua_pushnumber(L, 0.0); lua_pushnumber(L, 0.0);
      lua_pushnumber(L, 10.0); lua_pushnumber(L, 1.0);
      rc = lua_pcall(L, 5, 1, 0);
      CHECK(rc != 0 && lua_isstring(L, -1) && strstr(lua_tostring(L, -1), "Ents") != NULL,
            "P1-8: FindEntities_Registered (stack, Ents=false) raises Lua error without crashing");
      lua_pop(L, 1);

      /* (2) FindEntities_Registered count=0 with Ents=nil -> returns empty table cleanly */
      lua_pushnil(L);
      lua_setglobal(L, "Ents");
      lua_pushlightuserdata(L, fake_proxy);
      lua_pushcclosure(L, r3_fereg_empty_trampoline, 1);
      lua_pushnumber(L, 0.0); lua_pushnumber(L, 0.0); lua_pushnumber(L, 0.0);
      lua_pushnumber(L, 10.0); lua_pushnumber(L, 1.0);
      rc = lua_pcall(L, 5, 1, 0);
      CHECK(rc == 0 && lua_istable(L, -1) && lua_objlen(L, -1) == 0u,
            "P1-8: FindEntities_Registered (count=0, Ents=nil) returns empty table cleanly");
      lua_pop(L, 1);

      /* (3) FindEntities_Registered heap path (count=300 > 256, Ents=42) -> Lua error + zero leak! */
      lua_pushinteger(L, 42);
      lua_setglobal(L, "Ents");
      sj_srv_ut_fereg_get_alloc_counts(&a0, &f0);
      lua_pushlightuserdata(L, fake_proxy);
      lua_pushcclosure(L, r2_fereg_big_trampoline, 1);
      lua_pushnumber(L, 0.0); lua_pushnumber(L, 0.0); lua_pushnumber(L, 0.0);
      lua_pushnumber(L, 10.0); lua_pushnumber(L, 1.0);
      rc = lua_pcall(L, 5, 1, 0);
      sj_srv_ut_fereg_get_alloc_counts(&a1, &f1);
      CHECK(rc != 0 && lua_isstring(L, -1) && strstr(lua_tostring(L, -1), "Ents") != NULL &&
            a1 == a0 + 1u && f1 == f0 + 1u,
            "P1-8/P2-17: FindEntities_Registered (heap >256, Ents=42) raises cleanly & frees guids");
      lua_pop(L, 1);

      /* (4) Sim:FindEntities fast cell-scan stack path (n=1, Ents=nil) -> Lua error, zero crash! */
      sj_srv_fe_cell_snap_invalidate();
      lua_pushnil(L);
      lua_setglobal(L, "Ents");
      lua_pushlightuserdata(L, fake_proxy);
      lua_pushcclosure(L, r3_fe_fast_trampoline, 1);
      lua_pushnumber(L, 1.0); lua_pushnumber(L, 0.0); lua_pushnumber(L, 1.0);
      lua_pushnumber(L, 5.0);
      rc = lua_pcall(L, 4, 1, 0);
      CHECK(rc != 0 && lua_isstring(L, -1) && strstr(lua_tostring(L, -1), "Ents") != NULL,
            "P1-8: Sim:FindEntities (stack, Ents=nil) raises Lua error without crashing");
      lua_pop(L, 1);

      /* (5) Sim:FindEntities fast cell-scan heap path (n=2100 > 2048, Ents=false) -> Lua error, zero crash/leak! */
      cell.ents.end = big_fe_ptrs + 2100;
      sj_srv_fe_cell_snap_invalidate();
      lua_pushboolean(L, 0);
      lua_setglobal(L, "Ents");
      lua_pushlightuserdata(L, fake_proxy);
      lua_pushcclosure(L, r3_fe_fast_trampoline, 1);
      lua_pushnumber(L, 1.0); lua_pushnumber(L, 0.0); lua_pushnumber(L, 1.0);
      lua_pushnumber(L, 5.0);
      rc = lua_pcall(L, 4, 1, 0);
      CHECK(rc != 0 && lua_isstring(L, -1) && strstr(lua_tostring(L, -1), "Ents") != NULL,
            "P1-8/P2-15: Sim:FindEntities (heap >2048, Ents=false) raises Lua error without crashing/leaking");
      lua_pop(L, 1);

      sj_dst_opt_win64_server_on_lua_close(L);
      lua_close(L);
    }
  }

  /* 42B: P1-9 — sj_srv_spatial_query_impl huge finite radius (1e6f) completes instantaneously */
  {
    uint8_t sh[0x80];
    uint8_t ents[4][0x220];
    void *ptrs[4][1];
    SjMsvcSpatialCell cells[4];
    float center[2] = { 2.0f, 2.0f };
    int i;

    memset(ents, 0, sizeof(ents));
    for (i = 0; i < 4; i++) {
      *(uint32_t *)(ents[i] + 0x08) = (uint32_t)(9000 + i);
      ptrs[i][0] = ents[i];
    }
    /* Sorted (cx, cz) occupied cells with cell_sz=4.0f; radius=1e6f -> [-250000..+250000]:
       cells[0]: (-500000, 0)  -> outside min_cx
       cells[1]: (0, 0)        -> INSIDE!
       cells[2]: (0, 500000)   -> outside max_cz
       cells[3]: (500000, 0)   -> outside max_cx */
    memset(cells, 0, sizeof(cells));
    cells[0].cx = -500000; cells[0].cz = 0;      cells[0].ents.begin = ptrs[0]; cells[0].ents.end = ptrs[0] + 1;
    cells[1].cx = 0;       cells[1].cz = 0;      cells[1].ents.begin = ptrs[1]; cells[1].ents.end = ptrs[1] + 1;
    cells[2].cx = 0;       cells[2].cz = 500000; cells[2].ents.begin = ptrs[2]; cells[2].ents.end = ptrs[2] + 1;
    cells[3].cx = 500000;  cells[3].cz = 0;      cells[3].ents.begin = ptrs[3]; cells[3].ents.end = ptrs[3] + 1;

    memset(sh, 0, sizeof(sh));
    *(const SjMsvcSpatialCell **)(sh + 0x08) = &cells[0];
    *(const SjMsvcSpatialCell **)(sh + 0x10) = &cells[4];
    *(float *)(sh + 0x38) = 4.0f;

    g_r3_sq_vis_count = 0;
    g_r3_sq_last_ent = NULL;
    g_r3_sq_stop_after = 0;
    g_r2_sq_cc_calls = 0;
    sj_srv_ut_call_spatial_query_impl(sh, center, 1e6f, NULL,
                                      r3_mock_sq_visitor_record, r2_mock_sq_cell_circle);
    CHECK(g_r3_sq_vis_count == 1 && g_r3_sq_last_ent == (void *)ents[1] && g_r2_sq_cc_calls == 1,
          "P1-9: spatial_query_impl with radius=1e6f scans occupied cells instantaneously with exact match");

    /* Early visitor stop (return 0) stops immediately on sparse scan */
    cells[2].cz = 1; /* move cells[2] inside box too */
    g_r3_sq_vis_count = 0;
    g_r3_sq_stop_after = 1;
    sj_srv_ut_call_spatial_query_impl(sh, center, 1e6f, NULL,
                                      r3_mock_sq_visitor_record, r2_mock_sq_cell_circle);
    CHECK(g_r3_sq_vis_count == 1 && g_r3_sq_last_ent == (void *)ents[1],
          "P1-9: sparse scan respects early visitor return 0");

    /* Empty spatial grid (cbegin == cend) with radius=1e6f returns immediately */
    *(const SjMsvcSpatialCell **)(sh + 0x10) = &cells[0];
    g_r3_sq_vis_count = 0;
    g_r2_sq_cc_calls = 0;
    sj_srv_ut_call_spatial_query_impl(sh, center, 1e6f, NULL,
                                      r3_mock_sq_visitor_record, r2_mock_sq_cell_circle);
    CHECK(g_r3_sq_vis_count == 0 && g_r2_sq_cc_calls == 0,
          "P1-9: empty grid with radius=1e6f returns immediately with 0 work");
  }

  /* 42C: P2-18 — setfenv(OnPhysicsWake, custom_env) rejected by Win64 RO wake skip */
  {
    lua_State *L = luaL_newstate();
    CHECK(L != NULL, "luaL_newstate for P2-18 Win64 setfenv test");
    if (L) {
      const GCtab *ents_t;
      const void *stock_fn, *class_idx;
      uint8_t fake_sim[0x100], fake_ent[0x120], fake_comp[0x40];
      luaL_openlibs(L);
      CHECK(luaL_dostring(L,
          "Ents = { [42] = { components = {} } }\n"
          "function OnPhysicsWake(guid) end\n"
          "function ClassIndex(t, k) local p = rawget(t, '_')[k]; if p ~= nil then return p[1] end return getmetatable(t)[k] end\n"
          "CUSTOM_ENV = { Ents = {} }\n") == 0,
          "P2-18 Win64: setup OnPhysicsWake & custom env");
      lua_getglobal(L, "Ents");          ents_t    = tabV(L->top - 1); lua_pop(L, 1);
      lua_getglobal(L, "OnPhysicsWake"); stock_fn  = (const void *)funcV(L->top - 1); lua_pop(L, 1);
      lua_getglobal(L, "ClassIndex");    class_idx = (const void *)funcV(L->top - 1); lua_pop(L, 1);

      memset(fake_sim, 0, sizeof(fake_sim));
      memset(fake_ent, 0, sizeof(fake_ent));
      memset(fake_comp, 0, sizeof(fake_comp));
      *(lua_State **)(fake_sim + 0xb0) = L;
      *(uint32_t *)(fake_ent + 0x08) = 42u;
      *(void **)(fake_ent + 0xf0) = fake_sim;
      *(void **)(fake_comp + 0x18) = fake_ent;

      sj_srv_ut_pw_ro_setup_direct(L, ents_t, stock_fn, class_idx);
      CHECK(sj_srv_ut_phys_can_skip_wake_readonly(fake_comp) == 1,
            "P2-18 Win64: baseline stock OnPhysicsWake skips cleanly");
      CHECK(luaL_dostring(L, "setfenv(OnPhysicsWake, CUSTOM_ENV)") == 0,
            "P2-18 Win64: setfenv(OnPhysicsWake, CUSTOM_ENV)");
      CHECK(sj_srv_ut_phys_can_skip_wake_readonly(fake_comp) == 0,
            "P2-18 Win64: setfenv(OnPhysicsWake, custom_env) rejected by RO wake skip");
      CHECK(luaL_dostring(L, "setfenv(OnPhysicsWake, _G)") == 0,
            "P2-18 Win64: restore setfenv(OnPhysicsWake, _G)");
      CHECK(sj_srv_ut_phys_can_skip_wake_readonly(fake_comp) == 1,
            "P2-18 Win64: RO wake skip recovers after env restored to _G");
      sj_srv_ut_pw_ro_setup_direct(NULL, NULL, NULL, NULL);

      sj_dst_opt_win64_server_on_lua_close(L);
      lua_close(L);
    }
  }
}

/* =========================================================================
** Round-6 DST Audit Regression Tests (Win64 Unified Engine):
**   [DST-R6-P1-1] SimProxy:SpawnPrefab Zero-Stack-Shift Luna Error Propagation
**   via g_srv_rvas->direct.fn_sim_call_lua (cSimulation::CallLuaFunction).
** ========================================================================= */
extern void sj_srv_ut_setup_luna_sim_spawn_prefab(void *tag_ptr,
                                                  const void *reg_ptr,
                                                  void *fn_sim_call_lua,
                                                  void *fn_get_by_guid,
                                                  void *fn_ent_on_spawned,
                                                  void *fn_nm_reference,
                                                  void *g_netmgr_slot,
                                                  lua_CFunction fallback_orig,
                                                  int enable_ok);
extern int  sj_srv_ut_luna_thunk_sim(lua_State *L);

static lua_State *g_r6_srv_L = NULL;
static uint8_t   *g_r6_srv_ent_ptr = NULL;
static uint32_t   g_r6_srv_expect_guid = 0u;
static int        g_r6_srv_on_spawned_cnt = 0;
static int        g_r6_srv_nm_ref_cnt = 0;
static int        g_r6_srv_sim_call_cnt = 0;
static int        g_r6_srv_sim_last_rc = 0;
static int        g_r6_srv_fallback_cnt = 0;
static char       g_r6_srv_sim_err_buf[512];

static void *r6_mock_get_by_guid(void *em, uint32_t guid)
{
  (void)em;
  return (guid == g_r6_srv_expect_guid) ? g_r6_srv_ent_ptr : NULL;
}

static void r6_mock_ent_on_spawned(void *ent)
{
  if (ent == g_r6_srv_ent_ptr)
    g_r6_srv_on_spawned_cnt++;
}

static void r6_mock_nm_reference(void *nm, void *nc)
{
  if (nm && nc)
    g_r6_srv_nm_ref_cnt++;
}

static uint8_t r6_mock_sim_call_lua(void *sim, int nargs, int nresults)
{
  lua_State *L = *(lua_State *const *)((const uint8_t *)sim + 0xb0);
  int rc;
  g_r6_srv_sim_call_cnt++;
  rc = lua_pcall(L, nargs, nresults, 0);
  g_r6_srv_sim_last_rc = rc;
  if (rc != 0) {
    const char *msg = lua_tostring(L, -1);
    snprintf(g_r6_srv_sim_err_buf, sizeof(g_r6_srv_sim_err_buf), "%s",
             msg ? msg : "(non-string)");
    lua_pop(L, 1);
    return 0;
  }
  return 1;
}

static int r6_mock_sim_mfunc_fallback(void *obj, lua_State *L)
{
  (void)obj;
  g_r6_srv_fallback_cnt++;
  lua_pushinteger(L, -777);
  return 1;
}

static int r6_mock_sim_luna_fallback(lua_State *L)
{
  return r6_mock_sim_mfunc_fallback(NULL, L);
}

static void test_round6_dst_engine_win64(void)
{
  lua_State *L = luaL_newstate();
  static int sim_tag = 0;
  static W12LunaReg sim_spawn_reg;
  uint8_t sim[0x200], sim_state[0x40], sim_proxy[0x10];
  uint8_t em[0x40], ent[0x200], nc[0x80], nm[0x320];
  void *nm_global_slot = nm;
  int err_ref;
  uint8_t *ud;

  printf("\n--- Round-6 Win64 SimProxy:SpawnPrefab Error Propagation Tests ---\n");
  CHECK(L != NULL, "R6 Win64: luaL_newstate succeeded");
  if (!L)
    return;
  luaL_openlibs(L);
  g_r6_srv_L = L;

  sim_spawn_reg.name  = "SpawnPrefab";
  sim_spawn_reg.mfunc = (void *)r6_mock_sim_mfunc_fallback;
  sim_spawn_reg.pad   = NULL;

  memset(sim, 0, sizeof(sim));
  memset(sim_state, 0, sizeof(sim_state));
  memset(sim_proxy, 0, sizeof(sim_proxy));
  memset(em, 0, sizeof(em));
  memset(ent, 0, sizeof(ent));
  memset(nc, 0, sizeof(nc));
  memset(nm, 0, sizeof(nm));

  CHECK(luaL_dostring(L,
      "function R6ErrHandler(e) return '[R6_TB] ' .. tostring(e) end\n"
      "function SpawnPrefabFromSim(name)\n"
      "  if name == 'broken_prefab' then error('boom_in_prefab_ctor') end\n"
      "  return 777\n"
      "end\n") == 0,
      "R6 Win64: define err_ref handler and SpawnPrefabFromSim");
  lua_getglobal(L, "R6ErrHandler");
  err_ref = luaL_ref(L, LUA_REGISTRYINDEX);

  *(void **)sim_proxy = sim;
  *(void **)(sim + 0x78) = em;
  *(lua_State **)(sim + 0xb0) = L;
  *(void **)(sim + 0xb8) = sim_state;
  *(int32_t *)(sim + 0x1a4) = err_ref;
  *(int32_t *)(sim_state + 0x20) = 1;
  *(uint32_t *)(ent + 0x08) = 777u;
  *(void **)(ent + 0x1d0) = nc;
  nm[0x309] = 1u;
  g_r6_srv_ent_ptr = ent;
  g_r6_srv_expect_guid = 777u;

  sj_srv_ut_setup_luna_sim_spawn_prefab(
      &sim_tag, &sim_spawn_reg,
      (void *)r6_mock_sim_call_lua,
      (void *)r6_mock_get_by_guid,
      (void *)r6_mock_ent_on_spawned,
      (void *)r6_mock_nm_reference,
      &nm_global_slot,
      r6_mock_sim_luna_fallback,
      1);

  luaL_newmetatable(L, "Sim");
  lua_pop(L, 1);

  lua_pushlightuserdata(L, &sim_spawn_reg);
  lua_pushcclosure(L, sj_srv_ut_luna_thunk_sim, 1);
  lua_setglobal(L, "r6_spawn_prefab");

  ud = (uint8_t *)lua_newuserdata(L, 0x18u);
  memset(ud, 0, 0x18u);
  *(void **)(ud + 0x00) = sim_proxy;
  *(void **)(ud + 0x08) = &sim_tag;
  luaL_getmetatable(L, "Sim");
  lua_setmetatable(L, -2);
  lua_setglobal(L, "r6_sim_ud");

  /* 1. Fast path success: 0 calls to fn_sim_call_lua, returns GUID 777 */
  g_r6_srv_on_spawned_cnt = 0;
  g_r6_srv_nm_ref_cnt = 0;
  g_r6_srv_sim_call_cnt = 0;
  g_r6_srv_fallback_cnt = 0;
  lua_getglobal(L, "r6_spawn_prefab");
  lua_getglobal(L, "r6_sim_ud");
  lua_pushliteral(L, "wilson");
  lua_call(L, 2, 1);
  CHECK(lua_gettop(L) == 1 && lua_isnumber(L, -1) &&
        (int)lua_tonumber(L, -1) == 777 &&
        g_r6_srv_on_spawned_cnt == 1 && g_r6_srv_nm_ref_cnt == 1 &&
        g_r6_srv_sim_call_cnt == 0 && g_r6_srv_fallback_cnt == 0,
        "R6-P1-1(1): SimProxy:SpawnPrefab('wilson') fast path returns GUID 777 with 0 CallLuaFunction overhead");
  lua_pop(L, 1);

  /* 2. Prefab runtime error: MUST invoke fn_sim_call_lua with formatted traceback & return nil */
  g_r6_srv_sim_err_buf[0] = '\0';
  g_r6_srv_sim_last_rc = 0;
  lua_getglobal(L, "r6_spawn_prefab");
  lua_getglobal(L, "r6_sim_ud");
  lua_pushliteral(L, "broken_prefab");
  lua_call(L, 2, 1);
  CHECK(lua_gettop(L) == 1 && lua_isnil(L, -1) &&
        g_r6_srv_sim_call_cnt == 1 &&
        g_r6_srv_sim_last_rc == LUA_ERRRUN &&
        strstr(g_r6_srv_sim_err_buf, "[R6_TB]") != NULL &&
        strstr(g_r6_srv_sim_err_buf, "boom_in_prefab_ctor") != NULL,
        "R6-P1-1(2): SimProxy:SpawnPrefab('broken_prefab') propagates formatted traceback to cSimulation::CallLuaFunction");
  lua_pop(L, 1);

  /* 3. Unverified g_srv_spawn_prefab_ok == 0 falls back cleanly to stock Luna thunk */
  sj_srv_ut_setup_luna_sim_spawn_prefab(
      &sim_tag, &sim_spawn_reg,
      (void *)r6_mock_sim_call_lua,
      (void *)r6_mock_get_by_guid,
      (void *)r6_mock_ent_on_spawned,
      (void *)r6_mock_nm_reference,
      &nm_global_slot,
      r6_mock_sim_luna_fallback,
      0);
  lua_getglobal(L, "r6_spawn_prefab");
  lua_getglobal(L, "r6_sim_ud");
  lua_pushliteral(L, "wilson");
  lua_call(L, 2, 1);
  CHECK(lua_gettop(L) == 1 && (int)lua_tointeger(L, -1) == -777 &&
        g_r6_srv_fallback_cnt == 1,
        "R6-P1-1(3): unverified fn_sim_call_lua (g_srv_spawn_prefab_ok=0) falls back to stock thunk");
  lua_pop(L, 1);

  sj_dst_opt_win64_server_on_lua_close(L);
  lua_close(L);
  g_r6_srv_L = NULL;
}

