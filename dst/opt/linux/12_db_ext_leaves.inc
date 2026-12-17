#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)
/* Forward declarations for Opt 61B physics helpers (defined below in Opt 18). */
SJ_OPT_API int sj_phys_should_be_active(const uint8_t *phys);
SJ_OPT_API int sj_phys_direct_action_decide(int has_body, int in_world,
                                            int want_after, int notify_lua,
                                            int wake_skip_proven);
static int sj_phys_is_in_world_now(const uint8_t *comp);

/* =========================================================================
** Opt 60D: Direct-Bridge Round 4 (+13 Verified Leaf Intrinsics)
** ========================================================================= */

static int32_t sj_dir_transform_get_local_pos(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  void *vfn;
  const float *pos;
  if (!comp) return -1;
  vfn = (*(void *const *const *)comp)[0xf0 / sizeof(void *)];
  if (vfn != (void *)(g_opt_pie + DST_OFF_DB_TRANSFORM_LPOS_VFN))
    return -1;
  pos = (const float *)(comp + 0x38);
  out[0] = (double)pos[0];
  out[1] = (double)pos[1];
  out[2] = (double)pos[2];
  return 0;
}

static int32_t sj_dir_phys_set_vel(void *proxy, double vx, double vy, double vz)
{
  typedef void (*phys_setvel_fn)(void *comp, const float *v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  float v[3];
  if (!comp || !sj_phys_vel_is_leaf_safe(comp)) return -1;
  v[0] = (float)vx;
  v[1] = (float)vy;
  v[2] = (float)vz;
  ((phys_setvel_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETVEL_FN))(comp, v);
  return 0;
}

static int32_t sj_dir_phys_set_active(void *proxy, int32_t en)
{
  typedef void (*phys_setb_fn)(void *comp, uint8_t b);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint8_t b = en ? 1u : 0u;
  int has_body, in_world, want_after, act;
  if (!comp) return -1;
  if (comp[0xa4] == b)
    return 0; /* Exact match to 0x12abb4: unchanged active flag is a no-op! */
  has_body = (*(void *const *)(comp + 0x78) != NULL);
  if (!has_body) {
    ((phys_setb_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETACTIVE_FN))(comp, b);
    return 0;
  }
  if (!g_phys_update_active_hooked)
    return -1;
  in_world = sj_phys_is_in_world_now(comp);
  /* Predict want_after without mutating comp[0xa4] first. */
  {
    uint8_t saved = comp[0xa4];
    comp[0xa4] = b;
    want_after = sj_phys_should_be_active(comp);
    comp[0xa4] = saved;
  }
  act = sj_phys_direct_action_decide(1, in_world, want_after, 1,
                                     (want_after && !in_world)
                                         ? sj_phys_can_skip_wake_readonly(comp)
                                         : 0);
  if (act < 0)
    return -1;
  if (act == 1) g_phys_suppress_wake_lua = 1;
  ((phys_setb_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETACTIVE_FN))(comp, b);
  g_phys_suppress_wake_lua = 0;
  return 0;
}

static int32_t sj_dir_phys_set_dont_rem_sleep(void *proxy, int32_t en)
{
  typedef void (*phys_setb_fn)(void *comp, uint8_t b);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint8_t b = en ? 1u : 0u;
  int has_body, in_world, want_after, act;
  if (!comp) return -1;
  has_body = (*(void *const *)(comp + 0x78) != NULL);
  if (!has_body) {
    ((phys_setb_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETDONTREM_FN))(comp, b);
    return 0;
  }
  if (!g_phys_update_active_hooked)
    return -1;
  in_world = sj_phys_is_in_world_now(comp);
  {
    uint8_t saved = comp[0xa5];
    comp[0xa5] = b;
    want_after = sj_phys_should_be_active(comp);
    comp[0xa5] = saved;
  }
  act = sj_phys_direct_action_decide(1, in_world, want_after, 1,
                                     (want_after && !in_world)
                                         ? sj_phys_can_skip_wake_readonly(comp)
                                         : 0);
  if (act < 0)
    return -1;
  if (act == 1) g_phys_suppress_wake_lua = 1;
  ((phys_setb_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETDONTREM_FN))(comp, b);
  g_phys_suppress_wake_lua = 0;
  return 0;
}

/* Opt 61B: Guarded Direct-Bridge for Physics::SetSphere/SetCapsule/SetCylinder
   (0x12a1a0). Transitive objdump proof: 0x1294e0 (UpdateActiveState) is the
   ONLY Lua-reaching callee in 0x12a1a0. We prove zero Lua re-entry BEFORE
   calling 0x12a1a0 and suppress notify_lua only when OnPhysicsWake is proven
   to be a literal no-op! */
static int32_t sj_dir_phys_set_shape_guarded(void *proxy, int shape_type,
                                             double radius, double height)
{
  typedef void (*phys_setshape_fn)(void *comp, int shape_type, float r, float h);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  const uint8_t *old_body;
  int notify_lua, want_after, act;
  if (!comp || !g_phys_update_active_hooked)
    return -1;
  old_body = *(const uint8_t *const *)(comp + 0x78);
  /* Exact match to 0x12a27f..0x12a29d: r13b = (old_body == NULL || old_body->bpHandle != NULL). */
  notify_lua = (!old_body || *(void *const *)(old_body + 0xc0) != NULL) ? 1 : 0;
  want_after = sj_phys_should_be_active(comp);
  /* After creating the new btRigidBody, its bpHandle is NULL (in_world == 0). */
  act = sj_phys_direct_action_decide(1, 0, want_after, notify_lua,
                                     (want_after && notify_lua)
                                         ? sj_phys_can_skip_wake_readonly(comp)
                                         : 0);
  if (act < 0)
    return -1;
  if (act == 1) g_phys_suppress_wake_lua = 1;
  ((phys_setshape_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETSHAPE_FN))(
      comp, shape_type, (float)radius, (float)height);
  g_phys_suppress_wake_lua = 0;
  return 0;
}

static int32_t sj_dir_phys_set_sphere(void *proxy, double r)
{
  return sj_dir_phys_set_shape_guarded(proxy, 2, r, 0.0);
}

static int32_t sj_dir_phys_set_capsule(void *proxy, double r, double h)
{
  return sj_dir_phys_set_shape_guarded(proxy, 1, r, h);
}

static int32_t sj_dir_phys_set_cylinder(void *proxy, double r, double h)
{
  return sj_dir_phys_set_shape_guarded(proxy, 3, r, h);
}

/* Opt 61B: Entity::CallPrefabConstructionComplete (0x1a9d00).
   Exhaustively verified lua=0 across all 45 cComponent subclasses in Build 765779;
   skips the 0x6e9b0 no-op vtbl+0x40 calls (39/45 components) inline! */
static int32_t sj_dir_ent_call_prefab_complete(void *proxy)
{
  typedef void (*comp_void_vfn)(void *comp);
  typedef uint32_t (*comp_tid_vfn)(void *comp);
  uint8_t *ent;
  void **cbeg, **cend;
  void *noop_fn;
  uint8_t flag;
  const uint8_t *nm;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return -1;
  cbeg = *(void ***)(ent + 0xd0);
  cend = *(void ***)(ent + 0xd8);
  noop_fn = (void *)(g_opt_pie + DST_OFF_COMP_PREFABCOMP_NOOP);
  flag = ent[0x1b3];
  for (; cbeg < cend; cbeg++) {
    void *c = *cbeg;
    void *const *vtbl = *(void *const *const *)c;
    void *fn40 = vtbl[0x40 / sizeof(void *)];
    if (fn40 != noop_fn)
      ((comp_void_vfn)fn40)(c);
    if (flag) {
      uint32_t tid = ((comp_tid_vfn)vtbl[0x38 / sizeof(void *)])(c);
      if (tid == DST_COMP_TYPEID_NETWORK)
        flag = 0;
    }
  }
  nm = *(const uint8_t *const *)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  if (nm)
    flag |= nm[0x2d1];
  ent[0x1ae] &= flag;
  ent[0x1b3] = flag;
  return 0;
}

/* Opt 61B: 10 Newly Verified lua=0, ind=0 Pure Direct-Bridge Leaves */
static int32_t sj_dir_network_get_player_age(void *proxy, double *out)
{
  typedef int (*net_age_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)((net_age_fn)(g_opt_pie + DST_OFF_DB_NETWORK_GETAGE_FN))(comp);
  return 1;
}

static int32_t sj_dir_anim_set_bank_and_play(void *proxy, const char *bank,
                                             const char *anim)
{
  typedef void (*anim_bp_fn)(void *comp, const SjHashedStr *b,
                             const SjHashedStr *a, uint8_t loop);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hb, ha;
  uint32_t bh, ah;
  if (!comp || !bank || !anim) return -1;
  bh = sj_gcstr_strdata_hash_r34(bank);
  ah = sj_gcstr_strdata_hash_r34(anim);
  hb.hash = bh; hb.pad = 0; hb.str = sj_hs_intern_cached(bh, bank);
  ha.hash = ah; ha.pad = 0; ha.str = sj_hs_intern_cached(ah, anim);
  ((anim_bp_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETBANKPLAY_FN))(comp, &hb, &ha, 0u);
  return 0;
}

static int32_t sj_dir_anim_get_cur_len(void *proxy, double *out)
{
  typedef float (*anim_f_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)((anim_f_fn)(g_opt_pie + DST_OFF_DB_ANIM_GETCURLEN_FN))(comp);
  return 1;
}

static int32_t sj_dir_anim_get_cur_time(void *proxy, double *out)
{
  typedef float (*anim_f_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)((anim_f_fn)(g_opt_pie + DST_OFF_DB_ANIM_GETCURTIME_FN))(comp);
  return 1;
}

static int32_t sj_dir_anim_set_light_override(void *proxy, double v)
{
  typedef void (*anim_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setf_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETLIGHTOVR_FN))(comp, (float)v);
  return 0;
}

static int32_t sj_dir_anim_set_float_params(void *proxy, double x, double y, double z)
{
  typedef void (*anim_fp_fn)(void *comp, const float *v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  float v[3];
  if (!comp) return -1;
  v[0] = (float)x;
  v[1] = (float)y;
  v[2] = (float)z;
  ((anim_fp_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETFLOATP_FN))(comp, v);
  return 0;
}

static int32_t sj_dir_anim_add_override_build(void *proxy, const char *build)
{
  typedef uint8_t (*anim_ovr_fn)(void *comp, const SjHashedStr *hs);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  uint32_t h;
  if (!comp || !build) return -1;
  h = sj_gcstr_strdata_hash_r34(build);
  hs.hash = h; hs.pad = 0; hs.str = sj_hs_intern_cached(h, build);
  if (!((anim_ovr_fn)(g_opt_pie + DST_OFF_DB_ANIM_ADDOVRBLD_FN))(comp, &hs))
    return -1; /* Missing build -> fallback to stock warning print. */
  return 0;
}

static int32_t sj_dir_anim_clear_override_build(void *proxy, const char *build)
{
  typedef uint8_t (*anim_ovr_fn)(void *comp, const SjHashedStr *hs);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  uint32_t h;
  if (!comp || !build) return -1;
  h = sj_gcstr_strdata_hash_r34(build);
  hs.hash = h; hs.pad = 0; hs.str = sj_hs_intern_cached(h, build);
  if (!((anim_ovr_fn)(g_opt_pie + DST_OFF_DB_ANIM_CLROVRBLD_FN))(comp, &hs))
    return -1;
  return 0;
}

static int32_t sj_dir_anim_animate_while_paused(void *proxy, int32_t en)
{
  typedef void (*anim_setb_fn)(void *comp, uint8_t b);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setb_fn)(g_opt_pie + DST_OFF_DB_ANIM_ANIMPAUSED_FN))(comp, en ? 1u : 0u);
  return 0;
}

static int32_t sj_dir_minimap_set_enabled(void *proxy, int32_t en)
{
  typedef void (*mm_setb_fn)(void *comp, uint8_t b);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((mm_setb_fn)(g_opt_pie + DST_OFF_DB_MINIMAP_SETEN_FN))(comp, en ? 1u : 0u);
  return 0;
}

static int32_t sj_dir_anim_set_scale(void *proxy, double sx, double sy)
{
  typedef void (*anim_setscale_fn)(void *comp, const float *s);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  float s[2];
  if (!comp) return -1;
  s[0] = (float)sx;
  s[1] = (float)sy;
  ((anim_setscale_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETSCALE_FN))(comp, s);
  return 0;
}

static int32_t sj_dir_anim_set_depth_write(void *proxy, int32_t en)
{
  typedef void (*anim_setb_fn)(void *comp, uint8_t b);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setb_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETDEPTHWRITE_FN))(comp, en ? 1u : 0u);
  return 0;
}

static int32_t sj_dir_anim_set_depth_test(void *proxy, int32_t en)
{
  typedef void (*anim_setb_fn)(void *comp, uint8_t b);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setb_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETDEPTHTEST_FN))(comp, en ? 1u : 0u);
  return 0;
}

static int32_t sj_dir_sound_set_volume(void *proxy, const char *name, double vol)
{
  typedef void (*snd_setvol_fn)(void *comp, const SjHashedStr *hs, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = sj_gcstr_strdata_hash_r34(name);
  hs.pad = 0;
  hs.str = name;
  ((snd_setvol_fn)(g_opt_pie + DST_OFF_DB_SOUND_SETVOL_FN))(comp, &hs, (float)vol);
  return 0;
}

static int32_t sj_dir_sound_set_mute(void *proxy, int32_t en)
{
  typedef void (*snd_setb_fn)(void *comp, uint8_t b);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((snd_setb_fn)(g_opt_pie + DST_OFF_DB_SOUND_SETMUTE_FN))(comp, en ? 1u : 0u);
  return 0;
}

static const SjDirectSpec g_dst_direct_specs_r17[] = {
  { "Transform", "GetLocalPosition", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TRANSFORM_GETLPOS, DST_OFF_DB_TRANSFORM_GETLPOS_M, 1,
    (void *)sj_dir_transform_get_local_pos, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_NUM3, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "SetVel", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETVEL, DST_OFF_DB_PHYSICS_SETVEL_M, 1,
    (void *)sj_dir_phys_set_vel, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetActive", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETACTIVE, DST_OFF_DB_PHYSICS_SETACTIVE_M, 1,
    (void *)sj_dir_phys_set_active, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetDontRemoveOnSleep", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETDONTREMSLP, DST_OFF_DB_PHYSICS_SETDONTREM_M, 1,
    (void *)sj_dir_phys_set_dont_rem_sleep, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetScale", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETSCALE, DST_OFF_DB_ANIM_SETSCALE_M, 1,
    (void *)sj_dir_anim_set_scale, 3, 3,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetDepthWriteEnabled", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETDEPTHWRITE, DST_OFF_DB_ANIM_SETDEPTHWRITE_M, 1,
    (void *)sj_dir_anim_set_depth_write, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetDepthTestEnabled", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETDEPTHTEST, DST_OFF_DB_ANIM_SETDEPTHTEST_M, 1,
    (void *)sj_dir_anim_set_depth_test, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "SoundEmitter", "SetVolume", DST_OFF_DB_SOUND_THUNK, DST_OFF_DB_SOUND_CN,
    DST_OFF_DB_SOUND_SETVOL, DST_OFF_DB_SOUND_SETVOL_M, 1,
    (void *)sj_dir_sound_set_volume, 3, 3,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "SoundEmitter", "SetMute", DST_OFF_DB_SOUND_THUNK, DST_OFF_DB_SOUND_CN,
    DST_OFF_DB_SOUND_SETMUTE, DST_OFF_DB_SOUND_SETMUTE_M, 1,
    (void *)sj_dir_sound_set_mute, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL }, SJ_DRET_VOID, 0, NULL },
};

static const SjDirectSpec g_dst_direct_specs_r18[] = {
  { "Network", "GetPlayerAge", DST_OFF_DB_NETWORK_THUNK, DST_OFF_DB_NETWORK_CN,
    DST_OFF_DB_NETWORK_GETAGE, DST_OFF_DB_NETWORK_GETAGE_M, 1,
    (void *)sj_dir_network_get_player_age, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "AnimState", "SetBankAndPlayAnimation", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETBANKPLAY, DST_OFF_DB_ANIM_SETBANKPLAY_M, 1,
    (void *)sj_dir_anim_set_bank_and_play, 3, 3,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "GetCurrentAnimationLength", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_GETCURLEN, DST_OFF_DB_ANIM_GETCURLEN_M, 1,
    (void *)sj_dir_anim_get_cur_len, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "AnimState", "GetCurrentAnimationTime", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_GETCURTIME, DST_OFF_DB_ANIM_GETCURTIME_M, 1,
    (void *)sj_dir_anim_get_cur_time, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "AnimState", "SetLightOverride", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETLIGHTOVR, DST_OFF_DB_ANIM_SETLIGHTOVR_M, 1,
    (void *)sj_dir_anim_set_light_override, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetFloatParams", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETFLOATP, DST_OFF_DB_ANIM_SETFLOATP_M, 1,
    (void *)sj_dir_anim_set_float_params, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "AddOverrideBuild", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_ADDOVRBLD, DST_OFF_DB_ANIM_ADDOVRBLD_M, 1,
    (void *)sj_dir_anim_add_override_build, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "ClearOverrideBuild", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_CLROVRBLD, DST_OFF_DB_ANIM_CLROVRBLD_M, 1,
    (void *)sj_dir_anim_clear_override_build, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "AnimateWhilePaused", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_ANIMPAUSED, DST_OFF_DB_ANIM_ANIMPAUSED_M, 1,
    (void *)sj_dir_anim_animate_while_paused, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "MiniMapEntity", "SetEnabled", DST_OFF_DB_MINIMAP_THUNK, DST_OFF_DB_MINIMAP_CN,
    DST_OFF_DB_MINIMAP_SETEN, DST_OFF_DB_MINIMAP_SETEN_M, 1,
    (void *)sj_dir_minimap_set_enabled, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "Entity", "CallPrefabConstructionComplete", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_PREFABCOMP, DST_OFF_DB_ENTITY_PREFABCOMP_M, 1,
    (void *)sj_dir_ent_call_prefab_complete, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetSphere", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETSPHERE, DST_OFF_DB_PHYSICS_SETSPHERE_M, 1,
    (void *)sj_dir_phys_set_sphere, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetCapsule", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETCAPSULE, DST_OFF_DB_PHYSICS_SETCAPSULE_M, 1,
    (void *)sj_dir_phys_set_capsule, 3, 3,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetCylinder", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYSICS_SETCYLINDER, DST_OFF_DB_PHYSICS_SETCYLINDER_M, 1,
    (void *)sj_dir_phys_set_cylinder, 3, 3,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
};

/* Opt 62B-2: Direct-Bridge Round 19 (+3 pure inline TheSim reads, lua=0, ind=0) */
static int32_t sj_dir_sim_get_ambient_colour(void *proxy, double *out)
{
  const uint8_t *sim = *(const uint8_t *const *)proxy;
  if (!sim) return -1;
  out[0] = (double)sim[0x244];
  out[1] = (double)sim[0x245];
  out[2] = (double)sim[0x246];
  return 0;
}

static double sj_dir_sim_get_static_tick(void *proxy)
{
  const uint8_t *sim = *(const uint8_t *const *)proxy;
  return (double)(*(const uint32_t *)(sim + 0xc8));
}

static double sj_dir_sim_get_time_scale(void *proxy)
{
  const uint8_t *sim = *(const uint8_t *const *)proxy;
  return (double)(*(const float *)(sim + 0x74));
}

static const SjDirectSpec g_dst_direct_specs_r19[] = {
  { "Sim", "GetAmbientColour", DST_OFF_DB_SIM_THUNK, DST_OFF_DB_SIM_CN,
    DST_OFF_DB_SIM_GETAMB, DST_OFF_DB_SIM_GETAMB_M, 1,
    (void *)sj_dir_sim_get_ambient_colour, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_NUM3, SJ_DCALL_PURE_READ, NULL },
  { "Sim", "GetStaticTick", DST_OFF_DB_SIM_THUNK, DST_OFF_DB_SIM_CN,
    DST_OFF_DB_SIM_GETSTATICK, DST_OFF_DB_SIM_GETSTATICK_M, 1,
    (void *)sj_dir_sim_get_static_tick, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Sim", "GetTimeScale", DST_OFF_DB_SIM_THUNK, DST_OFF_DB_SIM_CN,
    DST_OFF_DB_SIM_GETTIMESCALE, DST_OFF_DB_SIM_GETTIMESCALE_M, 1,
    (void *)sj_dir_sim_get_time_scale, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
};

/* --- Opt 63C: Direct-Bridge Round 20 (+7 Verified Zero-Lua-Reentry Leaves) ---
   Transitive callgraph audit (Build 765779):
   - AnimState:BuildHasSymbol              (0xb3300): visited=4, lua=0, ind=0
   - AnimState:SetDepthBias                (0xb4630): 8-insn leaf, lua=0, ind=0
   - AnimState:GetSortOrder                (0xd35b8): inline read (0x17a), lua=0, ind=0
   - AnimState:UsePointFiltering           (0xb2980): 3-insn leaf, lua=0, ind=0
   - AnimState:GetCurrentAnimationNumFrames(0xb5240): 7-insn leaf, lua=0, ind=0
   - AnimState:GetCurrentAnimationFrame    (0xb4a40): arithmetic leaf, lua=0, ind=0
   - net_string:set                        (unchanged fast-path -> strcmp + dirty bit,
                                            changed -> -1 clean fallback to stock) */

static int32_t sj_dir_anim_build_has_symbol(void *proxy, uint32_t sym_h)
{
  typedef uint8_t (*anim_has_sym_fn)(void *comp, const SjHashedStr *sym);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = sym_h; hs.pad = 0; hs.str = NULL;
  return ((anim_has_sym_fn)(g_opt_pie + DST_OFF_DB_ANIM_BUILDHASSYM_FN))(comp, &hs) ? 1 : 0;
}

static int32_t sj_dir_anim_set_depth_bias(void *proxy, double bias)
{
  typedef void (*anim_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setf_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETDEPTHBIAS_FN))(comp, (float)bias);
  return 0;
}

static int32_t sj_dir_anim_get_sort_order(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint8_t *inst;
  void *const *vtbl;
  if (!comp) return -1;
  inst = *(uint8_t **)(comp + 0xf0);
  if (!inst) return -1;
  vtbl = *(void *const *const *)inst;
  if (!vtbl || vtbl[0x10 / sizeof(void *)] != (void *)(g_opt_pie + DST_OFF_DB_ANIM_GETSORTORDER_DEF))
    return -1;
  out[0] = (double)(*(const int8_t *)(inst + 0x17a));
  return 1;
}

static int32_t sj_dir_anim_use_point_filtering(void *proxy, int32_t b)
{
  typedef void (*anim_setb_fn)(void *comp, uint8_t v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setb_fn)(g_opt_pie + DST_OFF_DB_ANIM_USEPTFILT_FN))(comp, b ? 1u : 0u);
  return 0;
}

static int32_t sj_dir_anim_get_cur_anim_num_frames(void *proxy, double *out)
{
  typedef uint32_t (*anim_getu32_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)((anim_getu32_fn)(g_opt_pie + DST_OFF_DB_ANIM_GETNUMFRAMES_FN))(comp);
  return 1;
}

static int32_t sj_dir_anim_get_cur_anim_frame(void *proxy, double *out)
{
  typedef uint32_t (*anim_getu32_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint32_t fr;
  if (!comp) return -1;
  fr = ((anim_getu32_fn)(g_opt_pie + DST_OFF_DB_ANIM_GETCURFRAME_FN))(comp);
  if (fr == 0xffffffffu)
    return 0; /* Stock pushes nil when no active animation (0x44ecc4 == 0xffffffff). */
  out[0] = (double)fr;
  return 1;
}

static int32_t sj_dir_nv_string_set(void *nv, const char *s)
{
  uint8_t *n = (uint8_t *)nv;
  if (!n || !s || *(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_STRING)
    return -1;
  if (sj_nv_string_is_unchanged(n, s)) {
    if (n[0x08] & 0x04u)
      sj_nv_mark_dirty_and_queue(n);
    return 0;
  }
  return -1; /* Value changed -> clean fallback to stock RakString assign. */
}

static const SjDirectSpec g_dst_direct_specs_r20[] = {
  { "AnimState", "BuildHasSymbol", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_BUILDHASSYM, DST_OFF_DB_ANIM_BUILDHASSYM_M, 1,
    (void *)sj_dir_anim_build_has_symbol, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH }, SJ_DRET_BOOL, SJ_DCALL_PURE_READ, sj_dst_string_hash },
  { "AnimState", "SetDepthBias", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETDEPTHBIAS, DST_OFF_DB_ANIM_SETDEPTHBIAS_M, 1,
    (void *)sj_dir_anim_set_depth_bias, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "GetSortOrder", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_GETSORTORDER, DST_OFF_DB_ANIM_GETSORTORDER_M, 1,
    (void *)sj_dir_anim_get_sort_order, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "AnimState", "UsePointFiltering", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_USEPTFILT, DST_OFF_DB_ANIM_USEPTFILT_M, 1,
    (void *)sj_dir_anim_use_point_filtering, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "GetCurrentAnimationNumFrames", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_GETNUMFRAMES, DST_OFF_DB_ANIM_GETNUMFRAMES_M, 1,
    (void *)sj_dir_anim_get_cur_anim_num_frames, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "AnimState", "GetCurrentAnimationFrame", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_GETCURFRAME, DST_OFF_DB_ANIM_GETCURFRAME_M, 1,
    (void *)sj_dir_anim_get_cur_anim_frame, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "net_string", "set", DST_OFF_DB_NV_STRING_THUNK, DST_OFF_DB_NV_STRING_CN,
    DST_OFF_DB_NV_STRING_SET_REG, 0x41UL, 0,
    (void *)sj_dir_nv_string_set, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR }, SJ_DRET_VOID, 0, NULL },
};

/* --- Opt 64C: Direct-Bridge Round 21 (+10 Verified Zero-Lua-Reentry Leaves) ---
   Targets combat_replica.lua:307 (TheNet:GetPVPEnabled = 113x [C]!) plus hot
   TheNet status getters and Map:GetTile (0xe6a90: 12-insn leaf, lua=0, ind=0). */

__attribute__((target("no-sse")))
static int32_t sj_dir_net_get_pvp_enabled(void *proxy)
{
  const uint8_t *nm = *(const uint8_t *const *)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  const uint8_t *sd;
  (void)proxy;
  if (!nm) return -1;
  sd = *(const uint8_t *const *)(nm + 0x2f0);
  if (!sd) return -1;
  /* 0x1fef00 returns sd+0x38; 0x23aee7 reads (sd+0x38)[0x286] == sd[0x2be]. */
  return (sd[0x2be] != 0u) ? 1 : 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_net_get_is_server(void *proxy)
{
  const uint8_t *nm = *(const uint8_t *const *)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  (void)proxy;
  if (!nm) return -1;
  return (nm[0x2d1] != 0u) ? 1 : 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_net_get_is_client(void *proxy)
{
  const uint8_t *nm = *(const uint8_t *const *)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  (void)proxy;
  if (!nm) return -1;
  return (nm[0x2d0] != 0u) ? 1 : 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_net_const_true(void *proxy)
{
  (void)proxy;
  return 1;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_net_get_srv_dedicated(void *proxy)
{
  const uint8_t *nm = *(const uint8_t *const *)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  const uint8_t *sd;
  (void)proxy;
  if (!nm) return -1;
  sd = *(const uint8_t *const *)(nm + 0x2f0);
  if (!sd) return -1;
  /* 0x23afd7 reads (sd+0x38)[0x284] == sd[0x2bc]. */
  return (sd[0x2bc] != 0u) ? 1 : 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_net_get_srv_client_hosted(void *proxy)
{
  const uint8_t *nm = *(const uint8_t *const *)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  const uint8_t *sd;
  (void)proxy;
  if (!nm) return -1;
  sd = *(const uint8_t *const *)(nm + 0x2f0);
  if (!sd) return -1;
  /* 0x23b007 reads (sd+0x38)[0x285] == sd[0x2bd]. */
  return (sd[0x2bd] != 0u) ? 1 : 0;
}

static int32_t sj_dir_net_get_srv_max_players(void *proxy, double *out)
{
  const uint8_t *nm = *(const uint8_t *const *)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  const uint8_t *sd;
  (void)proxy;
  if (!nm) return -1;
  sd = *(const uint8_t *const *)(nm + 0x2f0);
  if (!sd) return -1;
  /* 0x23b097 reads u16 (sd+0x38)[0x20a] == sd[0x242]. */
  out[0] = (double)(*(const uint16_t *)(sd + 0x242));
  return 1;
}

static double sj_dir_map_get_tile(void *proxy, int32_t tx, int32_t ty)
{
  typedef uint16_t (*map_gettile_fn)(void *map, int32_t tx, int32_t ty);
  void *map = *(void **)((uint8_t *)proxy + 0x08);
  return (double)((map_gettile_fn)(g_opt_pie + DST_OFF_DB_MAP_GETTILE_FN))(map, tx, ty);
}

static const SjDirectSpec g_dst_direct_specs_r21[] = {
  { "NetworkProxy", "GetPVPEnabled", DST_OFF_DB_NET_THUNK, DST_OFF_DB_NET_CN,
    DST_OFF_DB_NET_GETPVP, DST_OFF_DB_NET_GETPVP_M, 1,
    (void *)sj_dir_net_get_pvp_enabled, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL, SJ_DCALL_PURE_READ | SJ_DCALL_NOFPRCLOBBER, NULL },
  { "NetworkProxy", "GetIsServer", DST_OFF_DB_NET_THUNK, DST_OFF_DB_NET_CN,
    DST_OFF_DB_NET_GETISSERVER, DST_OFF_DB_NET_GETISSERVER_M, 1,
    (void *)sj_dir_net_get_is_server, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL, SJ_DCALL_PURE_READ | SJ_DCALL_NOFPRCLOBBER, NULL },
  { "NetworkProxy", "GetIsClient", DST_OFF_DB_NET_THUNK, DST_OFF_DB_NET_CN,
    DST_OFF_DB_NET_GETISCLIENT, DST_OFF_DB_NET_GETISCLIENT_M, 1,
    (void *)sj_dir_net_get_is_client, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL, SJ_DCALL_PURE_READ | SJ_DCALL_NOFPRCLOBBER, NULL },
  { "NetworkProxy", "GetIsMasterSimulation", DST_OFF_DB_NET_THUNK, DST_OFF_DB_NET_CN,
    DST_OFF_DB_NET_GETISMASTERSIM, DST_OFF_DB_NET_GETISMASTERSIM_M, 1,
    (void *)sj_dir_net_get_is_server, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL, SJ_DCALL_PURE_READ | SJ_DCALL_NOFPRCLOBBER, NULL },
  { "NetworkProxy", "IsDedicated", DST_OFF_DB_NET_THUNK, DST_OFF_DB_NET_CN,
    DST_OFF_DB_NET_ISDEDICATED, DST_OFF_DB_NET_ISDEDICATED_M, 1,
    (void *)sj_dir_net_const_true, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL, SJ_DCALL_PURE_READ | SJ_DCALL_NOFPRCLOBBER, NULL },
  { "NetworkProxy", "GetIsHosting", DST_OFF_DB_NET_THUNK, DST_OFF_DB_NET_CN,
    DST_OFF_DB_NET_GETISHOSTING, DST_OFF_DB_NET_GETISHOSTING_M, 1,
    (void *)sj_dir_net_const_true, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL, SJ_DCALL_PURE_READ | SJ_DCALL_NOFPRCLOBBER, NULL },
  { "NetworkProxy", "GetServerIsDedicated", DST_OFF_DB_NET_THUNK, DST_OFF_DB_NET_CN,
    DST_OFF_DB_NET_GETSRVDED, DST_OFF_DB_NET_GETSRVDED_M, 1,
    (void *)sj_dir_net_get_srv_dedicated, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL, SJ_DCALL_PURE_READ | SJ_DCALL_NOFPRCLOBBER, NULL },
  { "NetworkProxy", "GetServerIsClientHosted", DST_OFF_DB_NET_THUNK, DST_OFF_DB_NET_CN,
    DST_OFF_DB_NET_GETSRVCLIHOST, DST_OFF_DB_NET_GETSRVCLIHOST_M, 1,
    (void *)sj_dir_net_get_srv_client_hosted, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_BOOL, SJ_DCALL_PURE_READ | SJ_DCALL_NOFPRCLOBBER, NULL },
  { "NetworkProxy", "GetServerMaxPlayers", DST_OFF_DB_NET_THUNK, DST_OFF_DB_NET_CN,
    DST_OFF_DB_NET_GETSRVMAXPL, DST_OFF_DB_NET_GETSRVMAXPL_M, 1,
    (void *)sj_dir_net_get_srv_max_players, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Map", "GetTile", DST_OFF_DB_MAP_THUNK, DST_OFF_DB_MAP_CN,
    DST_OFF_DB_MAP_GETTILE, DST_OFF_DB_MAP_GETTILE_M, 1,
    (void *)sj_dir_map_get_tile, 3, 3,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32, SJ_DARG_INT32 }, SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
};

/* =========================================================================
** Opt 67D: Direct-Bridge Round 24 (+15 verified lua=0, ind=0 leaf intrinsics:
**          LightWatcher x7, Follower x2, Light x3, MiniMapEntity x2, SoundEmitter x1)
** ========================================================================= */

static int32_t sj_dir_lw_is_in_light(void *proxy)
{
  const uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  return (comp[0x20] != 0u) ? 1 : 0;
}

static int32_t sj_dir_lw_get_light_value(void *proxy, double *out)
{
  const uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x28));
  return 1;
}

static int32_t sj_dir_lw_get_time_in_light(void *proxy, double *out)
{
  typedef float (*lw_getf_fn)(const void *comp);
  const uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)((lw_getf_fn)(g_opt_pie + DST_OFF_DB_LW_GETTIMEINLIGHT_FN))(comp);
  return 1;
}

static int32_t sj_dir_lw_get_time_in_dark(void *proxy, double *out)
{
  typedef float (*lw_getf_fn)(const void *comp);
  const uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)((lw_getf_fn)(g_opt_pie + DST_OFF_DB_LW_GETTIMEINDARK_FN))(comp);
  return 1;
}

static int32_t sj_dir_lw_set_light_thresh(void *proxy, double v)
{
  typedef void (*lw_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((lw_setf_fn)(g_opt_pie + DST_OFF_DB_LW_SETLIGHTTHRESH_FN))(comp, (float)v);
  return 0;
}

static int32_t sj_dir_lw_set_dark_thresh(void *proxy, double v)
{
  typedef void (*lw_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((lw_setf_fn)(g_opt_pie + DST_OFF_DB_LW_SETDARKTHRESH_FN))(comp, (float)v);
  return 0;
}

static int32_t sj_dir_lw_set_min_light_thresh(void *proxy, double v)
{
  typedef void (*lw_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((lw_setf_fn)(g_opt_pie + DST_OFF_DB_LW_SETMINLIGHTTHRESH_FN))(comp, (float)v);
  return 0;
}

static int32_t sj_dir_follower_is_following(void *proxy)
{
  const uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  return (*(const uint32_t *)(comp + 0x4c) != 0u) ? 1 : 0;
}

static int32_t sj_dir_follower_set_offset(void *proxy, double x, double y, double z)
{
  typedef void (*fol_setoff_fn)(void *comp, const float *vec3);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  float v[3];
  if (!comp) return -1;
  v[0] = (float)x;
  v[1] = (float)y;
  v[2] = (float)z;
  ((fol_setoff_fn)(g_opt_pie + DST_OFF_DB_FOL_SETOFFSET_FN))(comp, v);
  return 0;
}

static int32_t sj_dir_light_get_calc_radius(void *proxy, double *out)
{
  const uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x20));
  return 1;
}

static int32_t sj_dir_light_get_disable_sr(void *proxy)
{
  const uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  return (comp[0x35] != 0u) ? 1 : 0;
}

static int32_t sj_dir_light_set_disable_sr(void *proxy, int32_t b)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint8_t v = (uint8_t)(b ? 1u : 0u);
  if (!comp) return -1;
  /* Exact match 0x140350: if (comp[0x35] != v) { comp[0x38] ^= 0x40; comp[0x35] = v; } */
  if (comp[0x35] != v) {
    comp[0x38] ^= 0x40u;
    comp[0x35] = v;
  }
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_mm_set_can_use_cache(void *proxy, int32_t b)
{
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  /* Exact match 0x0d9d80 -> 0x0dcff0 */
  comp[0x3e] = (uint8_t)(b ? 1u : 0u);
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_mm_set_is_proxy(void *proxy, int32_t b)
{
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  /* Exact match 0x0d9d50 -> 0x0dd000 */
  comp[0x3f] = (uint8_t)(b ? 1u : 0u);
  return 0;
}

static int32_t sj_dir_sound_override_vol_mult(void *proxy, double v)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  /* Exact match 0x0faed0 -> 0x0ec540 */
  *(float *)(comp + 0x98) = (float)v;
  return 0;
}

static const SjDirectSpec g_dst_direct_specs_r24[] = {
  { "LightWatcher", "IsInLight", DST_OFF_DB_LW_THUNK, DST_OFF_DB_LW_CN,
    DST_OFF_DB_LW_ISINLIGHT, DST_OFF_DB_LW_ISINLIGHT_M, 1,
    (void *)sj_dir_lw_is_in_light, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_OPT_BOOL, SJ_DCALL_PURE_READ, NULL },
  { "LightWatcher", "GetLightValue", DST_OFF_DB_LW_THUNK, DST_OFF_DB_LW_CN,
    DST_OFF_DB_LW_GETLIGHTVALUE, DST_OFF_DB_LW_GETLIGHTVALUE_M, 1,
    (void *)sj_dir_lw_get_light_value, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "LightWatcher", "GetTimeInLight", DST_OFF_DB_LW_THUNK, DST_OFF_DB_LW_CN,
    DST_OFF_DB_LW_GETTIMEINLIGHT, DST_OFF_DB_LW_GETTIMEINLIGHT_M, 1,
    (void *)sj_dir_lw_get_time_in_light, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "LightWatcher", "GetTimeInDark", DST_OFF_DB_LW_THUNK, DST_OFF_DB_LW_CN,
    DST_OFF_DB_LW_GETTIMEINDARK, DST_OFF_DB_LW_GETTIMEINDARK_M, 1,
    (void *)sj_dir_lw_get_time_in_dark, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "LightWatcher", "SetLightThresh", DST_OFF_DB_LW_THUNK, DST_OFF_DB_LW_CN,
    DST_OFF_DB_LW_SETLIGHTTHRESH, DST_OFF_DB_LW_SETLIGHTTHRESH_M, 1,
    (void *)sj_dir_lw_set_light_thresh, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "LightWatcher", "SetDarkThresh", DST_OFF_DB_LW_THUNK, DST_OFF_DB_LW_CN,
    DST_OFF_DB_LW_SETDARKTHRESH, DST_OFF_DB_LW_SETDARKTHRESH_M, 1,
    (void *)sj_dir_lw_set_dark_thresh, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "LightWatcher", "SetMinLightThresh", DST_OFF_DB_LW_THUNK, DST_OFF_DB_LW_CN,
    DST_OFF_DB_LW_SETMINLIGHTTHRESH, DST_OFF_DB_LW_SETMINLIGHTTHRESH_M, 1,
    (void *)sj_dir_lw_set_min_light_thresh, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Follower", "IsFollowing", DST_OFF_DB_FOLLOWER_THUNK, DST_OFF_DB_FOLLOWER_CN,
    DST_OFF_DB_FOL_ISFOLLOWING, DST_OFF_DB_FOL_ISFOLLOWING_M, 1,
    (void *)sj_dir_follower_is_following, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_OPT_BOOL, SJ_DCALL_PURE_READ, NULL },
  { "Follower", "SetOffset", DST_OFF_DB_FOLLOWER_THUNK, DST_OFF_DB_FOLLOWER_CN,
    DST_OFF_DB_FOL_SETOFFSET, DST_OFF_DB_FOL_SETOFFSET_M, 1,
    (void *)sj_dir_follower_set_offset, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "Light", "GetCalculatedRadius", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_GETCALCRAD, DST_OFF_DB_LIGHT_GETCALCRAD_M, 1,
    (void *)sj_dir_light_get_calc_radius, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Light", "GetDisableOnSceneRemoval", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_GETDISSR, DST_OFF_DB_LIGHT_GETDISSR_M, 1,
    (void *)sj_dir_light_get_disable_sr, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_OPT_BOOL, SJ_DCALL_PURE_READ, NULL },
  { "Light", "SetDisableOnSceneRemoval", DST_OFF_DB_LIGHT_THUNK, DST_OFF_DB_LIGHT_CN,
    DST_OFF_DB_LIGHT_SETDISSR, DST_OFF_DB_LIGHT_SETDISSR_M, 1,
    (void *)sj_dir_light_set_disable_sr, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "MiniMapEntity", "SetCanUseCache", DST_OFF_DB_MINIMAP_THUNK, DST_OFF_DB_MINIMAP_CN,
    DST_OFF_DB_MM_SETCANUSECACHE, DST_OFF_DB_MM_SETCANUSECACHE_M, 1,
    (void *)sj_dir_mm_set_can_use_cache, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_BOOL }, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, NULL },
  { "MiniMapEntity", "SetIsProxy", DST_OFF_DB_MINIMAP_THUNK, DST_OFF_DB_MINIMAP_CN,
    DST_OFF_DB_MM_SETISPROXY, DST_OFF_DB_MM_SETISPROXY_M, 1,
    (void *)sj_dir_mm_set_is_proxy, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_BOOL }, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, NULL },
  { "SoundEmitter", "OverrideVolumeMultiplier", DST_OFF_DB_SOUND_THUNK, DST_OFF_DB_SOUND_CN,
    DST_OFF_DB_SND_OVERVOLMULT, DST_OFF_DB_SND_OVERVOLMULT_M, 1,
    (void *)sj_dir_sound_override_vol_mult, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
};

/* =========================================================================
** Opt 68D: Direct-Bridge Round 25 (+14 verified lua=0, ind=0 leaf intrinsics:
** Transform:SetIsOnPlatform, Physics:IsPassable/CheckGridOffset, and
** 11 AnimState getters/setters)
** ========================================================================= */

static int32_t sj_dir_transform_set_is_on_platform(void *proxy, int32_t b)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  comp[0x19c] = (uint8_t)(b ? 1u : 0u);
  return 0;
}

static int32_t sj_dir_phys_is_passable(void *proxy)
{
  const uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  return 1;
}

static int32_t sj_dir_phys_check_grid_offset(void *proxy, double dx, double dz)
{
  const uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  (void)dx;
  (void)dz;
  if (!comp) return -1;
  return 1;
}

static int32_t sj_dir_anim_get_current_facing(void *proxy, double *out)
{
  const uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const int32_t *)(comp + 0x110));
  return 1;
}

static int32_t sj_dir_anim_get_bank_hash(void *proxy, double *out)
{
  const uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const uint32_t *)(comp + 0x40));
  return 1;
}

static int32_t sj_dir_anim_get_inherits_sort_key(void *proxy)
{
  const uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  const uint8_t *inner;
  if (!comp) return -1;
  inner = *(const uint8_t *const *)(comp + 0xf0);
  if (!inner) return -1;
  return (inner[0x0a] != 0u) ? 1 : 0;
}

static int32_t sj_dir_anim_set_inherits_sort_key(void *proxy, int32_t b)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint8_t *inner;
  if (!comp) return -1;
  inner = *(uint8_t **)(comp + 0xf0);
  if (!inner) return -1;
  inner[0x0a] = (uint8_t)(b ? 1u : 0u);
  return 0;
}

static int32_t sj_dir_anim_get_hue(void *proxy, double *out)
{
  const uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)((float)(*(const uint16_t *)(comp + 0xb4)) / 64800.0f);
  return 1;
}

static int32_t sj_dir_anim_get_saturation(void *proxy, double *out)
{
  const uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)((float)(*(const uint16_t *)(comp + 0xb6)) / 255.0f);
  return 1;
}

static int32_t sj_dir_anim_get_brightness(void *proxy, double *out)
{
  const uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)((float)(*(const uint16_t *)(comp + 0xb8)) / 255.0f);
  return 1;
}

static int32_t sj_dir_anim_override_shade(void *proxy, double v)
{
  typedef void (*anim_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setf_fn)(g_opt_pie + DST_OFF_DB_ANIM_OVRSHADE_FN))(comp, (float)v);
  return 0;
}

static int32_t sj_dir_anim_set_erosion_params(void *proxy, double a, double b, double c)
{
  typedef void (*anim_vec3_fn)(void *comp, const float *vec3);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  float v[3];
  if (!comp) return -1;
  v[0] = (float)a;
  v[1] = (float)b;
  v[2] = (float)c;
  ((anim_vec3_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETEROSION_FN))(comp, v);
  return 0;
}

static int32_t sj_dir_anim_make_facing_dirty(void *proxy)
{
  typedef void (*anim_void_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_void_fn)(g_opt_pie + DST_OFF_DB_ANIM_MKFACEDIRTY_FN))(comp);
  return 0;
}

static int32_t sj_dir_anim_set_hat_offset(void *proxy, double x, double y)
{
  typedef void (*anim_vec2_fn)(void *comp, const float *vec2);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  float v[2];
  if (!comp) return -1;
  v[0] = (float)x;
  v[1] = (float)y;
  ((anim_vec2_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETHATOFF_FN))(comp, v);
  return 0;
}

static const SjDirectSpec g_dst_direct_specs_r25[] = {
  { "Transform", "SetIsOnPlatform", DST_OFF_DB_TRANSFORM_THUNK, DST_OFF_DB_TRANSFORM_CN,
    DST_OFF_DB_TR_SETISONPLAT, DST_OFF_DB_TR_SETISONPLAT_M, 1,
    (void *)sj_dir_transform_set_is_on_platform, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "Physics", "IsPassable", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYS_ISPASSABLE, DST_OFF_DB_PHYS_ISPASSABLE_M, 1,
    (void *)sj_dir_phys_is_passable, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_OPT_BOOL, SJ_DCALL_PURE_READ, NULL },
  { "Physics", "CheckGridOffset", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYS_CHKGRIDOFF, DST_OFF_DB_PHYS_CHKGRIDOFF_M, 1,
    (void *)sj_dir_phys_check_grid_offset, 3, 3,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_OPT_BOOL, SJ_DCALL_PURE_READ, NULL },
  { "AnimState", "GetCurrentFacing", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_GETCURFACING, DST_OFF_DB_ANIM_GETCURFACING_M, 1,
    (void *)sj_dir_anim_get_current_facing, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "AnimState", "GetBankHash", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_GETBANKHASH, DST_OFF_DB_ANIM_GETBANKHASH_M, 1,
    (void *)sj_dir_anim_get_bank_hash, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "AnimState", "GetInheritsSortKey", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_GETINHSORT, DST_OFF_DB_ANIM_GETINHSORT_M, 1,
    (void *)sj_dir_anim_get_inherits_sort_key, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_OPT_BOOL, SJ_DCALL_PURE_READ, NULL },
  { "AnimState", "SetInheritsSortKey", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETINHSORT, DST_OFF_DB_ANIM_SETINHSORT_M, 1,
    (void *)sj_dir_anim_set_inherits_sort_key, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_BOOL }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "GetHue", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_GETHUE, DST_OFF_DB_ANIM_GETHUE_M, 1,
    (void *)sj_dir_anim_get_hue, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "AnimState", "GetSaturation", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_GETSAT, DST_OFF_DB_ANIM_GETSAT_M, 1,
    (void *)sj_dir_anim_get_saturation, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "AnimState", "GetBrightness", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_GETBRIGHT, DST_OFF_DB_ANIM_GETBRIGHT_M, 1,
    (void *)sj_dir_anim_get_brightness, 1, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR }, SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "AnimState", "OverrideShade", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_OVRSHADE, DST_OFF_DB_ANIM_OVRSHADE_M, 1,
    (void *)sj_dir_anim_override_shade, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetErosionParams", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETEROSION, DST_OFF_DB_ANIM_SETEROSION_M, 1,
    (void *)sj_dir_anim_set_erosion_params, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "MakeFacingDirty", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_MKFACEDIRTY, DST_OFF_DB_ANIM_MKFACEDIRTY_M, 1,
    (void *)sj_dir_anim_make_facing_dirty, 1, 1,
    { SJ_DARG_SELF_THIS }, SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetHatOffset", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETHATOFF, DST_OFF_DB_ANIM_SETHATOFF_M, 1,
    (void *)sj_dir_anim_set_hat_offset, 3, 3,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM }, SJ_DRET_VOID, 0, NULL },
};

/* =========================================================================
** Opt 69A: Direct-Bridge Round 26 (+6 new hot leaves + upgraded PlayAnimation:
** Entity:HasAnyTag/HasAllTags 1..3-tag native, GroundCreep:OnCreep,
** RoadManager:IsOnRoad, Pathfinder:GetSearchStatus/KillSearch)
** ========================================================================= */

static int32_t sj_dir_anim_play_anim_r26(void *proxy, const char *anim, int32_t loop)
{
  typedef void (*anim_play_fn)(void *comp, const SjHashedStr *hs, int loop);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = sj_gcstr_strdata_hash_r34(anim);
  hs.pad = 0;
  hs.str = NULL;
  ((anim_play_fn)(g_opt_pie + DST_OFF_DB_ANIM_PLAYANIM_FN))(comp, &hs, loop ? 1 : 0);
  return 0;
}

static int32_t sj_dir_ent_has_any_tag_r26(void *proxy, const char *s1,
                                          const char *s2, const char *s3)
{
  uint8_t *ent;
  uint32_t n;
  const uint32_t *base;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  n = *(const uint32_t *)(ent + 0x160);
  if (n == 0) return 0;
  base = *(const uint32_t *const *)(ent + 0x150);
  if (sj_tagset_contains_u32(base, n, sj_gcstr_strdata_hash_r34(s1)))
    return 1;
  if (s2 && sj_tagset_contains_u32(base, n, sj_gcstr_strdata_hash_r34(s2)))
    return 1;
  if (s3 && sj_tagset_contains_u32(base, n, sj_gcstr_strdata_hash_r34(s3)))
    return 1;
  return 0;
}

static int32_t sj_dir_ent_has_all_tags_r26(void *proxy, const char *s1,
                                           const char *s2, const char *s3)
{
  uint8_t *ent;
  uint32_t n;
  const uint32_t *base;
  if (!s2 && s3) return -1; /* sparse nil arg -> safe fallback to Opt 64B */
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  n = *(const uint32_t *)(ent + 0x160);
  if (n == 0) return 0;
  base = *(const uint32_t *const *)(ent + 0x150);
  if (!sj_tagset_contains_u32(base, n, sj_gcstr_strdata_hash_r34(s1)))
    return 0;
  if (s2 && !sj_tagset_contains_u32(base, n, sj_gcstr_strdata_hash_r34(s2)))
    return 0;
  if (s3 && !sj_tagset_contains_u32(base, n, sj_gcstr_strdata_hash_r34(s3)))
    return 0;
  return 1;
}

static int32_t sj_dir_gcreep_on_creep(void *proxy, double x, double y, double z)
{
  typedef uint8_t (*on_creep_fn)(void *gc, const float *pos);
  void *gc = *(void *const *)((const uint8_t *)proxy + 0x08);
  float pos[3];
  if (!gc) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  return ((on_creep_fn)(g_opt_pie + DST_OFF_DB_GCREEP_ONCREEP_FN))(gc, pos) ? 1 : 0;
}

static int32_t sj_dir_roadmgr_is_on_road(void *proxy, double x, double y, double z)
{
  typedef uint8_t (*is_on_road_fn)(void *rm, const float *pos);
  void *rm = *(void *const *)((const uint8_t *)proxy + 0x08);
  float pos[3];
  if (!rm) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  return ((is_on_road_fn)(g_opt_pie + DST_OFF_DB_ROADMGR_ISONROAD_FN))(rm, pos) ? 1 : 0;
}

static int32_t sj_dir_pf_get_search_status(void *proxy, int32_t handle, double *out)
{
  typedef uint8_t (*pf_get_status_fn)(void *pf, intptr_t h, uint32_t *out_st);
  void *pf = *(void *const *)((const uint8_t *)proxy + 0x08);
  uint32_t st = 2u;
  if (!pf) return -1;
  if (!((pf_get_status_fn)(g_opt_pie + DST_OFF_DB_PF_GETSTATUS_FN))(pf, (intptr_t)handle, &st))
    return 0; /* nil */
  out[0] = (double)st;
  return 1;
}

static int32_t sj_dir_pf_kill_search(void *proxy, int32_t handle)
{
  typedef void (*pf_kill_fn)(void *pf, intptr_t h);
  void *pf = *(void *const *)((const uint8_t *)proxy + 0x08);
  if (!pf) return -1;
  ((pf_kill_fn)(g_opt_pie + DST_OFF_DB_PF_KILLSEARCH_FN))(pf, (intptr_t)handle);
  return 0;
}

static const SjDirectSpec g_dst_direct_specs_r26[] = {
  { "Entity", "HasAnyTag", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENT_HASANYTAG, DST_OFF_ENT_HAS_ANY_TAG, 1,
    (void *)sj_dir_ent_has_any_tag_r26, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_OPT_STR_PTR, SJ_DARG_OPT_STR_PTR },
    SJ_DRET_BOOL, SJ_DCALL_PURE_READ, NULL },
  { "Entity", "HasAllTags", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENT_HASALLTAGS, DST_OFF_ENT_HAS_ALL_TAGS, 1,
    (void *)sj_dir_ent_has_all_tags_r26, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_OPT_STR_PTR, SJ_DARG_OPT_STR_PTR },
    SJ_DRET_BOOL, SJ_DCALL_PURE_READ, NULL },
  { "GroundCreep", "OnCreep", DST_OFF_DB_GCREEP_THUNK, DST_OFF_DB_GCREEP_CN,
    DST_OFF_DB_GCREEP_ONCREEP, DST_OFF_DB_GCREEP_ONCREEP_M, 1,
    (void *)sj_dir_gcreep_on_creep, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM },
    SJ_DRET_BOOL, SJ_DCALL_PURE_READ, NULL },
  { "RoadManager", "IsOnRoad", DST_OFF_DB_ROADMGR_THUNK, DST_OFF_DB_ROADMGR_CN,
    DST_OFF_DB_ROADMGR_ISONROAD, DST_OFF_DB_ROADMGR_ISONROAD_M, 1,
    (void *)sj_dir_roadmgr_is_on_road, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM },
    SJ_DRET_BOOL, SJ_DCALL_PURE_READ, NULL },
  { "Pathfinder", "GetSearchStatus", DST_OFF_DB_PATHFINDER_THUNK, DST_OFF_DB_PATHFINDER_CN,
    DST_OFF_DB_PF_GETSTATUS, DST_OFF_DB_PF_GETSTATUS_M, 1,
    (void *)sj_dir_pf_get_search_status, 2, 3,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32, SJ_DARG_OUT3_PTR },
    SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Pathfinder", "KillSearch", DST_OFF_DB_PATHFINDER_THUNK, DST_OFF_DB_PATHFINDER_CN,
    DST_OFF_DB_PF_KILLSEARCH, DST_OFF_DB_PF_KILLSEARCH_M, 1,
    (void *)sj_dir_pf_kill_search, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 },
    SJ_DRET_VOID, 0, NULL },
};

/* Opt 70E: Direct-Bridge Round 27 (+4 new leaves + PlaySound 2..3-arg & SetRayTestOnBB upgrades). */
static int32_t sj_dir_sound_play_r27(void *proxy, const char *ev_str,
                                     const char *name_str)
{
  typedef void (*snd_play1_fn)(void *comp, const char *ev, void *p3,
                               int flag, float vol);
  typedef void (*snd_play2_fn)(void *comp, const SjHashedStr *hs,
                               const char *ev, int flag, float vol);
  typedef void (*hs_ctor_fn)(SjHashedStr *hs, const char *s);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  if (!name_str || name_str[0] == '\0') {
    ((snd_play1_fn)(g_opt_pie + DST_OFF_DB_SOUND_PLAY1_FN))(
        comp, ev_str, NULL, 0, 1.0f);
  } else {
    SjHashedStr hs;
    ((hs_ctor_fn)(g_opt_pie + DST_OFF_HASHED_STR_CTOR))(&hs, name_str);
    ((snd_play2_fn)(g_opt_pie + DST_OFF_DB_SOUND_PLAY2_FN))(
        comp, &hs, ev_str, 0, 1.0f);
  }
  return 0;
}

static int32_t sj_dir_sound_set_param_r27(void *proxy, const char *name_str,
                                          const char *param_str, double val)
{
  typedef void (*snd_setparam_fn)(void *comp, const SjHashedStr *hs,
                                  const char *param, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = sj_gcstr_strdata_hash_r34(name_str);
  hs.pad = 0;
  hs.str = NULL;
  ((snd_setparam_fn)(g_opt_pie + DST_OFF_DB_SOUND_SETPARAM_FN))(
      comp, &hs, param_str, (float)val);
  return 0;
}

static int32_t sj_dir_anim_set_cs_build_override_r27(void *proxy,
                                                     const char *s1,
                                                     const char *s2,
                                                     const char *s3)
{
  typedef void (*anim_setcsbo_fn)(void *comp, const SjHashedStr *h1,
                                  const SjHashedStr *h2, const SjHashedStr *h3);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr h1, h2, h3;
  if (!comp) return -1;
  h1.hash = sj_gcstr_strdata_hash_r34(s1); h1.pad = 0; h1.str = NULL;
  h2.hash = sj_gcstr_strdata_hash_r34(s2); h2.pad = 0; h2.str = NULL;
  h3.hash = sj_gcstr_strdata_hash_r34(s3); h3.pad = 0; h3.str = NULL;
  ((anim_setcsbo_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETCSBO_FN))(comp, &h1, &h2, &h3);
  return 0;
}

static int32_t sj_dir_ent_retire_r27(void *proxy)
{
  typedef void (*ent_retire_fn)(void *ent);
  return sj_dir_ent_retire_impl_linux(
      proxy, (ent_retire_fn)(g_opt_pie + DST_OFF_DB_ENTITY_RETIRE_FN));
}

static int32_t sj_dir_ent_set_parent_nil_r27(void *proxy, const char *opt_str)
{
  typedef void (*ent_setparent_c_fn)(void *child, void *parent, uint8_t flag);
  uint8_t *ent;
  int decision;
  if (opt_str != NULL)
    return -1; /* Non-nil string -> safe fallback. */
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  decision = sj_dir_ent_setparent_check_linux(ent, NULL, g_opt_setparent_defer_r29);
  if (decision <= 0)
    return decision;
  ((ent_setparent_c_fn)(g_opt_pie + DST_OFF_ENT_SETPARENT_FN))(ent, NULL, 0u);
  return 0;
}

/* Opt 71A-Part2 + STARVEJIT-31: Full Direct-Bridge Entity:SetParent(parent_ent_or_nil)
   using SJ_DARG_OPT_UDATA_THIS with complete zero-Lua-reentry guard. */
#ifdef STARVEJIT_HAS_R28_BRIDGE_HELPERS
static int32_t sj_dir_ent_set_parent_r28(void *self_proxy, void *parent_proxy)
{
  typedef void (*ent_setparent_c_fn)(void *ent, void *parent, uint8_t keep_world);
  uint8_t *ent, *parent_ent = NULL;
  int decision;
  SJ_RESOLVE_ENTITY_PROXY(self_proxy, ent);
  if (!ent)
    return 0;
  if (parent_proxy != NULL) {
    SJ_RESOLVE_ENTITY_PROXY(parent_proxy, parent_ent);
    if (!parent_ent)
      return 0; /* Exact match to EntityProxy::SetParent 0x1b04d3: invalid parent -> no-op. */
  }
  decision = sj_dir_ent_setparent_check_linux(ent, parent_ent, g_opt_setparent_defer_r29);
  if (decision <= 0)
    return decision; /* 0 = no-op, -1 = clean pre-mutation bail to stock */
  ((ent_setparent_c_fn)(g_opt_pie + DST_OFF_ENT_SETPARENT_FN))(ent, parent_ent, 0u);
  return 0;
}
#endif

static const SjDirectSpec g_dst_direct_specs_r27[] = {
  { "SoundEmitter", "SetParameter", DST_OFF_DB_SOUND_THUNK, DST_OFF_DB_SOUND_CN,
    DST_OFF_DB_SOUND_SETPARAM, DST_OFF_DB_SOUND_SETPARAM_M, 1,
    (void *)sj_dir_sound_set_param_r27, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_STR_PTR, SJ_DARG_NUM },
    SJ_DRET_VOID, 0, NULL },
  { "AnimState", "SetClientsideBuildOverride", DST_OFF_DB_ANIM_THUNK, DST_OFF_DB_ANIM_CN,
    DST_OFF_DB_ANIM_SETCSBO, DST_OFF_DB_ANIM_SETCSBO_M, 1,
    (void *)sj_dir_anim_set_cs_build_override_r27, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_STR_PTR, SJ_DARG_STR_PTR },
    SJ_DRET_VOID, 0, NULL },
  { "Entity", "Retire", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_RETIRE, DST_OFF_DB_ENTITY_RETIRE_M, 1,
    (void *)sj_dir_ent_retire_r27, 1, 1,
    { SJ_DARG_SELF_THIS },
    SJ_DRET_VOID, 0, NULL },
  { "Entity", "SetParent", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENTITY_SETPARENT, DST_OFF_DB_ENTITY_SETPARENT_M, 1,
    (void *)sj_dir_ent_set_parent_nil_r27, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OPT_STR_PTR },
    SJ_DRET_VOID, 0, NULL },
};

/* Opt 71F-2: Direct-Bridge guarded net_entity:set(nil) & net_entity:set_local(nil).
   In Build 765779, nil encodes as UINT64_MAX (UNASSIGNED_NETWORK_ID), NOT 0ULL! */
static int32_t sj_dir_nv_entity_set_nil_r28(void *nv, const char *opt_str)
{
  uint8_t *n = (uint8_t *)nv;
  if (opt_str != NULL || *(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_ENTITY)
    return -1;
  if (*(const uint64_t *)(n + 0x38) != UINT64_MAX) {
    *(uint64_t *)(n + 0x38) = UINT64_MAX;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

static int32_t sj_dir_nv_entity_set_local_nil_r28(void *nv, const char *opt_str)
{
  uint8_t *n = (uint8_t *)nv;
  if (opt_str != NULL || *(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_ENTITY)
    return -1;
  *(uint64_t *)(n + 0x38) = UINT64_MAX;
  sj_nv_mark_set_local(n);
  return 0;
}

static const SjDirectSpec g_dst_direct_specs_r28[] = {
  { "net_entity", "set", DST_OFF_DB_NV_ENTITY_THUNK, DST_OFF_DB_NV_ENTITY_CN,
    DST_OFF_DB_NV_ENTITY_SET, 0x41UL, 0,
    (void *)sj_dir_nv_entity_set_nil_r28, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OPT_STR_PTR },
    SJ_DRET_VOID, 0, NULL },
  { "net_entity", "set_local", DST_OFF_DB_NV_ENTITY_THUNK, DST_OFF_DB_NV_ENTITY_CN,
    DST_OFF_DB_NV_ENTITY_SETLOCAL, 0x39UL, 0,
    (void *)sj_dir_nv_entity_set_local_nil_r28, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_OPT_STR_PTR },
    SJ_DRET_VOID, 0, NULL },
};

/* =========================================================================
** Opt 73E (direct-r30): +8 Pure Direct-Bridge Leaves (257 -> 265) +
** Fast Zero-Lua-API TValue Hooks (GetTileCoordsAtPoint, GetTileXYAtPoint,
** toarrayornil).
** ========================================================================= */
static int32_t sj_dir_map_get_tile_center_pt_r30(void *proxy, double x,
                                                 double z, double *out)
{
  typedef void (*map_tcenter_fn)(void *map, const float *pos, float *out2);
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3], res[2];
  if (!map) return -1;
  pos[0] = (float)x; pos[1] = 0.0f; pos[2] = (float)z;
  res[0] = 0.0f; res[1] = 0.0f;
  ((map_tcenter_fn)(g_opt_pie + DST_OFF_DB_MAP_GETTILECENTER_FN))(map, pos, res);
  out[0] = (double)res[0];
  out[1] = 0.0;
  out[2] = (double)res[1];
  return 0;
}

static int32_t sj_dir_map_is_not_valid_ground_r30(void *proxy, double x,
                                                  double y, double z)
{
  typedef uint8_t (*map_notval_fn)(void *map, const float *pos);
  uint8_t *map = sj_resolve_comp_proxy((uint8_t *)proxy);
  float pos[3];
  if (!map) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  return ((map_notval_fn)(g_opt_pie + DST_OFF_DB_MAP_ISNOTVALGND_FN))(map, pos) ? 1 : 0;
}

static double sj_dir_map_get_node_id_r30(void *proxy, double x, double y, double z)
{
  typedef uint16_t (*map_nodeid_fn)(void *map, const float *pos);
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  if (!map) return 0.0;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  return (double)((map_nodeid_fn)(g_opt_pie + DST_OFF_DB_MAP_GETNODEID_FN))(map, pos);
}

static int32_t sj_dir_pf_has_static_hoppable_r30(void *proxy, double x,
                                                 double y, double z)
{
  typedef void (*pf_pos2cell_fn)(void *pf, const float *pos, uint64_t *cell);
  typedef uint8_t (*pf_cell_bool_fn)(void *pf, const uint64_t *cell);
  uint8_t *pf = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  uint64_t cell = 0ULL;
  if (!pf) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  ((pf_pos2cell_fn)(g_opt_pie + DST_OFF_DB_PF_POS2CELL_FN))(pf, pos, &cell);
  return ((pf_cell_bool_fn)(g_opt_pie + DST_OFF_DB_PF_HASHOPPABLE_FN))(pf, &cell) ? 1 : 0;
}

static int32_t sj_dir_pf_has_wall_r30(void *proxy, double x, double y, double z)
{
  typedef void (*pf_pos2cell_fn)(void *pf, const float *pos, uint64_t *cell);
  typedef uint8_t (*pf_cell_bool_fn)(void *pf, const uint64_t *cell);
  uint8_t *pf = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  uint64_t cell = 0ULL;
  if (!pf) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  ((pf_pos2cell_fn)(g_opt_pie + DST_OFF_DB_PF_POS2CELL_FN))(pf, pos, &cell);
  return ((pf_cell_bool_fn)(g_opt_pie + DST_OFF_DB_PF_HASWALL_FN))(pf, &cell) ? 1 : 0;
}

static int32_t sj_dir_ent_set_selected_r30(void *proxy, int32_t sel)
{
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (ent)
    ent[0xf9] = (sel != 0) ? 1u : 0u;
  return 0;
}

static int32_t sj_dir_ent_can_predict_mvmt_r30(void *proxy)
{
  typedef uint8_t (*ent_pred_fn)(void *ent);
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  return ((ent_pred_fn)(g_opt_pie + DST_OFF_DB_ENT_CANPREDICTMVMT_FN))(ent) ? 1 : 0;
}

static int32_t sj_dir_ent_flush_local_dirty_nv_r30(void *proxy)
{
  /* v1.1.7 (Verifier #3): When dirty local netvars exist, cEntity::FlushLocalDirtyNetVars
     (0x1ae2e0) calls PushEntityEvent (0x1a2680) -> lua_pcall (0x421200). Bail out (-1)
     to stock EntityProxy::FlushLocalDirtyNetVars (0x1afc00) when flush is needed; stay
     on the zero-call inline leaf fast path (return 0) when entity is clean/no-netcomp. */
  return sj_dir_ent_flush_local_dirty_nv_impl(proxy);
}

static const SjDirectSpec g_dst_direct_specs_r30[] = {
  { "Map", "GetTileCenterPoint", DST_OFF_DB_MAP_THUNK, DST_OFF_DB_MAP_CN,
    DST_OFF_DB_MAP_GETTILECENTER, DST_OFF_DB_MAP_GETTILECENTER_M, 1,
    (void *)sj_dir_map_get_tile_center_pt_r30, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_OUT3_PTR },
    SJ_DRET_NUM3, SJ_DCALL_PURE_READ, NULL },
  { "Map", "IsNotValidGroundAtPoint", DST_OFF_DB_MAP_THUNK, DST_OFF_DB_MAP_CN,
    DST_OFF_DB_MAP_ISNOTVALGND, DST_OFF_DB_MAP_ISNOTVALGND_M, 1,
    (void *)sj_dir_map_is_not_valid_ground_r30, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM },
    SJ_DRET_BOOL, SJ_DCALL_PURE_READ, NULL },
  { "Map", "GetNodeIdAtPoint", DST_OFF_DB_MAP_THUNK, DST_OFF_DB_MAP_CN,
    DST_OFF_DB_MAP_GETNODEID, DST_OFF_DB_MAP_GETNODEID_M, 1,
    (void *)sj_dir_map_get_node_id_r30, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM },
    SJ_DRET_NUM, SJ_DCALL_PURE_READ, NULL },
  { "Pathfinder", "HasStaticHoppablePlatform", DST_OFF_DB_PATHFINDER_THUNK, DST_OFF_DB_PATHFINDER_CN,
    DST_OFF_DB_PF_HASHOPPABLE, DST_OFF_DB_PF_HASHOPPABLE_M, 1,
    (void *)sj_dir_pf_has_static_hoppable_r30, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM },
    SJ_DRET_BOOL, SJ_DCALL_PURE_READ, NULL },
  { "Pathfinder", "HasWall", DST_OFF_DB_PATHFINDER_THUNK, DST_OFF_DB_PATHFINDER_CN,
    DST_OFF_DB_PF_HASWALL, DST_OFF_DB_PF_HASWALL_M, 1,
    (void *)sj_dir_pf_has_wall_r30, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM },
    SJ_DRET_BOOL, SJ_DCALL_PURE_READ, NULL },
  { "Entity", "SetSelected", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENT_SETSELECTED, DST_OFF_DB_ENT_SETSELECTED_M, 1,
    (void *)sj_dir_ent_set_selected_r30, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL },
    SJ_DRET_VOID, 0, NULL },
  { "Entity", "CanPredictMovement", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENT_CANPREDICTMVMT, DST_OFF_DB_ENT_CANPREDICTMVMT_M, 1,
    (void *)sj_dir_ent_can_predict_mvmt_r30, 1, 1,
    { SJ_DARG_SELF_THIS },
    SJ_DRET_BOOL, SJ_DCALL_PURE_READ, NULL },
  { "Entity", "FlushLocalDirtyNetVars", DST_OFF_DB_ENTITY_THUNK, DST_OFF_DB_ENTITY_CN,
    DST_OFF_DB_ENT_FLUSHLOCALNV, DST_OFF_DB_ENT_FLUSHLOCALNV_M, 1,
    (void *)sj_dir_ent_flush_local_dirty_nv_r30, 1, 1,
    { SJ_DARG_SELF_THIS },
    SJ_DRET_VOID, 0, NULL },
};

#ifdef STARVEJIT_HAS_R32_BRIDGE_HELPERS
/* Opt 74E-1: Direct-Bridge SJ_DRET_NUM2 pure read-only leaves for
   Map:GetTileCoordsAtPoint (0x528640 -> 0x0e6d20) and
   Map:GetTileXYAtPoint (0x528980 -> 0x0e6b60), eliminating locomotor.lua:1440
   trace breaks! Both C++ functions ignore pos[1] (y), matching GetTileCenterPoint. */
static int32_t sj_dir_map_get_tile_coords_r33(void *proxy, double x,
                                              double z, double *out)
{
  typedef float *(*map_tcoords_fn)(float out2[2], void *map, const float pos[3]);
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3], res[2];
  if (!map) return -1;
  pos[0] = (float)x; pos[1] = 0.0f; pos[2] = (float)z;
  res[0] = 0.0f; res[1] = 0.0f;
  ((map_tcoords_fn)(g_opt_pie + DST_OFF_MAP_GETTILECOORDS_FN))(res, map, pos);
  sj_map_tile_coords_pack_r33(res[0], res[1], out);
  return 0;
}

static int32_t sj_dir_map_get_tile_xy_r33(void *proxy, double x,
                                          double z, double *out)
{
  typedef void (*map_txy_fn)(void *map, const float pos[3], int32_t *out_x, int32_t *out_y);
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  int32_t tx = 0, ty = 0;
  if (!map) return -1;
  pos[0] = (float)x; pos[1] = 0.0f; pos[2] = (float)z;
  ((map_txy_fn)(g_opt_pie + DST_OFF_MAP_GETTILEXY_FN))(map, pos, &tx, &ty);
  sj_map_tile_xy_pack_r33(tx, ty, out);
  return 0;
}

static const SjDirectSpec g_dst_direct_specs_r33[] = {
  { "Map", "GetTileCoordsAtPoint", DST_OFF_DB_MAP_THUNK, DST_OFF_DB_MAP_CN,
    DST_OFF_DB_MAP_GETTILECOORDS, DST_OFF_MAP_GETTILECOORDS_M, 1,
    (void *)sj_dir_map_get_tile_coords_r33, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_OUT3_PTR },
    SJ_DRET_NUM2, SJ_DCALL_PURE_READ | SJ_DCALL_NO_TAB_MUT, NULL },
  { "Map", "GetTileXYAtPoint", DST_OFF_DB_MAP_THUNK, DST_OFF_DB_MAP_CN,
    DST_OFF_DB_MAP_GETTILEXY, DST_OFF_MAP_GETTILEXY_M, 1,
    (void *)sj_dir_map_get_tile_xy_r33, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_OUT3_PTR },
    SJ_DRET_NUM2, SJ_DCALL_PURE_READ | SJ_DCALL_NO_TAB_MUT, NULL },
};

/* Opt 75D-1: Wave 12 Direct-Bridge (+4 new leaves: 267 -> 271). */
static int32_t sj_dir_pf_get_path_tile_index_r34(void *proxy, double x,
                                                 double z, double *out)
{
  typedef void (*pf_tile_idx_fn)(void *pf, const float pos[3], int32_t out_xy[2]);
  const uint8_t *pf = *(const uint8_t *const *)((const uint8_t *)proxy + 0x08);
  float pos[3];
  int32_t xy[2] = { 0, 0 };
  if (!pf || *(const void *const *)(pf + 0x20) == NULL)
    return -1;
  pos[0] = (float)x;
  pos[1] = 0.0f;
  pos[2] = (float)z;
  ((pf_tile_idx_fn)(g_opt_pie + DST_OFF_DB_PF_GETPATHTILEIDX_FN))((void *)pf, pos, xy);
  sj_pf_tile_index_pack_r34(xy[0], xy[1], out);
  return 0;
}

static double sj_dir_sim_get_real_time_r34(void *proxy)
{
  (void)proxy;
  return sj_sim_realtime_ms_r34((int64_t)clock());
}

static int32_t sj_dir_phys_clear_local_cmask_r34(void *proxy)
{
  typedef void (*phys_setlocal_fn)(void *comp, int16_t mask);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_setlocal_fn)(g_opt_pie + DST_OFF_DB_PHYS_SETLOCALCMASK_FN))(comp, -1);
  return 0;
}

static int32_t sj_dir_phys_set_local_cmask_r34(void *proxy, int32_t mask)
{
  typedef void (*phys_setlocal_fn)(void *comp, int16_t mask);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_setlocal_fn)(g_opt_pie + DST_OFF_DB_PHYS_SETLOCALCMASK_FN))(comp, (int16_t)mask);
  return 0;
}

static const SjDirectSpec g_dst_direct_specs_r34[] = {
  { "Pathfinder", "GetPathTileIndexFromPoint", DST_OFF_DB_PATHFINDER_THUNK, DST_OFF_DB_PATHFINDER_CN,
    DST_OFF_DB_PF_GETPATHTILEIDX, DST_OFF_DB_PF_GETPATHTILEIDX_M, 1,
    (void *)sj_dir_pf_get_path_tile_index_r34, 4, 4,
    { SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_OUT3_PTR },
    SJ_DRET_NUM2, SJ_DCALL_PURE_READ | SJ_DCALL_NO_TAB_MUT, NULL },
  { "Sim", "GetRealTime", DST_OFF_DB_SIM_THUNK, DST_OFF_DB_SIM_CN,
    DST_OFF_DB_SIM_GETREALTIME, DST_OFF_DB_SIM_GETREALTIME_M, 1,
    (void *)sj_dir_sim_get_real_time_r34, 1, 1,
    { SJ_DARG_SELF_THIS },
    SJ_DRET_NUM, SJ_DCALL_NO_TAB_MUT, NULL },
  { "Physics", "ClearLocalCollisionMask", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYS_CLRLOCALCMASK, DST_OFF_DB_PHYS_CLRLOCALCMASK_M, 1,
    (void *)sj_dir_phys_clear_local_cmask_r34, 1, 1,
    { SJ_DARG_SELF_THIS },
    SJ_DRET_VOID, 0, NULL },
  { "Physics", "SetLocalCollisionMask", DST_OFF_DB_PHYSICS_THUNK, DST_OFF_DB_PHYSICS_CN,
    DST_OFF_DB_PHYS_SETLOCALCMASK, DST_OFF_DB_PHYS_SETLOCALCMASK_M, 1,
    (void *)sj_dir_phys_set_local_cmask_r34, 2, 2,
    { SJ_DARG_SELF_THIS, SJ_DARG_INT32 },
    SJ_DRET_VOID, 0, NULL },
};
#endif

#endif /* !STARVEJIT_OPT_UNIT_TEST && STARVEJIT_HAS_DIRECT_CFUNC */
