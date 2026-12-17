/* Opt 64A / Opt 61B: Guarded Direct-Bridge for Physics::SetSphere/SetCapsule/
   SetCylinder (cPhysicsComponent::SetShape). Transitive disassembly proof on
   both Build 765779 Win64 EXEs: UpdateActiveState (srv 0x09a040 / cli 0x0a5850)
   is the ONLY Lua-reaching callee. Prove zero Lua re-entry BEFORE calling
   SetShape and suppress notify_lua only when OnPhysicsWake is proven a no-op! */
static int32_t sj_srv_dir_phys_set_shape_guarded(void *proxy, int32_t shape_type,
                                                 double r, double h)
{
  typedef void (*fn_t)(void *, int32_t, float, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  const uint8_t *old_body;
  int notify_lua, want_after, act;
  if (!comp || !g_srv_phys_update_active_hooked)
    return -1;
  old_body = *(const uint8_t *const *)(comp + 0x78);
  /* Exact match to SetShape (+0x163..+0x181):
     notify_lua = (old_body == NULL || old_body->m_broadphaseHandle != NULL). */
  notify_lua = (!old_body || *(void *const *)(old_body + 0xc8) != NULL) ? 1 : 0;
  want_after = sj_srv_phys_should_be_active(comp);
  /* Newly created btRigidBody has m_broadphaseHandle == NULL (in_world == 0). */
  act = sj_srv_phys_direct_action_decide(1, 0, want_after, notify_lua,
                                         (want_after && notify_lua)
                                             ? sj_srv_phys_can_skip_wake_readonly(comp)
                                             : 0);
  if (act < 0)
    return -1;
  g_srv_phys_in_direct_bridge = 1;
  if (act == 1) g_srv_phys_suppress_wake_lua = 1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_shape))(
      comp, shape_type, (float)r, (float)h);
  g_srv_phys_suppress_wake_lua = 0;
  g_srv_phys_in_direct_bridge = 0;
  return 0;
}

static int32_t sj_srv_dir_phys_set_sphere(void *proxy, double r)
{
  return sj_srv_dir_phys_set_shape_guarded(proxy, 2, r, 0.0);
}

static int32_t sj_srv_dir_phys_set_capsule(void *proxy, double r, double h)
{
  return sj_srv_dir_phys_set_shape_guarded(proxy, 1, r, h);
}

static int32_t sj_srv_dir_phys_set_cylinder(void *proxy, double r, double h)
{
  return sj_srv_dir_phys_set_shape_guarded(proxy, 3, r, h);
}

/* --- Wave 2/4 AnimState leaves --- */
static int32_t sj_srv_dir_anim_play_r26(void *proxy, const char *anim, int32_t loop)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { 0, 0, NULL };
  if (!comp) return -1;
  hs.hash = sj_srv_strptr_klei_hash(anim);
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_play))(comp, &hs, loop ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_anim_push2(void *proxy, uint32_t hash, int32_t loop)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_push))(comp, &hs, loop ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_anim_set_build(void *proxy, uint32_t hash)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_build))(comp, &hs);
  return 0;
}

static int32_t sj_srv_dir_anim_build_has_sym(void *proxy, uint32_t hash)
{
  typedef uint8_t (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_buildhassym))(comp, &hs) ? 1 : 0;
}

static int32_t sj_srv_dir_anim_set_bank(void *proxy, uint32_t hash)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_bank))(comp, &hs);
  return 0;
}

static int32_t sj_srv_dir_anim_set_bank_play(void *proxy, uint32_t bank_h, uint32_t anim_h)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *, const SjMsvcHashedString *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hb = { bank_h, 0, NULL };
  SjMsvcHashedString ha = { anim_h, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_bankplay))(comp, &hb, &ha, 0);
  return 0;
}

static int32_t sj_srv_dir_anim_set_layer(void *proxy, int32_t layer)
{
  typedef void (*fn_t)(void *, int32_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_layer))(comp, layer);
  return 0;
}

static int32_t sj_srv_dir_anim_get_layer(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t *anim;
  if (!comp) return -1;
  anim = *(uint8_t **)(comp + 0xf0);
  if (!anim) return -1;
  out[0] = (double)(*(const int32_t *)(anim + 0x4c));
  return 1;
}

static int32_t sj_srv_dir_anim_set_scale(void *proxy, double sx, double sy)
{
  typedef void (*fn_t)(void *, const float[2]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float s[2];
  if (!comp) return -1;
  s[0] = (float)sx; s[1] = (float)sy;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_scale))(comp, s);
  return 0;
}

static int32_t sj_srv_dir_anim_set_dtest(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_dtest))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_anim_set_dwrite(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_dwrite))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_anim_set_dbias(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_dbias))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_anim_hide(void *proxy, uint32_t hash)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_hide))(comp, &hs);
  return 0;
}

static int32_t sj_srv_dir_anim_show(void *proxy, uint32_t hash)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_show))(comp, &hs);
  return 0;
}

static int32_t sj_srv_dir_anim_hide_sym(void *proxy, uint32_t hash)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_hide_sym))(comp, &hs);
  return 0;
}

static int32_t sj_srv_dir_anim_show_sym(void *proxy, uint32_t hash)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_show_sym))(comp, &hs);
  return 0;
}

static int32_t sj_srv_dir_anim_pause(void *proxy)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_paused))(comp, 1);
  return 0;
}

static int32_t sj_srv_dir_anim_resume(void *proxy)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_paused))(comp, 0);
  return 0;
}

static int32_t sj_srv_dir_anim_set_pct(void *proxy, uint32_t hash, double pct)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_pct))(comp, &hs, (float)pct);
  return 0;
}

static int32_t sj_srv_dir_anim_set_hue(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_hue))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_anim_set_sat(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_sat))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_anim_set_bri(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_bri))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_anim_set_time(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_time))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_anim_set_frame(void *proxy, int32_t f)
{
  typedef void (*fn_t)(void *, int32_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_frame))(comp, f);
  return 0;
}

static int32_t sj_srv_dir_anim_clr_allsym(void *proxy)
{
  typedef void (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_clr_allsym))(comp);
  return 0;
}

static int32_t sj_srv_dir_anim_clr_sym(void *proxy, uint32_t hash)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_clr_sym))(comp, &hs);
  return 0;
}

static int32_t sj_srv_dir_anim_set_finoff(void *proxy, int32_t v)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  if (v > 7) v = 7;
  if (v < -7) v = -7;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_finoff))(comp, (uint8_t)(int8_t)v);
  return 0;
}

static int32_t sj_srv_dir_anim_set_sortord(void *proxy, int32_t v)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  if (v > 3) v = 3;
  if (v < -3) v = -3;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_sortord))(comp, (uint8_t)(int8_t)v);
  return 0;
}

static int32_t sj_srv_dir_anim_get_sortord(void *proxy, double *out)
{
  typedef int8_t (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t *anim;
  void *const *vtbl;
  if (!comp) return -1;
  anim = *(uint8_t **)(comp + 0xf0);
  if (!anim) return -1;
  vtbl = *(void *const *const *)anim;
  out[0] = (double)((fn_t)vtbl[2])(anim); /* +0x10 */
  return 1;
}

static int32_t sj_srv_dir_anim_set_orient1(void *proxy, int32_t o)
{
  typedef void (*fn_t)(void *, int32_t, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_orient))(comp, o, 0.0f);
  return 0;
}

static int32_t sj_srv_dir_anim_clr_bloom(void *proxy)
{
  typedef void (*fn_t)(void *, const char *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_bloom))(comp, NULL);
  return 0;
}

static int32_t sj_srv_dir_anim_set_bloom(void *proxy, const char *s)
{
  typedef void (*fn_t)(void *, const char *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp || !s) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_bloom))(comp, s);
  return 0;
}

static int32_t sj_srv_dir_anim_set_haunted(void *proxy, int32_t b)
{
  /* Build 765779 cAnimStateComponent::SetHaunted (srv 0x091820 / cli 0x09cbd0)
     takes float in xmm1 (1.0f / 0.0f), NOT uint8_t in edx (Verifier #3 Check A). */
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_haunted))(comp, b ? 1.0f : 0.0f);
  return 0;
}

static int32_t sj_srv_dir_anim_set_lightovr(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_lightovr))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_anim_set_floatp(void *proxy, double a, double b, double c)
{
  typedef void (*fn_t)(void *, const float[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float v[3];
  if (!comp) return -1;
  v[0] = (float)a; v[1] = (float)b; v[2] = (float)c;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_floatp))(comp, v);
  return 0;
}

static int32_t sj_srv_dir_anim_use_ptfilt(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_use_ptfilt))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_anim_get_curhash(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const uint32_t *)(comp + 0x30));
  return 1;
}

static int32_t sj_srv_dir_anim_get_bankhash(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const uint32_t *)(comp + 0x40));
  return 1;
}

static int32_t sj_srv_dir_anim_make_fdirty(void *proxy)
{
  typedef void (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_make_fdirty))(comp);
  return 0;
}

/* --- Wave 2 Network (+1), Map (+1), Sim (+3), NetworkProxy (9) leaves --- */
static int32_t sj_srv_dir_net_get_age(void *proxy, double *out)
{
  typedef uint8_t *(*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t *cli;
  if (!comp) return -1;
  cli = ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_net_get_client))(comp);
  out[0] = cli ? (double)(*(const uint16_t *)(cli + 0x246)) : 0.0;
  return 1;
}

static double sj_srv_dir_map_get_tile_xy(void *proxy, int32_t tx, int32_t ty)
{
  typedef uint16_t (*fn_t)(void *, int32_t, int32_t);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return 0.0;
  return (double)((fn_t)(g_srv_base + g_srv_rvas->direct.fn_map_get_tile_xy))(comp, tx, ty);
}

static int32_t sj_srv_dir_sim_get_statick(void *proxy, double *out)
{
  uint8_t *sim = *(uint8_t **)proxy;
  if (!sim) return -1;
  out[0] = (double)(*(const uint32_t *)(sim + 0xa0));
  return 1;
}

static int32_t sj_srv_dir_sim_get_timescale(void *proxy, double *out)
{
  uint8_t *sim = *(uint8_t **)proxy;
  if (!sim) return -1;
  out[0] = (double)(*(const float *)(sim + 0x44));
  return 1;
}

static int32_t sj_srv_dir_sim_get_ambcol(void *proxy, double *out3)
{
  uint8_t *sim = *(uint8_t **)proxy;
  uint32_t rgba;
  if (!sim) return -1;
  rgba = *(const uint32_t *)(sim + 0x1cc);
  out3[0] = (double)(rgba & 0xffu);
  out3[1] = (double)((rgba >> 8) & 0xffu);
  out3[2] = (double)((rgba >> 16) & 0xffu);
  return 0;
}

static int32_t sj_srv_dir_np_is_server(void *proxy)
{
  const uint8_t *nm = *(const uint8_t *const *)(g_srv_base + g_srv_rvas->g_netmgr);
  (void)proxy;
  return (nm && nm[0x309] != 0) ? 1 : 0;
}

static int32_t sj_srv_dir_np_is_client(void *proxy)
{
  const uint8_t *nm = *(const uint8_t *const *)(g_srv_base + g_srv_rvas->g_netmgr);
  (void)proxy;
  return (nm && nm[0x308] != 0) ? 1 : 0;
}

static int32_t sj_srv_dir_np_const_true(void *proxy)
{
  (void)proxy;
  return 1;
}

static int32_t sj_srv_dir_np_const_false(void *proxy)
{
  (void)proxy;
  return 0;
}

static int32_t sj_srv_dir_np_client_is_hosting(void *proxy)
{
  const uint8_t *nm = *(const uint8_t *const *)(g_srv_base + g_srv_rvas->g_netmgr);
  (void)proxy;
  return (nm && *(void *const *)(nm + g_srv_rvas->np_is_hosting_off) != NULL) ? 1 : 0;
}

static inline const uint8_t *sj_srv_netmgr_listing(void)
{
  typedef const uint8_t *(*fn_t)(const void *);
  const void *nm = *(void *const *)(g_srv_base + g_srv_rvas->g_netmgr);
  if (!nm) return NULL;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_netmgr_listing))(nm);
}

static int32_t sj_srv_dir_np_get_pvp(void *proxy)
{
  const uint8_t *lst = sj_srv_netmgr_listing();
  (void)proxy;
  return (lst && lst[0x2de] != 0) ? 1 : 0;
}

static int32_t sj_srv_dir_np_get_srvded(void *proxy)
{
  const uint8_t *lst = sj_srv_netmgr_listing();
  (void)proxy;
  return (lst && lst[0x2dc] != 0) ? 1 : 0;
}

static int32_t sj_srv_dir_np_get_srvclihost(void *proxy)
{
  const uint8_t *lst = sj_srv_netmgr_listing();
  (void)proxy;
  return (lst && lst[0x2dd] != 0) ? 1 : 0;
}

static int32_t sj_srv_dir_np_get_maxplayers(void *proxy, double *out)
{
  const uint8_t *lst = sj_srv_netmgr_listing();
  (void)proxy;
  if (!lst) return -1;
  out[0] = (double)(*(const uint16_t *)(lst + 0x262));
  return 1;
}

/* --- Light (10), LightWatcher (4), DynamicShadow (2), MiniMapEntity (3), SoundEmitter (6), Follower (3) --- */
static int32_t sj_srv_dir_light_enable(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_light_enable))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_light_is_enabled(void *proxy)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  return (comp[0x34] != 0) ? 1 : 0;
}

static int32_t sj_srv_dir_light_set_rad(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_light_set_rad))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_light_get_rad(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x2c));
  return 1;
}

static int32_t sj_srv_dir_light_set_falloff(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_light_set_falloff))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_light_get_falloff(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x24));
  return 1;
}

static int32_t sj_srv_dir_light_set_intens(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_light_set_intens))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_light_get_intens(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x28));
  return 1;
}

static int32_t sj_srv_dir_light_set_colour(void *proxy, double r, double g, double b)
{
  typedef void (*col_ctor_fn)(uint32_t *, float, float, float, float);
  typedef void (*setcol_fn)(void *, const uint32_t *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint32_t col = 0;
  if (!comp) return -1;
  ((col_ctor_fn)(g_srv_base + g_srv_rvas->direct.fn_color4_ctor))(&col, (float)r, (float)g, (float)b, 1.0f);
  ((setcol_fn)(g_srv_base + g_srv_rvas->direct.fn_light_set_colour))(comp, &col);
  return 0;
}

static int32_t sj_srv_dir_light_en_climod(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_light_en_climod))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_lw_is_in_light(void *proxy)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  return (comp[0x20] != 0) ? 1 : 0;
}

static int32_t sj_srv_dir_lw_time_in_light(void *proxy, double *out)
{
  typedef float (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((fn_t)(g_srv_base + g_srv_rvas->direct.fn_lw_time_in_light))(comp);
  return 1;
}

static int32_t sj_srv_dir_lw_time_in_dark(void *proxy, double *out)
{
  typedef float (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((fn_t)(g_srv_base + g_srv_rvas->direct.fn_lw_time_in_dark))(comp);
  return 1;
}

static int32_t sj_srv_dir_ds_set_size(void *proxy, double w, double h)
{
  typedef void (*fn_t)(void *, float, float);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ds_set_size))(comp, (float)w, (float)h);
  return 0;
}

static int32_t sj_srv_dir_ds_enable(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ds_enable))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_mm_set_icon(void *proxy, const char *s)
{
  typedef void (*fn_t)(void *, const char *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp || !s) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_mm_set_icon))(comp, s);
  return 0;
}

static int32_t sj_srv_dir_mm_set_prio(void *proxy, int32_t p)
{
  typedef void (*fn_t)(void *, int32_t);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_mm_set_prio))(comp, p);
  return 0;
}

static int32_t sj_srv_dir_mm_set_enabled(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_mm_set_enabled))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_snd_kill(void *proxy, uint32_t hash)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_snd_kill))(comp, &hs);
  return 0;
}

static int32_t sj_srv_dir_snd_killall(void *proxy)
{
  typedef void (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_snd_killall))(comp);
  return 0;
}

static int32_t sj_srv_dir_snd_play_r27(void *proxy, const char *ev_str,
                                       const char *name_str)
{
  typedef void (*fn1_t)(void *, const char *, const void *, float, uint8_t);
  typedef void (*fn2_t)(void *, const SjMsvcHashedString *, const char *, float, uint8_t);
  typedef void (*hs_ctor_t)(SjMsvcHashedString *, const char *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp || !ev_str) return -1;
  if (!name_str || name_str[0] == '\0') {
    ((fn1_t)(g_srv_base + g_srv_rvas->direct.fn_snd_play1))(comp, ev_str, NULL, 1.0f, 0u);
  } else {
    SjMsvcHashedString hs = { 0, 0, NULL };
    ((hs_ctor_t)(g_srv_base + g_srv_rvas->direct.fn_hs_ctor))(&hs, name_str);
    ((fn2_t)(g_srv_base + g_srv_rvas->direct.fn_snd_play2))(comp, &hs, ev_str, 1.0f, 0u);
  }
  return 0;
}

static int32_t sj_srv_dir_snd_set_vol(void *proxy, uint32_t hash, double vol)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_snd_set_vol))(comp, &hs, (float)vol);
  return 0;
}

static int32_t sj_srv_dir_snd_playing(void *proxy, uint32_t hash)
{
  typedef uint8_t (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_snd_playing))(comp, &hs) ? 1 : 0;
}

static int32_t sj_srv_dir_snd_set_mute(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_snd_set_mute))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_fol_set_offset(void *proxy, double x, double y, double z)
{
  typedef void (*fn_t)(void *, const float[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float v[3];
  if (!comp) return -1;
  v[0] = (float)x; v[1] = (float)y; v[2] = (float)z;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_fol_set_offset))(comp, v);
  return 0;
}

static int32_t sj_srv_dir_fol_stop(void *proxy)
{
  /* STARVEJIT-N: Klei Follower:StopFollowing (srv 0x060d90 / cli 0x06bb80)
     invokes cFollowerComponent::FollowSymbol (srv 0x0aa4b0 / cli 0x0b5b20)
     with all 7 arguments: (comp, 0u, &empty_hs, Vector3::ZERO, 0u, 0u, 0u).
     empty_hs uses static "" so comp+0x28 never holds a dangling pointer. */
  typedef void (*fn_t)(void *, uint32_t, const SjMsvcHashedString *,
                       const float[3], uint8_t, uint8_t, uint16_t);
  static const SjMsvcHashedString empty_hs = { 0u, 0u, "" };
  static const float zero_vec3[3] = { 0.0f, 0.0f, 0.0f };
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_fol_stop))(
      comp, 0u, &empty_hs, zero_vec3, 0u, 0u, 0u);
  return 0;
}

static int32_t sj_srv_dir_fol_is_following(void *proxy)
{
  typedef uint8_t (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_fol_is_following))(comp) ? 1 : 0;
}

/* --- Scalar NetVar Direct-Bridge leaves (10 classes x 3 = 30) --- */
SJ_SRV_API int32_t sj_srv_dir_nv_float_val(void *nv, double *out)
{
  out[0] = (double)(*(const float *)((const uint8_t *)nv + 0x40));
  return 1;
}
static int32_t sj_srv_dir_nv_float_set(void *nv, double v)
{
  if (sj_srv_nv_apply_f32((uint8_t *)nv, (float)v, 0))
    sj_srv_nv_mark_dirty(nv);
  return 0;
}
static int32_t sj_srv_dir_nv_float_set_local(void *nv, double v)
{
  sj_srv_nv_apply_f32((uint8_t *)nv, (float)v, 1);
  return 0;
}

SJ_SRV_API int32_t sj_srv_dir_nv_u8_val(void *nv, double *out)
{
  out[0] = (double)(*((const uint8_t *)nv + 0x40));
  return 1;
}
static int32_t sj_srv_dir_nv_u8_set(void *nv, int32_t v)
{
  if (sj_srv_nv_apply_u8((uint8_t *)nv, (uint8_t)v, 0))
    sj_srv_nv_mark_dirty(nv);
  return 0;
}
static int32_t sj_srv_dir_nv_u8_set_local(void *nv, int32_t v)
{
  sj_srv_nv_apply_u8((uint8_t *)nv, (uint8_t)v, 1);
  return 0;
}

static int32_t sj_srv_dir_nv_s16_val(void *nv, double *out)
{
  out[0] = (double)(*(const int16_t *)((const uint8_t *)nv + 0x40));
  return 1;
}
static int32_t sj_srv_dir_nv_u16_val(void *nv, double *out)
{
  out[0] = (double)(*(const uint16_t *)((const uint8_t *)nv + 0x40));
  return 1;
}
static int32_t sj_srv_dir_nv_u16_set(void *nv, int32_t v)
{
  if (sj_srv_nv_apply_u16((uint8_t *)nv, (uint16_t)v, 0))
    sj_srv_nv_mark_dirty(nv);
  return 0;
}
static int32_t sj_srv_dir_nv_u16_set_local(void *nv, int32_t v)
{
  sj_srv_nv_apply_u16((uint8_t *)nv, (uint16_t)v, 1);
  return 0;
}

static int32_t sj_srv_dir_nv_s32_val(void *nv, double *out)
{
  out[0] = (double)(*(const int32_t *)((const uint8_t *)nv + 0x40));
  return 1;
}
static int32_t sj_srv_dir_nv_u32_val(void *nv, double *out)
{
  out[0] = (double)(*(const uint32_t *)((const uint8_t *)nv + 0x40));
  return 1;
}
static int32_t sj_srv_dir_nv_u32_set(void *nv, double v)
{
  uint32_t u = (uint32_t)(int64_t)v;
  if (sj_srv_nv_apply_u32((uint8_t *)nv, u, 0))
    sj_srv_nv_mark_dirty(nv);
  return 0;
}
static int32_t sj_srv_dir_nv_u32_set_local(void *nv, double v)
{
  uint32_t u = (uint32_t)(int64_t)v;
  sj_srv_nv_apply_u32((uint8_t *)nv, u, 1);
  return 0;
}

SJ_SRV_API int32_t sj_srv_dir_nv_bool_val(void *nv)
{
  return (*((const uint8_t *)nv + 0x40) != 0) ? 1 : 0;
}
static int32_t sj_srv_dir_nv_bool_set(void *nv, int32_t v)
{
  if (sj_srv_nv_apply_u8((uint8_t *)nv, v ? 1 : 0, 0))
    sj_srv_nv_mark_dirty(nv);
  return 0;
}
static int32_t sj_srv_dir_nv_bool_set_local(void *nv, int32_t v)
{
  sj_srv_nv_apply_u8((uint8_t *)nv, v ? 1 : 0, 1);
  return 0;
}

static int32_t sj_srv_dir_nv_hash_set(void *nv, uint32_t h)
{
  uint8_t *p = (uint8_t *)nv;
  if (*(uint32_t *)(p + 0x40) != h) {
    *(uint32_t *)(p + 0x40) = h;
    *(void **)(p + 0x48) = NULL;
    sj_srv_nv_mark_dirty(nv);
  } else if (p[0x08] & 0x04u) {
    sj_srv_nv_mark_dirty(nv);
  }
  return 0;
}
static int32_t sj_srv_dir_nv_hash_set_local(void *nv, uint32_t h)
{
  uint8_t *p = (uint8_t *)nv;
  uint8_t fl = p[0x08];
  *(uint32_t *)(p + 0x40) = h;
  *(void **)(p + 0x48) = NULL;
  if (fl != 0x0bu)
    p[0x08] = (uint8_t)(fl | 0x0cu);
  return 0;
}

/* Wave 3 Direct-Bridge (+26 verified zero-Lua-reentry C++ leaf wrappers) */
static int32_t sj_srv_dir_lw_set_lthresh(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return 0;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_lw_set_lthresh))(comp, (float)v);
  return 0;
}
static int32_t sj_srv_dir_lw_set_dthresh(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return 0;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_lw_set_dthresh))(comp, (float)v);
  return 0;
}
static int32_t sj_srv_dir_lw_set_mthresh(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return 0;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_lw_set_mthresh))(comp, (float)v);
  return 0;
}
static int32_t sj_srv_dir_light_get_calcrad(void *proxy, double *out)
{
  const uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return 0;
  out[0] = (double)(*(const float *)(comp + 0x20));
  return 1;
}
static int32_t sj_srv_dir_light_get_colour(void *proxy, double *out3)
{
  const uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out3[0] = (double)((float)comp[0x30] / 255.0f);
  out3[1] = (double)((float)comp[0x31] / 255.0f);
  out3[2] = (double)((float)comp[0x32] / 255.0f);
  return 0;
}
static int32_t sj_srv_dir_light_get_dissr(void *proxy)
{
  const uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return 2;
  return (comp[0x35] != 0u) ? 1 : 0;
}
static int32_t sj_srv_dir_light_set_dissr(void *proxy, int32_t b)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t v = (uint8_t)(b ? 1u : 0u);
  if (!comp) return 0;
  /* Exact match 0x038060: if (comp[0x35] != v) { comp[0x38] ^= 0x40; comp[0x35] = v; } */
  if (comp[0x35] != v) {
    comp[0x38] ^= 0x40u;
    comp[0x35] = v;
  }
  return 0;
}
static int32_t sj_srv_dir_mm_set_canucache(void *proxy, int32_t b)
{
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  /* Exact match 0x066120 -> 0x038950 */
  comp[0x3e] = (uint8_t)(b ? 1u : 0u);
  return 0;
}
static int32_t sj_srv_dir_mm_set_isproxy(void *proxy, int32_t b)
{
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  /* Exact match 0x066150 -> 0x038960 */
  comp[0x3f] = (uint8_t)(b ? 1u : 0u);
  return 0;
}
static int32_t sj_srv_dir_mm_set_alwoutvrs(void *proxy, int32_t b)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t v = (uint8_t)(b ? 1u : 0u);
  if (!comp) return 0;
  /* Exact match 0x066d50 -> 0x038970 */
  if (comp[0x3d] != v) {
    comp[0x3a] |= 0x20u;
    comp[0x3d] = v;
  }
  return 0;
}
static int32_t sj_srv_dir_mm_get_alwoutvrs(void *proxy)
{
  const uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return 2;
  return (comp[0x3d] != 0u) ? 1 : 0;
}
static int32_t sj_srv_dir_snd_overvolmult(void *proxy, double v)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return 0;
  /* Exact match 0x07cc40 -> 0x08bfa0 (MSVC offset 0x90) */
  *(float *)(comp + 0x90) = (float)v;
  return 0;
}
static int32_t sj_srv_dir_gc_on_creep(void *proxy, double x, double y, double z)
{
  typedef uint8_t (*fn_t)(void *, const float *);
  void *gc = *(void **)((uint8_t *)proxy + 0x08);
  float pos[3];
  if (!gc) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_gc_on_creep))(gc, pos) ? 1 : 0;
}
static int32_t sj_srv_dir_rm_is_on_road(void *proxy, double x, double y, double z)
{
  typedef uint8_t (*fn_t)(void *, const float *);
  void *rm = *(void **)((uint8_t *)proxy + 0x08);
  float pos[3];
  if (!rm) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_rm_is_on_road))(rm, pos) ? 1 : 0;
}
static int32_t sj_srv_dir_pf_has_wall(void *proxy, double x, double y, double z)
{
  typedef void (*w2t_fn)(void *, const float *, int32_t *);
  typedef uint8_t (*hw_fn)(void *, const int32_t *);
  void *pf = *(void **)((uint8_t *)proxy + 0x08);
  float pos[3];
  int32_t tile[2] = {0, 0};
  if (!pf) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  ((w2t_fn)(g_srv_base + g_srv_rvas->proxies.pf_world_to_tile))(pf, pos, tile);
  return ((hw_fn)(g_srv_base + g_srv_rvas->direct.fn_pf_has_wall))(pf, tile) ? 1 : 0;
}
static int32_t sj_srv_dir_pf_get_status(void *proxy, int32_t handle, double *out)
{
  typedef uint8_t (*fn_t)(void *, int32_t, int32_t *);
  void *pf = *(void **)((uint8_t *)proxy + 0x08);
  int32_t st = 2;
  if (!pf) return -1;
  if (!((fn_t)(g_srv_base + g_srv_rvas->direct.fn_pf_get_status))(pf, handle, &st))
    return 0;
  out[0] = (double)st;
  return 1;
}
static int32_t sj_srv_dir_pf_kill_search(void *proxy, int32_t handle)
{
  typedef void (*fn_t)(void *, int32_t);
  void *pf = *(void **)((uint8_t *)proxy + 0x08);
  if (!pf) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_pf_kill_search))(pf, handle);
  return 0;
}
static int32_t sj_srv_dir_map_is_notvalid(void *proxy, double x, double y, double z)
{
  typedef uint8_t (*fn_t)(void *, const float *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float pos[3];
  if (!comp) return 2;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_map_is_notvalid))(comp, pos) ? 1 : 0;
}
static double sj_srv_dir_map_get_nodeid_pt(void *proxy, double x, double y, double z)
{
  typedef uint16_t (*fn_t)(void *, const float *);
  void *map = *(void **)((uint8_t *)proxy + 0x08);
  float pos[3];
  if (!map) return 0.0;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  return (double)((fn_t)(g_srv_base + g_srv_rvas->direct.fn_map_get_nodeid_pt))(map, pos);
}
static double sj_srv_dir_map_get_tilenode(void *proxy, int32_t tx, int32_t ty)
{
  typedef uint16_t (*fn_t)(void *, int32_t, int32_t);
  void *map = *(void **)((uint8_t *)proxy + 0x08);
  if (!map) return 0.0;
  return (double)((fn_t)(g_srv_base + g_srv_rvas->direct.fn_map_get_tilenode))(map, tx, ty);
}
static double sj_srv_dir_map_get_island(void *proxy, double x, double y, double z)
{
  (void)proxy; (void)x; (void)y; (void)z;
  return 127.0; /* Exact match 0x06d9f0: lua_pushinteger(L, 0x7f) */
}
static int32_t sj_srv_dir_net_get_uflags(void *proxy, double *out)
{
  typedef const uint8_t *(*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  const uint8_t *ct;
  if (!comp) return 0;
  ct = ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_net_get_client))(comp);
  out[0] = ct ? (double)ct[0x244] : 0.0;
  return 1;
}
static int32_t sj_srv_dir_net_is_admin(void *proxy)
{
  typedef const uint8_t *(*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  const uint8_t *ct;
  if (!comp) return 2;
  ct = ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_net_get_client))(comp);
  return (ct && ct[0x248] != 0u) ? 1 : 0;
}
static int32_t sj_srv_dir_net_is_consec(void *proxy)
{
  typedef const uint8_t *(*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  const uint8_t *ct;
  if (!comp) return 2;
  ct = ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_net_get_client))(comp);
  return (ct && ct[0x350] != 0u) ? 1 : 0;
}
static int32_t sj_srv_dir_net_is_friends(void *proxy)
{
  typedef const uint8_t *(*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  const uint8_t *ct;
  if (!comp) return 2;
  ct = ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_net_get_client))(comp);
  return (ct && ct[0x351] != 0u) ? 1 : 0;
}
static int32_t sj_srv_dir_net_is_borrowed(void *proxy)
{
  if (!sj_srv_comp_resolve(proxy)) return 2;
  return 0; /* Exact match 0x080400: lua_pushboolean(L, 0) */
}

/* --- Wave 4 Direct-Bridge leaves (+13 -> 229 total) --- */
static int32_t sj_srv_dir_ent_has_any_tag_r26(void *proxy, const char *s1,
                                              const char *s2, const char *s3)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  const SjMsvcTagSet *ts;
  if (!ent) return 0;
  ts = (const SjMsvcTagSet *)(ent + 0x150);
  if (ts->count == 0u) return 0;
  if (sj_srv_tagset_has_tag(ts->data, ts->count, sj_srv_strptr_klei_hash(s1)))
    return 1;
  if (s2 && sj_srv_tagset_has_tag(ts->data, ts->count, sj_srv_strptr_klei_hash(s2)))
    return 1;
  if (s3 && sj_srv_tagset_has_tag(ts->data, ts->count, sj_srv_strptr_klei_hash(s3)))
    return 1;
  return 0;
}

static int32_t sj_srv_dir_ent_has_all_tags_r26(void *proxy, const char *s1,
                                               const char *s2, const char *s3)
{
  uint8_t *ent;
  const SjMsvcTagSet *ts;
  if (!s2 && s3) return -1; /* sparse nil arg -> safe fallback */
  ent = sj_srv_ent_resolve(proxy);
  if (!ent) return 0;
  ts = (const SjMsvcTagSet *)(ent + 0x150);
  if (ts->count == 0u) return 0;
  if (!sj_srv_tagset_has_tag(ts->data, ts->count, sj_srv_strptr_klei_hash(s1)))
    return 0;
  if (s2 && !sj_srv_tagset_has_tag(ts->data, ts->count, sj_srv_strptr_klei_hash(s2)))
    return 0;
  if (s3 && !sj_srv_tagset_has_tag(ts->data, ts->count, sj_srv_strptr_klei_hash(s3)))
    return 0;
  return 1;
}

static int32_t sj_srv_dir_tr_set_on_platform(void *proxy, int32_t on_plat)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_tr_set_on_plat))(comp, on_plat ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_phys_is_passable(void *proxy)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1; /* exact match 0x0773a0: invalid returns 0 Lua values */
  return 1;
}

static int32_t sj_srv_dir_phys_check_grid(void *proxy, double dx, double dz)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  (void)dx; (void)dz;
  if (!comp) return -1; /* exact match 0x0773a0 */
  return 1;
}

static int32_t sj_srv_dir_anim_get_inh_sort(void *proxy)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  const uint8_t *inner;
  if (!comp) return -1;
  inner = *(const uint8_t *const *)(comp + 0xf0);
  return inner[0x0a] ? 1 : 0;
}

static int32_t sj_srv_dir_anim_set_inh_sort(void *proxy, int32_t v)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t *inner;
  if (!comp) return -1;
  inner = *(uint8_t **)(comp + 0xf0);
  inner[0x0a] = v ? 1u : 0u;
  return 0;
}

static int32_t sj_srv_dir_anim_get_hue(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((float)(*(const uint16_t *)(comp + 0xb4)) / 64800.0f);
  return 1;
}

static int32_t sj_srv_dir_anim_get_sat(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((float)(*(const uint16_t *)(comp + 0xb6)) / 255.0f);
  return 1;
}

static int32_t sj_srv_dir_anim_get_bri(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((float)(*(const uint16_t *)(comp + 0xb8)) / 255.0f);
  return 1;
}

static int32_t sj_srv_dir_anim_ovr_shade(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_ovr_shade))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_anim_set_erosion(void *proxy, double a, double b, double c)
{
  typedef void (*fn_t)(void *, const float *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float v[3];
  if (!comp) return -1;
  v[0] = (float)a; v[1] = (float)b; v[2] = (float)c;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_erosion))(comp, v);
  return 0;
}

static int32_t sj_srv_dir_anim_set_hat_off(void *proxy, double x, double y)
{
  typedef void (*fn_t)(void *, const float *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float v[2];
  if (!comp) return -1;
  v[0] = (float)x; v[1] = (float)y;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_hat_off))(comp, v);
  return 0;
}

/* --- Wave 5 Direct-Bridge pure guard kernels & leaves (+7 -> 236 total) --- */
SJ_SRV_API int sj_srv_ent_retire_is_nonreentrant(const void *netcomp,
                                                 const void *ch_beg,
                                                 const void *ch_end,
                                                 const void *fl_beg,
                                                 const void *fl_end)
{
  if (netcomp != NULL) return 0;
  if (ch_beg != ch_end) return 0;
  if (fl_beg != fl_end) return 0;
  return 1;
}

SJ_SRV_API int sj_srv_setparent_decide(const void *ent, const void *cur_parent,
                                       const void *new_parent, uint8_t pre_flush_flag)
{
  if (!ent || cur_parent == new_parent)
    return 0; /* No-op (zero Lua possible). */
  if (pre_flush_flag == 0u || ent == new_parent)
    return -1; /* May trigger OnEntitySleep/Wake or cycle -> safe bailout. */
  return 1;
}

/* Opt 10 v6 (R29B Opt 72D-1): Post-flush Entity:SetParent safe direct-C++ decision kernel.
   Matches cEntity::SetParent (0x103c60) + cEntityManager::TrySleepEntity (0x10d430):
   - pre-flush (in_pending_add != 0): TrySleepEntity skipped -> zero Lua re-entry.
   - post-flush & in_spatial_hash == 0: TrySleepEntity returns on cmp [rdx+0x1c9],0 -> zero Lua.
   - post-flush & !can_sleep & !is_sleeping & !has_children: stays awake -> zero Lua re-entry. */
SJ_SRV_API int sj_srv_setparent_decide_v2(const void *ent, const void *cur_parent,
                                          const void *new_parent,
                                          uint8_t in_pending_add,
                                          uint8_t in_spatial_hash,
                                          uint8_t can_sleep,
                                          uint8_t is_sleeping,
                                          int has_children)
{
  if (!ent || cur_parent == new_parent)
    return 0;
  if (ent == new_parent)
    return -1;
  if (in_pending_add != 0u)
    return 1;
  if (in_spatial_hash == 0u)
    return 1;
  if (can_sleep == 0u && is_sleeping == 0u && !has_children)
    return 1;
  return -1;
}

#define SJ_SRV_COMP_TYPEID_PHYSICS_WAKER 0x248c82c7u

/* Verified on Build 765779 Win64 Server (0x101990 / 0x0baf20) & Client
   (0x10e780 / 0x0c57f0): cEntity::GetComponent<cPhysicsWaker>() binary-searches
   mComponents [ent+0x100..ent+0x108) sorted by vtable[+0x30] (slot 6) GetTypeId()
   against cPhysicsWaker::StaticTypeId() == 0x248c82c7u. */
static inline int sj_srv_ent_has_phys_waker(const uint8_t *ent)
{
  typedef uint32_t (*get_tid_fn)(void *);
  void *const *beg = *(void *const *const *)(ent + 0x100);
  void *const *end = *(void *const *const *)(ent + 0x108);
  size_t lo = 0, hi;
  if (!beg || !end || end <= beg)
    return 0;
  hi = (size_t)(end - beg);
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    void *c = beg[mid];
    uint32_t tid;
    if (!c) return 1;
    tid = ((get_tid_fn)(*(void *const *const *)c)[6])(c);
    if (tid < SJ_SRV_COMP_TYPEID_PHYSICS_WAKER)
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo < (size_t)(end - beg)) {
    void *c = beg[lo];
    if (!c) return 1;
    if (((get_tid_fn)(*(void *const *const *)c)[6])(c) == SJ_SRV_COMP_TYPEID_PHYSICS_WAKER)
      return 1;
  }
  return 0;
}

SJ_SRV_API int sj_srv_ent_retire_is_nonreentrant_v2(const void *netcomp,
                                                    const void *ch_beg,
                                                    const void *ch_end,
                                                    const void *fl_beg,
                                                    const void *fl_end,
                                                    int has_phys_waker)
{
  if (has_phys_waker) return 0;
  return sj_srv_ent_retire_is_nonreentrant(netcomp, ch_beg, ch_end, fl_beg, fl_end);
}

/* Opt 10 v7 (STARVEJIT-31): Complete zero-Lua-reentry decision kernel for
   Direct-Bridge Entity:SetParent (cEntity::SetParent srv 0x103c60 / cli 0x110a60).
   Fixes all 4 Lua re-entry misses:
   1. ent+0xc8 != NULL (mPlatform): SetParent calls SetPlatform(NULL) -> CheckEntitySleep -> Lua.
   2. ent+0xb0 != ent+0xb8 (mPlatformChildren): OnParentChanged -> UpdateEntityPosition -> OnPhysicsSleep.
   3. ent[0x20c] is mRetired (NOT in_pending_add): bail when retired != 0.
   4. ent[0x1c9] != 0 (in_spatial_hash): OnParentChanged -> UpdateEntityPosition & TrySleepEntity
      can fire OnEntityWake/OnEntitySleep when em[0x268] != 0, including when can_sleep==0 &&
      is_sleeping==0 if ent->spawn_tick (+0x12c) == sim->current_tick (+0x80) (cEntity::SetSleeping
      srv 0x100a80 / cli 0x10dcf0). */
SJ_SRV_API int sj_srv_setparent_decide_v3(const void *ent,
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
                                          int same_spawn_tick)
{
  if (!ent || cur_parent == new_parent)
    return 0; /* Exact no-op (zero Lua possible). */
  if (ent == new_parent)
    return -1; /* Cycle -> bail cleanly to stock. */
  if (is_retired != 0u)
    return -1; /* mRetired != 0 still runs SetPlatform / OnParentChanged -> bail. */
  if (has_platform || has_platform_children)
    return -1; /* SetPlatform(NULL) / UpdateEntityPosition platform children -> Lua. */
  if (in_spatial_hash == 0u)
    return 1; /* Not in SpatialHash (incl. all pre-flush entities): TrySleepEntity & UpdateEntityPosition return immediately. */
  if (has_children)
    return -1; /* Subtree recursion in UpdateEntityPosition / TrySleepEntity -> bail. */
  if (!em_sleep_on)
    return 1; /* em->sleep_enabled == 0 & no children/platform children -> zero Lua. */
  if (can_sleep == 0u && is_sleeping == 0u && !same_spawn_tick)
    return 1; /* SleepPred -> SetSleeping(0) early-returns (is_sleeping==0 && spawn_tick!=current_tick). */
  return -1;
}

SJ_SRV_API int sj_srv_createent_precheck(int has_ents_tab, int ents_has_mt,
                                         uint32_t next_guid, int can_setint,
                                         int has_mt_ref, int has_str_entity)
{
  if (!has_ents_tab || ents_has_mt || !has_mt_ref || !has_str_entity)
    return 0;
  if (next_guid > (uint32_t)INT32_MAX || !can_setint)
    return 0;
  return 1;
}

static int32_t sj_srv_dir_snd_set_param_r27(void *proxy, const char *name_str,
                                            const char *param_str, double val)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *, const char *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { 0, 0, NULL };
  if (!comp || !name_str || !param_str) return -1;
  hs.hash = sj_srv_string_hash(name_str);
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_snd_setparam))(comp, &hs, param_str, (float)val);
  return 0;
}

static int32_t sj_srv_dir_anim_set_csbo_r27(void *proxy, const char *s1,
                                            const char *s2, const char *s3)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *,
                       const SjMsvcHashedString *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString h1 = { 0, 0, NULL };
  SjMsvcHashedString h2 = { 0, 0, NULL };
  SjMsvcHashedString h3 = { 0, 0, NULL };
  if (!comp || !s1 || !s2 || !s3) return -1;
  h1.hash = sj_srv_string_hash(s1);
  h2.hash = sj_srv_string_hash(s2);
  h3.hash = sj_srv_string_hash(s3);
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_csbo))(comp, &h1, &h2, &h3);
  return 0;
}

static int32_t sj_srv_dir_ent_retire_r27(void *proxy)
{
  typedef void (*fn_t)(void *ent);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  const uint8_t *sim, *st;
  if (!ent) return 0;
  /* STARVEJIT-2R: Always verify ent->mGUID (+0x08) == proxy->expected_guid (+0x10)
     to prevent same-tick PostUpdate stale-proxy double-free / slot-reuse retire. */
  if (*(const uint32_t *)(ent + 0x08) !=
      *(const uint32_t *)((const uint8_t *)proxy + 0x10)) {
    *(void **)proxy = NULL;
    return 0;
  }
  sim = *(const uint8_t *const *)((const uint8_t *)proxy + 0x08);
  st = sim ? *(const uint8_t *const *)(sim + 0xb8) : NULL;
  if (!st || *(const int32_t *)(st + 0x20) == 2)
    return 0; /* Exact match 0x118c38: state==2 skips cEntity::Retire */
  /* Strict soundness guard: cEntity::Retire (srv 0x101b10 / cli 0x10e900) can
     re-enter Lua via netcomp (+0x1d0), children (+0x88/+0x90), followers
     (+0xd8/+0xe0), or cPhysicsWaker::Disable -> DecWakeCount -> OnPhysicsSleep. */
  if (!sj_srv_ent_retire_is_nonreentrant(
          *(void *const *)(ent + 0x1d0),
          *(void *const *)(ent + 0x88), *(void *const *)(ent + 0x90),
          *(void *const *)(ent + 0xd8), *(void *const *)(ent + 0xe0)) ||
      sj_srv_ent_has_phys_waker(ent))
    return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ent_retire))(ent);
  return 0;
}

static int32_t sj_srv_dir_ent_set_parent_r28(void *self_proxy, void *parent_proxy)
{
  typedef void (*fn_t)(void *ent, void *parent, uint8_t keep_world);
  uint8_t *ent = sj_srv_ent_resolve(self_proxy);
  uint8_t *parent_ent = NULL;
  const uint8_t *sim, *em;
  int has_platform, has_plat_children, has_children, em_sleep_on, same_spawn_tick, dec;
  if (!ent) return 0;
  if (parent_proxy != NULL) {
    parent_ent = sj_srv_ent_resolve(parent_proxy);
    if (!parent_ent)
      return 0; /* Invalid parent -> no-op */
  }
  sim = *(const uint8_t *const *)(ent + 0xf0);
  em  = sim ? *(const uint8_t *const *)(sim + 0x78) : NULL;
  has_platform      = (*(void *const *)(ent + 0xc8) != NULL) ? 1 : 0;
  has_plat_children = (*(void *const *)(ent + 0xb0) != *(void *const *)(ent + 0xb8)) ? 1 : 0;
  has_children      = (*(void *const *)(ent + 0x88) != *(void *const *)(ent + 0x90)) ? 1 : 0;
  em_sleep_on       = em ? (em[0x268] != 0u) : 1;
  same_spawn_tick   = (!sim || *(const uint32_t *)(ent + 0x12c) == *(const uint32_t *)(sim + 0x80)) ? 1 : 0;
  dec = sj_srv_setparent_decide_v3(ent, *(void *const *)(ent + 0xa0), parent_ent,
                                   ent[0x20c], has_platform, has_plat_children,
                                   ent[0x1c9], em_sleep_on, ent[0x1c6], ent[0x1c4],
                                   has_children, same_spawn_tick);
  if (dec <= 0)
    return dec; /* 0 = no-op, -1 = clean pre-mutation bailout */
  ((fn_t)(g_srv_base + g_srv_rvas->proxies.ent_set_parent_cpp))(ent, parent_ent, 0u);
  return 0;
}

/* --- Wave 6 Direct-Bridge Leaves (+7 verified zero-Lua-reentry -> 243 total) --- */
static int32_t sj_srv_dir_map_get_tile_center_w6(void *proxy, double x,
                                                 double z, double *out)
{
  typedef void (*fn_t)(void *map, const float pos[3], float out_xz[2]);
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3], res[2];
  if (!map) return -1;
  pos[0] = (float)x; pos[1] = 0.0f; pos[2] = (float)z;
  res[0] = 0.0f; res[1] = 0.0f;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_map_get_tcenter3))(map, pos, res);
  out[0] = (double)res[0];
  out[1] = 0.0;
  out[2] = (double)res[1];
  return 0;
}

static int32_t sj_srv_dir_map_tile_visited_w6(void *proxy, double tx, double ty)
{
  typedef uint8_t (*fn_t)(void *map, int32_t x, int32_t y);
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!map) return 0;
  /* Exact bounds check matching 0x06d8f3..0x06d919: (-1.0 < tx < 2147483647.0). */
  if (!(tx > -1.0 && tx < 2147483647.0 && ty > -1.0 && ty < 2147483647.0))
    return 0;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_map_tile_visited))(map, (int32_t)tx, (int32_t)ty) ? 1 : 0;
}

static int32_t sj_srv_dir_pf_has_hoppable_w6(void *proxy, double x, double y, double z)
{
  typedef void (*pos2cell_fn)(void *pf, const float pos[3], uint64_t *cell);
  typedef uint8_t (*cell_fn)(void *pf, const uint64_t *cell);
  uint8_t *pf = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  uint64_t cell = 0ULL;
  if (!pf) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  ((pos2cell_fn)(g_srv_base + g_srv_rvas->direct.fn_pf_pos_to_cell))(pf, pos, &cell);
  return ((cell_fn)(g_srv_base + g_srv_rvas->direct.fn_pf_has_hoppable))(pf, &cell) ? 1 : 0;
}

static int32_t sj_srv_dir_pf_add_wall_w6(void *proxy, double x, double y, double z)
{
  typedef void (*pos2cell_fn)(void *pf, const float pos[3], uint64_t *cell);
  typedef void (*wall_fn)(void *pf, const uint64_t *cell);
  uint8_t *pf = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  uint64_t cell = 0ULL;
  if (!pf) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  ((pos2cell_fn)(g_srv_base + g_srv_rvas->direct.fn_pf_pos_to_cell))(pf, pos, &cell);
  ((wall_fn)(g_srv_base + g_srv_rvas->direct.fn_pf_add_wall))(pf, &cell);
  return 0;
}

static int32_t sj_srv_dir_pf_rem_wall_w6(void *proxy, double x, double y, double z)
{
  typedef void (*pos2cell_fn)(void *pf, const float pos[3], uint64_t *cell);
  typedef void (*wall_fn)(void *pf, const uint64_t *cell);
  uint8_t *pf = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  uint64_t cell = 0ULL;
  if (!pf) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  ((pos2cell_fn)(g_srv_base + g_srv_rvas->direct.fn_pf_pos_to_cell))(pf, pos, &cell);
  ((wall_fn)(g_srv_base + g_srv_rvas->direct.fn_pf_rem_wall))(pf, &cell);
  return 0;
}

static int32_t sj_srv_dir_ent_set_selected_w6(void *proxy, int32_t sel)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent)
    ent[0x129] = (sel != 0) ? 1u : 0u;
  return 0;
}

static int32_t sj_srv_dir_ent_can_predict_w6(void *proxy)
{
  typedef uint8_t (*fn_t)(void *ent);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (!ent) return 0;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ent_can_pred_mvmt))(ent) ? 1 : 0;
}

/* --- Opt 24 (Opt 74E-1): Wave 7 SJ_DRET_NUM2 Map Direct-Bridge Leaves (+2 -> 245 total) --- */
SJ_SRV_API void sj_srv_map_tile_coords_pack(float rx, float rz, double out[2])
{
  out[0] = (double)rx;
  out[1] = (double)rz;
}

SJ_SRV_API void sj_srv_map_tile_xy_pack(int32_t tx, int32_t ty, double out[2])
{
  out[0] = (double)tx;
  out[1] = (double)ty;
}

#ifdef STARVEJIT_HAS_R32_BRIDGE_HELPERS
static int32_t sj_srv_dir_map_get_tile_coords_w7(void *proxy, double x,
                                                 double z, double *out)
{
  /* Win64 MSVC sret ABI: (rcx=map, rdx=out_f2, r8=in_pos3) verified @ 0x06deb8! */
  typedef float *(*map_tcoords_fn)(void *map, float out2[2], const float pos[3]);
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3], res[2];
  if (!map) return -1;
  pos[0] = (float)x; pos[1] = 0.0f; pos[2] = (float)z;
  res[0] = 0.0f; res[1] = 0.0f;
  ((map_tcoords_fn)(g_srv_base + g_srv_rvas->direct.fn_map_get_tcoords))(map, res, pos);
  sj_srv_map_tile_coords_pack(res[0], res[1], out);
  return 0;
}

static int32_t sj_srv_dir_map_get_tile_xy_w7(void *proxy, double x,
                                             double z, double *out)
{
  typedef void (*map_txy_fn)(void *map, const float pos[3], int32_t *out_x, int32_t *out_y);
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  int32_t tx = 0, ty = 0;
  if (!map) return -1;
  pos[0] = (float)x; pos[1] = 0.0f; pos[2] = (float)z;
  ((map_txy_fn)(g_srv_base + g_srv_rvas->direct.fn_map_get_txy))(map, pos, &tx, &ty);
  sj_srv_map_tile_xy_pack(tx, ty, out);
  return 0;
}
#endif

/* --- Opt 32 (Wave 12): +6 Direct-Bridge Leaves (245 -> 251 total) --- */
SJ_SRV_API void sj_srv_map_size_pack(int32_t w, int32_t h, double out[2])
{
  out[0] = (double)w;
  out[1] = (double)h;
}

static double sj_srv_dir_sim_get_realtime_w8(void *proxy)
{
  typedef int32_t (*clock_fn_t)(void);
  (void)proxy;
  {
    clock_fn_t cfn = *(const clock_fn_t *)(g_srv_base + g_srv_rvas->direct.iat_clock);
    int32_t c = cfn();
    int32_t sec = (int32_t)((float)c / 1000.0f);
    return (double)(sec * 1000);
  }
}

static int32_t sj_srv_dir_phys_clr_local_cmask_w8(void *proxy)
{
  typedef void (*fn_t)(void *, uint16_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (comp) ((fn_t)(g_srv_base + g_srv_rvas->bullet.phys_set_collides_cpp))(comp, 0xffffu);
  return 0;
}

static int32_t sj_srv_dir_phys_set_local_cmask_w8(void *proxy, int32_t mask)
{
  typedef void (*fn_t)(void *, uint16_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (comp) ((fn_t)(g_srv_base + g_srv_rvas->bullet.phys_set_collides_cpp))(comp, (uint16_t)mask);
  return 0;
}

#ifdef STARVEJIT_HAS_R32_BRIDGE_HELPERS
static int32_t sj_srv_dir_pf_get_tile_idx_w8(void *proxy, double x,
                                             double z, double *out)
{
  typedef void (*pf_pos2cell_fn)(void *pf, const float pos[3], int32_t out2[2]);
  uint8_t *pf = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  int32_t res[2] = { 0, 0 };
  if (!pf) return -1;
  pos[0] = (float)x; pos[1] = 0.0f; pos[2] = (float)z;
  ((pf_pos2cell_fn)(g_srv_base + g_srv_rvas->direct.fn_pf_pos_to_cell))(pf, pos, res);
  sj_srv_map_tile_xy_pack(res[0], res[1], out);
  return 0;
}

static int32_t sj_srv_dir_map_get_size_w8(void *proxy, double *out)
{
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  uint8_t *grid = map ? *(uint8_t **)(map + 0x1a0) : NULL;
  if (!grid) return -1; /* Fallback to C++ warning log */
  sj_srv_map_size_pack(*(const int32_t *)(grid + 0x10),
                       *(const int32_t *)(grid + 0x14), out);
  return 0;
}
#endif

static int32_t sj_srv_dir_nv_ent_set_nil_r28(void *nv_ptr, const char *opt_str)
{
  uint8_t *nv = (uint8_t *)nv_ptr;
  if (opt_str != NULL || *(const uintptr_t *)nv != (g_srv_base + g_srv_rvas->luna[SJ_WIN64_LUNA_NV_ENTITY].vtbl_rva))
    return -1;
  if (*(const uint64_t *)(nv + 0x40) != UINT64_MAX) {
    *(uint64_t *)(nv + 0x40) = UINT64_MAX;
    sj_srv_nv_mark_dirty(nv);
  } else if (nv[0x08] & 0x04u) {
    sj_srv_nv_mark_dirty(nv);
  }
  return 0;
}

static int32_t sj_srv_dir_nv_ent_set_local_nil_r28(void *nv_ptr, const char *opt_str)
{
  uint8_t *nv = (uint8_t *)nv_ptr;
  if (opt_str != NULL || *(const uintptr_t *)nv != (g_srv_base + g_srv_rvas->luna[SJ_WIN64_LUNA_NV_ENTITY].vtbl_rva))
    return -1;
  *(uint64_t *)(nv + 0x40) = UINT64_MAX;
  if (nv[0x08] != 0x0bu)
    nv[0x08] |= 0x0cu;
  return 0;
}

#ifdef STARVEJIT_HAS_R28_BRIDGE_HELPERS
static void *sj_srv_dir_sim_create_entity_r28(void *sim_proxy, lua_State *L)
{
  typedef void *(*klei_alloc_fn)(size_t sz);
  typedef void  (*klei_free_fn)(void *p);
  typedef void *(*em_create_fn)(void *em, uint8_t local_flag);
  typedef void *(*eproxy_ctor_fn)(void *proxy, void *ent);
  uint8_t *sim, *em, *ent, *proxy = NULL, *ud_pay = NULL;
  void *ud_gc = NULL, *ent_tab = NULL;
  uint32_t next_guid, guid, cnt;

  if (!sim_proxy || !L || G(L) != g_srv_lua_cache_g)
    return NULL;
  sim = *(uint8_t **)sim_proxy;
  em  = sim ? *(uint8_t **)(sim + 0x78) : NULL;
  if (!em)
    return NULL;

  next_guid = *(const uint32_t *)(em + 0x08);
  GCtab *ents = sj_current_plain_ents(L, g_srv_ents_key_ref);
  GCstr *key = sj_binding_key(L, g_srv_entity_hi_ref, "Entity");
  if (!sj_srv_createent_precheck(
          ents != NULL,
          ents != NULL && tabref(ents->metatable) != NULL,
          next_guid,
          (ents && next_guid <= (uint32_t)INT32_MAX)
              ? starvejit_tab_can_setint_norehash(ents, (int32_t)next_guid)
              : 0,
          sj_binding_matches_mt(L, g_srv_ent_mt_ref, key),
          key != NULL))
    return NULL;

  /* Pre-allocate EntityProxy (0x18B), GCudata*, and 1-KV { Entity = ud } BEFORE
     mutating C++ cEntityManager state (100% pre-mutation zero-throw safe!). */
  proxy = (uint8_t *)((klei_alloc_fn)(g_srv_base + g_srv_rvas->direct.fn_klei_alloc))(0x18u);
  if (!proxy)
    return NULL;

  ud_gc = starvejit_newuserdata_mt_nothrow(L, 0x18u, g_srv_ent_mt_ref, (void **)&ud_pay);
  if (!ud_gc || !ud_pay) {
    ((klei_free_fn)(g_srv_base + g_srv_rvas->spatial.klei_free))(proxy);
    return NULL;
  }
  *(void **)(ud_pay + 0x00) = NULL;
  *(void **)(ud_pay + 0x08) = NULL;
  ud_pay[0x10] = 0u;
  *(uint32_t *)(ud_pay + 0x14) = 0u;

  ent_tab = starvejit_tab_new_1kv_nothrow(L, key, ud_gc);
  if (!ent_tab) {
    ((klei_free_fn)(g_srv_base + g_srv_rvas->spatial.klei_free))(proxy);
    return NULL;
  }

  ent = (uint8_t *)((em_create_fn)(g_srv_base + g_srv_rvas->direct.fn_em_create_ent))(em, 0u);
  if (!ent) {
    ((klei_free_fn)(g_srv_base + g_srv_rvas->spatial.klei_free))(proxy);
    return NULL;
  }

  ((eproxy_ctor_fn)(g_srv_base + g_srv_rvas->direct.fn_ent_proxy_ctor))(proxy, ent);
  guid = *(const uint32_t *)(ent + 0x08);

  *(void **)(ud_pay + 0x00) = proxy;
  *(void **)(ud_pay + 0x08) = (void *)(g_srv_base + g_srv_rvas->luna[SJ_WIN64_LUNA_ENTITY].tag_rva);
  ud_pay[0x10] = 1u;
  cnt = *(uint32_t *)(g_srv_base + g_srv_rvas->direct.ent_proxy_ctr) + 1u;
  *(uint32_t *)(ud_pay + 0x14) = cnt;
  *(uint32_t *)(g_srv_base + g_srv_rvas->direct.ent_proxy_ctr) = cnt;

  (void)starvejit_tab_setint_tab_norehash(L, ents, (int32_t)guid, ent_tab);
  return ud_gc;
}
#endif

static int g_srv_direct_verified = 0;
static int g_srv_direct_logged = 0;

static int sj_srv_verify_direct_bridge(void)
{
  static const uint8_t sig_tr_upd[8]   = {0x4c, 0x8b, 0xdc, 0x49, 0x89, 0x5b, 0x08, 0x49};
  static const uint8_t sig_p_vel[8]    = {0x4c, 0x8b, 0x41, 0x78, 0x4d, 0x85, 0xc0, 0x75};
  static const uint8_t sig_p_mspd[8]   = {0xf3, 0x0f, 0x10, 0x49, 0x58, 0xf3, 0x0f, 0x10};
  static const uint8_t sig_a_done[8]   = {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b};
  static const uint8_t sig_a_len[8]    = {0x48, 0x8b, 0x81, 0xf0, 0x00, 0x00, 0x00, 0x48};
  static const uint8_t sig_a_time[8]   = {0x83, 0xb9, 0x90, 0x00, 0x00, 0x00, 0x01, 0x75};
  static const uint8_t sig_a_nfr[8]    = {0x48, 0x8b, 0x81, 0xf0, 0x00, 0x00, 0x00, 0x48};
  static const uint8_t sig_a_fr[8]     = {0x48, 0x8b, 0x81, 0xf0, 0x00, 0x00, 0x00, 0x4c};
  static const uint8_t sig_a_dt[8]     = {0xf3, 0x0f, 0x10, 0x41, 0x2c, 0x0f, 0x2e, 0xc1};
  static const uint8_t sig_a_rt[8]     = {0x38, 0x91, 0x98, 0x00, 0x00, 0x00, 0x74, 0x10};
  static const uint8_t sig_m_tile[8]   = {0x48, 0x8b, 0x81, 0xa0, 0x01, 0x00, 0x00, 0xf3};
  static const uint8_t sig_m_vg[8]     = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c};
  static const uint8_t sig_tr_sp[8]    = {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b};
  static const uint8_t sig_p_sp[8]     = {0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x48};
  static const uint8_t sig_p_mv[8]     = {0x48, 0x83, 0xec, 0x38, 0x48, 0x8b, 0x41, 0x28};
  static const uint8_t sig_a_pl[8]     = {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x4c, 0x8b};
  static const uint8_t sig_nv_md[7]    = {0xc6, 0x41, 0x08, 0x0b, 0x48, 0x8b, 0x15};
  static const uint8_t sig_m_txy[8]    = {0x85, 0xd2, 0x78, 0x2b, 0x4c, 0x8b, 0x89, 0xa0};
  static const uint8_t sig_tr_plat[8]  = {0x88, 0x91, 0x9c, 0x01, 0x00, 0x00, 0xc3, 0xcc};
  static const uint8_t sig_a_shd[16]   = {
    0xf3, 0x0f, 0x10, 0x05, 0x00, 0x00, 0x00, 0x00,
    0x0f, 0x57, 0xd2, 0x48, 0x8d, 0x44, 0x24, 0x10
  };
  static const uint8_t mask_a_shd[16]  = {
    0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff
  };
  static const uint8_t sig_a_ero[8]    = {0x4c, 0x8b, 0x81, 0xf0, 0x00, 0x00, 0x00, 0xf3};
  static const uint8_t sig_a_hat[8]    = {0x48, 0x8b, 0x89, 0xf0, 0x00, 0x00, 0x00, 0xe9};
  static const uint8_t sig_s_pl1[8]    = {0x4c, 0x8b, 0xdc, 0x55, 0x41, 0x54, 0x41, 0x56};
  static const uint8_t sig_s_pl2[8]    = {0x4c, 0x8b, 0xdc, 0x55, 0x41, 0x54, 0x41, 0x55};
  static const uint8_t sig_hs_ct[8]    = {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b};
  static const uint8_t sig_s_prm[8]    = {0x40, 0x55, 0x41, 0x54, 0x41, 0x55, 0x48, 0x83};
  static const uint8_t sig_a_csb[8]    = {0x48, 0x83, 0xec, 0x48, 0x48, 0x83, 0xb9, 0x50};
  static const uint8_t sig_e_ret[8]    = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83};
  static const uint8_t sig_nm_ge[8]    = {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b};
  static const uint8_t sig_em_ce[8]    = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74};
  static const uint8_t sig_k_alc[8]    = {0x48, 0x83, 0xec, 0x48, 0x33, 0xc0, 0x48, 0x8b};
  static const uint8_t sig_ep_ct[8]    = {0x48, 0x89, 0x11, 0x4c, 0x8b, 0x82, 0xf0, 0x00};
  static const uint8_t sig_m_tc3[8]    = {0x48, 0x83, 0xec, 0x18, 0x48, 0x8b, 0x81, 0xa0};
  static const uint8_t sig_m_tvis[8]   = {0x48, 0x83, 0xec, 0x48, 0x4c, 0x8b, 0x89, 0xa8};
  static const uint8_t sig_pf_p2c[8]   = {0x48, 0x8b, 0x41, 0x20, 0xf3, 0x0f, 0x10, 0x25};
  static const uint8_t sig_pf_hop[8]   = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x4c, 0x8b, 0x89};
  static const uint8_t sig_pf_addw_srv[8] = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x83};
  static const uint8_t sig_pf_addw_cli[8] = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c};
  const uint8_t *sig_pf_addw = g_srv_rvas->is_client ? sig_pf_addw_cli : sig_pf_addw_srv;
  static const uint8_t sig_pf_remw[8]  = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c};
  static const uint8_t sig_e_cpred[8]  = {0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8b};
  static const uint8_t sig_e_onsp[8]   = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x56, 0x48, 0x83};
  static const uint8_t sig_em_getg[8]  = {0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83};
  static const uint8_t sig_nm_ref[8]   = {0x48, 0x85, 0xd2, 0x74, 0x13, 0x48, 0x8b, 0x89};
  static const uint8_t sig_sim_clua[16] = {
    0x40, 0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41,
    0x55, 0x41, 0x56, 0x48, 0x81, 0xec, 0x30, 0x01
  };
  static const uint8_t sig_m_tco[8]    = {0x4c, 0x8b, 0x89, 0xa0, 0x01, 0x00, 0x00, 0xf3};
  static const uint8_t sig_m_txy7[8]   = {0x48, 0x8b, 0x81, 0xa0, 0x01, 0x00, 0x00, 0xf3};
  /* Exact 14B prologue of cFollowerComponent::SetOffset (srv 0x0aa180 / cli 0x0b57f0),
     including movss xmm1, [rdx] (f3 0f 10 0a) proving const float v[3] pointer ABI. */
  static const uint8_t sig_fol_off[14] = {
    0x83, 0x79, 0x4c, 0x00, 0x0f, 0x84, 0x88, 0x00,
    0x00, 0x00, 0xf3, 0x0f, 0x10, 0x0a
  };
  /* Exact 16B prologue of cFollowerComponent::FollowSymbol (srv 0x0aa4b0 / cli 0x0b5b20):
     mov [rsp+8],rbx; mov [rsp+0x10],rbp; mov [rsp+0x18],rsi; push rdi (7-arg ABI). */
  static const uint8_t sig_fol_stop[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
    0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57
  };

  if (!sj_srv_verify_bytes(g_srv_rvas->direct.fn_tr_update, sig_tr_upd, 8, "DB::cTransform::Update") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_phys_get_vel, sig_p_vel, 8, "DB::cPhys::GetVel") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_phys_get_mspeed, sig_p_mspd, 8, "DB::cPhys::GetMSpeed") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_done, sig_a_done, 8, "DB::cAnim::Done") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_get_len, sig_a_len, 8, "DB::cAnim::GetLen") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_get_time, sig_a_time, 8, "DB::cAnim::GetTime") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_get_nframes, sig_a_nfr, 8, "DB::cAnim::GetNFrames") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_get_frame, sig_a_fr, 8, "DB::cAnim::GetFrame") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_set_dtmult, sig_a_dt, 8, "DB::cAnim::SetDTMult") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_set_raytest, sig_a_rt, 8, "DB::cAnim::SetRayTest") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_get_tile, sig_m_tile, 8, "DB::cMap::GetTile") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_is_vground, sig_m_vg, 8, "DB::cMap::IsVGround") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_tr_set_pos, sig_tr_sp, 8, "DB::cTransform::SetPos") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_phys_set_pos, sig_p_sp, 8, "DB::cPhys::SetPos") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_phys_set_mvel, sig_p_mv, 8, "DB::cPhys::SetMVel") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_play, sig_a_pl, 8, "DB::cAnim::PlayAnim") ||
      !sj_srv_verify_bytes(g_srv_rvas->nv.mark_dirty, sig_nv_md, sizeof(sig_nv_md), "DB::cNetVar::MarkDirty") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_get_tile_xy, sig_m_txy, 8, "DB::cMap::GetTileXY") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_tr_set_on_plat, sig_tr_plat, 8, "DB::cTr::SetOnPlat") ||
      !sj_srv_verify_bytes_masked(g_srv_rvas->direct.fn_anim_ovr_shade, sig_a_shd, mask_a_shd, sizeof(sig_a_shd), "DB::cAnim::OvrShade") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_set_erosion, sig_a_ero, 8, "DB::cAnim::SetErosion") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_set_hat_off, sig_a_hat, 8, "DB::cAnim::SetHatOff") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_snd_play1, sig_s_pl1, 8, "DB::cSnd::Play1") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_snd_play2, sig_s_pl2, 8, "DB::cSnd::Play2") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_hs_ctor, sig_hs_ct, 8, "DB::HashedStr::ctor") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_snd_setparam, sig_s_prm, 8, "DB::cSnd::SetParam") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_set_csbo, sig_a_csb, 8, "DB::cAnim::SetCSBO") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_ent_retire, sig_e_ret, 8, "DB::cEnt::Retire") ||
      !sj_srv_verify_bytes(g_srv_rvas->nv.nm_get_ent_by_netid, sig_nm_ge, 8, "DB::NM::GetEntByNID") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_em_create_ent, sig_em_ce, 8, "DB::cEM::CreateEnt") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_klei_alloc, sig_k_alc, 8, "DB::KleiAlloc") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_ent_proxy_ctor, sig_ep_ct, 8, "DB::EntProxy::ctor") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_get_tcenter3, sig_m_tc3, 8, "DB::cMap::GetTCenter3") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_tile_visited, sig_m_tvis, 8, "DB::cMap::TileVisited") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_pf_pos_to_cell, sig_pf_p2c, 8, "DB::cPF::PosToCell") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_pf_has_hoppable, sig_pf_hop, 8, "DB::cPF::HasHoppable") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_pf_add_wall, sig_pf_addw, 8, "DB::cPF::AddWall") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_pf_rem_wall, sig_pf_remw, 8, "DB::cPF::RemWall") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_ent_can_pred_mvmt, sig_e_cpred, 8, "DB::cEnt::CanPredMvmt") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_get_tcoords, sig_m_tco, 8, "DB::cMap::GetTCoords") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_get_txy, sig_m_txy7, 8, "DB::cMap::GetTXY") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_fol_set_offset, sig_fol_off, sizeof(sig_fol_off), "DB::cFollower::SetOffset") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_fol_stop, sig_fol_stop, sizeof(sig_fol_stop), "DB::cFollower::FollowSymbol")) {
    return 0;
  }
  if (sj_srv_verify_bytes(g_srv_rvas->direct.fn_ent_on_spawned, sig_e_onsp, 8, "Spawn::cEnt::OnSpawned") &&
      (g_srv_opt6_getent_hooked ||
       sj_srv_verify_bytes(g_srv_rvas->core.entmgr_get_by_guid, sig_em_getg, 8, "Spawn::cEM::GetByGUID")) &&
      sj_srv_verify_bytes(g_srv_rvas->direct.fn_nm_reference, sig_nm_ref, 8, "Spawn::cNM::Reference") &&
      sj_srv_verify_bytes(g_srv_rvas->direct.fn_sim_call_lua, sig_sim_clua, sizeof(sig_sim_clua), "Spawn::cSim::CallLuaFn")) {
    g_srv_spawn_prefab_ok = 1;
  }
#ifdef STARVEJIT_HAS_DIRECT_TAB_RET
  {
    static const uint8_t sig_emfer_db[8] = {
      0x40, 0x57, 0x48, 0x83, 0xec, 0x60, 0x0f, 0xb7
    };
    g_srv_direct_findent_ok = (g_srv_entmgr_find != NULL) ? 1 : 0;
    g_srv_direct_findent_reg_ok =
      (g_srv_vec_reserve != NULL &&
       sj_srv_verify_bytes(g_srv_rvas->proxies.em_find_ents_reg, sig_emfer_db, 8,
                           "DB::cEM::FindEntsReg")) ? 1 : 0;
  }
#endif
  g_srv_direct_verified = 1;
  return 1;
}

