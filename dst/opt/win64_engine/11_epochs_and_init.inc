/* =========================================================================
** Opt 26 (Opt 74D-2): Mutation-Safe Epoch Invalidation Hooks for FindEntities v5
**                     64-Slot Packed Cell Snapshot Cache
** ========================================================================= */
typedef void (*srv_tagset_mut_fn)(void *ts, const void *hs);
typedef void (*srv_ent_ucp_fn)(void *ent);
typedef void (*srv_em_flush_fn)(void *em);

static srv_tagset_mut_fn g_srv_orig_ts_add_w7 = NULL;
static srv_tagset_mut_fn g_srv_orig_ts_rem_w7 = NULL;
static srv_ent_ucp_fn    g_srv_orig_ent_ucp_w7 = NULL;
static srv_em_flush_fn   g_srv_orig_em_flush_w7 = NULL;

static void sj_srv_ts_add_hook_w7(void *ts, const void *hs)
{
  uint32_t old_cnt = ts ? *(const uint32_t *)((const uint8_t *)ts + 0x40) : 0u;
  g_srv_orig_ts_add_w7(ts, hs);
  if (ts && *(const uint32_t *)((const uint8_t *)ts + 0x40) != old_cnt) {
    /* Opt 29 (Opt 75B-1): Monotonic bloom OR instead of global epoch bump! */
    if (hs) {
      sj_srv_fe_on_add_tag(*(const uint32_t *)hs);
    } else {
      g_srv_fe_cell_epoch++;
      g_srv_fe_added_bloom = 0ULL;
    }
  }
}

static void sj_srv_ts_rem_hook_w7(void *ts, const void *hs)
{
  /* Opt 29 (Opt 75B-1): RemoveTag NEVER bumps cell_epoch (bloom stays superset). */
  g_srv_orig_ts_rem_w7(ts, hs);
  sj_srv_fe_on_remove_tag();
}

static void sj_srv_ent_ucp_hook_w7(void *ent_ptr)
{
  const uint8_t *e = (const uint8_t *)ent_ptr;
  float ox = e ? *(const float *)(e + 0x200) : 0.0f;
  float oy = e ? *(const float *)(e + 0x204) : 0.0f;
  float oz = e ? *(const float *)(e + 0x208) : 0.0f;
  g_srv_orig_ent_ucp_w7(ent_ptr);
  if (e) {
    float nx = *(const float *)(e + 0x200);
    float ny = *(const float *)(e + 0x204);
    float nz = *(const float *)(e + 0x208);
    if (nx != ox || ny != oy || nz != oz)
      sj_srv_fe_on_pos_change(ox, oz, nx, nz, g_srv_fe_last_cell_sz);
  }
}

static void sj_srv_em_flush_hook_w7(void *em)
{
  g_srv_fe_cell_epoch++;
  g_srv_fe_added_bloom = 0ULL;
  g_srv_orig_em_flush_w7(em);
  g_srv_fe_cell_epoch++;
  g_srv_fe_added_bloom = 0ULL;
}

static int sj_srv_install_opt26_fe_v5(void)
{
  static const uint8_t sig_add_srv[16] = {
    0x48,0x89,0x5c,0x24,0x10, 0x48,0x89,0x6c,0x24,0x18,
    0x57, 0x41,0x54, 0x41,0x55, 0x48
  };
  static const uint8_t sig_add_cli[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x6c,0x24,0x10,
    0x48,0x89,0x74,0x24,0x18, 0x57
  };
  const uint8_t *sig_add = g_srv_rvas->is_client ? sig_add_cli : sig_add_srv;
  static const uint8_t sig_rem[16] = {
    0x4c,0x8b,0x41,0x30, 0x8b,0x41,0x40, 0x44,0x8b,0x12,
    0x4d,0x8d,0x0c,0x80, 0x4c,0x8b
  };
  static const uint8_t sig_ucp[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9,
    0x48,0x8b,0x89,0xf0,0x01,0x00,0x00
  };
  static const uint8_t sig_fl[16] = {
    0x40,0x56, 0x48,0x83,0xec,0x50, 0x48,0x8b,0xf1,
    0x4c,0x8d,0x05,0x00,0x00,0x00,0x00
  };
  static const uint8_t mask_fl[16] = {
    0xff,0xff, 0xff,0xff,0xff,0xff, 0xff,0xff,0xff,
    0xff,0xff,0xff,0x00,0x00,0x00,0x00
  };
  uintptr_t o_add = 0, o_rem = 0, o_ucp = 0, o_fl = 0;
  int n = 0;

  if (sj_srv_install_detour(g_srv_rvas->spatial.tagset_add_tag, sig_add, 16, 10,
                            (uintptr_t)sj_srv_ts_add_hook_w7, &o_add,
                            "cTagSet::AddTag_inval")) {
    g_srv_orig_ts_add_w7 = (srv_tagset_mut_fn)o_add;
    n++;
  }
  if (sj_srv_install_detour(g_srv_rvas->spatial.tagset_rem_tag, sig_rem, sizeof(sig_rem), 10,
                            (uintptr_t)sj_srv_ts_rem_hook_w7, &o_rem,
                            "cTagSet::RemoveTag_inval")) {
    g_srv_orig_ts_rem_w7 = (srv_tagset_mut_fn)o_rem;
    n++;
  }
  if (sj_srv_install_detour(g_srv_rvas->spatial.ent_upd_cached_pos, sig_ucp, sizeof(sig_ucp), 9,
                            (uintptr_t)sj_srv_ent_ucp_hook_w7, &o_ucp,
                            "cEnt::UpdateCachedPos_inval")) {
    g_srv_orig_ent_ucp_w7 = (srv_ent_ucp_fn)o_ucp;
    n++;
  }
  if (sj_srv_install_detour_masked(g_srv_rvas->core.em_flush_pending, sig_fl, mask_fl,
                                   sizeof(sig_fl), 9,
                                   (uintptr_t)sj_srv_em_flush_hook_w7, &o_fl,
                                   "cEM::FlushPending_inval")) {
    g_srv_orig_em_flush_w7 = (srv_em_flush_fn)o_fl;
    n++;
  }
  if (n == 4 && g_srv_orig_sh_upd_pos && g_srv_orig_em_upd_pos)
    g_srv_fe_inval_hooks_ok = 1;
  return n;
}

/* =========================================================================
** Client Coordination Helpers & Unified Dual-Profile Initialization
** ========================================================================= */

void sj_dst_opt_win64_server_set_sim_gc_cb(sj_dst_opt_sim_gc_cb_fn cb)
{
  g_srv_sim_gc_client_cb = cb;
}

void sj_dst_opt_win64_server_on_rm3_dtor(void)
{
  g_srv_opt2_host_dirty = 0;
  sj_srv_rm3_preser_on_reset();
}

int sj_dst_opt_win64_server_rm3_deref_hooks_active(void)
{
  return g_srv_opt31_deref_hooked;
}

void sj_dst_opt_win64_engine_init(uintptr_t exe_base, uint32_t timestamp,
                                  int is_client, lua_State *L_or_null,
                                  sj_dst_opt_srv_log_fn log_fn)
{
  const SjWin64EngineRvas *R;
  int want_bullet, want_slab, want_jit_reset, want_mat4, want_strhash;
  int want_postupd, want_getent, want_spatial, want_luna, want_direct, want_loadlua;
  int want_anim_cache, want_proxies, want_rm3, want_rm3_v3, want_rm3_full, want_em_upd, want_nv_fast;
  int want_bt_step, want_bt_integ, want_phys_shape, want_bt_w5;
  int want_phys_mask, want_bt_sync, want_rm3_vismask, want_client_vis, want_fe_v5, want_rm3_preser;
  int opt1_adj = 0, opt1_defer = 0, opt1_phys = 0, opt1_sub = 0, opt1_slab = 0;
  int opt2_upd_gc = 0, opt2_jit = 0, opt3_mul = 0, opt3_tr = 0, opt4_hash = 0;
  int opt5_pu = 0, opt6_ge = 0, opt7_sh = 0, opt8_fe = 0;
  int opt9_luna = 0, opt10_db = 0, opt10_reg = 0, opt10_phys_act = 0, opt11_zlib = 0;
  int opt12_bld = 0, opt12_anm = 0, opt13_prx = 0;
  int opt14_clean = 0, opt14_ser = 0, opt14_post = 0, opt14_tags = 0, opt14_bsw = 0;
  int opt15_upd = 0, opt15_wupd = 0, opt16_nv = 0, opt17_btstep = 0;
  int opt18_btinteg = 0, opt19_shape = 0, opt20_btw5 = 0;
  int opt21_pmask = 0, opt22_btsync = 0, opt23_vismask = 0, opt23_clivis = 0, opt26_fev5 = 0;
  int opt31_preser = 0;
  const char *sub_env;

  R = sj_dst_win64_rvas_for_timestamp(timestamp, is_client ? 1 : 0);
  if (!exe_base || !R)
    return;

  g_srv_rvas = R;
  g_srv_base = exe_base;
  g_srv_verified = 1;
  g_srv_log = log_fn;
  g_srv_jit_reset_enabled = 0;
  g_srv_client_vis_opt_enabled = 0;
  g_srv_rm3_vismask_opt_enabled = 0;
  g_srv_opt2_host_dirty = 0;
  g_srv_opt6_getent_hooked = 0;
  g_srv_opt31_deref_hooked = 0;
  g_srv_phys_update_active_hooked = 0;
  g_srv_phys_suppress_wake_lua = 0;
  g_srv_phys_in_direct_bridge = 0;
  g_orig_srv_phys_update_active = NULL;
  sj_srv_pw_ro_reset();

  if (sj_srv_env_is_disabled("STARVEJIT_DST_ENGINE_OPT")) {
    if (g_srv_log)
      g_srv_log("%s engine opts: disabled (STARVEJIT_DST_ENGINE_OPT=0)",
                R->is_client ? "Client" : "Server");
    return;
  }

  sj_srv_init_luna_tables();

  want_bullet     = !sj_srv_env_is_disabled("STARVEJIT_DST_BULLET_OPT");
  want_slab       = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_BULLET_SLAB");
#ifdef STARVEJIT_HAS_JIT_FRAME_BUDGET
  want_jit_reset  = !sj_srv_env_is_disabled("STARVEJIT_DST_JIT_FRAME_BUDGET");
#else
  want_jit_reset  = 0;
#endif
  want_mat4       = !sj_srv_env_is_disabled("STARVEJIT_DST_MAT4_OPT");
  want_strhash    = !sj_srv_env_is_disabled("STARVEJIT_DST_STRHASH_OPT");
  want_postupd    = !sj_srv_env_is_disabled("STARVEJIT_DST_POSTUPDATE_OPT");
  want_getent     = !sj_srv_env_is_disabled("STARVEJIT_DST_GETENT_OPT");
  want_spatial    = !sj_srv_env_is_disabled("STARVEJIT_DST_SPATIAL_OPT");
  want_luna       = !sj_srv_env_is_disabled("STARVEJIT_DST_LUNA_THUNK_OPT");
  want_direct     = !sj_srv_env_is_disabled("STARVEJIT_DST_DIRECT_BRIDGE");
  want_loadlua    = !sj_srv_env_is_disabled("STARVEJIT_DST_LOADLUA_OPT");
  want_anim_cache = !sj_srv_env_is_disabled("STARVEJIT_DST_ANIM_CACHE_OPT");
  want_proxies    = !sj_srv_env_is_disabled("STARVEJIT_DST_PROXY_FAST_OPT");
  want_rm3        = !sj_srv_env_is_disabled("STARVEJIT_DST_RM3_CLEAN_OPT");
  want_rm3_v3     = want_rm3 && !sj_srv_env_is_disabled("STARVEJIT_DST_RM3_SER_V3_OPT");
  want_rm3_full   = want_rm3_v3 && !sj_srv_env_is_disabled("STARVEJIT_DST_RM3_FULL_OPT");
  want_em_upd     = !sj_srv_env_is_disabled("STARVEJIT_DST_EM_UPDATE_OPT");
  want_nv_fast    = !sj_srv_env_is_disabled("STARVEJIT_DST_NV_SET_FAST_OPT");
  want_bt_step    = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_BT_STEP_FAST_OPT");
  want_bt_integ   = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_BT_INTEG_FAST_OPT");
  want_phys_shape = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_PHYS_SETSHAPE_OPT");
  want_bt_w5      = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_BT_PHYS_W5_OPT");
  want_phys_mask  = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_PHYS_MASK_INPLACE_OPT");
  want_bt_sync    = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_BT_SYNC_MOTION_OPT");
  want_rm3_vismask = want_rm3 && !sj_srv_env_is_disabled("STARVEJIT_DST_RM3_VISMASK_OPT");
  want_client_vis  = R->is_client && !sj_srv_env_is_disabled("STARVEJIT_DST_CLIENT_VIS_OPT");
  want_rm3_preser  = want_rm3 && !sj_srv_env_is_disabled("STARVEJIT_DST_RM3_PRESER_OPT");
  want_fe_v5      = want_spatial && !sj_srv_env_is_disabled("STARVEJIT_DST_FINDENTS_V5_OPT");
#if defined(STARVEJIT_HAS_JIT_FRAME_BUDGET) && defined(STARVEJIT_HAS_R32_BRIDGE_HELPERS)
  g_srv_idle_prefault_on = !sj_srv_env_is_disabled("STARVEJIT_DST_IDLE_PREFAULT_OPT");
#endif

  g_srv_bt_max_substeps = R->is_client ? 0 : 1;
  g_srv_bt_max_substeps_explicit = 0;
  sub_env = getenv("STARVEJIT_DST_BT_MAX_SUBSTEPS");
  if (sub_env && sub_env[0] != '\0') {
    char *endp = NULL;
    long val = strtol(sub_env, &endp, 10);
    if (endp != sub_env && val > 0 && val <= 16) {
      g_srv_bt_max_substeps = (int)val;
      g_srv_bt_max_substeps_explicit = 1;
    } else {
      g_srv_bt_max_substeps = 0;
      g_srv_bt_max_substeps_explicit = 1;
    }
  }

  if (want_bullet)
    sj_srv_install_opt1_bullet(want_slab, &opt1_adj, &opt1_defer,
                               &opt1_phys, &opt1_sub, &opt1_slab);
  /* Always install UpdateGC on client so Opt 3 pacing / host-dirty tracking
     stays decoupled from STARVEJIT_DST_JIT_FRAME_BUDGET. */
  if (want_jit_reset || R->is_client) {
    opt2_upd_gc = sj_srv_install_opt2_jit_reset();
    g_srv_jit_reset_enabled = (want_jit_reset && opt2_upd_gc) ? 1 : 0;
    opt2_jit = g_srv_jit_reset_enabled;
  }
  if (want_mat4)
    sj_srv_install_opt3_mat4(&opt3_mul, &opt3_tr);
  if (want_strhash)
    opt4_hash = sj_srv_install_opt4_strhash();
  if (want_postupd)
    opt5_pu = sj_srv_install_opt5_postupdate();
  if (want_getent)
    opt6_ge = sj_srv_install_opt6_get_entity();
  if (want_spatial)
    sj_srv_install_opt7_8_spatial(&opt7_sh, &opt8_fe);
  if (want_luna)
    opt9_luna = sj_srv_install_opt9_luna_thunks();
  if (want_direct) {
    opt10_db = sj_srv_verify_direct_bridge();
    if (opt10_db) {
      opt10_phys_act = sj_srv_install_phys_update_active();
      if (L_or_null)
        opt10_reg = sj_dst_opt_win64_server_register_direct(L_or_null);
    }
  }
  if (want_loadlua)
    opt11_zlib = sj_srv_install_opt11_loadlua();
  if (want_anim_cache)
    sj_srv_install_opt12_anim_cache(&opt12_bld, &opt12_anm);
  if (want_proxies)
    opt13_prx = sj_srv_install_opt13_proxies();
  if (want_rm3)
    sj_srv_install_opt14_rm3(want_rm3_v3, want_rm3_full,
                             &opt14_clean, &opt14_ser, &opt14_post,
                             &opt14_tags, &opt14_bsw);
  if (want_em_upd)
    sj_srv_install_opt15_em_updates(&opt15_upd, &opt15_wupd);
  if (want_nv_fast)
    opt16_nv = sj_srv_install_opt16_nv_fast();
  if (want_bt_step)
    opt17_btstep = sj_srv_install_opt17_bt_step_fast();
  if (want_bt_integ)
    opt18_btinteg = sj_srv_install_opt18_bt_integ_fast();
  if (want_phys_shape)
    opt19_shape = sj_srv_install_opt19_phys_setshape_fast();
  if (want_bt_w5)
    opt20_btw5 = sj_srv_install_opt20_bt_phys_w5();
  if (want_phys_mask)
    opt21_pmask = sj_srv_install_opt21_phys_mask_inplace();
  if (want_bt_sync)
    opt22_btsync = sj_srv_install_opt22_bt_sync_motion();
  if (want_rm3_vismask || want_client_vis)
    sj_srv_install_opt23_rm3_vismask(want_rm3_vismask, want_client_vis,
                                     &opt23_vismask, &opt23_clivis);
  if (want_rm3_preser)
    opt31_preser = sj_srv_install_opt31_rm3_preser(opt14_clean);
  if (want_fe_v5)
    opt26_fev5 = sj_srv_install_opt26_fe_v5();

  sj_srv_seal_island();

  if (g_srv_log) {
    char sub_buf[32];
    if (!want_bullet || g_srv_bt_max_substeps <= 0)
      snprintf(sub_buf, sizeof(sub_buf), "off");
    else if (!opt1_sub)
      snprintf(sub_buf, sizeof(sub_buf), "SKIP");
    else if (!R->is_client && !g_srv_bt_max_substeps_explicit && g_srv_bt_max_substeps < 2)
      snprintf(sub_buf, sizeof(sub_buf), "%d(60Hz>=2)", g_srv_bt_max_substeps);
    else
      snprintf(sub_buf, sizeof(sub_buf), "%d", g_srv_bt_max_substeps);

    g_srv_log("%s engine opts (Win64 Unified Wave 8): Bullet(adj=%s,defer=%s,phys=%s,sub=%s,slab=%s,step=%d/4,integ=%d/3,shape=%d/2,w5=%d/3,mask=%d/3,sync=%s) "
              "JitReset=%s Mat4(mul=%s,tr=%s) StrHash=%s PostUpd=%s(ent=%s) GetEnt=%s "
              "Spatial=%s FindEnt=%s(v5.5=%d/4,snap=%s) LunaThunk=%d/%d DirectBridge=%s(reg=%d) LoadLuaV2=%s "
              "AnimCache(b=%s,a=%s) Proxies=%d/9 RM3(clean=%s,ser=%s,post=%s,tags=%s,bsw=%d/4,vis=%s,clivis=%s,preser=%s) EM(upd=%s,wupd=%s) NvFast=%s PhysAct=%s",
              R->is_client ? "Client" : "Server",
              !want_bullet ? "OFF" : (opt1_adj   ? "ON" : "SKIP"),
              !want_bullet ? "OFF" : (opt1_defer ? "ON" : "SKIP"),
              !want_bullet ? "OFF" : (opt1_phys  ? "ON" : "SKIP"),
              sub_buf,
              !want_slab   ? "OFF" : (opt1_slab  ? "ON" : "SKIP"),
              opt17_btstep,
              opt18_btinteg,
              opt19_shape,
              opt20_btw5,
              opt21_pmask,
              !want_bt_sync ? "OFF" : (opt22_btsync ? "ON" : "SKIP"),
              !want_jit_reset ? "OFF" : (opt2_jit ? "ON" : "SKIP"),
              !want_mat4   ? "OFF" : (opt3_mul   ? "ON" : "SKIP"),
              !want_mat4   ? "OFF" : (opt3_tr    ? "ON" : "SKIP"),
              !want_strhash ? "OFF" : (opt4_hash ? "ON" : "SKIP"),
              !want_postupd ? "OFF" : (opt5_pu   ? "ON" : "SKIP"),
              g_srv_pu_ent_driven_ok ? "ON" : "OFF",
              !want_getent  ? "OFF" : (opt6_ge   ? "ON" : "SKIP"),
              !want_spatial ? "OFF" : (opt7_sh   ? "ON" : "SKIP"),
              !want_spatial ? "OFF" : (opt8_fe   ? "ON" : "SKIP"),
              opt26_fev5,
              g_srv_fe_inval_hooks_ok ? "ON" : "OFF",
              opt9_luna, SJ_SRV_LUNA_NCLASSES,
              !want_direct  ? "OFF" : (opt10_db  ? "READY" : "SKIP"),
              opt10_reg,
              !want_loadlua ? "OFF" : (opt11_zlib ? "ON" : "SKIP"),
              !want_anim_cache ? "OFF" : (opt12_bld ? "ON" : "SKIP"),
              !want_anim_cache ? "OFF" : (opt12_anm ? "ON" : "SKIP"),
              opt13_prx,
              !want_rm3      ? "OFF" : (opt14_clean ? "ON" : "SKIP"),
              !want_rm3_v3   ? "OFF" : (opt14_ser   ? "ON" : "SKIP"),
              !want_rm3_v3   ? "OFF" : (opt14_post  ? "ON" : "SKIP"),
              !want_rm3_full ? "OFF" : (opt14_tags  ? "ON" : "SKIP"),
              opt14_bsw,
              !want_rm3_vismask ? "OFF" : (opt23_vismask ? "ON" : "SKIP"),
              !want_client_vis  ? "OFF" : (opt23_clivis  ? "ON" : "SKIP"),
              !want_rm3_preser  ? "OFF" : (opt31_preser  ? "ON" : "SKIP"),
              !want_em_upd ? "OFF" : (opt15_upd ? "ON" : "SKIP"),
              !want_em_upd ? "OFF" : (opt15_wupd ? "ON" : "SKIP"),
              !want_nv_fast ? "OFF" : (opt16_nv ? "ON" : "SKIP"),
              !want_direct ? "OFF" : (opt10_phys_act ? "ON" : "SKIP"));
  }
}

#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
static SjWin64EngineRvas g_srv_ut_mock_rvas;

SJ_SRV_API void sj_srv_ut_setup_phys_mocks(const SjSrvUtPhysMockFns *fns)
{
  sj_srv_pw_ro_reset();
  g_srv_phys_suppress_wake_lua = 0;
  g_srv_phys_in_direct_bridge = 0;
  if (!fns) {
    g_srv_rvas = &g_sj_win64_rvas_srv_765779;
    g_srv_base = 0;
    g_orig_srv_phys_update_active = NULL;
    g_srv_phys_update_active_hooked = 0;
    return;
  }
  memset(&g_srv_ut_mock_rvas, 0, sizeof(g_srv_ut_mock_rvas));
  g_srv_ut_mock_rvas.direct.fn_fol_set_offset = (uintptr_t)fns->fol_set_offset;
  g_srv_ut_mock_rvas.direct.fn_phys_set_pos   = (uintptr_t)fns->phys_set_pos;
  g_srv_ut_mock_rvas.direct.fn_phys_clr_hist  = (uintptr_t)fns->phys_clr_hist;
  g_srv_ut_mock_rvas.direct.fn_phys_set_active  = (uintptr_t)fns->phys_set_active;
  g_srv_ut_mock_rvas.direct.fn_phys_set_dontrem = (uintptr_t)fns->phys_set_dontrem;
  g_srv_ut_mock_rvas.direct.fn_phys_set_shape   = (uintptr_t)fns->phys_set_shape;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = 0;
  g_orig_srv_phys_update_active = fns->phys_orig_update_active;
  g_srv_phys_update_active_hooked = fns->update_active_hooked ? 1 : 0;
}

SJ_SRV_API void sj_srv_ut_call_phys_update_active_hook(void *comp, uint8_t notify_lua)
{
  sj_srv_phys_update_active_hook(comp, notify_lua);
}

SJ_SRV_API int sj_srv_ut_phys_can_skip_wake_readonly(const uint8_t *comp)
{
  return sj_srv_phys_can_skip_wake_readonly(comp);
}

SJ_SRV_API int32_t sj_srv_ut_dir_fol_set_offset(void *proxy, double x, double y, double z)
{
  return sj_srv_dir_fol_set_offset(proxy, x, y, z);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_teleport(void *proxy, double x, double y, double z)
{
  return sj_srv_dir_phys_teleport(proxy, x, y, z);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_set_active(void *proxy, int32_t b)
{
  return sj_srv_dir_phys_set_active(proxy, b);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_set_dontrem(void *proxy, int32_t b)
{
  return sj_srv_dir_phys_set_dontrem(proxy, b);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_set_sphere(void *proxy, double r)
{
  return sj_srv_dir_phys_set_sphere(proxy, r);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_set_capsule(void *proxy, double r, double h)
{
  return sj_srv_dir_phys_set_capsule(proxy, r, h);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_set_cylinder(void *proxy, double r, double h)
{
  return sj_srv_dir_phys_set_cylinder(proxy, r, h);
}

SJ_SRV_API cTValue *sj_srv_ut_tab_getstr_fast(const GCtab *t, const GCstr *key)
{
  return sj_srv_lj_tab_getstr_fast(t, key);
}

SJ_SRV_API int sj_srv_ut_fe_parse_tag_tv(const TValue *tv, uint32_t *out, int max_n)
{
  return sj_srv_fe_parse_tag_tv(tv, out, max_n);
}

SJ_SRV_API int sj_srv_ut_pf_parse_flags_tab(const GCtab *t, uint8_t flags[6])
{
  return sj_srv_pf_parse_flags_tab(t, flags);
}

SJ_SRV_API void sj_srv_ut_set_fol_stop_mock(void *fn_fol_stop)
{
  g_srv_ut_mock_rvas.direct.fn_fol_stop = (uintptr_t)fn_fol_stop;
}

SJ_SRV_API int32_t sj_srv_ut_dir_fol_stop(void *proxy)
{
  return sj_srv_dir_fol_stop(proxy);
}

SJ_SRV_API void sj_srv_ut_set_ent_mocks(void *fn_tr_set_pos,
                                        void *fn_ent_retire,
                                        void *fn_ent_set_parent)
{
  g_srv_ut_mock_rvas.direct.fn_tr_set_pos       = (uintptr_t)fn_tr_set_pos;
  g_srv_ut_mock_rvas.direct.fn_ent_retire       = (uintptr_t)fn_ent_retire;
  g_srv_ut_mock_rvas.proxies.ent_set_parent_cpp = (uintptr_t)fn_ent_set_parent;
}

SJ_SRV_API int32_t sj_srv_ut_dir_tr_set_pos(void *proxy, double x, double y, double z)
{
  return sj_srv_dir_tr_set_pos(proxy, x, y, z);
}

SJ_SRV_API int32_t sj_srv_ut_dir_ent_retire(void *proxy)
{
  return sj_srv_dir_ent_retire_r27(proxy);
}

SJ_SRV_API int32_t sj_srv_ut_dir_ent_set_parent(void *self_proxy, void *parent_proxy)
{
  return sj_srv_dir_ent_set_parent_r28(self_proxy, parent_proxy);
}

SJ_SRV_API int sj_srv_ut_ent_has_phys_waker(const uint8_t *ent)
{
  return sj_srv_ent_has_phys_waker(ent);
}

SJ_SRV_API int sj_srv_ut_pw_ro_is_inited(const lua_State *L)
{
  return (g_srv_pw_ro_L == L && g_srv_pw_ro_ents != NULL) ? 1 : 0;
}

SJ_SRV_API void sj_srv_ut_set_v117_mocks(void *fn_anim_set_haunted,
                                         void *fn_tr_set_rot,
                                         void *fn_tr_set_facingmodel)
{
  g_srv_ut_mock_rvas.direct.fn_anim_set_haunted   = (uintptr_t)fn_anim_set_haunted;
  g_srv_ut_mock_rvas.direct.fn_tr_set_rot         = (uintptr_t)fn_tr_set_rot;
  g_srv_ut_mock_rvas.direct.fn_tr_set_facingmodel = (uintptr_t)fn_tr_set_facingmodel;
}

SJ_SRV_API int32_t sj_srv_ut_dir_anim_set_haunted(void *proxy, int32_t b)
{
  return sj_srv_dir_anim_set_haunted(proxy, b);
}

SJ_SRV_API int32_t sj_srv_ut_dir_tr_set_rot(void *proxy, double deg)
{
  return sj_srv_dir_tr_set_rot(proxy, deg);
}

SJ_SRV_API int32_t sj_srv_ut_dir_tr_set_facing_model(void *proxy, int32_t mode)
{
  return sj_srv_dir_tr_set_facing_model(proxy, mode);
}

SJ_SRV_API int sj_srv_ut_setpos_safe(const uint8_t *tr, const uint8_t *phys,
                                     float nx, float ny, float nz)
{
  return sj_srv_setpos_safe(tr, phys, nx, ny, nz);
}

SJ_SRV_API void sj_srv_ut_setup_luna_ent_retire(void *tag_ptr, const void *reg_ptr,
                                                void *fn_ent_retire,
                                                lua_CFunction fallback_orig)
{
  memset(&g_srv_luna[0], 0, sizeof(g_srv_luna[0]));
  g_srv_luna[0].class_name = "Entity";
  g_srv_luna[0].tag_rva    = (uintptr_t)tag_ptr;
  g_srv_luna[0].orig_thunk = fallback_orig;
  g_srv_luna_fast.ent_retire = (uintptr_t)reg_ptr;
  g_srv_ut_mock_rvas.direct.fn_ent_retire = (uintptr_t)fn_ent_retire;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = 0;
}

SJ_SRV_API int sj_srv_ut_luna_thunk0(lua_State *L)
{
  return sj_srv_luna_thunk_dispatch(L, 0);
}

SJ_SRV_API void sj_srv_ut_call_post_update_components(void *mgr,
                                                      const SjMsvcPtrVec *filter,
                                                      void *noop_fn,
                                                      void *se_vtbl,
                                                      void *fol_vtbl)
{
  int saved_ok = g_srv_pu_ent_driven_ok;
  g_srv_ut_mock_rvas.core.comp_postupdate_noop = (uintptr_t)noop_fn;
  g_srv_ut_mock_rvas.core.vtbl_soundemitter    = (uintptr_t)se_vtbl;
  g_srv_ut_mock_rvas.core.vtbl_follower        = (uintptr_t)fol_vtbl;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = 0;
  g_srv_pu_ent_driven_ok = 1;
  sj_srv_post_update_components(mgr, filter);
  g_srv_pu_ent_driven_ok = saved_ok;
}

SJ_SRV_API int sj_srv_ut_luna_mt_matches_slot0(lua_State *L, const GCtab *mt)
{
  return sj_srv_luna_mt_matches(L, &g_srv_luna[0], mt);
}

SJ_SRV_API void sj_srv_ut_luna_slot0_poison_reg_node(const void *bad_node)
{
  g_srv_luna[0].cached_reg_node = (const Node *)bad_node;
}

SJ_SRV_API int sj_srv_ut_source_is_stock_script(const char *src, const char *rel)
{
  return sj_srv_source_is_stock_script(src, rel);
}

SJ_SRV_API int sj_srv_ut_call_find_ents_reg_hook(void *proxy, lua_State *L,
                                                 void *mock_em_fereg,
                                                 void *mock_orig_fn,
                                                 void *mock_vec_reserve,
                                                 int preset_in_use)
{
  int rc;
  g_srv_ut_mock_rvas.proxies.em_find_ents_reg = (uintptr_t)mock_em_fereg;
  g_srv_orig_find_ents_reg = (srv_proxy_mfn_t)mock_orig_fn;
  g_srv_vec_reserve = (srv_vec_reserve_fn)mock_vec_reserve;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = 0;
  g_srv_fereg_in_use = preset_in_use;
  rc = sj_srv_sim_find_ents_reg_hook(proxy, L);
  g_srv_fereg_in_use = 0;
  return rc;
}

SJ_SRV_API int sj_srv_ut_fereg_is_in_use(void)
{
  return g_srv_fereg_in_use;
}

SJ_SRV_API void sj_srv_ut_fereg_get_alloc_counts(uint64_t *allocs, uint64_t *frees)
{
  if (allocs) *allocs = g_srv_ut_fereg_allocs;
  if (frees)  *frees  = g_srv_ut_fereg_frees;
}

SJ_SRV_API void sj_srv_ut_call_spatial_query_impl(void *sh, const float *center2,
                                                  float radius, void *ctx,
                                                  uint8_t (*visitor)(void *, void *),
                                                  uint8_t (*cell_circle_fn)(void *, const float *, float, float, float, float, float))
{
  srv_cell_circle_fn saved_cc = g_srv_cell_circle_fn;
  srv_vec_insert_n_fn saved_ins = g_srv_vec_insert_n;
  g_srv_cell_circle_fn = cell_circle_fn;
  g_srv_vec_insert_n = NULL;
  sj_srv_spatial_query_impl(sh, center2, radius, ctx, visitor);
  g_srv_cell_circle_fn = saved_cc;
  g_srv_vec_insert_n = saved_ins;
}

SJ_SRV_API void sj_srv_ut_pw_ro_setup_direct(lua_State *L, const GCtab *ents,
                                             const void *stock_fn, const void *class_idx)
{
  if (!L) {
    sj_srv_pw_ro_reset();
    return;
  }
  sj_srv_pw_ro_reset();
  lua_pushliteral(L, "Ents");
  g_srv_pw_ro_str_ents = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "OnPhysicsWake");
  g_srv_pw_ro_str_onpw = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "components");
  g_srv_pw_ro_str_comps = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "__index");
  g_srv_pw_ro_str_index = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "_");
  g_srv_pw_ro_str_under = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "__metatable");
  g_srv_pw_ro_str_metatable = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  g_srv_pw_ro_L = L;
  g_srv_pw_ro_ents = ents;
  g_srv_pw_ro_stock_fn = stock_fn;
  g_srv_pw_ro_class_idx = class_idx;
  g_srv_pw_ro_stock_bad = 0;
}

SJ_SRV_API int sj_srv_ut_pw_ro_chain_lacks_onpw(const GCtab *t)
{
  return sj_srv_pw_ro_chain_lacks_key(t, g_srv_pw_ro_str_onpw, 6);
}

SJ_SRV_API int sj_srv_ut_call_find_entities_fast(void *sim_proxy, lua_State *L)
{
  return sj_srv_sim_find_entities_impl(sim_proxy, L, 0);
}

SJ_SRV_API void sj_srv_ut_setup_luna_sim_spawn_prefab(void *tag_ptr,
                                                      const void *reg_ptr,
                                                      void *fn_sim_call_lua,
                                                      void *fn_get_by_guid,
                                                      void *fn_ent_on_spawned,
                                                      void *fn_nm_reference,
                                                      void *g_netmgr_slot,
                                                      lua_CFunction fallback_orig,
                                                      int enable_ok)
{
  memset(&g_srv_luna[SJ_WIN64_LUNA_SIM], 0, sizeof(g_srv_luna[SJ_WIN64_LUNA_SIM]));
  g_srv_luna[SJ_WIN64_LUNA_SIM].class_name = "Sim";
  g_srv_luna[SJ_WIN64_LUNA_SIM].tag_rva    = (uintptr_t)tag_ptr;
  g_srv_luna[SJ_WIN64_LUNA_SIM].orig_thunk = fallback_orig;
  g_srv_luna_fast.sim_spawn_prefab = (uintptr_t)reg_ptr;
  g_srv_ut_mock_rvas.direct.fn_sim_call_lua   = (uintptr_t)fn_sim_call_lua;
  g_srv_ut_mock_rvas.core.entmgr_get_by_guid  = (uintptr_t)fn_get_by_guid;
  g_srv_ut_mock_rvas.direct.fn_ent_on_spawned = (uintptr_t)fn_ent_on_spawned;
  g_srv_ut_mock_rvas.direct.fn_nm_reference   = (uintptr_t)fn_nm_reference;
  g_srv_ut_mock_rvas.g_netmgr                 = (uintptr_t)g_netmgr_slot;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = 0;
  g_srv_spawn_prefab_ok = enable_ok;
}

SJ_SRV_API int sj_srv_ut_luna_thunk_sim(lua_State *L)
{
  return sj_srv_luna_thunk_dispatch(L, SJ_WIN64_LUNA_SIM);
}
#endif /* STARVEJIT_WIN64_SRV_UNIT_TEST */

void sj_dst_opt_win64_server_init(uintptr_t exe_base, uint32_t timestamp,
                                  lua_State *L_or_null,
                                  sj_dst_opt_srv_log_fn log_fn)
{
  int is_client = (timestamp == SJ_DST_WIN64_CLI_TIMESTAMP_765779) ? 1 : 0;
  sj_dst_opt_win64_engine_init(exe_base, timestamp, is_client, L_or_null, log_fn);
}
