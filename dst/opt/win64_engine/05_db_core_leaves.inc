/* =========================================================================
** Opt 10: Win64 Direct-Bridge (35 Verified Zero-Lua-Reentry C++ Leaves)
** ========================================================================= */

/* Refresh EntityProxy cached entity pointer using cSimulation+0x80 generation. */
static inline uint8_t *sj_srv_ent_resolve(void *proxy)
{
  uint8_t *p = (uint8_t *)proxy;
  uint8_t *sim = *(uint8_t **)(p + 0x08);
  if (sim) {
    uint32_t sim_gen = *(const uint32_t *)(sim + 0x80);
    uint32_t cached_gen = *(const uint32_t *)(p + 0x14);
    if (sim_gen > cached_gen) {
      uint8_t *ent = *(uint8_t **)(p + 0x00);
      if (ent) {
        uint32_t expected_guid = *(const uint32_t *)(p + 0x10);
        if (*(const uint32_t *)(ent + 0x08) != expected_guid)
          *(void **)(p + 0x00) = NULL;
      }
      *(uint32_t *)(p + 0x14) = sim_gen;
    }
  }
  return *(uint8_t **)(p + 0x00);
}

/* Refresh cComponentProxy cached component pointer (mirrors 0x061730 without
   logging; returns NULL on invalid so caller returns -1 for clean deopt). */
static inline uint8_t *sj_srv_comp_resolve(void *proxy)
{
  uint8_t *p = (uint8_t *)proxy;
  uint8_t *comp = *(uint8_t **)(p + 0x08);
  if (comp) {
    uint8_t *sim = *(uint8_t **)(p + 0x10);
    if (sim) {
      uint32_t sim_gen = *(const uint32_t *)(sim + 0x80);
      uint32_t cached_gen = *(const uint32_t *)(p + 0x1c);
      if (sim_gen > cached_gen) {
        uint8_t *ent = *(uint8_t **)(comp + 0x18);
        uint32_t expected_guid = *(const uint32_t *)(p + 0x18);
        if (!ent || *(const uint32_t *)(ent + 0x08) != expected_guid) {
          *(void **)(p + 0x08) = NULL;
          comp = NULL;
        }
        *(uint32_t *)(p + 0x1c) = sim_gen;
      }
    }
  }
  return comp;
}

/* --- Entity leaves (6) --- */
SJ_SRV_API int32_t sj_srv_dir_ent_get_guid(void *proxy, double *out)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (!ent)
    return 0; /* nil */
  out[0] = (double)(*(const uint32_t *)(ent + 0x08));
  return 1;
}

SJ_SRV_API int32_t sj_srv_dir_ent_is_valid(void *proxy)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  return (ent != NULL && ent[0x20c] == 0) ? 1 : 0;
}

SJ_SRV_API int32_t sj_srv_dir_ent_is_awake(void *proxy)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  return (ent != NULL && ent[0x1c4] == 0) ? 1 : 0;
}

static int32_t sj_srv_dir_ent_is_visible(void *proxy)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (!ent)
    return -1; /* stock returns 0 values (nil), deopt to preserve */
  return (ent[0x128] != 0) ? 1 : 0;
}

SJ_SRV_API int32_t sj_srv_dir_ent_has_tag(void *proxy, uint32_t hash)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  const uint8_t *ts;
  uint32_t cnt;
  const uint32_t *data;
  if (!ent)
    return 0;
  ts = ent + 0x150;
  cnt = *(const uint32_t *)(ts + 0x40);
  if (cnt == 0)
    return 0;
  data = *(const uint32_t *const *)(ts + 0x30);
  return sj_srv_tagset_has_tag(data, cnt, hash);
}

SJ_SRV_API int32_t sj_srv_dir_ent_set_in_limbo(void *proxy, int32_t val)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent)
    ent[0x1c8] = (val != 0) ? 1 : 0;
  return 0;
}

/* --- Transform leaves (5) --- */
static int32_t sj_srv_dir_tr_get_wpos(void *proxy, double *out3)
{
  typedef const float *(*cnode_pos_fn)(void *node);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  void *node;
  void *const *vtbl;
  const float *v;
  if (!comp) return -1;
  node = comp + 0x20;
  vtbl = *(void *const *const *)node;
  v = ((cnode_pos_fn)vtbl[7])(node); /* +0x38: GetWorldPosition */
  out3[0] = (double)v[0];
  out3[1] = (double)v[1];
  out3[2] = (double)v[2];
  return 0;
}

static int32_t sj_srv_dir_tr_get_lpos(void *proxy, double *out3)
{
  typedef const float *(*cnode_pos_fn)(void *node);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  void *node;
  void *const *vtbl;
  const float *v;
  if (!comp) return -1;
  node = comp + 0x20;
  vtbl = *(void *const *const *)node;
  v = ((cnode_pos_fn)vtbl[6])(node); /* +0x30: GetLocalPosition */
  out3[0] = (double)v[0];
  out3[1] = (double)v[1];
  out3[2] = (double)v[2];
  return 0;
}

SJ_SRV_API int32_t sj_srv_dir_tr_get_scale(void *proxy, double *out3)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out3[0] = (double)(*(const float *)(comp + 0x70));
  out3[1] = (double)(*(const float *)(comp + 0x74));
  out3[2] = (double)(*(const float *)(comp + 0x78));
  return 0;
}

static int32_t sj_srv_dir_tr_get_rot(void *proxy, double *out)
{
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float deg2rad;
  if (!comp) return -1;
  deg2rad = *(const float *)(g_srv_base + g_srv_rvas->direct.const_deg2rad);
  out[0] = (double)(*(const float *)(comp + 0x88) / deg2rad);
  return 1;
}

static int32_t sj_srv_dir_tr_update(void *proxy)
{
  typedef void (*tr_upd_fn)(void *comp);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  const uint8_t *ent;
  if (!comp) return -1;
  ent = *(const uint8_t *const *)(comp + 0x18);
  if (ent && *(void *const *)(ent + 0xd8) != *(void *const *)(ent + 0xe0))
    return -1; /* STARVEJIT-AY: attached FollowerComponent::UpdatePosition can wake/sleep -> Lua */
  ((tr_upd_fn)(g_srv_base + g_srv_rvas->direct.fn_tr_update))(comp);
  return 0;
}

/* --- Physics leaves (8) --- */
SJ_SRV_API int32_t sj_srv_dir_phys_get_radius(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x30));
  return 1;
}

static int32_t sj_srv_dir_phys_get_mass(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x34));
  return 1;
}

static int32_t sj_srv_dir_phys_is_active(void *proxy)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  return (comp[0xa4] != 0) ? 1 : 0;
}

static int32_t sj_srv_dir_phys_get_cmask(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const int16_t *)(comp + 0xac));
  return 1;
}

static int32_t sj_srv_dir_phys_get_cgroup(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const int16_t *)(comp + 0xb0));
  return 1;
}

SJ_SRV_API int32_t sj_srv_dir_phys_get_motor_vel(void *proxy, double *out3)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out3[0] = (double)(*(const float *)(comp + 0x54));
  out3[1] = (double)(*(const float *)(comp + 0x58));
  out3[2] = (double)(*(const float *)(comp + 0x5c));
  return 0;
}

static int32_t sj_srv_dir_phys_get_vel(void *proxy, double *out3)
{
  typedef float *(*phys_getvel_fn)(void *comp, float out[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float v[3];
  if (!comp) return -1;
  ((phys_getvel_fn)(g_srv_base + g_srv_rvas->direct.fn_phys_get_vel))(comp, v);
  out3[0] = (double)v[0];
  out3[1] = (double)v[1];
  out3[2] = (double)v[2];
  return 0;
}

static int32_t sj_srv_dir_phys_get_motor_speed(void *proxy, double *out)
{
  typedef float (*phys_mspeed_fn)(void *comp);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((phys_mspeed_fn)(g_srv_base + g_srv_rvas->direct.fn_phys_get_mspeed))(comp);
  return 1;
}

/* --- AnimState leaves (9) --- */
SJ_SRV_API int32_t sj_srv_dir_anim_is_cur(void *proxy, uint32_t hash)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  return (*(const uint32_t *)(comp + 0x30) == hash) ? 1 : 0;
}

SJ_SRV_API int32_t sj_srv_dir_anim_get_facing(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const int32_t *)(comp + 0x118));
  return 1;
}

static int32_t sj_srv_dir_anim_done(void *proxy)
{
  typedef uint8_t (*anim_done_fn)(void *comp);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  return ((anim_done_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_done))(comp) ? 1 : 0;
}

static int32_t sj_srv_dir_anim_get_len(void *proxy, double *out)
{
  typedef float (*anim_len_fn)(void *comp);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((anim_len_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_get_len))(comp);
  return 1;
}

static int32_t sj_srv_dir_anim_get_time(void *proxy, double *out)
{
  typedef float (*anim_time_fn)(void *comp);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((anim_time_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_get_time))(comp);
  return 1;
}

static int32_t sj_srv_dir_anim_get_nframes(void *proxy, double *out)
{
  typedef uint32_t (*anim_nfr_fn)(void *comp);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((anim_nfr_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_get_nframes))(comp);
  return 1;
}

static int32_t sj_srv_dir_anim_get_frame(void *proxy, double *out)
{
  typedef uint32_t (*anim_fr_fn)(void *comp);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint32_t fr, sentinel;
  if (!comp) return -1;
  fr = ((anim_fr_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_get_frame))(comp);
  sentinel = *(const uint32_t *)(g_srv_base + g_srv_rvas->direct.const_anim_noframe);
  if (fr == sentinel)
    return 0; /* nil */
  out[0] = (double)fr;
  return 1;
}

static int32_t sj_srv_dir_anim_set_dtmult(void *proxy, double mult)
{
  typedef void (*anim_dt_fn)(void *comp, float v);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((anim_dt_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_set_dtmult))(comp, (float)mult);
  return 0;
}

static int32_t sj_srv_dir_anim_set_raytest(void *proxy, int32_t flag)
{
  typedef void (*anim_rt_fn)(void *comp, uint8_t v);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((anim_rt_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_set_raytest))(comp, flag ? 1 : 0);
  return 0;
}

/* --- Network leaf (1) --- */
static int32_t sj_srv_dir_net_get_netid(void *proxy, double *out)
{
  typedef uint64_t (*net_id_fn)(void *rep);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  void *rep;
  void *const *vtbl;
  if (!comp) return -1;
  rep = comp + 0x20;
  vtbl = *(void *const *const *)rep;
  out[0] = (double)((net_id_fn)vtbl[3])(rep); /* +0x18 */
  return 1;
}

/* --- Map leaves (2) --- */
static double sj_srv_dir_map_get_tile(void *proxy, double x, double y, double z)
{
  typedef uint16_t (*map_tile_fn)(void *comp, const float pos[3]);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  if (!comp || !*(void *const *)(comp + 0x1a0))
    return 0.0;
  pos[0] = (float)x;
  pos[1] = (float)y;
  pos[2] = (float)z;
  return (double)((map_tile_fn)(g_srv_base + g_srv_rvas->direct.fn_map_get_tile))(comp, pos);
}

static int32_t sj_srv_dir_map_is_vground(void *proxy, double x, double y, double z)
{
  typedef uint8_t (*map_vg_fn)(void *comp, const float pos[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float pos[3];
  if (!comp) return -1;
  pos[0] = (float)x;
  pos[1] = (float)y;
  pos[2] = (float)z;
  return ((map_vg_fn)(g_srv_base + g_srv_rvas->direct.fn_map_is_vground))(comp, pos) ? 1 : 0;
}

/* --- Sim leaves (4) --- */
static int32_t sj_srv_dir_sim_get_tick(void *proxy, double *out)
{
  uint8_t *sim = *(uint8_t **)proxy;
  if (!sim) return -1;
  out[0] = (double)(*(const uint32_t *)(sim + 0x90));
  return 1;
}

static int32_t sj_srv_dir_sim_get_step(void *proxy, double *out)
{
  uint8_t *sim = *(uint8_t **)proxy;
  if (!sim) return -1;
  out[0] = (double)(*(const uint32_t *)(sim + 0x80));
  return 1;
}

static int32_t sj_srv_dir_sim_get_ticktime(void *proxy, double *out)
{
  (void)proxy;
  out[0] = *(const double *)(g_srv_base + g_srv_rvas->direct.const_ticktime);
  return 1;
}

static int32_t sj_srv_dir_sim_get_nents(void *proxy, double *out)
{
  uint8_t *sim = *(uint8_t **)proxy;
  uint8_t *em;
  uintptr_t b, e;
  if (!sim) return -1;
  em = *(uint8_t **)(sim + 0x78);
  if (!em) return -1;
  b = *(const uintptr_t *)(em + 0xe0);
  e = *(const uintptr_t *)(em + 0xe8);
  out[0] = (double)((uint32_t)((e - b) >> 3));
  return 1;
}

/* --- Opt 64A / Opt 61B: Mandatory zero-Lua-reentry safety kernels --- */
typedef void (*sj_srv_phys_upd_act_fn)(void *comp, uint8_t notify_lua);
static sj_srv_phys_upd_act_fn g_orig_srv_phys_update_active = NULL;
static int g_srv_phys_update_active_hooked = 0;
static int g_srv_phys_suppress_wake_lua    = 0;
static int g_srv_phys_in_direct_bridge     = 0;

/* Pinned read-only GC pointers populated outside Direct-Bridge (in
   sj_srv_phys_update_active_hook on normal engine/Lua wakes) so Direct-Bridge
   Physics helpers can prove OnPhysicsWake is a literal no-op with ZERO Lua
   C-API calls and ZERO writes to L! All pinned objects are rooted in
   LUA_REGISTRYINDEX (ABA-proof) and cleared on lua_close / state switch. */
static lua_State    *g_srv_pw_ro_L          = NULL;
static global_State *g_srv_pw_ro_g          = NULL;
static const GCtab  *g_srv_pw_ro_ents       = NULL;
static const GCstr  *g_srv_pw_ro_str_ents   = NULL;
static const GCstr  *g_srv_pw_ro_str_onpw   = NULL;
static const GCstr  *g_srv_pw_ro_str_comps  = NULL;
static const GCstr  *g_srv_pw_ro_str_index     = NULL;
static const GCstr  *g_srv_pw_ro_str_under     = NULL;
static const GCstr  *g_srv_pw_ro_str_metatable = NULL;
static const void   *g_srv_pw_ro_stock_fn      = NULL;
static const void   *g_srv_pw_ro_class_idx  = NULL;
static int           g_srv_pw_ro_stock_bad  = 0;
static int           g_srv_pw_ro_cidx_tries = 0;

static void sj_srv_pw_ro_reset(void)
{
  g_srv_pw_ro_L          = NULL;
  g_srv_pw_ro_g          = NULL;
  g_srv_pw_ro_ents       = NULL;
  g_srv_pw_ro_str_ents   = NULL;
  g_srv_pw_ro_str_onpw   = NULL;
  g_srv_pw_ro_str_comps  = NULL;
  g_srv_pw_ro_str_index     = NULL;
  g_srv_pw_ro_str_under     = NULL;
  g_srv_pw_ro_str_metatable = NULL;
  g_srv_pw_ro_stock_fn      = NULL;
  g_srv_pw_ro_class_idx  = NULL;
  g_srv_pw_ro_stock_bad  = 0;
  g_srv_pw_ro_cidx_tries = 0;
}

static void sj_srv_pw_ro_reset_if_g(global_State *g)
{
  if (g_srv_pw_ro_g == g)
    sj_srv_pw_ro_reset();
}

/* Exact Win64 Build 765779 active-state predicate matching
   cPhysicsComponent::UpdateActiveState (srv 0x09a040 / cli 0x0a5850, +0x1d..+0x52). */
SJ_SRV_API int sj_srv_phys_should_be_active(const uint8_t *phys)
{
  const uint8_t *ent;
  if (!phys || phys[0xa4] == 0)
    return 0;
  ent = *(const uint8_t *const *)(phys + 0x18);
  if (!ent)
    return 0;
  if (*(const uint16_t *)(phys + 0xa6) == 0 &&
      ent[0x1c4] != 0 &&
      phys[0xa5] == 0)
    return 0;
  if (*(void *const *)(ent + 0xa0) != NULL)
    return 0;
  return 1;
}

/* Exact Win64 Build 765779 Bullet membership check: btRigidBody::m_broadphaseHandle
   is at body + 0xc8 on MSVC x64 (srv 0x09a040 / cli 0x0a5850, +0x54/+0x81). */
SJ_SRV_API int sj_srv_phys_is_in_world_now(const uint8_t *phys)
{
  const uint8_t *body;
  if (!phys)
    return 0;
  body = *(const uint8_t *const *)(phys + 0x78);
  if (!body)
    return 0;
  return (*(void *const *)(body + 0xc8) != NULL) ? 1 : 0;
}

/* Opt 64A / Opt 61B: Exact zero-Lua-reentry decision kernel for Direct-Bridge
   Physics methods that call UpdateActiveState (SetShape / SetActive /
   SetDontRemoveOnSleep).
   Returns:
      0 -> zero Lua callback possible; run directly on IR_CALLXS
      1 -> wake transition with OnPhysicsWake proven no-op; suppress notify_lua
     -1 -> deopt cleanly to Lua C-call so OnPhysicsWake/OnPhysicsSleep runs */
SJ_SRV_API int sj_srv_phys_direct_action_decide(int has_body, int in_world,
                                                int want_after, int notify_lua,
                                                int wake_skip_proven)
{
  if (!has_body)
    return 0; /* UpdateActiveState returns immediately at +0x17. */
  if (want_after) {
    if (in_world)
      return 0; /* Already active -> UpdateActiveState returns at +0x5c. */
    if (!notify_lua)
      return 0; /* notify_lua == 0 -> no Lua call. */
    if (wake_skip_proven)
      return 1; /* OnPhysicsWake proven no-op -> suppress notify_lua! */
    return -1;  /* Fall back to Lua C-call so OnPhysicsWake runs synchronously. */
  } else {
    if (!in_world)
      return 0; /* Already inactive -> UpdateActiveState returns at +0x89. */
    if (!notify_lua)
      return 0; /* notify_lua == 0 -> no Lua call. */
    return -1;  /* Sleep transition -> fall back to Lua C-call for OnPhysicsSleep. */
  }
}

/* Opt 62A: Bounded read-only __index metatable-chain step decision kernel. */
SJ_SRV_API int sj_srv_pw_ro_chain_decide_step(int has_key, int has_mt, int idx_kind,
                                              int depth, int max_depth)
{
  if (has_key)
    return 0; /* Key present -> callback may be defined -> fallback! */
  if (!has_mt)
    return 1; /* No metatable -> guaranteed nil! */
  if (idx_kind == 0)
    return 1; /* Metatable has NO __index (e.g. Class mt = {__call=...}) -> nil! */
  if (depth + 1 >= max_depth)
    return 0; /* Cycle or deep chain -> cannot prove -> fallback! */
  if (idx_kind == 1)
    return 2; /* Follow table __index. */
  if (idx_kind == 2)
    return 3; /* Follow Class(props) __index closure (check "_" + advance to mt). */
  return 0;   /* Unknown __index function/value -> fallback! */
}

static inline int sj_srv_pw_ro_tab_has_key(const GCtab *t, const GCstr *key)
{
  cTValue *tv = sj_srv_lj_tab_getstr_fast(t, key);
  return (tv != NULL && !tvisnil(tv)) ? 1 : 0;
}

/* Bounded read-only __index chain walker matching LuaJIT lj_meta_tget +
   scripts/class.lua:__index (line 28). Returns 1 ONLY when proven that
   t[key] == nil with ZERO Lua API calls and ZERO mutations to L! */
static int sj_srv_pw_ro_chain_lacks_key(const GCtab *t, const GCstr *key, int max_depth)
{
  const GCtab *cur = t;
  int depth;
  if (!cur)
    return 1;
  for (depth = 0; depth < max_depth; depth++) {
    int has_key = sj_srv_pw_ro_tab_has_key(cur, key);
    const GCtab *mt = tabref(cur->metatable);
    cTValue *idx_tv = NULL;
    int idx_kind = 0;
    int step;
    if (mt) {
      if (!g_srv_pw_ro_str_index)
        return 0;
      idx_tv = sj_srv_lj_tab_getstr_fast(mt, g_srv_pw_ro_str_index);
      if (!idx_tv || tvisnil(idx_tv))
        idx_kind = 0;
      else if (tvistab(idx_tv))
        idx_kind = 1;
      else if (tvisfunc(idx_tv) && g_srv_pw_ro_class_idx != NULL &&
               (const void *)funcV(idx_tv) == g_srv_pw_ro_class_idx)
        idx_kind = 2;
      else
        idx_kind = 3;
    }
    step = sj_srv_pw_ro_chain_decide_step(has_key, mt != NULL, idx_kind, depth, max_depth);
    if (step == 1)
      return 1;
    if (step == 0)
      return 0;
    if (step == 2) {
      cur = tabV(idx_tv);
    } else { /* step == 3: Class(props) __index closure: check "_" then getmetatable(cur) */
      cTValue *utv;
      const GCtab *ut;
      if (!g_srv_pw_ro_str_under || !g_srv_pw_ro_str_metatable ||
          sj_srv_pw_ro_tab_has_key(mt, g_srv_pw_ro_str_metatable))
        return 0;
      utv = sj_srv_lj_tab_getstr_fast(cur, g_srv_pw_ro_str_under);
      if (!utv || !tvistab(utv))
        return 0; /* Missing/non-table "_" would error in __index -> fallback */
      /* 2A-06: Plain-table check avoids infinite recursion on cyclic rawset(comp, "_", comp). */
      ut = tabV(utv);
      if (tabref(ut->metatable) != NULL || sj_srv_pw_ro_tab_has_key(ut, key))
        return 0;
      cur = mt;
    }
  }
  return 0;
}

/* 100% READ-ONLY proof that scripts/mainfunctions.lua:OnPhysicsWake(guid) is a
   literal no-op. Zero Lua C-API calls, zero stack/GC mutations, 100% mod-safe
   (dynamically re-verifies _G.OnPhysicsWake == stock_fn and _G.Ents == ents). */
static int sj_srv_phys_can_skip_wake_readonly(const uint8_t *comp)
{
  const uint8_t *ent, *sim;
  lua_State *L;
  uint32_t guid;
  const GCtab *env, *inst, *comps;
  cTValue *tv;

  if (!comp || !g_srv_pw_ro_L || g_srv_pw_ro_stock_bad ||
      !g_srv_pw_ro_ents || !g_srv_pw_ro_str_onpw ||
      !g_srv_pw_ro_str_comps || !g_srv_pw_ro_stock_fn)
    return 0;
  ent = *(const uint8_t *const *)(comp + 0x18);
  if (!ent) return 0;
  sim = *(const uint8_t *const *)(ent + 0xf0);
  if (!sim) return 0;
  L = *(lua_State *const *)(sim + 0xb0);
  if (L != g_srv_pw_ro_L)
    return 0;

  env = tabref(L->env);
  if (!env) return 0;
  tv = sj_srv_lj_tab_getstr_fast(env, g_srv_pw_ro_str_onpw);
  if (!tv || !tvisfunc(tv) || (const void *)funcV(tv) != g_srv_pw_ro_stock_fn ||
      tabref(funcV(tv)->c.env) != env)
    return 0;
  if (g_srv_pw_ro_str_ents) {
    cTValue *etv = sj_srv_lj_tab_getstr_fast(env, g_srv_pw_ro_str_ents);
    if (!etv || !tvistab(etv) || tabV(etv) != g_srv_pw_ro_ents)
      return 0;
  }
  if (tabref(g_srv_pw_ro_ents->metatable) != NULL)
    return 0;

  guid = *(const uint32_t *)(ent + 0x08);
  tv = sj_lj_tab_getu32_fast(g_srv_pw_ro_ents, guid);
  if (!tv || tvisnil(tv))
    return 1; /* Ents[guid] == nil -> OnPhysicsWake is a no-op! */
  if (!tvistab(tv))
    return 0;
  inst = tabV(tv);
  if (!sj_srv_pw_ro_chain_lacks_key(inst, g_srv_pw_ro_str_onpw, 6))
    return 0;

  tv = sj_srv_lj_tab_getstr_fast(inst, g_srv_pw_ro_str_comps);
  if (!tv || !tvistab(tv))
    return 0;
  comps = tabV(tv);
  if (tabref(comps->metatable) != NULL)
    return 0;

  /* Single-pass scan over inst.components */
  {
    uint32_t i;
#if defined(STARVEJIT) && LJ_GC64
    if (sj_tab_is_shaped(comps)) {
      const SJShape *sh = sj_tab_shape(comps);
      const TValue *slots = tvref(comps->array);
      uint32_t nk = (uint32_t)sh->nkeys;
      for (i = 0; i < nk; i++) {
        if (!tvisnil(&slots[i])) {
          if (!tvistab(&slots[i]) ||
              !sj_srv_pw_ro_chain_lacks_key(tabV(&slots[i]), g_srv_pw_ro_str_onpw, 6))
            return 0;
        }
      }
    } else
#endif
    {
      uint32_t asz = comps->asize, hm = comps->hmask;
      if (asz > 0) {
        const TValue *arr = tvref(comps->array);
        for (i = 0; i < asz; i++) {
          if (!tvisnil(&arr[i])) {
            if (!tvistab(&arr[i]) ||
                !sj_srv_pw_ro_chain_lacks_key(tabV(&arr[i]), g_srv_pw_ro_str_onpw, 6))
              return 0;
          }
        }
      }
      if (hm > 0) {
        const Node *nd = noderef(comps->node);
        for (i = 0; i <= hm; i++) {
          if (!tvisnil(&nd[i].val)) {
            if (!tvistab(&nd[i].val) ||
                !sj_srv_pw_ro_chain_lacks_key(tabV(&nd[i].val), g_srv_pw_ro_str_onpw, 6))
              return 0;
          }
        }
      } else {
        const Node *nd = noderef(comps->node);
        if (!tvisnil(&nd[0].val)) {
          if (!tvistab(&nd[0].val) ||
              !sj_srv_pw_ro_chain_lacks_key(tabV(&nd[0].val), g_srv_pw_ro_str_onpw, 6))
            return 0;
        }
      }
    }
  }
  return 1;
}

static int sj_srv_pw_ent_has_func_index_ro(uint32_t guid)
{
  cTValue *tv;
  const GCtab *inst, *comps;
  uint32_t i, asz, hm;
  if (!g_srv_pw_ro_ents || !g_srv_pw_ro_str_comps || !g_srv_pw_ro_str_index)
    return 0;
  if (tabref(g_srv_pw_ro_ents->metatable) != NULL)
    return 0;
  tv = sj_lj_tab_getu32_fast(g_srv_pw_ro_ents, guid);
  if (!tv || !tvistab(tv)) return 0;
  inst = tabV(tv);
  tv = sj_srv_lj_tab_getstr_fast(inst, g_srv_pw_ro_str_comps);
  if (!tv || !tvistab(tv)) return 0;
  comps = tabV(tv);
  if (tabref(comps->metatable) != NULL) return 0;
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(comps)) {
    const SJShape *sh = sj_tab_shape(comps);
    const TValue *slots = tvref(comps->array);
    uint32_t nk = (uint32_t)sh->nkeys;
    for (i = 0; i < nk; i++) {
      if (tvistab(&slots[i])) {
        const GCtab *mt = tabref(tabV(&slots[i])->metatable);
        if (mt) {
          cTValue *itv = sj_srv_lj_tab_getstr_fast(mt, g_srv_pw_ro_str_index);
          if (itv && tvisfunc(itv)) return 1;
        }
      }
    }
    return 0;
  }
#endif
  asz = comps->asize;
  if (asz > 0) {
    const TValue *arr = tvref(comps->array);
    for (i = 0; i < asz; i++) {
      if (tvistab(&arr[i])) {
        const GCtab *mt = tabref(tabV(&arr[i])->metatable);
        if (mt) {
          cTValue *itv = sj_srv_lj_tab_getstr_fast(mt, g_srv_pw_ro_str_index);
          if (itv && tvisfunc(itv)) return 1;
        }
      }
    }
  }
  hm = comps->hmask;
  {
    const Node *nd = noderef(comps->node);
    for (i = 0; i <= hm; i++) {
      if (tvistab(&nd[i].val)) {
        const GCtab *mt = tabref(tabV(&nd[i].val)->metatable);
        if (mt) {
          cTValue *itv = sj_srv_lj_tab_getstr_fast(mt, g_srv_pw_ro_str_index);
          if (itv && tvisfunc(itv)) return 1;
        }
      }
    }
  }
  return 0;
}

/* Exact normalized DST stock script path check (A-05). */
static int sj_srv_source_is_stock_script(const char *src, const char *rel_path)
{
  const char *p = src;
  const char *q = rel_path;
  if (!p || !q)
    return 0;
  if (*p == '@' || *p == '=')
    p++;
  while (p[0] == '.' && (p[1] == '/' || p[1] == '\\'))
    p += 2;
  if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || p[2] == '\\') &&
      p[3] == 'd' && p[4] == 'a' && p[5] == 't' && p[6] == 'a' &&
      (p[7] == '/' || p[7] == '\\')) {
    p += 8;
  } else if (p[0] == 'd' && p[1] == 'a' && p[2] == 't' && p[3] == 'a' &&
             (p[4] == '/' || p[4] == '\\')) {
    p += 5;
  }
  while (*p && *q) {
    char cp = (*p == '\\') ? '/' : *p;
    if (cp != *q)
      return 0;
    p++;
    q++;
  }
  return (*p == '\0' && *q == '\0') ? 1 : 0;
}

static void sj_srv_pw_discover_class_index(lua_State *L, uint32_t guid)
{
  int base_top;
  int comp_checked = 0;

  if (!L || !g_srv_pw_ro_ents || g_srv_pw_ro_class_idx != NULL)
    return;
  if (g_srv_pw_ro_cidx_tries >= 64)
    return;
  g_srv_pw_ro_cidx_tries++;
  if (!lua_checkstack(L, 10))
    return;
  base_top = lua_gettop(L);

  lua_pushliteral(L, "Ents");
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (!lua_istable(L, -1)) {
    lua_settop(L, base_top);
    return;
  }
  if (guid <= (uint32_t)INT32_MAX) {
    lua_rawgeti(L, -1, (int)guid);
  } else {
    lua_pushnumber(L, (lua_Number)guid);
    lua_rawget(L, -2);
  }
  if (!lua_istable(L, -1)) {
    lua_settop(L, base_top);
    return;
  }
  lua_pushliteral(L, "components");
  lua_rawget(L, -2);
  if (!lua_istable(L, -1)) {
    lua_settop(L, base_top);
    return;
  }
  lua_pushnil(L);
  while (comp_checked < 32 && lua_next(L, -2) != 0) {
    comp_checked++;
    if (lua_istable(L, -1) && lua_getmetatable(L, -1)) {
      lua_pushliteral(L, "__index");
      lua_rawget(L, -2);
      if (lua_isfunction(L, -1) && tvisfunc(L->top - 1)) {
        const void *fn_ptr = (const void *)funcV(L->top - 1);
        lua_Debug ar;
        memset(&ar, 0, sizeof(ar));
        lua_pushvalue(L, -1);
        if (lua_getinfo(L, ">S", &ar) &&
            sj_srv_source_is_stock_script(ar.source, "scripts/class.lua") &&
            ar.linedefined == 28) {
          g_srv_pw_ro_class_idx = fn_ptr;
          lua_pushvalue(L, -1);
          (void)luaL_ref(L, LUA_REGISTRYINDEX);
          lua_settop(L, base_top);
          return;
        }
      }
      lua_pop(L, 2); /* __index + mt */
    }
    lua_pop(L, 1); /* value; keep key for lua_next */
  }
  lua_settop(L, base_top);
}

/* Called ONLY outside Direct-Bridge (from sj_srv_phys_update_active_hook right
   before stock UpdateActiveState invokes lua_getfield("OnPhysicsWake")). */
static void sj_srv_pw_ro_try_init(lua_State *L, uint32_t guid)
{
  int top;
  const void *stock_fn = NULL;
  const GCtab *ents_t = NULL;

  if (!L)
    return;
  if (g_srv_pw_ro_L == L) {
    if (!g_srv_pw_ro_stock_bad && g_srv_pw_ro_class_idx == NULL &&
        g_srv_pw_ro_cidx_tries < 64 && sj_srv_pw_ent_has_func_index_ro(guid)) {
      sj_srv_pw_discover_class_index(L, guid);
    }
    return;
  }

  sj_srv_pw_ro_reset();
  if (!lua_checkstack(L, 10))
    return;
  top = lua_gettop(L);

  /* Raw global lookups avoid strict.lua __index errors during early bootstrap. */
  lua_pushliteral(L, "OnPhysicsWake");
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (!lua_isfunction(L, -1) || !tvisfunc(L->top - 1)) {
    lua_settop(L, top);
    return;
  }
  stock_fn = (const void *)funcV(L->top - 1);
  {
    lua_Debug ar;
    memset(&ar, 0, sizeof(ar));
    lua_pushvalue(L, -1);
    if (!lua_getinfo(L, ">S", &ar) ||
        !sj_srv_source_is_stock_script(ar.source, "scripts/mainfunctions.lua")) {
      /* Mod replaced _G.OnPhysicsWake -> never skip on this L. */
      g_srv_pw_ro_L = L;
      g_srv_pw_ro_g = G(L);
      g_srv_pw_ro_stock_bad = 1;
      lua_settop(L, top);
      return;
    }
  }

  lua_pushliteral(L, "Ents");
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (!tvistab(L->top - 1)) {
    lua_settop(L, top);
    return;
  }
  ents_t = tabV(L->top - 1);
  if (tabref(ents_t->metatable) != NULL) {
    lua_settop(L, top);
    return;
  }

  /* Pin Ents + stock OnPhysicsWake closure + interned keys in LUA_REGISTRYINDEX
     so GC can never collect or reuse their pointers while L is alive. */
  (void)luaL_ref(L, LUA_REGISTRYINDEX); /* pops Ents */
  (void)luaL_ref(L, LUA_REGISTRYINDEX); /* pops OnPhysicsWake */

  lua_pushliteral(L, "Ents");
  g_srv_pw_ro_str_ents = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
  (void)luaL_ref(L, LUA_REGISTRYINDEX);

  lua_pushliteral(L, "OnPhysicsWake");
  g_srv_pw_ro_str_onpw = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
  (void)luaL_ref(L, LUA_REGISTRYINDEX);

  lua_pushliteral(L, "components");
  g_srv_pw_ro_str_comps = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
  (void)luaL_ref(L, LUA_REGISTRYINDEX);

  lua_pushliteral(L, "__index");
  g_srv_pw_ro_str_index = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
  (void)luaL_ref(L, LUA_REGISTRYINDEX);

  lua_pushliteral(L, "_");
  g_srv_pw_ro_str_under = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
  (void)luaL_ref(L, LUA_REGISTRYINDEX);

  lua_pushliteral(L, "__metatable");
  g_srv_pw_ro_str_metatable = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
  (void)luaL_ref(L, LUA_REGISTRYINDEX);

  g_srv_pw_ro_ents      = ents_t;
  g_srv_pw_ro_stock_fn  = stock_fn;
  g_srv_pw_ro_stock_bad = 0;
  g_srv_pw_ro_L         = L;
  g_srv_pw_ro_g         = G(L);

  lua_settop(L, top);

  if (sj_srv_pw_ent_has_func_index_ro(guid))
    sj_srv_pw_discover_class_index(L, guid);
}

/* Detour on cPhysicsComponent::UpdateActiveState (srv 0x09a040 / cli 0x0a5850):
   1. When g_srv_phys_suppress_wake_lua == 1 (called from guarded Direct-Bridge
      SetActive/SetDontRemoveOnSleep/SetShape after zero-Lua-API proof), passes
      notify_lua = 0 to original so zero Lua re-entry occurs inside IR_CALLXS.
   2. On normal (non-Direct-Bridge) wakes, lazily pins read-only GC pointers once
      per lua_State and fast-skips proven no-op OnPhysicsWake calls (Opt 20A). */
static void sj_srv_phys_update_active_hook(void *comp, uint8_t notify_lua)
{
  const uint8_t *p = (const uint8_t *)comp;
  const uint8_t *body;
  int in_bullet, want;

  if (!p) {
    g_orig_srv_phys_update_active(comp, notify_lua);
    return;
  }
  body = *(const uint8_t *const *)(p + 0x78);
  if (!body)
    return;

  in_bullet = (*(void *const *)(body + 0xc8) != NULL);
  want      = sj_srv_phys_should_be_active(p);

  if (want) {
    if (in_bullet)
      return;
    if (notify_lua) {
      if (g_srv_phys_suppress_wake_lua) {
        notify_lua = 0u;
      } else if (!g_srv_phys_in_direct_bridge) {
        const uint8_t *ent = *(const uint8_t *const *)(p + 0x18);
        if (ent) {
          const uint8_t *sim = *(const uint8_t *const *)(ent + 0xf0);
          lua_State *L = sim ? *(lua_State *const *)(sim + 0xb0) : NULL;
          if (L) {
            uint32_t guid = *(const uint32_t *)(ent + 0x08);
            if (!luaSJ_in_jit(L))
              sj_srv_pw_ro_try_init(L, guid);
            if (sj_srv_phys_can_skip_wake_readonly(p))
              notify_lua = 0u;
          }
        }
      }
    }
    g_orig_srv_phys_update_active(comp, notify_lua);
  } else {
    if (!in_bullet)
      return;
    g_orig_srv_phys_update_active(comp, notify_lua);
  }
}

static int sj_srv_install_phys_update_active(void)
{
  /* Exact 23B prologue of cPhysicsComponent::UpdateActiveState (srv 0x09a040 /
     cli 0x0a5850): mov [rsp+8],rbx (5B); push rdi; sub rsp,0x20; mov rdi,rcx;
     mov rcx,[rcx+0x78]; movzx ebx,dl; test rcx,rcx. Stolen prefix = 5B (0 RIP-rel). */
  static const uint8_t sig_phys_upd_act[23] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83,
    0xec, 0x20, 0x48, 0x8b, 0xf9, 0x48, 0x8b, 0x49,
    0x78, 0x0f, 0xb6, 0xda, 0x48, 0x85, 0xc9
  };
  uintptr_t orig_upd = 0;

  if (!sj_srv_install_detour(g_srv_rvas->bullet.phys_update_active,
                             sig_phys_upd_act, sizeof(sig_phys_upd_act), 5,
                             (uintptr_t)sj_srv_phys_update_active_hook,
                             &orig_upd, "cPhys::UpdateActiveState")) {
    return 0;
  }
  g_orig_srv_phys_update_active = (sj_srv_phys_upd_act_fn)orig_upd;
  g_srv_phys_update_active_hooked = 1;
  return 1;
}

SJ_SRV_API int sj_srv_dir_setpos_is_leaf_safe(int ent_registered, int em_sleep_on,
                                              int has_parent, float dx, float dy, float dz,
                                              int has_phys, int phys_in_bullet,
                                              int phys_want_active, int phys_body_flag0)
{
  if (ent_registered && em_sleep_on) {
    float dsq;
    if (has_parent)
      return 0;
    dsq = dx * dx + dy * dy + dz * dz;
    if (!(dsq <= 1.0f))
      return 0; /* > 1.0f or NaN -> could invoke OnEntityWake/OnEntitySleep */
  }
  if (has_phys && phys_in_bullet && !phys_want_active && phys_body_flag0)
    return 0; /* CheckActive -> OnPhysicsSleep */
  return 1;
}

SJ_SRV_API int sj_srv_phys_vel_is_leaf_safe(int has_waker, int waker_enabled)
{
  return (!has_waker || !waker_enabled) ? 1 : 0;
}

static inline int sj_srv_phys_vel_safe(const uint8_t *phys)
{
  const uint8_t *waker = *(const uint8_t *const *)(phys + 0x20);
  return sj_srv_phys_vel_is_leaf_safe(waker != NULL, waker ? (waker[0x50] != 0) : 0);
}

SJ_SRV_API int sj_srv_dir_setpos_is_leaf_safe_v2(int ent_registered, int em_sleep_on,
                                                 int has_parent, int has_platform_children,
                                                 float dx, float dy, float dz,
                                                 int has_phys, int phys_in_bullet,
                                                 int phys_want_active, int phys_body_flag0)
{
  if (has_platform_children)
    return 0; /* UpdateEntityPosition -> platform children OffsetPosition -> OnPhysicsSleep */
  return sj_srv_dir_setpos_is_leaf_safe(ent_registered, em_sleep_on, has_parent,
                                        dx, dy, dz, has_phys, phys_in_bullet,
                                        phys_want_active, phys_body_flag0);
}

static inline int sj_srv_ent_subtree_has_plat_children(const uint8_t *ent)
{
  void *const *cbeg = *(void *const *const *)(ent + 0x88);
  void *const *cend = *(void *const *const *)(ent + 0x90);
  while (cbeg < cend) {
    const uint8_t *ch = (const uint8_t *)(*cbeg++);
    if (!ch) continue;
    /* UpdateEntityPosition helper (srv 0x117690 / cli 0x124730) recurses into
       mChildren (+0x88/+0x90) and loops each child's mPlatformChildren (+0xb0/+0xb8). */
    if (*(void *const *)(ch + 0xb0) != *(void *const *)(ch + 0xb8) ||
        *(void *const *)(ch + 0x88) != *(void *const *)(ch + 0x90))
      return 1;
  }
  return 0;
}

static inline int sj_srv_setpos_safe(const uint8_t *tr, const uint8_t *phys,
                                     float nx, float ny, float nz)
{
  const uint8_t *ent = tr ? *(const uint8_t *const *)(tr + 0x18) : NULL;
  const uint8_t *sim, *em;
  int ent_reg = 0, em_sleep = 0, has_parent = 0, has_plat_children = 0;
  float dx = 0.0f, dy = 0.0f, dz = 0.0f;
  int has_phys = 0, in_bullet = 0, want_active = 1, body_flag0 = 0;

  if (!ent) return 0;
  /* STARVEJIT-31: UpdateEntityPosition (srv 0x117810 / cli 0x1248b0) -> helper
     (srv 0x117690 / cli 0x124730) loops platform children [ent+0xb0..ent+0xb8]
     even when delta_sq <= 1.0f -> cPhysicsComponent::OffsetPosition ->
     UpdateActiveState -> lua_pcall("OnPhysicsSleep"). */
  if (*(void *const *)(ent + 0xb0) != *(void *const *)(ent + 0xb8))
    return 0;
  if (*(void *const *)(ent + 0xd8) != *(void *const *)(ent + 0xe0))
    return 0; /* STARVEJIT-AY: attached mFollowers -> FollowerComponent::UpdatePosition -> Lua */
  ent_reg = (ent[0x1c9] != 0);
  if (ent_reg && sj_srv_ent_subtree_has_plat_children(ent))
    has_plat_children = 1;
  sim = *(const uint8_t *const *)(ent + 0xf0);
  em  = sim ? *(const uint8_t *const *)(sim + 0x78) : NULL;
  em_sleep = em ? (em[0x268] != 0) : 1;
  has_parent = (*(void *const *)(ent + 0xa0) != NULL);
  /* STARVEJIT-63: cTransformComponent::SetPosition snapshots mWorldPos (+0x50..0x58),
     NOT mLocalPos (+0x38..0x40), before UpdateEntityPosition -> TrySleepEntity. */
  dx = nx - *(const float *)(tr + 0x50);
  dy = ny - *(const float *)(tr + 0x54);
  dz = nz - *(const float *)(tr + 0x58);

  if (phys) {
    const uint8_t *body = *(const uint8_t *const *)(phys + 0x78);
    has_phys = 1;
    if (body) {
      in_bullet = (*(void *const *)(body + 0xc8) != NULL);
      body_flag0 = ((body[0xe8] & 1u) != 0);
      want_active = (phys[0xa4] != 0) &&
                    ((*(const uint16_t *)(phys + 0xa6) != 0) ||
                     (ent[0x1c4] == 0) ||
                     (phys[0xa5] != 0)) &&
                    !has_parent;
    }
  }
  return sj_srv_dir_setpos_is_leaf_safe_v2(ent_reg, em_sleep, has_parent,
                                           has_plat_children, dx, dy, dz,
                                           has_phys, in_bullet, want_active, body_flag0);
}

/* v1.1.7 (Verifier #3): Mandatory leaf-C zero-Lua-reentry guard for
   Transform:SetRotation (srv 0x089930 / cli 0x094de0) and SetFacingModel
   (srv 0x08a140 / cli 0x095590 -> SetRotation).
   Three Lua re-entry paths exist inside cTransformComponent::SetRotation:
     1. ent->mPlatformChildren [ent+0xb0..ent+0xb8] non-empty ->
        cPhysicsComponent::OffsetPosition -> UpdateActiveState -> OnPhysicsSleep
     2. ent->mPlatformChildren [ent+0xb0..ent+0xb8] non-empty ->
        cTransformComponent::OffsetPosition -> UpdateEntityPosition -> OnEntityWake/Sleep
     3. ent's cPhysicsComponent (cached at tr+0x28) -> cPhysicsComponent::SetRotation ->
        WakePhysicsWaker (srv 0x09acb0 / cli 0x0a65d0) -> cPhysicsWaker -> OnPhysicsWake
        (only when phys->mWaker [phys+0x20] != NULL && waker->mEnabled [waker+0x50] != 0).
   Safe entities (empty mPlatformChildren and no enabled cPhysicsWaker) stay on
   the fast Direct-Bridge leaf path with zero FP overhead. */
SJ_SRV_API int sj_srv_dir_setrot_is_leaf_safe(int has_platform_children,
                                              int has_phys,
                                              int phys_vel_safe)
{
  if (has_platform_children)
    return 0;
  if (has_phys && !phys_vel_safe)
    return 0;
  return 1;
}

static inline int sj_srv_setrot_safe(const uint8_t *tr)
{
  const uint8_t *ent = tr ? *(const uint8_t *const *)(tr + 0x18) : NULL;
  const uint8_t *phys;
  int has_plat_children, has_phys, vel_safe;
  if (!ent) return 0;
  if (*(void *const *)(ent + 0xd8) != *(void *const *)(ent + 0xe0))
    return 0; /* STARVEJIT-AY: attached mFollowers -> FollowerComponent::UpdatePosition -> Lua */
  has_plat_children = (*(void *const *)(ent + 0xb0) != *(void *const *)(ent + 0xb8)) ? 1 : 0;
  phys = *(const uint8_t *const *)(tr + 0x28);
  has_phys = (phys != NULL) ? 1 : 0;
  vel_safe = phys ? sj_srv_phys_vel_safe(phys) : 1;
  return sj_srv_dir_setrot_is_leaf_safe(has_plat_children, has_phys, vel_safe);
}

/* --- Opt 16 shared scalar NetVar apply kernels --- */
SJ_SRV_API int sj_srv_nv_apply_f32(uint8_t *nv, float v, int is_local)
{
  if (is_local) {
    uint8_t fl = nv[0x08];
    *(float *)(nv + 0x40) = v;
    if (fl != 0x0bu)
      nv[0x08] = (uint8_t)(fl | 0x0cu);
    return 0;
  }
  if (*(float *)(nv + 0x40) != v) {
    *(float *)(nv + 0x40) = v;
    return 1;
  }
  return (nv[0x08] & 0x04u) ? 1 : 0;
}

SJ_SRV_API int sj_srv_nv_apply_u8(uint8_t *nv, uint8_t v, int is_local)
{
  if (is_local) {
    uint8_t fl = nv[0x08];
    nv[0x40] = v;
    if (fl != 0x0bu)
      nv[0x08] = (uint8_t)(fl | 0x0cu);
    return 0;
  }
  if (nv[0x40] != v) {
    nv[0x40] = v;
    return 1;
  }
  return (nv[0x08] & 0x04u) ? 1 : 0;
}

SJ_SRV_API int sj_srv_nv_apply_u16(uint8_t *nv, uint16_t v, int is_local)
{
  if (is_local) {
    uint8_t fl = nv[0x08];
    *(uint16_t *)(nv + 0x40) = v;
    if (fl != 0x0bu)
      nv[0x08] = (uint8_t)(fl | 0x0cu);
    return 0;
  }
  if (*(uint16_t *)(nv + 0x40) != v) {
    *(uint16_t *)(nv + 0x40) = v;
    return 1;
  }
  return (nv[0x08] & 0x04u) ? 1 : 0;
}

SJ_SRV_API int sj_srv_nv_apply_u32(uint8_t *nv, uint32_t v, int is_local)
{
  if (is_local) {
    uint8_t fl = nv[0x08];
    *(uint32_t *)(nv + 0x40) = v;
    if (fl != 0x0bu)
      nv[0x08] = (uint8_t)(fl | 0x0cu);
    return 0;
  }
  if (*(uint32_t *)(nv + 0x40) != v) {
    *(uint32_t *)(nv + 0x40) = v;
    return 1;
  }
  return (nv[0x08] & 0x04u) ? 1 : 0;
}

static inline void sj_srv_nv_mark_dirty(void *nv)
{
  typedef void (*nv_dirty_fn)(void *nv);
  ((nv_dirty_fn)(g_srv_base + g_srv_rvas->nv.mark_dirty))(nv);
}

/* --- Wave 2 Entity leaves (+9 -> 15) --- */
static int32_t sj_srv_dir_ent_show(void *proxy)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent) ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ent_set_vis))(ent, 1);
  return 0;
}

static int32_t sj_srv_dir_ent_hide(void *proxy)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent) ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ent_set_vis))(ent, 0);
  return 0;
}

static int32_t sj_srv_dir_ent_set_cansleep(void *proxy, int32_t val)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent) ent[0x1c6] = (val && ent[0x1cb] != 0) ? 1 : 0;
  return 0;
}

static int32_t sj_srv_dir_ent_set_clickable(void *proxy, int32_t val)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent) ent[0x1c7] = val ? 1 : 0;
  return 0;
}

static int32_t sj_srv_dir_ent_set_aabb(void *proxy, double hw, double hh)
{
  typedef void (*fn_t)(void *, float, float);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent) ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ent_set_aabb))(ent, (float)hw, (float)hh);
  return 0;
}

static int32_t sj_srv_dir_ent_set_prefab(void *proxy, const char *s)
{
  typedef void (*fn_t)(void *, const char *);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent && s) ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ent_set_prefab))(ent, s);
  return 0;
}

static int32_t sj_srv_dir_ent_set_pristine(void *proxy)
{
  typedef void (*fn_t)(void *);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent) ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ent_set_pristine))(ent);
  return 0;
}

static int32_t sj_srv_dir_ent_add_tag(void *proxy, const char *s)
{
  typedef void (*hs_fn)(SjMsvcHashedString *, const char *);
  typedef void (*add_fn)(void *, const SjMsvcHashedString *);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent && s) {
    SjMsvcHashedString hs;
    hs.hash = 0;
    hs.pad04 = 0;
    hs.debug_str = *(const char *const *)(g_srv_base + g_srv_rvas->direct.g_empty_debug_str);
    ((hs_fn)(g_srv_base + g_srv_rvas->direct.fn_hs_intern))(&hs, s);
    ((add_fn)(g_srv_base + g_srv_rvas->direct.fn_ent_add_tag))(ent, &hs);
  }
  return 0;
}

static int32_t sj_srv_dir_ent_remove_tag(void *proxy, uint32_t hash)
{
  typedef void (*rem_fn)(void *, const SjMsvcHashedString *);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent) {
    SjMsvcHashedString hs = { hash, 0, NULL };
    ((rem_fn)(g_srv_base + g_srv_rvas->direct.fn_ent_remove_tag))(ent, &hs);
  }
  return 0;
}

/* --- Wave 2 Transform leaves (+11 -> 16) --- */
static int32_t sj_srv_dir_tr_set_pos(void *proxy, double x, double y, double z)
{
  typedef void (*p_setpos_fn)(void *, const float[3], uint8_t);
  typedef void (*t_setpos_fn)(void *, const float[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t *phys;
  float pos[3];
  if (!comp) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  if (!isfinite(pos[0]) || !isfinite(pos[1]) || !isfinite(pos[2]))
    return -1; /* let stock log NaN/Inf warning */
  phys = *(uint8_t **)(comp + 0x28);
  if (!sj_srv_setpos_safe(comp, phys, pos[0], pos[1], pos[2]))
    return -1; /* Opt 64A: potential Lua wake/sleep callback -> deopt */
  if (phys)
    ((p_setpos_fn)(g_srv_base + g_srv_rvas->direct.fn_phys_set_pos))(phys, pos, 1);
  else
    ((t_setpos_fn)(g_srv_base + g_srv_rvas->direct.fn_tr_set_pos))(comp, pos);
  return 0;
}

static int32_t sj_srv_dir_tr_set_rot(void *proxy, double deg)
{
  typedef void (*fn_t)(void *, float, uint8_t, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  if (!sj_srv_setrot_safe(comp))
    return -1; /* v1.1.7: platform children or enabled cPhysicsWaker -> deopt */
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_tr_set_rot))(comp, (float)deg, 1, 1);
  return 0;
}

static int32_t sj_srv_dir_tr_set_scale(void *proxy, double x, double y, double z)
{
  typedef void (*fn_t)(void *, const float[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  const uint8_t *ent;
  float s[3];
  if (!comp) return -1;
  ent = *(const uint8_t *const *)(comp + 0x18);
  if (ent && *(void *const *)(ent + 0xd8) != *(void *const *)(ent + 0xe0))
    return -1; /* STARVEJIT-AY: UpdateTransform loops ent->mFollowers -> SetPosition -> Lua */
  s[0] = (float)x; s[1] = (float)y; s[2] = (float)z;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_tr_set_scale))(comp, s);
  return 0;
}

static int32_t sj_srv_dir_tr_get_facing(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const int32_t *)(comp + 0x190));
  return 1;
}

static int32_t sj_srv_dir_tr_get_facing_rot(void *proxy, double *out)
{
  typedef int32_t (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((fn_t)(g_srv_base + g_srv_rvas->direct.fn_tr_get_facingrot))(comp);
  return 1;
}

static int32_t sj_srv_dir_tr_set_facing_model(void *proxy, int32_t mode)
{
  typedef void (*fn_t)(void *, int32_t, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  /* Exact match to cTransformComponent::SetFacingModel (srv 0x08a140 / cli 0x095590):
     when is_override == 0 and mFacingModel (+0x194) == mode, it returns immediately. */
  if (*(const int32_t *)(comp + 0x194) == mode)
    return 0;
  if (!sj_srv_setrot_safe(comp))
    return -1; /* SetFacingModel calls SetRotation -> platform children / cPhysicsWaker */
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_tr_set_facingmodel))(comp, mode, 0);
  return 0;
}
static int32_t sj_srv_dir_tr_set_nofaced(void *p)    { return sj_srv_dir_tr_set_facing_model(p, 4); }
static int32_t sj_srv_dir_tr_set_twofaced(void *p)   { return sj_srv_dir_tr_set_facing_model(p, 0); }
static int32_t sj_srv_dir_tr_set_fourfaced(void *p)  { return sj_srv_dir_tr_set_facing_model(p, 1); }
static int32_t sj_srv_dir_tr_set_sixfaced(void *p)   { return sj_srv_dir_tr_set_facing_model(p, 2); }
static int32_t sj_srv_dir_tr_set_eightfaced(void *p) { return sj_srv_dir_tr_set_facing_model(p, 3); }

static int32_t sj_srv_dir_tr_clr_hist(void *proxy)
{
  typedef void (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_tr_clr_hist))(comp);
  return 0;
}

/* --- Wave 2 Physics leaves (+24 -> 32) --- */
static int32_t sj_srv_dir_phys_get_height(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x38));
  return 1;
}

static int32_t sj_srv_dir_phys_set_mvel(void *proxy, double x, double y, double z)
{
  typedef void (*fn_t)(void *, const float[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float v[3];
  if (!comp || !sj_srv_phys_vel_safe(comp)) return -1;
  v[0] = (float)x; v[1] = (float)y; v[2] = (float)z;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_mvel))(comp, v);
  return 0;
}

static int32_t sj_srv_dir_phys_set_mvelovr(void *proxy, double x, double y, double z)
{
  typedef void (*fn_t)(void *, const float[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float v[3];
  if (!comp || !sj_srv_phys_vel_safe(comp)) return -1;
  v[0] = (float)x; v[1] = (float)y; v[2] = (float)z;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_mvelovr))(comp, v);
  return 0;
}

static int32_t sj_srv_dir_phys_clr_mvelovr(void *proxy)
{
  typedef void (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp || !sj_srv_phys_vel_safe(comp)) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_clr_mvelovr))(comp);
  return 0;
}

static int32_t sj_srv_dir_phys_set_vel(void *proxy, double x, double y, double z)
{
  typedef void (*fn_t)(void *, const float[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float v[3];
  if (!comp || !sj_srv_phys_vel_safe(comp)) return -1;
  v[0] = (float)x; v[1] = (float)y; v[2] = (float)z;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_vel))(comp, v);
  return 0;
}

static int32_t sj_srv_dir_phys_stop(void *proxy)
{
  typedef void (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp || !sj_srv_phys_vel_safe(comp)) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_stop))(comp);
  return 0;
}

static int32_t sj_srv_dir_phys_set_damping(void *proxy, double d)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp || !sj_srv_phys_vel_safe(comp)) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_damp))(comp, (float)d);
  return 0;
}

static int32_t sj_srv_dir_phys_teleport(void *proxy, double x, double y, double z)
{
  typedef void (*setpos_fn)(void *, const float[3], uint8_t);
  typedef void (*clrh_fn)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t *tr;
  float pos[3];
  if (!comp) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  if (!isfinite(pos[0]) || !isfinite(pos[1]) || !isfinite(pos[2]))
    return -1; /* Opt 64A: let stock handle NaN/Inf safely */
  tr = *(uint8_t **)(comp + 0x28);
  if (!sj_srv_setpos_safe(tr, comp, pos[0], pos[1], pos[2]))
    return -1; /* Opt 64A */
  ((setpos_fn)(g_srv_base + g_srv_rvas->direct.fn_phys_set_pos))(comp, pos, 1);
  ((clrh_fn)(g_srv_base + g_srv_rvas->direct.fn_phys_clr_hist))(comp);
  return 0;
}

static int32_t sj_srv_dir_phys_set_cmask1(void *proxy, int32_t m)
{
  typedef void (*fn_t)(void *, uint16_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_cmask))(comp, (uint16_t)m);
  return 0;
}

static int32_t sj_srv_dir_phys_coll_with(void *proxy, int32_t m)
{
  typedef void (*fn_t)(void *, uint16_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_cmask))(
      comp, (uint16_t)(*(const uint16_t *)(comp + 0xac) | (uint16_t)m));
  return 0;
}

static int32_t sj_srv_dir_phys_clr_collwith(void *proxy, int32_t m)
{
  typedef void (*fn_t)(void *, uint16_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_cmask))(
      comp, (uint16_t)(*(const uint16_t *)(comp + 0xac) & (uint16_t)(~m)));
  return 0;
}

static int32_t sj_srv_dir_phys_clr_cmask(void *proxy)
{
  typedef void (*fn_t)(void *, uint16_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_cmask))(comp, 0);
  return 0;
}

static int32_t sj_srv_dir_phys_set_cgroup(void *proxy, int32_t g)
{
  typedef void (*fn_t)(void *, uint16_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_cgroup))(comp, (uint16_t)g);
  return 0;
}

static int32_t sj_srv_dir_phys_set_mass(void *proxy, double m)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_mass))(comp, (float)m);
  return 0;
}

static int32_t sj_srv_dir_phys_set_tmass0(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_tmass0))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_phys_set_collides(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_collides))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_phys_set_active(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t en = b ? 1u : 0u;
  int has_body, in_world, want_after, act;
  if (!comp) return -1;
  if (comp[0xa4] == en)
    return 0; /* Exact match to SetActive +0x04: unchanged active flag is a no-op! */
  has_body = (*(void *const *)(comp + 0x78) != NULL);
  if (!has_body) {
    ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_active))(comp, en);
    return 0;
  }
  if (!g_srv_phys_update_active_hooked)
    return -1;
  in_world = sj_srv_phys_is_in_world_now(comp);
  /* Predict want_after without mutating comp[0xa4] permanently. */
  {
    uint8_t saved = comp[0xa4];
    comp[0xa4] = en;
    want_after = sj_srv_phys_should_be_active(comp);
    comp[0xa4] = saved;
  }
  act = sj_srv_phys_direct_action_decide(1, in_world, want_after, 1,
                                         (want_after && !in_world)
                                             ? sj_srv_phys_can_skip_wake_readonly(comp)
                                             : 0);
  if (act < 0)
    return -1;
  g_srv_phys_in_direct_bridge = 1;
  if (act == 1) g_srv_phys_suppress_wake_lua = 1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_active))(comp, en);
  g_srv_phys_suppress_wake_lua = 0;
  g_srv_phys_in_direct_bridge = 0;
  return 0;
}

static int32_t sj_srv_dir_phys_set_dontrem(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t en = b ? 1u : 0u;
  int has_body, in_world, want_after, act;
  if (!comp) return -1;
  has_body = (*(void *const *)(comp + 0x78) != NULL);
  if (!has_body) {
    ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_dontrem))(comp, en);
    return 0;
  }
  if (!g_srv_phys_update_active_hooked)
    return -1;
  in_world = sj_srv_phys_is_in_world_now(comp);
  {
    uint8_t saved = comp[0xa5];
    comp[0xa5] = en;
    want_after = sj_srv_phys_should_be_active(comp);
    comp[0xa5] = saved;
  }
  act = sj_srv_phys_direct_action_decide(1, in_world, want_after, 1,
                                         (want_after && !in_world)
                                             ? sj_srv_phys_can_skip_wake_readonly(comp)
                                             : 0);
  if (act < 0)
    return -1;
  g_srv_phys_in_direct_bridge = 1;
  if (act == 1) g_srv_phys_suppress_wake_lua = 1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_dontrem))(comp, en);
  g_srv_phys_suppress_wake_lua = 0;
  g_srv_phys_in_direct_bridge = 0;
  return 0;
}

static int32_t sj_srv_dir_phys_set_frict(void *proxy, double f)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_frict))(comp, (float)f);
  return 0;
}

static int32_t sj_srv_dir_phys_set_restit(void *proxy, double r)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_restit))(comp, (float)r);
  return 0;
}

static int32_t sj_srv_dir_phys_clr_hist(void *proxy)
{
  typedef void (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_clr_hist))(comp);
  return 0;
}

