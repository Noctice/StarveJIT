#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)
/* Opt 73E fast zero-Lua-API TValue hooks:
   MapProxy::GetTileCoordsAtPoint (0x10e900), MapProxy::GetTileXYAtPoint (0x10e2f0),
   and toarrayornil (0x1c5460). */
typedef int (*sj_map_lua_method_fn)(void *proxy, lua_State *L);
static sj_map_lua_method_fn g_orig_map_get_tile_coords_r30 = NULL;
static sj_map_lua_method_fn g_orig_map_get_tile_xy_r30 = NULL;

static int sj_map_get_tile_coords_hook_r30(void *proxy, lua_State *L)
{
  typedef float *(*map_tcoords_fn)(float out2[2], void *map, const float pos[3]);
  TValue *base = L->base;
  TValue *top  = L->top;
  if (g_opt_direct_r30 && (top - base) >= 3 &&
      tvisnumber(&base[0]) && tvisnumber(&base[1]) && tvisnumber(&base[2])) {
    void *map = *(void **)((uint8_t *)proxy + 0x08);
    if (map) {
      float pos[3], out[2];
      pos[0] = (float)numberVnum(&base[0]);
      pos[1] = (float)numberVnum(&base[1]);
      pos[2] = (float)numberVnum(&base[2]);
      out[0] = 0.0f; out[1] = 0.0f;
      ((map_tcoords_fn)(g_opt_pie + DST_OFF_MAP_GETTILECOORDS_FN))(out, map, pos);
      setnumV(&base[0], (double)out[0]);
      setnumV(&base[1], (double)out[1]);
      L->top = base + 2;
      return 2;
    }
  }
  return g_orig_map_get_tile_coords_r30(proxy, L);
}

static int sj_map_get_tile_xy_hook_r30(void *proxy, lua_State *L)
{
  typedef void (*map_txy_fn)(void *map, const float pos[3], int32_t *out_x, int32_t *out_y);
  TValue *base = L->base;
  TValue *top  = L->top;
  if (g_opt_direct_r30 && (top - base) >= 3 &&
      tvisnumber(&base[0]) && tvisnumber(&base[1]) && tvisnumber(&base[2])) {
    void *map = *(void **)((uint8_t *)proxy + 0x08);
    if (map) {
      float pos[3];
      int32_t tx = 0, ty = 0;
      pos[0] = (float)numberVnum(&base[0]);
      pos[1] = (float)numberVnum(&base[1]);
      pos[2] = (float)numberVnum(&base[2]);
      ((map_txy_fn)(g_opt_pie + DST_OFF_MAP_GETTILEXY_FN))(map, pos, &tx, &ty);
      setnumV(&base[0], (double)tx);
      setnumV(&base[1], (double)ty);
      L->top = base + 2;
      return 2;
    }
  }
  return g_orig_map_get_tile_xy_r30(proxy, L);
}

static int sj_toarrayornil_hook_r30(lua_State *L)
{
  TValue *base = L->base;
  int n = (int)(L->top - base);
  while (n > 0 && tvisnil(&base[n - 1]))
    n--;
  if (n <= 0)
    return 0;
  lua_createtable(L, n, 0);
  {
    GCtab *res = tabV(L->top - 1);
    base = L->base; /* reload after potential stack grow / GC */
    if (g_opt_direct_r30 && res && res->asize > (uint32_t)n &&
        !isblack(obj2gco(res))) {
      TValue *arr = tvref(res->array);
      int i;
      for (i = 0; i < n; i++)
        arr[i + 1].u64 = base[i].u64;
      return 1;
    }
  }
  {
    int i;
    for (i = 1; i <= n; i++) {
      lua_pushvalue(L, i);
      lua_rawseti(L, -2, i);
    }
    return 1;
  }
}

static int install_opt_direct_hooks_r30(void)
{
  static const uint8_t p_map_tile[13] = {
    0xf3,0x0f,0x1e,0xfa, 0x55, 0x48,0x89,0xf5, 0xbe,0x01,0x00,0x00,0x00
  };
  static const uint8_t p_toarrayornil[11] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54, 0x55, 0x48,0x89,0xfd, 0x53
  };
  static const uint8_t endbr64[4] = { 0xf3,0x0f,0x1e,0xfa };
  void *o_coords = NULL, *o_xy = NULL;
  int ok = 0;

  if (opt_verify_bytes(DST_OFF_MAP_GETTILECOORDS_FN, endbr64, 4, "map_tcoords_fn_73e") &&
      opt_install_callorig(DST_OFF_MAP_GETTILECOORDS_M, p_map_tile, 9,
                           (void *)sj_map_get_tile_coords_hook_r30, &o_coords,
                           "map_get_tile_coords_73e")) {
    g_orig_map_get_tile_coords_r30 = (sj_map_lua_method_fn)o_coords;
    ok |= 1;
  }
  if (opt_verify_bytes(DST_OFF_MAP_GETTILEXY_FN, endbr64, 4, "map_txy_fn_73e") &&
      opt_install_callorig(DST_OFF_MAP_GETTILEXY_M, p_map_tile, 9,
                           (void *)sj_map_get_tile_xy_hook_r30, &o_xy,
                           "map_get_tile_xy_73e")) {
    g_orig_map_get_tile_xy_r30 = (sj_map_lua_method_fn)o_xy;
    ok |= 2;
  }
  if (opt_install_dropin(DST_OFF_LUA_TOARRAYORNIL_FN, p_toarrayornil, sizeof(p_toarrayornil),
                         (void *)sj_toarrayornil_hook_r30, "toarrayornil_73e")) {
    ok |= 4;
  }
  return ok;
}

/* Opt 62B-1: Zero-Lua-API TValue stack fast path + inline daytime ambient
   fast-out for SimProxy::GetLightAtPoint (0x1ccb30, #7 overall [C] hotspot!). */
typedef int (*sim_proxy_get_light_fn)(void *sim_proxy, lua_State *L);
static sim_proxy_get_light_fn g_orig_sim_proxy_get_light = NULL;

static int sj_sim_proxy_get_light_hook(void *sim_proxy, lua_State *L)
{
  typedef void (*em_get_light_fn)(void *em, const float *pos,
                                  float *out_light, const float *thresh);
  const uint8_t *sim;
  const TValue *base;
  int top;
  double xd, yd, zd, td = 1.0;
  float amb, t_f, light;

  if (!g_opt_direct_r19 || !sim_proxy || !L)
    return g_orig_sim_proxy_get_light(sim_proxy, L);
  sim = *(const uint8_t *const *)sim_proxy;
  if (!sim)
    return g_orig_sim_proxy_get_light(sim_proxy, L);
  base = L->base;
  top = (int)(L->top - base);
  if (top < 3 || !tvisnumber(&base[0]) || !tvisnumber(&base[1]) || !tvisnumber(&base[2]))
    return g_orig_sim_proxy_get_light(sim_proxy, L);
  if (top >= 4 && !tvisnil(&base[3])) {
    if (!tvisnumber(&base[3]))
      return g_orig_sim_proxy_get_light(sim_proxy, L);
    td = numberVnum(&base[3]);
  }
  xd = numberVnum(&base[0]);
  yd = numberVnum(&base[1]);
  zd = numberVnum(&base[2]);
  if (!(fabs(xd) <= (double)FLT_MAX && fabs(yd) <= (double)FLT_MAX &&
        fabs(zd) <= (double)FLT_MAX && fabs(td) <= (double)FLT_MAX))
    return g_orig_sim_proxy_get_light(sim_proxy, L);

  amb = sj_sim_ambient_lum_f32(sim[0x244], sim[0x245], sim[0x246]);
  t_f = (float)td;
  light = amb;
  if (amb < t_f) {
    void *em = *(void *const *)(sim + 0xa0);
    if (!em)
      return g_orig_sim_proxy_get_light(sim_proxy, L);
    {
      float pos[3];
      pos[0] = (float)xd;
      pos[1] = (float)yd;
      pos[2] = (float)zd;
      ((em_get_light_fn)(g_opt_pie + DST_OFF_EM_GET_LIGHT_AT_PT))(em, pos, &light, &t_f);
    }
  }
  if (L->top < tvref(L->maxstack)) {
    setnumV(L->top, (lua_Number)(double)light);
    L->top++;
  } else {
    lua_pushnumber(L, (lua_Number)(double)light);
  }
  return 1;
}

static int install_opt_sim_get_light_fast(void)
{
  /* 0x1ccb30: endbr64; push r12 (2B); push rbp (1B); mov rbp, rsi (3B) -> 6B stolen */
  static const uint8_t p_gl[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x48,0x89,0xf5, 0xbe,0x04,0x00,0x00,0x00,0x53
  };
  static const uint8_t p_em_gl[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54
  };
  void *o_gl = NULL;
  if (!opt_verify_bytes(DST_OFF_EM_GET_LIGHT_AT_PT, p_em_gl, sizeof(p_em_gl), "em_get_light"))
    return 0;
  if (opt_install_callorig(DST_OFF_DB_SIM_GETLIGHT_M, p_gl, 6,
                           (void *)sj_sim_proxy_get_light_hook, &o_gl,
                           "sim_proxy_get_light")) {
    g_orig_sim_proxy_get_light = (sim_proxy_get_light_fn)o_gl;
    return 1;
  }
  return 0;
}

static int verify_opt_direct_bridge(int en_r8, int en_r9)
{
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  static const uintptr_t helper_rvas_r7[] = {
    DST_OFF_DB_TRANSFORM_WPOS_VFN,
    DST_OFF_DB_TRANSFORM_SETPOS_FN,
    DST_OFF_DB_TRANSFORM_SETROT_FN,
    DST_OFF_DB_PHYS_SETPOS_FN,
    DST_OFF_DB_HASHSTR_CTOR_REG,
    DST_OFF_DB_TAGSET_ADD,
    DST_OFF_DB_TAGSET_REMOVE,
    DST_OFF_DB_PHYSICS_SETMVEL_FN,
    DST_OFF_DB_PHYSICS_GETMSPD_FN,
    DST_OFF_DB_PHYSICS_STOP_FN,
    DST_OFF_DB_PHYSICS_SETMVELOVR_FN,
    DST_OFF_DB_PHYSICS_CLRMVELOVR_FN,
    DST_OFF_DB_PHYSICS_TELEPOST_FN,
    DST_OFF_DB_PHYSICS_SETCMASK_FN,
    DST_OFF_DB_ENTITY_SETVIS_FN,
    DST_OFF_ENT_SET_PRISTINE,
    DST_OFF_DB_ANIM_ANIMDONE_FN,
    DST_OFF_DB_MAP_GETTILEATPT_FN,
    DST_OFF_DB_MAP_ISVISGNDATPT_FN,
    DST_OFF_DIRTY_NV_VEC_REALLOC,
    DST_OFF_DB_TRANSFORM_SETSCALE_FN,
    DST_OFF_DB_TRANSFORM_SETFACED_FN,
    DST_OFF_DB_PHYSICS_SETMASS_FN,
    DST_OFF_DB_PHYSICS_SETCGROUP_FN,
    DST_OFF_DB_PHYSICS_SETFRIC_FN,
    DST_OFF_DB_PHYSICS_SETREST_FN,
    DST_OFF_DB_PHYSICS_SETDAMP_FN,
    DST_OFF_DB_ANIM_PLAYANIM_FN,
    DST_OFF_DB_ANIM_SETBUILD_FN,
    DST_OFF_DB_ANIM_SETBANK_FN,
    DST_OFF_DB_ANIM_SETLAYER_FN,
    DST_OFF_DB_ANIM_PUSHANIM_FN,
    DST_OFF_DB_ANIM_PAUSERES_FN,
    DST_OFF_DB_ANIM_SETPERCENT_FN,
    DST_OFF_DB_ANIM_SETTIME_FN,
    DST_OFF_DB_ANIM_SETDTMUL_FN,
    DST_OFF_DB_ANIM_OVRSYM_FN,
    DST_OFF_DB_ANIM_CLROVRSYM_FN,
    DST_OFF_DB_ANIM_SETFINOFS_FN,
    DST_OFF_DB_ANIM_SETSORTORD_FN,
    DST_OFF_DB_ANIM_SETORIENT_FN,
    DST_OFF_DB_ANIM_SETBLOOM_FN,
    DST_OFF_DB_ANIM_SETHAUNT_FN,
    DST_OFF_DB_SOUND_KILL_FN,
    DST_OFF_DB_SOUND_KILLALL_FN,
    DST_OFF_DB_SOUND_PLAY1_FN,
    DST_OFF_DB_DYNSHAD_SETSIZE_FN,
    DST_OFF_DB_LIGHT_ENABLE_FN,
    DST_OFF_DB_LIGHT_SETRADIUS_FN,
    DST_OFF_DB_LIGHT_SETFALLOFF_FN,
    DST_OFF_DB_LIGHT_SETINTENS_FN,
    DST_OFF_DB_LIGHT_SETCOLOUR_FN,
    DST_OFF_DB_MINIMAP_SETICON_FN,
  };
  static const uintptr_t helper_rvas_r8[] = {
    DST_OFF_DB_ENTITY_SETPREFAB_FN,
    DST_OFF_DB_ENTITY_SETAABB_FN,
    DST_OFF_DB_TRANSFORM_GETFROT_FN,
    DST_OFF_DB_TRANSFORM_UPDATE_FN,
    DST_OFF_DB_TRANSFORM_CLRHIST_FN,
    DST_OFF_DB_PHYSICS_GETVEL_FN,
    DST_OFF_DB_PHYSICS_SETCOLL_FN,
    DST_OFF_DB_PHYSICS_SETTEMPM0_FN,
    DST_OFF_DB_PHYSICS_CLRHIST_FN,
    DST_OFF_DB_ANIM_HIDE_FN,
    DST_OFF_DB_ANIM_SHOW_FN,
    DST_OFF_DB_ANIM_HIDESYM_FN,
    DST_OFF_DB_ANIM_SHOWSYM_FN,
    DST_OFF_DB_ANIM_SETHUE_FN,
    DST_OFF_DB_ANIM_SETSAT_FN,
    DST_OFF_DB_ANIM_SETBRIGHT_FN,
    DST_OFF_DB_ANIM_SETFRAME_FN,
    DST_OFF_DB_ANIM_CLRALLOVR_FN,
    DST_OFF_DB_LIGHT_ENCLIMOD_FN,
    DST_OFF_DB_SOUND_PLAYING_FN,
    DST_OFF_NETIDOBJ_GET_ID,
  };
  static const uintptr_t helper_rvas_r9[] = {
    DST_OFF_ANIM_SETADDCOL_FN,
    DST_OFF_ANIM_SETMULTCOL_FN,
    DST_OFF_ENT_POST_SPAWN_FN,
    DST_OFF_RM3_REFERENCE,
  };
  size_t total = sizeof(g_dst_direct_specs) / sizeof(g_dst_direct_specs[0]);
  size_t nspec = en_r8 ? (en_r9 ? total : k_direct_bridge_r8_count) : k_direct_bridge_r7_count;
  size_t i;
  int extra = 0;

  for (i = 0; i < sizeof(helper_rvas_r7) / sizeof(helper_rvas_r7[0]); i++) {
    if (!opt_verify_bytes(helper_rvas_r7[i], endbr64, 4, "direct_bridge_helper"))
      return 0;
  }
  if (en_r8) {
    for (i = 0; i < sizeof(helper_rvas_r8) / sizeof(helper_rvas_r8[0]); i++) {
      if (!opt_verify_bytes(helper_rvas_r8[i], endbr64, 4, "direct_bridge_helper_r8"))
        return 0;
    }
  }
  if (en_r9) {
    for (i = 0; i < sizeof(helper_rvas_r9) / sizeof(helper_rvas_r9[0]); i++) {
      if (!opt_verify_bytes(helper_rvas_r9[i], endbr64, 4, "direct_bridge_helper_r9"))
        return 0;
    }
#if SJ_DIRECT_MAX_NATIVE_ARGS >= 5
    extra += 2; /* Native 5-arg AnimState SetAddColour / SetMultColour */
#endif
  }

  for (i = 0; i < nspec; i++) {
    const SjDirectSpec *s = &g_dst_direct_specs[i];
    const char *cn_str = *(const char *const *)(g_opt_pie + s->cn_rva);
    const char *reg_name = *(const char *const *)(g_opt_pie + s->reg_rva);
    uintptr_t reg_mfunc = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 8);
    uintptr_t reg_adj = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 16);
    uintptr_t exp_mfunc = s->mfunc_is_rva ? (g_opt_pie + s->expected_mfunc) : s->expected_mfunc;

    if (!opt_verify_bytes(s->thunk_rva, endbr64, 4, s->class_name))
      return 0;
    if (!cn_str || strcmp(cn_str, s->class_name) != 0)
      return 0;
    if (!reg_name || strcmp(reg_name, s->method_name) != 0)
      return 0;
    if (reg_mfunc != exp_mfunc || reg_adj != 0)
      return 0;
  }

  /* Opt 50A: Independently verify AnimState:SetRayTestOnBB (0x526160 -> 0xd04d0 -> 0xb5260). */
  g_direct_bridge_r11_raytest_ok = 0;
  if (g_opt_spawn_c_direct) {
    const char *cn_str = *(const char *const *)(g_opt_pie + DST_OFF_DB_ANIM_CN);
    const char *reg_name = *(const char *const *)(g_opt_pie + DST_OFF_DB_ANIM_SETRAYTEST);
    uintptr_t reg_mfunc = *(const uintptr_t *)(g_opt_pie + DST_OFF_DB_ANIM_SETRAYTEST + 8);
    uintptr_t reg_adj = *(const uintptr_t *)(g_opt_pie + DST_OFF_DB_ANIM_SETRAYTEST + 16);
    if (opt_verify_bytes(DST_OFF_DB_ANIM_THUNK, endbr64, 4, "AnimState") &&
        opt_verify_bytes(DST_OFF_DB_ANIM_SETRAYTEST_FN, endbr64, 4, "SetRayTestOnBB") &&
        cn_str && strcmp(cn_str, "AnimState") == 0 &&
        reg_name && strcmp(reg_name, "SetRayTestOnBB") == 0 &&
        reg_mfunc == (g_opt_pie + DST_OFF_DB_ANIM_SETRAYTEST_M) &&
        reg_adj == 0) {
      g_direct_bridge_r11_raytest_ok = 1;
      extra += 1;
    }
  }
#ifdef STARVEJIT_HAS_DIRECT_CFUNC_R12
  if (g_opt_nv_direct_v2)
    extra += sj_verify_r12_nv_direct();
#endif

  /* Opt 60D: Independently verify Round 4 (+13 leaf intrinsics). */
  g_direct_bridge_r17_ok = 0;
  if (g_opt_direct_r17) {
    static const uintptr_t helper_rvas_r17[] = {
      DST_OFF_DB_TRANSFORM_LPOS_VFN,
      DST_OFF_DB_PHYSICS_SETVEL_FN,
      DST_OFF_DB_PHYSICS_SETACTIVE_FN,
      DST_OFF_DB_PHYSICS_SETSHAPE_FN,
      DST_OFF_DB_PHYSICS_SETDONTREM_FN,
      DST_OFF_DB_ENTITY_PREFABCOMP_FN,
      DST_OFF_DB_ANIM_SETSCALE_FN,
      DST_OFF_DB_ANIM_SETDEPTHWRITE_FN,
      DST_OFF_DB_ANIM_SETDEPTHTEST_FN,
      DST_OFF_DB_SOUND_SETVOL_FN,
      DST_OFF_DB_SOUND_SETMUTE_FN,
    };
    int r17_ok = 1;
    size_t nr17 = sizeof(g_dst_direct_specs_r17) / sizeof(g_dst_direct_specs_r17[0]);
    for (i = 0; i < sizeof(helper_rvas_r17) / sizeof(helper_rvas_r17[0]); i++) {
      if (!opt_verify_bytes(helper_rvas_r17[i], endbr64, 4, "direct_bridge_helper_r17")) {
        r17_ok = 0;
        break;
      }
    }
    if (r17_ok) {
      for (i = 0; i < nr17; i++) {
        const SjDirectSpec *s = &g_dst_direct_specs_r17[i];
        const char *cn_str = *(const char *const *)(g_opt_pie + s->cn_rva);
        const char *reg_name = *(const char *const *)(g_opt_pie + s->reg_rva);
        uintptr_t reg_mfunc = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 8);
        uintptr_t reg_adj = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 16);
        uintptr_t exp_mfunc = s->mfunc_is_rva ? (g_opt_pie + s->expected_mfunc) : s->expected_mfunc;
        if (!opt_verify_bytes(s->thunk_rva, endbr64, 4, s->class_name) ||
            !cn_str || strcmp(cn_str, s->class_name) != 0 ||
            !reg_name || strcmp(reg_name, s->method_name) != 0 ||
            reg_mfunc != exp_mfunc || reg_adj != 0) {
          r17_ok = 0;
          break;
        }
      }
    }
    if (r17_ok) {
      g_direct_bridge_r17_ok = 1;
      extra += (int)nr17;
    }
  }

  /* Opt 61B: Independently verify Round 18 (+15 verified zero-Lua-reentry leaves). */
  g_direct_bridge_r18_ok = 0;
  if (g_opt_direct_r18) {
    static const uintptr_t helper_rvas_r18[] = {
      DST_OFF_DB_NETWORK_GETAGE_FN,
      DST_OFF_DB_ANIM_SETBANKPLAY_FN,
      DST_OFF_DB_ANIM_GETCURLEN_FN,
      DST_OFF_DB_ANIM_GETCURTIME_FN,
      DST_OFF_DB_ANIM_SETLIGHTOVR_FN,
      DST_OFF_DB_ANIM_SETFLOATP_FN,
      DST_OFF_DB_ANIM_ADDOVRBLD_FN,
      DST_OFF_DB_ANIM_CLROVRBLD_FN,
      DST_OFF_DB_ANIM_ANIMPAUSED_FN,
      DST_OFF_DB_MINIMAP_SETEN_FN,
      DST_OFF_DB_ENTITY_PREFABCOMP_FN,
      DST_OFF_DB_PHYSICS_SETSHAPE_FN,
    };
    static const uint8_t p_pc_noop[5] = { 0xf3,0x0f,0x1e,0xfa, 0xc3 };
    int r18_ok = opt_verify_bytes(DST_OFF_COMP_PREFABCOMP_NOOP, p_pc_noop,
                                  sizeof(p_pc_noop), "comp_prefabcomp_noop");
    size_t nr18 = sizeof(g_dst_direct_specs_r18) / sizeof(g_dst_direct_specs_r18[0]);
    for (i = 0; r18_ok && i < sizeof(helper_rvas_r18) / sizeof(helper_rvas_r18[0]); i++) {
      if (!opt_verify_bytes(helper_rvas_r18[i], endbr64, 4, "direct_bridge_helper_r18")) {
        r18_ok = 0;
        break;
      }
    }
    if (r18_ok) {
      for (i = 0; i < nr18; i++) {
        const SjDirectSpec *s = &g_dst_direct_specs_r18[i];
        const char *cn_str = *(const char *const *)(g_opt_pie + s->cn_rva);
        const char *reg_name = *(const char *const *)(g_opt_pie + s->reg_rva);
        uintptr_t reg_mfunc = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 8);
        uintptr_t reg_adj = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 16);
        uintptr_t exp_mfunc = s->mfunc_is_rva ? (g_opt_pie + s->expected_mfunc) : s->expected_mfunc;
        if (!opt_verify_bytes(s->thunk_rva, endbr64, 4, s->class_name) ||
            !cn_str || strcmp(cn_str, s->class_name) != 0 ||
            !reg_name || strcmp(reg_name, s->method_name) != 0 ||
            reg_mfunc != exp_mfunc || reg_adj != 0) {
          r18_ok = 0;
          break;
        }
      }
    }
    if (r18_ok) {
      g_direct_bridge_r18_ok = 1;
      extra += (int)nr18;
    }
  }

  /* Opt 62B-2: Independently verify Round 19 (+3 pure inline TheSim reads). */
  g_direct_bridge_r19_ok = 0;
  if (g_opt_direct_r19) {
    int r19_ok = 1;
    size_t nr19 = sizeof(g_dst_direct_specs_r19) / sizeof(g_dst_direct_specs_r19[0]);
    for (i = 0; i < nr19; i++) {
      const SjDirectSpec *s = &g_dst_direct_specs_r19[i];
      const char *cn_str = *(const char *const *)(g_opt_pie + s->cn_rva);
      const char *reg_name = *(const char *const *)(g_opt_pie + s->reg_rva);
      uintptr_t reg_mfunc = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 8);
      uintptr_t reg_adj = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 16);
      uintptr_t exp_mfunc = s->mfunc_is_rva ? (g_opt_pie + s->expected_mfunc) : s->expected_mfunc;
      if (!opt_verify_bytes(s->thunk_rva, endbr64, 4, s->class_name) ||
          !cn_str || strcmp(cn_str, s->class_name) != 0 ||
          !reg_name || strcmp(reg_name, s->method_name) != 0 ||
          reg_mfunc != exp_mfunc || reg_adj != 0) {
        r19_ok = 0;
        break;
      }
    }
    if (r19_ok) {
      g_direct_bridge_r19_ok = 1;
      extra += (int)nr19;
    }
  }

  /* Opt 63C: Independently verify Round 20 (+7 zero-Lua-reentry leaves). */
  g_direct_bridge_r20_ok = 0;
  if (g_opt_direct_r20) {
    int r20_ok = 1;
    if (!opt_verify_bytes(DST_OFF_DB_ANIM_BUILDHASSYM_FN, endbr64, 4, "r20_buildhas_fn") ||
        !opt_verify_bytes(DST_OFF_DB_ANIM_SETDEPTHBIAS_FN, endbr64, 4, "r20_depthbias_fn") ||
        !opt_verify_bytes(DST_OFF_DB_ANIM_GETSORTORDER_DEF, endbr64, 4, "r20_sortord_def") ||
        !opt_verify_bytes(DST_OFF_DB_ANIM_USEPTFILT_FN, endbr64, 4, "r20_ptfilt_fn") ||
        !opt_verify_bytes(DST_OFF_DB_ANIM_GETNUMFRAMES_FN, endbr64, 4, "r20_numframes_fn") ||
        !opt_verify_bytes(DST_OFF_DB_ANIM_GETCURFRAME_FN, endbr64, 4, "r20_curframe_fn")) {
      r20_ok = 0;
    } else {
      size_t nr20 = sizeof(g_dst_direct_specs_r20) / sizeof(g_dst_direct_specs_r20[0]);
      for (i = 0; i < nr20; i++) {
        const SjDirectSpec *s = &g_dst_direct_specs_r20[i];
        const char *cn_str = *(const char *const *)(g_opt_pie + s->cn_rva);
        const char *reg_name = *(const char *const *)(g_opt_pie + s->reg_rva);
        uintptr_t reg_mfunc = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 8);
        uintptr_t reg_adj = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 16);
        uintptr_t exp_mfunc = s->mfunc_is_rva ? (g_opt_pie + s->expected_mfunc) : s->expected_mfunc;
        if (!opt_verify_bytes(s->thunk_rva, endbr64, 4, s->class_name) ||
            !cn_str || strcmp(cn_str, s->class_name) != 0 ||
            !reg_name || strcmp(reg_name, s->method_name) != 0 ||
            reg_mfunc != exp_mfunc || reg_adj != 0) {
          r20_ok = 0;
          break;
        }
      }
      if (r20_ok) {
        g_direct_bridge_r20_ok = 1;
        extra += (int)nr20;
      }
    }
  }

  /* Opt 64C: Independently verify Round 21 (+10 zero-Lua-reentry leaves). */
  g_direct_bridge_r21_ok = 0;
  if (g_opt_direct_r21) {
    int r21_ok = 1;
    if (!opt_verify_bytes(DST_OFF_DB_MAP_GETTILE_FN, endbr64, 4, "r21_map_gettile_fn")) {
      r21_ok = 0;
    } else {
      size_t nr21 = sizeof(g_dst_direct_specs_r21) / sizeof(g_dst_direct_specs_r21[0]);
      for (i = 0; i < nr21; i++) {
        const SjDirectSpec *s = &g_dst_direct_specs_r21[i];
        const char *cn_str = *(const char *const *)(g_opt_pie + s->cn_rva);
        const char *reg_name = *(const char *const *)(g_opt_pie + s->reg_rva);
        uintptr_t reg_mfunc = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 8);
        uintptr_t reg_adj = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 16);
        uintptr_t exp_mfunc = s->mfunc_is_rva ? (g_opt_pie + s->expected_mfunc) : s->expected_mfunc;
        if (!opt_verify_bytes(s->thunk_rva, endbr64, 4, s->class_name) ||
            !cn_str || strcmp(cn_str, s->class_name) != 0 ||
            !reg_name || strcmp(reg_name, s->method_name) != 0 ||
            reg_mfunc != exp_mfunc || reg_adj != 0) {
          r21_ok = 0;
          break;
        }
      }
      if (r21_ok) {
        g_direct_bridge_r21_ok = 1;
        extra += (int)nr21;
      }
    }
  }

  /* Opt 67D: Independently verify Round 24 (+15 zero-Lua-reentry leaves). */
  g_direct_bridge_r24_ok = 0;
  if (g_opt_direct_r24) {
    static const uintptr_t r24_helpers[] = {
      DST_OFF_DB_LW_GETTIMEINLIGHT_FN,
      DST_OFF_DB_LW_GETTIMEINDARK_FN,
      DST_OFF_DB_LW_SETLIGHTTHRESH_FN,
      DST_OFF_DB_LW_SETDARKTHRESH_FN,
      DST_OFF_DB_LW_SETMINLIGHTTHRESH_FN,
      DST_OFF_DB_FOL_SETOFFSET_FN,
      DST_OFF_DB_LIGHT_SETDISSR_FN,
      DST_OFF_DB_MM_SETCANUSECACHE_FN,
      DST_OFF_DB_MM_SETISPROXY_FN,
      DST_OFF_DB_SND_OVERVOLMULT_FN
    };
    int r24_ok = 1;
    for (i = 0; i < sizeof(r24_helpers) / sizeof(r24_helpers[0]); i++) {
      if (!opt_verify_bytes(r24_helpers[i], endbr64, 4, "r24_helper_fn")) {
        r24_ok = 0;
        break;
      }
    }
    if (r24_ok) {
      size_t nr24 = sizeof(g_dst_direct_specs_r24) / sizeof(g_dst_direct_specs_r24[0]);
      for (i = 0; i < nr24; i++) {
        const SjDirectSpec *s = &g_dst_direct_specs_r24[i];
        const char *cn_str = *(const char *const *)(g_opt_pie + s->cn_rva);
        const char *reg_name = *(const char *const *)(g_opt_pie + s->reg_rva);
        uintptr_t reg_mfunc = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 8);
        uintptr_t reg_adj = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 16);
        uintptr_t exp_mfunc = s->mfunc_is_rva ? (g_opt_pie + s->expected_mfunc) : s->expected_mfunc;
        if (!opt_verify_bytes(s->thunk_rva, endbr64, 4, s->class_name) ||
            !cn_str || strcmp(cn_str, s->class_name) != 0 ||
            !reg_name || strcmp(reg_name, s->method_name) != 0 ||
            reg_mfunc != exp_mfunc || reg_adj != 0) {
          r24_ok = 0;
          break;
        }
      }
      if (r24_ok) {
        g_direct_bridge_r24_ok = 1;
        extra += (int)nr24;
      }
    }
  }

  /* Opt 68D: Independently verify Round 25 (+14 zero-Lua-reentry leaves). */
  g_direct_bridge_r25_ok = 0;
  if (g_opt_direct_r25) {
    static const uintptr_t r25_helpers[] = {
      DST_OFF_DB_ANIM_OVRSHADE_FN,
      DST_OFF_DB_ANIM_SETEROSION_FN,
      DST_OFF_DB_ANIM_MKFACEDIRTY_FN,
      DST_OFF_DB_ANIM_SETHATOFF_FN
    };
    int r25_ok = 1;
    for (i = 0; i < sizeof(r25_helpers) / sizeof(r25_helpers[0]); i++) {
      if (!opt_verify_bytes(r25_helpers[i], endbr64, 4, "r25_helper_fn")) {
        r25_ok = 0;
        break;
      }
    }
    if (r25_ok) {
      size_t nr25 = sizeof(g_dst_direct_specs_r25) / sizeof(g_dst_direct_specs_r25[0]);
      for (i = 0; i < nr25; i++) {
        const SjDirectSpec *s = &g_dst_direct_specs_r25[i];
        const char *cn_str = *(const char *const *)(g_opt_pie + s->cn_rva);
        const char *reg_name = *(const char *const *)(g_opt_pie + s->reg_rva);
        uintptr_t reg_mfunc = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 8);
        uintptr_t reg_adj = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 16);
        uintptr_t exp_mfunc = s->mfunc_is_rva ? (g_opt_pie + s->expected_mfunc) : s->expected_mfunc;
        if (!opt_verify_bytes(s->thunk_rva, endbr64, 4, s->class_name) ||
            !cn_str || strcmp(cn_str, s->class_name) != 0 ||
            !reg_name || strcmp(reg_name, s->method_name) != 0 ||
            reg_mfunc != exp_mfunc || reg_adj != 0) {
          r25_ok = 0;
          break;
        }
      }
      if (r25_ok) {
        g_direct_bridge_r25_ok = 1;
        extra += (int)nr25;
      }
    }
  }

  /* Opt 69A: Independently verify Round 26 (+6 new leaves + PlayAnimation upgrade). */
  g_direct_bridge_r26_ok = 0;
  if (g_opt_direct_r26) {
    static const uintptr_t r26_helpers[] = {
      DST_OFF_DB_ANIM_PLAYANIM_FN,
      DST_OFF_DB_GCREEP_ONCREEP_FN,
      DST_OFF_DB_ROADMGR_ISONROAD_FN,
      DST_OFF_DB_PF_GETSTATUS_FN,
      DST_OFF_DB_PF_KILLSEARCH_FN
    };
    int r26_ok = 1;
    for (i = 0; i < sizeof(r26_helpers) / sizeof(r26_helpers[0]); i++) {
      if (!opt_verify_bytes(r26_helpers[i], endbr64, 4, "r26_helper_fn")) {
        r26_ok = 0;
        break;
      }
    }
    if (r26_ok) {
      size_t nr26 = sizeof(g_dst_direct_specs_r26) / sizeof(g_dst_direct_specs_r26[0]);
      for (i = 0; i < nr26; i++) {
        const SjDirectSpec *s = &g_dst_direct_specs_r26[i];
        const char *cn_str = *(const char *const *)(g_opt_pie + s->cn_rva);
        const char *reg_name = *(const char *const *)(g_opt_pie + s->reg_rva);
        uintptr_t reg_mfunc = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 8);
        uintptr_t reg_adj = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 16);
        uintptr_t exp_mfunc = s->mfunc_is_rva ? (g_opt_pie + s->expected_mfunc) : s->expected_mfunc;
        if (!opt_verify_bytes(s->thunk_rva, endbr64, 4, s->class_name) ||
            !cn_str || strcmp(cn_str, s->class_name) != 0 ||
            !reg_name || strcmp(reg_name, s->method_name) != 0 ||
            reg_mfunc != exp_mfunc || reg_adj != 0) {
          r26_ok = 0;
          break;
        }
      }
      if (r26_ok) {
        g_direct_bridge_r26_ok = 1;
        extra += (int)nr26;
      }
    }
  }

  /* Opt 70E: Independently verify Round 27 (+4 new leaves + PlaySound/SetRayTestOnBB upgrades). */
  g_direct_bridge_r27_ok = 0;
  if (g_opt_direct_r27) {
    static const uintptr_t r27_helpers[] = {
      DST_OFF_DB_SOUND_PLAY2_FN,
      DST_OFF_DB_SOUND_SETPARAM_FN,
      DST_OFF_DB_ANIM_SETCSBO_FN,
      DST_OFF_DB_ENTITY_RETIRE_FN,
      DST_OFF_ENT_SETPARENT_FN,
      DST_OFF_HASHED_STR_CTOR
    };
    int r27_ok = 1;
    for (i = 0; i < sizeof(r27_helpers) / sizeof(r27_helpers[0]); i++) {
      if (!opt_verify_bytes(r27_helpers[i], endbr64, 4, "r27_helper_fn")) {
        r27_ok = 0;
        break;
      }
    }
    if (r27_ok) {
      size_t nr27 = sizeof(g_dst_direct_specs_r27) / sizeof(g_dst_direct_specs_r27[0]);
      for (i = 0; i < nr27; i++) {
        const SjDirectSpec *s = &g_dst_direct_specs_r27[i];
        const char *cn_str = *(const char *const *)(g_opt_pie + s->cn_rva);
        const char *reg_name = *(const char *const *)(g_opt_pie + s->reg_rva);
        uintptr_t reg_mfunc = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 8);
        uintptr_t reg_adj = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 16);
        uintptr_t exp_mfunc = s->mfunc_is_rva ? (g_opt_pie + s->expected_mfunc) : s->expected_mfunc;
        if (!opt_verify_bytes(s->thunk_rva, endbr64, 4, s->class_name) ||
            !cn_str || strcmp(cn_str, s->class_name) != 0 ||
            !reg_name || strcmp(reg_name, s->method_name) != 0 ||
            reg_mfunc != exp_mfunc || reg_adj != 0) {
          r27_ok = 0;
          break;
        }
      }
      if (r27_ok) {
        g_direct_bridge_r27_ok = 1;
        extra += (int)nr27;
      }
    }
  }

  /* Opt 71F-2: Independently verify Round 28 (+2 net_entity nil leaves). */
  g_direct_bridge_r28_ok = 0;
  if (g_opt_misc_r28 && g_opt_netvar_on) {
    int r28_ok = opt_verify_bytes(DST_OFF_NM_GET_ENT_BY_NETID_FN, endbr64, 4, "nm_get_ent_netid");
    if (r28_ok) {
      size_t nr28 = sizeof(g_dst_direct_specs_r28) / sizeof(g_dst_direct_specs_r28[0]);
      for (i = 0; i < nr28; i++) {
        const SjDirectSpec *s = &g_dst_direct_specs_r28[i];
        const char *cn_str = *(const char *const *)(g_opt_pie + s->cn_rva);
        const char *reg_name = *(const char *const *)(g_opt_pie + s->reg_rva);
        uintptr_t reg_mfunc = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 8);
        uintptr_t reg_adj = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 16);
        uintptr_t exp_mfunc = s->mfunc_is_rva ? (g_opt_pie + s->expected_mfunc) : s->expected_mfunc;
        if (!opt_verify_bytes(s->thunk_rva, endbr64, 4, s->class_name) ||
            !cn_str || strcmp(cn_str, s->class_name) != 0 ||
            !reg_name || strcmp(reg_name, s->method_name) != 0 ||
            reg_mfunc != exp_mfunc || reg_adj != 0) {
          r28_ok = 0;
          break;
        }
      }
      if (r28_ok) {
        g_direct_bridge_r28_ok = 1;
        extra += (int)nr28;
      }
    }
  }
#ifdef STARVEJIT_HAS_R28_BRIDGE_HELPERS
  if (g_opt_r28_71a)
    extra += sj_verify_r28_71a_direct();
#endif
#ifdef STARVEJIT_HAS_DIRECT_TAB_RET
  extra += sj_verify_findents_direct();
#endif

  /* Opt 73E: Independently verify Round 30 (+8 pure leaves: 257 -> 265). */
  g_direct_bridge_r30_ok = 0;
  if (g_opt_direct_r30) {
    static const uintptr_t r30_helpers[] = {
      DST_OFF_DB_MAP_GETTILECENTER_FN,
      DST_OFF_DB_MAP_ISNOTVALGND_FN,
      DST_OFF_DB_MAP_GETNODEID_FN,
      DST_OFF_DB_PF_POS2CELL_FN,
      DST_OFF_DB_PF_HASHOPPABLE_FN,
      DST_OFF_DB_PF_HASWALL_FN,
      DST_OFF_DB_ENT_CANPREDICTMVMT_FN,
      DST_OFF_DB_ENT_FLUSHLOCALNV_FN
    };
    int r30_ok = 1;
    for (i = 0; i < sizeof(r30_helpers) / sizeof(r30_helpers[0]); i++) {
      if (!opt_verify_bytes(r30_helpers[i], endbr64, 4, "r30_helper_fn")) {
        r30_ok = 0;
        break;
      }
    }
    if (r30_ok) {
      size_t nr30 = sizeof(g_dst_direct_specs_r30) / sizeof(g_dst_direct_specs_r30[0]);
      for (i = 0; i < nr30; i++) {
        const SjDirectSpec *s = &g_dst_direct_specs_r30[i];
        const char *cn_str = *(const char *const *)(g_opt_pie + s->cn_rva);
        const char *reg_name = *(const char *const *)(g_opt_pie + s->reg_rva);
        uintptr_t reg_mfunc = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 8);
        uintptr_t reg_adj = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 16);
        uintptr_t exp_mfunc = s->mfunc_is_rva ? (g_opt_pie + s->expected_mfunc) : s->expected_mfunc;
        if (!opt_verify_bytes(s->thunk_rva, endbr64, 4, s->class_name) ||
            !cn_str || strcmp(cn_str, s->class_name) != 0 ||
            !reg_name || strcmp(reg_name, s->method_name) != 0 ||
            reg_mfunc != exp_mfunc || reg_adj != 0) {
          r30_ok = 0;
          break;
        }
      }
      if (r30_ok) {
        g_direct_bridge_r30_ok = 1;
        extra += (int)nr30;
      }
    }
  }

  /* Opt 74E-1: Independently verify Round 33 (+2 SJ_DRET_NUM2 pure leaves: 265 -> 267). */
  g_direct_bridge_r33_ok = 0;
#ifdef STARVEJIT_HAS_R32_BRIDGE_HELPERS
  if (g_opt_opt74e_r33) {
    static const uintptr_t r33_helpers[] = {
      DST_OFF_MAP_GETTILECOORDS_FN,
      DST_OFF_MAP_GETTILEXY_FN
    };
    int r33_ok = 1;
    for (i = 0; i < sizeof(r33_helpers) / sizeof(r33_helpers[0]); i++) {
      if (!opt_verify_bytes(r33_helpers[i], endbr64, 4, "r33_helper_fn")) {
        r33_ok = 0;
        break;
      }
    }
    if (r33_ok) {
      size_t nr33 = sizeof(g_dst_direct_specs_r33) / sizeof(g_dst_direct_specs_r33[0]);
      for (i = 0; i < nr33; i++) {
        const SjDirectSpec *s = &g_dst_direct_specs_r33[i];
        const char *cn_str = *(const char *const *)(g_opt_pie + s->cn_rva);
        const char *reg_name = *(const char *const *)(g_opt_pie + s->reg_rva);
        uintptr_t reg_mfunc = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 8);
        uintptr_t reg_adj = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 16);
        uintptr_t exp_mfunc = s->mfunc_is_rva ? (g_opt_pie + s->expected_mfunc) : s->expected_mfunc;
        if (!opt_verify_bytes(s->thunk_rva, endbr64, 4, s->class_name) ||
            !cn_str || strcmp(cn_str, s->class_name) != 0 ||
            !reg_name || strcmp(reg_name, s->method_name) != 0 ||
            reg_mfunc != exp_mfunc || reg_adj != 0) {
          r33_ok = 0;
          break;
        }
      }
      if (r33_ok) {
        g_direct_bridge_r33_ok = 1;
        extra += (int)nr33;
      }
    }
  }

  /* Opt 75D-1: Independently verify Wave 12 (+4 new leaves: 267 -> 271). */
  g_direct_bridge_r34_ok = 0;
  if (g_opt_opt75d_r34) {
    static const uintptr_t r34_helpers[] = {
      DST_OFF_DB_PF_GETPATHTILEIDX_FN,
      DST_OFF_DB_PHYS_SETLOCALCMASK_FN
    };
    int r34_ok = 1;
    for (i = 0; i < sizeof(r34_helpers) / sizeof(r34_helpers[0]); i++) {
      if (!opt_verify_bytes(r34_helpers[i], endbr64, 4, "r34_helper_fn")) {
        r34_ok = 0;
        break;
      }
    }
    if (r34_ok) {
      size_t nr34 = sizeof(g_dst_direct_specs_r34) / sizeof(g_dst_direct_specs_r34[0]);
      for (i = 0; i < nr34; i++) {
        const SjDirectSpec *s = &g_dst_direct_specs_r34[i];
        const char *cn_str = *(const char *const *)(g_opt_pie + s->cn_rva);
        const char *reg_name = *(const char *const *)(g_opt_pie + s->reg_rva);
        uintptr_t reg_mfunc = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 8);
        uintptr_t reg_adj = *(const uintptr_t *)(g_opt_pie + s->reg_rva + 16);
        uintptr_t exp_mfunc = s->mfunc_is_rva ? (g_opt_pie + s->expected_mfunc) : s->expected_mfunc;
        if (!opt_verify_bytes(s->thunk_rva, endbr64, 4, s->class_name) ||
            !cn_str || strcmp(cn_str, s->class_name) != 0 ||
            !reg_name || strcmp(reg_name, s->method_name) != 0 ||
            reg_mfunc != exp_mfunc || reg_adj != 0) {
          r34_ok = 0;
          break;
        }
      }
      if (r34_ok) {
        g_direct_bridge_r34_ok = 1;
        extra += (int)nr34;
      }
    }
  }
#endif
  return (int)nspec + extra;
}

int sj_dst_opt_linux_register_direct(struct lua_State *L)
{
  size_t total = sizeof(g_dst_direct_specs) / sizeof(g_dst_direct_specs[0]);
  size_t nspec = g_direct_bridge_r8_on
      ? (g_direct_bridge_r9_on ? total : k_direct_bridge_r8_count)
      : k_direct_bridge_r7_count;
  size_t i;
  int reg_ok = 0;
  if (!L || !g_opt_pie || !g_direct_bridge_ready)
    return 0;

  for (i = 0; i < nspec; i++) {
    const SjDirectSpec *s = &g_dst_direct_specs[i];
    SJDirectCFuncDesc d;
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = (lua_CFunction)(g_opt_pie + s->thunk_rva);
    d.match_uv0_lud = 1;
    d.expected_uv0_lud = (void *)(g_opt_pie + s->reg_rva);
    d.native_fn = s->native_fn;
    d.nlua_args = s->nlua_args;
    d.nnative_args = s->nnative_args;
    memcpy(d.arg_kinds, s->arg_kinds, sizeof(d.arg_kinds));
    d.ret_kind = s->ret_kind;
    d.flags = s->flags;
    d.ud_mt_name = s->class_name;
    d.min_ud_len = 24u;
    d.tag_ofs = 8u;
    d.this_ofs = 0u;
    d.expected_tag = (void *)(g_opt_pie + s->cn_rva);
    d.str_hash_fn = s->str_hash_fn;
    /* Opt 50B: Upgrade AnimState:Show to pure-GPR NOFPRCLOBBER SJ_DARG_STR_HASH leaf. */
    if (g_opt_spawn_c_direct && s->reg_rva == DST_OFF_DB_ANIM_SHOW) {
      d.native_fn = (void *)sj_dir_anim_show_fast;
      d.arg_kinds[1] = SJ_DARG_STR_HASH;
      d.flags = SJ_DCALL_NOFPRCLOBBER;
      d.str_hash_fn = sj_dst_string_hash;
    }
    /* Opt 69A: Upgrade AnimState:PlayAnimation to native 2..3-arg (self, anim_str [, loop_bool]). */
    if (g_opt_direct_r26 && g_direct_bridge_r26_ok &&
        s->reg_rva == DST_OFF_DB_ANIM_PLAYANIM) {
      d.native_fn = (void *)sj_dir_anim_play_anim_r26;
      d.min_lua_args = 2;
      d.nlua_args = 3;
      d.nnative_args = 3;
      d.arg_kinds[0] = SJ_DARG_SELF_THIS;
      d.arg_kinds[1] = SJ_DARG_STR_PTR;
      d.arg_kinds[2] = SJ_DARG_BOOL;
      d.str_hash_fn = NULL;
    }
    /* Opt 70E: Upgrade SoundEmitter:PlaySound to native 2..3-arg (self, ev_str [, name_str]). */
    if (g_opt_direct_r27 && g_direct_bridge_r27_ok &&
        s->reg_rva == DST_OFF_DB_SOUND_PLAY) {
      d.native_fn = (void *)sj_dir_sound_play_r27;
      d.min_lua_args = 2;
      d.nlua_args = 3;
      d.nnative_args = 3;
      d.arg_kinds[0] = SJ_DARG_SELF_THIS;
      d.arg_kinds[1] = SJ_DARG_STR_PTR;
      d.arg_kinds[2] = SJ_DARG_OPT_STR_PTR;
      d.str_hash_fn = NULL;
    }
    if (starvejit_register_direct_cfunc(L, &d) == 0)
      reg_ok++;
  }

  /* Opt 50A + Opt 70E: Register AnimState:SetRayTestOnBB pure-GPR NOFPRCLOBBER leaf. */
  if (g_opt_spawn_c_direct && g_direct_bridge_r11_raytest_ok) {
    SJDirectCFuncDesc d;
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = (lua_CFunction)(g_opt_pie + DST_OFF_DB_ANIM_THUNK);
    d.match_uv0_lud = 1;
    d.expected_uv0_lud = (void *)(g_opt_pie + DST_OFF_DB_ANIM_SETRAYTEST);
    d.native_fn = (void *)sj_dir_anim_set_ray_test_on_bb;
    d.nlua_args = 2;
    d.nnative_args = 2;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS;
    d.arg_kinds[1] = g_opt_direct_r27 ? SJ_DARG_BOOL : SJ_DARG_STRICT_BOOL;
    d.ret_kind = SJ_DRET_VOID;
    d.flags = SJ_DCALL_NOFPRCLOBBER;
    d.ud_mt_name = "AnimState";
    d.min_ud_len = 24u;
    d.tag_ofs = 8u;
    d.this_ofs = 0u;
    d.expected_tag = (void *)(g_opt_pie + DST_OFF_DB_ANIM_CN);
    if (starvejit_register_direct_cfunc(L, &d) == 0)
      reg_ok++;
  }

#if SJ_DIRECT_MAX_NATIVE_ARGS >= 5
  if (g_direct_bridge_r9_on) {
    SJDirectCFuncDesc d;
    /* Native 5-arg AnimState:SetAddColour & SetMultColour when VM supports >=5 args. */
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = (lua_CFunction)(g_opt_pie + DST_OFF_DB_ANIM_THUNK);
    d.match_uv0_lud = 1;
    d.expected_uv0_lud = (void *)(g_opt_pie + DST_OFF_DB_ANIM_SETADDCOL);
    d.native_fn = (void *)sj_dir_anim_set_add_colour5;
    d.nlua_args = 5; d.nnative_args = 5;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS;
    d.arg_kinds[1] = SJ_DARG_NUM;
    d.arg_kinds[2] = SJ_DARG_NUM;
    d.arg_kinds[3] = SJ_DARG_NUM;
    d.arg_kinds[4] = SJ_DARG_NUM;
    d.ret_kind = SJ_DRET_VOID;
    d.ud_mt_name = "AnimState"; d.min_ud_len = 24u; d.tag_ofs = 8u; d.this_ofs = 0u;
    d.expected_tag = (void *)(g_opt_pie + DST_OFF_DB_ANIM_CN);
    if (starvejit_register_direct_cfunc(L, &d) == 0) reg_ok++;

    d.expected_uv0_lud = (void *)(g_opt_pie + DST_OFF_DB_ANIM_SETMULTCOL);
    d.native_fn = (void *)sj_dir_anim_set_mult_colour5;
    if (starvejit_register_direct_cfunc(L, &d) == 0) reg_ok++;
  }
#endif

#ifdef STARVEJIT_HAS_DIRECT_CFUNC_R12
  if (g_opt_nv_direct_v2)
    reg_ok += sj_register_r12_nv_direct(L);
#endif

  /* Opt 60D: Register Round 4 (+13 verified leaf intrinsics). */
  if (g_opt_direct_r17 && g_direct_bridge_r17_ok) {
    size_t nr17 = sizeof(g_dst_direct_specs_r17) / sizeof(g_dst_direct_specs_r17[0]);
    for (i = 0; i < nr17; i++) {
      const SjDirectSpec *s = &g_dst_direct_specs_r17[i];
      SJDirectCFuncDesc d;
      memset(&d, 0, sizeof(d));
      d.lua_cfunc = (lua_CFunction)(g_opt_pie + s->thunk_rva);
      d.match_uv0_lud = 1;
      d.expected_uv0_lud = (void *)(g_opt_pie + s->reg_rva);
      d.native_fn = s->native_fn;
      d.nlua_args = s->nlua_args;
      d.nnative_args = s->nnative_args;
      memcpy(d.arg_kinds, s->arg_kinds, sizeof(d.arg_kinds));
      d.ret_kind = s->ret_kind;
      d.flags = s->flags;
      d.ud_mt_name = s->class_name;
      d.min_ud_len = 24u;
      d.tag_ofs = 8u;
      d.this_ofs = 0u;
      d.expected_tag = (void *)(g_opt_pie + s->cn_rva);
      d.str_hash_fn = s->str_hash_fn;
      if (starvejit_register_direct_cfunc(L, &d) == 0)
        reg_ok++;
    }
  }

  /* Opt 61B: Register Round 18 (+15 verified zero-Lua-reentry leaves). */
  if (g_opt_direct_r18 && g_direct_bridge_r18_ok) {
    size_t nr18 = sizeof(g_dst_direct_specs_r18) / sizeof(g_dst_direct_specs_r18[0]);
    for (i = 0; i < nr18; i++) {
      const SjDirectSpec *s = &g_dst_direct_specs_r18[i];
      SJDirectCFuncDesc d;
      memset(&d, 0, sizeof(d));
      d.lua_cfunc = (lua_CFunction)(g_opt_pie + s->thunk_rva);
      d.match_uv0_lud = 1;
      d.expected_uv0_lud = (void *)(g_opt_pie + s->reg_rva);
      d.native_fn = s->native_fn;
      d.nlua_args = s->nlua_args;
      d.nnative_args = s->nnative_args;
      memcpy(d.arg_kinds, s->arg_kinds, sizeof(d.arg_kinds));
      d.ret_kind = s->ret_kind;
      d.flags = s->flags;
      d.ud_mt_name = s->class_name;
      d.min_ud_len = 24u;
      d.tag_ofs = 8u;
      d.this_ofs = 0u;
      d.expected_tag = (void *)(g_opt_pie + s->cn_rva);
      d.str_hash_fn = s->str_hash_fn;
      if (starvejit_register_direct_cfunc(L, &d) == 0)
        reg_ok++;
    }
  }

  /* Opt 62B-2: Register Round 19 (+3 pure inline TheSim reads). */
  if (g_opt_direct_r19 && g_direct_bridge_r19_ok) {
    size_t nr19 = sizeof(g_dst_direct_specs_r19) / sizeof(g_dst_direct_specs_r19[0]);
    for (i = 0; i < nr19; i++) {
      const SjDirectSpec *s = &g_dst_direct_specs_r19[i];
      SJDirectCFuncDesc d;
      memset(&d, 0, sizeof(d));
      d.lua_cfunc = (lua_CFunction)(g_opt_pie + s->thunk_rva);
      d.match_uv0_lud = 1;
      d.expected_uv0_lud = (void *)(g_opt_pie + s->reg_rva);
      d.native_fn = s->native_fn;
      d.nlua_args = s->nlua_args;
      d.nnative_args = s->nnative_args;
      memcpy(d.arg_kinds, s->arg_kinds, sizeof(d.arg_kinds));
      d.ret_kind = s->ret_kind;
      d.flags = s->flags;
      d.ud_mt_name = s->class_name;
      d.min_ud_len = 24u;
      d.tag_ofs = 8u;
      d.this_ofs = 0u;
      d.expected_tag = (void *)(g_opt_pie + s->cn_rva);
      d.str_hash_fn = s->str_hash_fn;
      if (starvejit_register_direct_cfunc(L, &d) == 0)
        reg_ok++;
    }
  }

  /* Opt 63C: Register Round 20 (+7 verified zero-Lua-reentry leaves). */
  if (g_opt_direct_r20 && g_direct_bridge_r20_ok) {
    size_t nr20 = sizeof(g_dst_direct_specs_r20) / sizeof(g_dst_direct_specs_r20[0]);
    for (i = 0; i < nr20; i++) {
      const SjDirectSpec *s = &g_dst_direct_specs_r20[i];
      SJDirectCFuncDesc d;
      memset(&d, 0, sizeof(d));
      d.lua_cfunc = (lua_CFunction)(g_opt_pie + s->thunk_rva);
      d.match_uv0_lud = 1;
      d.expected_uv0_lud = (void *)(g_opt_pie + s->reg_rva);
      d.native_fn = s->native_fn;
      d.nlua_args = s->nlua_args;
      d.nnative_args = s->nnative_args;
      memcpy(d.arg_kinds, s->arg_kinds, sizeof(d.arg_kinds));
      d.ret_kind = s->ret_kind;
      d.flags = s->flags;
      d.ud_mt_name = s->class_name;
      d.min_ud_len = 24u;
      d.tag_ofs = 8u;
      d.this_ofs = 0u;
      d.expected_tag = (void *)(g_opt_pie + s->cn_rva);
      d.str_hash_fn = s->str_hash_fn;
      if (starvejit_register_direct_cfunc(L, &d) == 0)
        reg_ok++;
    }
  }

  /* Opt 64C: Register Round 21 (+10 verified zero-Lua-reentry leaves). */
  if (g_opt_direct_r21 && g_direct_bridge_r21_ok) {
    size_t nr21 = sizeof(g_dst_direct_specs_r21) / sizeof(g_dst_direct_specs_r21[0]);
    for (i = 0; i < nr21; i++) {
      const SjDirectSpec *s = &g_dst_direct_specs_r21[i];
      SJDirectCFuncDesc d;
      memset(&d, 0, sizeof(d));
      d.lua_cfunc = (lua_CFunction)(g_opt_pie + s->thunk_rva);
      d.match_uv0_lud = 1;
      d.expected_uv0_lud = (void *)(g_opt_pie + s->reg_rva);
      d.native_fn = s->native_fn;
      d.nlua_args = s->nlua_args;
      d.nnative_args = s->nnative_args;
      memcpy(d.arg_kinds, s->arg_kinds, sizeof(d.arg_kinds));
      d.ret_kind = s->ret_kind;
      d.flags = s->flags;
      d.ud_mt_name = s->class_name;
      d.min_ud_len = 24u;
      d.tag_ofs = 8u;
      d.this_ofs = 0u;
      d.expected_tag = (void *)(g_opt_pie + s->cn_rva);
      d.str_hash_fn = s->str_hash_fn;
      if (starvejit_register_direct_cfunc(L, &d) == 0)
        reg_ok++;
    }
  }

  /* Opt 67D: Register Round 24 (+15 verified zero-Lua-reentry leaves). */
  if (g_opt_direct_r24 && g_direct_bridge_r24_ok) {
    size_t nr24 = sizeof(g_dst_direct_specs_r24) / sizeof(g_dst_direct_specs_r24[0]);
    for (i = 0; i < nr24; i++) {
      const SjDirectSpec *s = &g_dst_direct_specs_r24[i];
      SJDirectCFuncDesc d;
      memset(&d, 0, sizeof(d));
      d.lua_cfunc = (lua_CFunction)(g_opt_pie + s->thunk_rva);
      d.match_uv0_lud = 1;
      d.expected_uv0_lud = (void *)(g_opt_pie + s->reg_rva);
      d.native_fn = s->native_fn;
      d.nlua_args = s->nlua_args;
      d.nnative_args = s->nnative_args;
      memcpy(d.arg_kinds, s->arg_kinds, sizeof(d.arg_kinds));
      d.ret_kind = s->ret_kind;
      d.flags = s->flags;
      d.ud_mt_name = s->class_name;
      d.min_ud_len = 24u;
      d.tag_ofs = 8u;
      d.this_ofs = 0u;
      d.expected_tag = (void *)(g_opt_pie + s->cn_rva);
      d.str_hash_fn = s->str_hash_fn;
      if (starvejit_register_direct_cfunc(L, &d) == 0)
        reg_ok++;
    }
  }

  /* Opt 68D: Register Round 25 (+14 verified zero-Lua-reentry leaves). */
  if (g_opt_direct_r25 && g_direct_bridge_r25_ok) {
    size_t nr25 = sizeof(g_dst_direct_specs_r25) / sizeof(g_dst_direct_specs_r25[0]);
    for (i = 0; i < nr25; i++) {
      const SjDirectSpec *s = &g_dst_direct_specs_r25[i];
      SJDirectCFuncDesc d;
      memset(&d, 0, sizeof(d));
      d.lua_cfunc = (lua_CFunction)(g_opt_pie + s->thunk_rva);
      d.match_uv0_lud = 1;
      d.expected_uv0_lud = (void *)(g_opt_pie + s->reg_rva);
      d.native_fn = s->native_fn;
      d.nlua_args = s->nlua_args;
      d.nnative_args = s->nnative_args;
      memcpy(d.arg_kinds, s->arg_kinds, sizeof(d.arg_kinds));
      d.ret_kind = s->ret_kind;
      d.flags = s->flags;
      d.ud_mt_name = s->class_name;
      d.min_ud_len = 24u;
      d.tag_ofs = 8u;
      d.this_ofs = 0u;
      d.expected_tag = (void *)(g_opt_pie + s->cn_rva);
      d.str_hash_fn = s->str_hash_fn;
      if (starvejit_register_direct_cfunc(L, &d) == 0)
        reg_ok++;
    }
  }

  /* Opt 69A: Register Round 26 (+6 hot leaves: HasAnyTag/HasAllTags, OnCreep,
     IsOnRoad, GetSearchStatus, KillSearch). */
  if (g_opt_direct_r26 && g_direct_bridge_r26_ok) {
    size_t nr26 = sizeof(g_dst_direct_specs_r26) / sizeof(g_dst_direct_specs_r26[0]);
    for (i = 0; i < nr26; i++) {
      const SjDirectSpec *s = &g_dst_direct_specs_r26[i];
      SJDirectCFuncDesc d;
      memset(&d, 0, sizeof(d));
      d.lua_cfunc = (lua_CFunction)(g_opt_pie + s->thunk_rva);
      d.match_uv0_lud = 1;
      d.expected_uv0_lud = (void *)(g_opt_pie + s->reg_rva);
      d.native_fn = s->native_fn;
      d.nlua_args = s->nlua_args;
      d.nnative_args = s->nnative_args;
      if (s->reg_rva == DST_OFF_DB_ENT_HASANYTAG ||
          s->reg_rva == DST_OFF_DB_ENT_HASALLTAGS)
        d.min_lua_args = 2;
      memcpy(d.arg_kinds, s->arg_kinds, sizeof(d.arg_kinds));
      d.ret_kind = s->ret_kind;
      d.flags = s->flags;
      d.ud_mt_name = s->class_name;
      d.min_ud_len = 24u;
      d.tag_ofs = 8u;
      d.this_ofs = 0u;
      d.expected_tag = (void *)(g_opt_pie + s->cn_rva);
      d.str_hash_fn = s->str_hash_fn;
      if (starvejit_register_direct_cfunc(L, &d) == 0)
        reg_ok++;
    }
  }

  /* Opt 70E: Register Round 27 (+4 hot leaves: SoundEmitter:SetParameter,
     AnimState:SetClientsideBuildOverride, Entity:Retire [guarded],
     Entity:SetParent(nil) [guarded]). */
  if (g_opt_direct_r27 && g_direct_bridge_r27_ok) {
    size_t nr27 = sizeof(g_dst_direct_specs_r27) / sizeof(g_dst_direct_specs_r27[0]);
    for (i = 0; i < nr27; i++) {
      const SjDirectSpec *s = &g_dst_direct_specs_r27[i];
      /* SetParent can trigger sleep/wake callbacks. A trace returning from
         the native leaf was observed with a displaced Lua frame. Keep the
         normal C call boundary for these mutations. */
      if (s->reg_rva == DST_OFF_DB_ENTITY_SETPARENT) continue;
      SJDirectCFuncDesc d;
      memset(&d, 0, sizeof(d));
      d.lua_cfunc = (lua_CFunction)(g_opt_pie + s->thunk_rva);
      d.match_uv0_lud = 1;
      d.expected_uv0_lud = (void *)(g_opt_pie + s->reg_rva);
      d.native_fn = s->native_fn;
      d.nlua_args = s->nlua_args;
      d.nnative_args = s->nnative_args;
      if (s->reg_rva == DST_OFF_DB_ENTITY_SETPARENT) {
        d.min_lua_args = 1;
#ifdef STARVEJIT_HAS_R28_BRIDGE_HELPERS
        if (g_opt_r28_71a) {
          /* Opt 71A-Part2: Upgrade Entity:SetParent from nil-only to full
             SetParent(parent_ent_or_nil) via SJ_DARG_OPT_UDATA_THIS! */
          d.native_fn = (void *)sj_dir_ent_set_parent_r28;
          memcpy(d.arg_kinds, s->arg_kinds, sizeof(d.arg_kinds));
          d.arg_kinds[1] = SJ_DARG_OPT_UDATA_THIS;
        } else
#endif
        {
          memcpy(d.arg_kinds, s->arg_kinds, sizeof(d.arg_kinds));
        }
      } else {
        memcpy(d.arg_kinds, s->arg_kinds, sizeof(d.arg_kinds));
      }
      d.ret_kind = s->ret_kind;
      d.flags = s->flags;
      d.ud_mt_name = s->class_name;
      d.min_ud_len = 24u;
      d.tag_ofs = 8u;
      d.this_ofs = 0u;
      d.expected_tag = (void *)(g_opt_pie + s->cn_rva);
      d.str_hash_fn = s->str_hash_fn;
      if (starvejit_register_direct_cfunc(L, &d) == 0)
        reg_ok++;
    }
  }

  /* Opt 71F-2: Register Round 28 (+2 net_entity:set(nil) & set_local(nil) leaves). */
  if (g_opt_misc_r28 && g_direct_bridge_r28_ok) {
    size_t nr28 = sizeof(g_dst_direct_specs_r28) / sizeof(g_dst_direct_specs_r28[0]);
    for (i = 0; i < nr28; i++) {
      const SjDirectSpec *s = &g_dst_direct_specs_r28[i];
      SJDirectCFuncDesc d;
      memset(&d, 0, sizeof(d));
      d.lua_cfunc = (lua_CFunction)(g_opt_pie + s->thunk_rva);
      d.match_uv0_lud = 1;
      d.expected_uv0_lud = (void *)(g_opt_pie + s->reg_rva);
      d.native_fn = s->native_fn;
      d.min_lua_args = 1;
      d.nlua_args = s->nlua_args;
      d.nnative_args = s->nnative_args;
      memcpy(d.arg_kinds, s->arg_kinds, sizeof(d.arg_kinds));
      d.ret_kind = s->ret_kind;
      d.flags = s->flags;
      d.ud_mt_name = s->class_name;
      d.min_ud_len = 24u;
      d.tag_ofs = 8u;
      d.this_ofs = 0u;
      d.expected_tag = (void *)(g_opt_pie + s->cn_rva);
      d.str_hash_fn = s->str_hash_fn;
      if (starvejit_register_direct_cfunc(L, &d) == 0)
        reg_ok++;
    }
  }

#ifdef STARVEJIT_HAS_R28_BRIDGE_HELPERS
  if (g_opt_r28_71a && g_direct_bridge_r28_71a_ok)
    reg_ok += sj_register_r28_71a_direct(L);
#endif
#ifdef STARVEJIT_HAS_DIRECT_TAB_RET
  if (g_direct_bridge_findent_ok || g_direct_bridge_findent_reg_ok)
    reg_ok += sj_register_findents_direct(L);
#endif

  /* Opt 73E: Register Round 30 (+8 pure leaves: 257 -> 265). */
  if (g_opt_direct_r30 && g_direct_bridge_r30_ok) {
    size_t nr30 = sizeof(g_dst_direct_specs_r30) / sizeof(g_dst_direct_specs_r30[0]);
    for (i = 0; i < nr30; i++) {
      const SjDirectSpec *s = &g_dst_direct_specs_r30[i];
      SJDirectCFuncDesc d;
      memset(&d, 0, sizeof(d));
      d.lua_cfunc = (lua_CFunction)(g_opt_pie + s->thunk_rva);
      d.match_uv0_lud = 1;
      d.expected_uv0_lud = (void *)(g_opt_pie + s->reg_rva);
      d.native_fn = s->native_fn;
      d.nlua_args = s->nlua_args;
      d.nnative_args = s->nnative_args;
      memcpy(d.arg_kinds, s->arg_kinds, sizeof(d.arg_kinds));
      if (s->reg_rva == DST_OFF_DB_MAP_GETTILECENTER) {
        /* 0x0e6db0 ignores pos[1] (y): pass Lua args (self=1, x=2, z=4, out3). */
        d.arg_lua_pos[0] = 1;
        d.arg_lua_pos[1] = 2;
        d.arg_lua_pos[2] = 4;
        d.arg_lua_pos[3] = 0;
      }
      d.ret_kind = s->ret_kind;
      d.flags = s->flags;
      d.ud_mt_name = s->class_name;
      d.min_ud_len = 24u;
      d.tag_ofs = 8u;
      d.this_ofs = 0u;
      d.expected_tag = (void *)(g_opt_pie + s->cn_rva);
      d.str_hash_fn = s->str_hash_fn;
      if (starvejit_register_direct_cfunc(L, &d) == 0)
        reg_ok++;
    }
  }

  /* Opt 74E-1: Register Round 33 (+2 SJ_DRET_NUM2 pure leaves: 265 -> 267). */
#ifdef STARVEJIT_HAS_R32_BRIDGE_HELPERS
  if (g_opt_opt74e_r33 && g_direct_bridge_r33_ok) {
    size_t nr33 = sizeof(g_dst_direct_specs_r33) / sizeof(g_dst_direct_specs_r33[0]);
    for (i = 0; i < nr33; i++) {
      const SjDirectSpec *s = &g_dst_direct_specs_r33[i];
      SJDirectCFuncDesc d;
      memset(&d, 0, sizeof(d));
      d.lua_cfunc = (lua_CFunction)(g_opt_pie + s->thunk_rva);
      d.match_uv0_lud = 1;
      d.expected_uv0_lud = (void *)(g_opt_pie + s->reg_rva);
      d.native_fn = s->native_fn;
      d.nlua_args = s->nlua_args;
      d.nnative_args = s->nnative_args;
      memcpy(d.arg_kinds, s->arg_kinds, sizeof(d.arg_kinds));
      /* Both 0x0e6d20 and 0x0e6b60 ignore pos[1] (y): pass (self=1, x=2, z=4, out). */
      d.arg_lua_pos[0] = 1;
      d.arg_lua_pos[1] = 2;
      d.arg_lua_pos[2] = 4;
      d.arg_lua_pos[3] = 0;
      d.ret_kind = s->ret_kind;
      d.flags = s->flags;
      d.ud_mt_name = s->class_name;
      d.min_ud_len = 24u;
      d.tag_ofs = 8u;
      d.this_ofs = 0u;
      d.expected_tag = (void *)(g_opt_pie + s->cn_rva);
      d.str_hash_fn = s->str_hash_fn;
      if (starvejit_register_direct_cfunc(L, &d) == 0)
        reg_ok++;
    }
  }

  /* Opt 75D-1: Register Wave 12 (+4 new leaves: 267 -> 271). */
  if (g_opt_opt75d_r34 && g_direct_bridge_r34_ok) {
    size_t nr34 = sizeof(g_dst_direct_specs_r34) / sizeof(g_dst_direct_specs_r34[0]);
    for (i = 0; i < nr34; i++) {
      const SjDirectSpec *s = &g_dst_direct_specs_r34[i];
      SJDirectCFuncDesc d;
      memset(&d, 0, sizeof(d));
      d.lua_cfunc = (lua_CFunction)(g_opt_pie + s->thunk_rva);
      d.match_uv0_lud = 1;
      d.expected_uv0_lud = (void *)(g_opt_pie + s->reg_rva);
      d.native_fn = s->native_fn;
      d.nlua_args = s->nlua_args;
      d.nnative_args = s->nnative_args;
      memcpy(d.arg_kinds, s->arg_kinds, sizeof(d.arg_kinds));
      if (s->reg_rva == DST_OFF_DB_PF_GETPATHTILEIDX) {
        /* 0x1398e0 ignores pos[1] (y): pass (self=1, x=2, z=4, out). */
        d.arg_lua_pos[0] = 1;
        d.arg_lua_pos[1] = 2;
        d.arg_lua_pos[2] = 4;
        d.arg_lua_pos[3] = 0;
      }
      d.ret_kind = s->ret_kind;
      d.flags = s->flags;
      d.ud_mt_name = s->class_name;
      d.min_ud_len = 24u;
      d.tag_ofs = 8u;
      d.this_ofs = 0u;
      d.expected_tag = (void *)(g_opt_pie + s->cn_rva);
      d.str_hash_fn = s->str_hash_fn;
      if (starvejit_register_direct_cfunc(L, &d) == 0)
        reg_ok++;
    }
  }
#endif

  return reg_ok;
}

#else

static int install_opt_direct_hooks_r30(void)
{
  return 0;
}

static int install_opt_sim_get_light_fast(void)
{
  return 0;
}

static int install_opt_anim_colour_fast(void)
{
  return 0;
}

static int verify_opt_direct_bridge(int en_r8, int en_r9)
{
  (void)en_r8;
  (void)en_r9;
  return 0;
}

int sj_dst_opt_linux_register_direct(struct lua_State *L)
{
  (void)L;
  return 0;
}

#endif /* !STARVEJIT_OPT_UNIT_TEST && STARVEJIT_HAS_DIRECT_CFUNC */

