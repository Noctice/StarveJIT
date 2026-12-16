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

