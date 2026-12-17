/* =========================================================================
** Round 29 (Opts 72A-72D) Pure Unit-Testable Kernels
** ========================================================================= */

/* Opt 72A-1: Zero-work worker-pool wake gate for Opt 70A-2 fused dispatch.
   Returns 0 (skip — all sleeping), 1 (serial fused on main thread),
   or 2 (parallel across worker pool). */
SJ_OPT_API int sj_bt_dispatch_choose_mode_r29(int pair_count, int any_awake,
                                              int mt_min_pairs)
{
  int par_thresh = (mt_min_pairs > 256) ? mt_min_pairs : 256;
  if (pair_count <= 0)
    return 0;
  if (pair_count < par_thresh)
    return any_awake ? 1 : 0;
  return any_awake ? 2 : 0;
}

SJ_OPT_API int sj_bt_mark_constraint_islands_r29(const int32_t *constraint_island_ids,
                                                 int n_cons,
                                                 const int32_t *island_ids,
                                                 uint8_t *has_kin_flags,
                                                 size_t n_islands)
{
  int newly_marked = 0;
  int c;
  size_t i;
  if (!constraint_island_ids || n_cons <= 0 || !island_ids || !has_kin_flags || n_islands == 0u)
    return 0;
  for (i = 0u; i < n_islands; i++) {
    int32_t iid;
    if (has_kin_flags[i] != 0u)
      continue;
    iid = island_ids[i];
    for (c = 0; c < n_cons; c++) {
      if (constraint_island_ids[c] == iid) {
        has_kin_flags[i] = 1u;
        newly_marked++;
        break;
      }
    }
  }
  return newly_marked;
}

/* Opt 72A-4: Fast translation-only 4x4 local/world + inverse matrix update
   for parentless/childless rigid bodies during synchronizeMotionStates.
   Exact mathematical match to cTransformComponent::SetPosition (0x150bb0) +
   UpdateTransform (0x150420) when only translation (pos[0..2]) changes:
     local_mat = [A | t; 0 1], inv_local = [A^-1 | -A^-1 * t; 0 1].
   Returns 1 if updated inline, 0 to fall back to stock SetPosition. */
SJ_OPT_API int sj_bt_transform_translate_only_r29(uint8_t *tr, const float pos[3],
                                                  float out_old_wpos[3])
{
  float px, py, pz;
  float *lmat, *imat, *wmat, *iwmat;
  uint16_t flags;
  float ix, iy, iz;

  if (!tr || !pos || !out_old_wpos)
    return 0;
  px = pos[0]; py = pos[1]; pz = pos[2];
  if (!isfinite(px) || !isfinite(py) || !isfinite(pz))
    return 0;

  lmat  = (float *)(tr + 0x90);
  imat  = (float *)(tr + 0xd0);
  wmat  = (float *)(tr + 0x110);
  iwmat = (float *)(tr + 0x150);

  /* Require already-initialized affine local/inverse matrices (bottom row 0,0,0,1). */
  if (lmat[12] != 0.0f || lmat[13] != 0.0f || lmat[14] != 0.0f || lmat[15] != 1.0f ||
      imat[12] != 0.0f || imat[13] != 0.0f || imat[14] != 0.0f || imat[15] != 1.0f)
    return 0;

  /* Exact match to 0x150bbc..0x150c22 dirty-flag update. */
  flags = *(const uint16_t *)(tr + 0x1ba);
  if (px != *(const float *)(tr + 0x38)) flags |= 0x02u;
  if (py != *(const float *)(tr + 0x3c)) flags |= 0x04u;
  if (pz != *(const float *)(tr + 0x40)) flags |= 0x08u;
  if ((flags & 0x0eu) != 0u) flags |= 0x01u;
  *(uint16_t *)(tr + 0x1ba) = flags;

  /* Save old world pos for cEntityManager::UpdateEntityPosition (0x1bb060). */
  out_old_wpos[0] = *(const float *)(tr + 0x50);
  out_old_wpos[1] = *(const float *)(tr + 0x54);
  out_old_wpos[2] = *(const float *)(tr + 0x58);

  /* Update local pos (+0x38) and world pos (+0x50). */
  *(float *)(tr + 0x38) = px;
  *(float *)(tr + 0x3c) = py;
  *(float *)(tr + 0x40) = pz;
  *(float *)(tr + 0x50) = px;
  *(float *)(tr + 0x54) = py;
  *(float *)(tr + 0x58) = pz;

  /* Update translation column of local_mat (+0x90) and copy to world_mat (+0x110). */
  lmat[3]  = px;
  lmat[7]  = py;
  lmat[11] = pz;
  memcpy(wmat, lmat, 64u);

  /* Update translation column of inv_local_mat (+0xd0): -A^-1 * pos, copy to inv_world (+0x150). */
  ix = -(imat[0] * px + imat[1] * py + imat[2]  * pz);
  iy = -(imat[4] * px + imat[5] * py + imat[6]  * pz);
  iz = -(imat[8] * px + imat[9] * py + imat[10] * pz);
  imat[3]  = ix;
  imat[7]  = iy;
  imat[11] = iz;
  memcpy(iwmat, imat, 64u);
  return 1;
}

/* Opt 72A-5: Parallel giant-island convertContacts merge helpers. */
SJ_OPT_API void sj_bt_merge_worker_deltas_r29(uint8_t *main_bodies,
                                              const uint8_t *const *worker_bodies,
                                              int nw, int32_t n_bodies)
{
  int w;
  int32_t i;
  if (!main_bodies || !worker_bodies || nw <= 0 || n_bodies <= 0)
    return;
  for (w = 0; w < nw; w++) {
    const uint8_t *wb = worker_bodies[w];
    if (!wb) continue;
    for (i = 0; i < n_bodies; i++) {
      uint8_t *dst = main_bodies + (size_t)i * 0xf8u;
      const uint8_t *src = wb + (size_t)i * 0xf8u;
      /* Sum deltaLinearVelocity (+0x40), deltaAngularVelocity (+0x50),
         pushVelocity (+0x90), turnVelocity (+0xa0) (3 floats each). */
      float *dl = (float *)(dst + 0x40);
      const float *sl = (const float *)(src + 0x40);
      float *da = (float *)(dst + 0x50);
      const float *sa = (const float *)(src + 0x50);
      float *dp = (float *)(dst + 0x90);
      const float *sp = (const float *)(src + 0x90);
      float *dt = (float *)(dst + 0xa0);
      const float *st = (const float *)(src + 0xa0);
      dl[0] += sl[0]; dl[1] += sl[1]; dl[2] += sl[2];
      da[0] += sa[0]; da[1] += sa[1]; da[2] += sa[2];
      dp[0] += sp[0]; dp[1] += sp[1]; dp[2] += sp[2];
      dt[0] += st[0]; dt[1] += st[1]; dt[2] += st[2];
    }
  }
}

SJ_OPT_API void sj_bt_merge_worker_frics_r29(uint8_t *dst_frics,
                                             const uint8_t *src_frics,
                                             int32_t n_frics,
                                             int32_t contact_base_off)
{
  int32_t i;
  if (!dst_frics || !src_frics || n_frics <= 0)
    return;
  memcpy(dst_frics, src_frics, (size_t)n_frics * 0xa0u);
  if (contact_base_off != 0) {
    for (i = 0; i < n_frics; i++) {
      int32_t *fi = (int32_t *)(dst_frics + (size_t)i * 0xa0u + 0x94u);
      if (*fi >= 0)
        *fi += contact_base_off;
    }
  }
}

/* Opt 72B-2: Bit-exact ReplicaManager3::SetVisibilityMask (0x27dc80) ctzll +
   empty-list remove elision planner (unit-testable mirror of sj_rm3_set_vismask_r29_hook). */
#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API void sj_rm3_vismask_plan_r29(uint64_t new_mask, uint64_t changed_bits,
                                        const uint32_t slot_sizes[64],
                                        int *out_rem_bits, int *out_n_rem,
                                        int *out_ins_bits, int *out_n_ins)
{
  int nr = 0, ni = 0;
  uint64_t rem = changed_bits;
  while (rem != 0ULL) {
    int b = __builtin_ctzll(rem);
    uint64_t bit = 1ULL << b;
    rem &= rem - 1ULL;
    if ((new_mask & bit) != 0ULL) {
      if (!slot_sizes || slot_sizes[b] != 0u) {
        if (out_rem_bits) out_rem_bits[nr] = b;
        nr++;
      }
    } else {
      if (out_ins_bits) out_ins_bits[ni] = b;
      ni++;
    }
  }
  if (out_n_rem) *out_n_rem = nr;
  if (out_n_ins) *out_n_ins = ni;
}
#endif

/* Opt 72C: SimProxy::SpawnPrefab nil-tail arg validator. */
SJ_OPT_API int sj_sim_spawnprefab_args_ok_r29(int nargs, int arg0_is_str,
                                              int tail_all_nil, int sim_state)
{
  if (sim_state == 2)
    return 0; /* Shutting down -> return nil (handled separately). */
  if (nargs < 1 || nargs > 5 || !arg0_is_str)
    return 0;
  if (nargs > 1 && !tail_all_nil)
    return 0;
  return 1;
}

/* Opt 72D-1: Post-flush Entity:SetParent safe direct-C++ decision kernel.
   Matches 0x1ad610 + 0x1b2ff0:
   - pre-flush (in_pending_add != 0): 0x1b2ff0 is skipped -> zero Lua re-entry.
   - post-flush & in_spatial_hash == 0: 0x1b2ff0 returns on instruction 2 -> zero Lua re-entry.
   - post-flush & !can_sleep & !is_sleeping & !has_children: ServerSleepPred keeps awake -> zero Lua re-entry. */
SJ_OPT_API int sj_dir_setparent_decide_r29(const void *ent, const void *cur_parent,
                                           const void *new_parent,
                                           uint8_t in_pending_add,
                                           uint8_t in_spatial_hash,
                                           uint8_t can_sleep,
                                           uint8_t is_sleeping,
                                           int has_children)
{
  if (!ent || cur_parent == new_parent)
    return 0; /* No-op (zero Lua possible). */
  if (ent == new_parent)
    return -1; /* Self-parent -> bail cleanly to stock. */
  if (in_pending_add != 0u)
    return 1; /* Pre-flush -> 0x1b2ff0 skipped. */
  if (in_spatial_hash == 0u)
    return 1; /* Post-flush not in SpatialHash -> 0x1b2ff0 returns immediately! */
  if (can_sleep == 0u && is_sleeping == 0u && !has_children)
    return 1; /* Post-flush non-sleeping awake leaf -> SetSleeping(0) no-op! */
  return -1;  /* Could sleep/wake -> bail cleanly to stock. */
}

/* STARVEJIT-31: Complete zero-Lua-reentry decision kernel for Linux Direct-Bridge
   Entity:SetParent (cEntity::SetParent 0x1ad610, TrySleepEntity 0x1b2ff0,
   cEntity::SetSleeping 0x1aa6c0, OnEntityMoved 0x1bb060 / 0x1bae60):
   1. ent+0xa8 != NULL (mPlatform): SetParent calls SetPlatform(NULL) (0x1ad970) -> Lua.
   2. ent+0x90 != ent+0x98 (mPlatformChildren): OnParentChanged -> OnEntityMoved -> OnPhysicsSleep.
   3. ent[0x1f4] is mRetired (NOT in_pending_add): bail when retired != 0.
   4. ent[0x1b1] != 0 (in_spatial_hash): OnEntityMoved & TrySleepEntity can fire
      OnEntityWake/OnEntitySleep when em[0x220] != 0, including when can_sleep==0 &&
      is_sleeping==0 if ent->spawn_tick (+0xfc) == sim->current_tick (+0xa8) (0x1aa6d4..0x1aa6e7). */
SJ_OPT_API int sj_dir_setparent_decide_v3(const void *ent,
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
    return -1; /* Self-parent -> bail cleanly to stock. */
  if (is_retired != 0u)
    return -1; /* mRetired != 0 still runs SetPlatform / OnParentChanged -> bail. */
  if (has_platform || has_platform_children)
    return -1; /* SetPlatform(NULL) / OnEntityMoved platform children -> Lua. */
  if (in_spatial_hash == 0u)
    return 1; /* Not in SpatialHash (incl. all pre-flush entities): TrySleepEntity & OnEntityMoved return immediately. */
  if (has_children)
    return -1; /* Subtree recursion in OnEntityMoved / TrySleepEntity -> bail. */
  if (!em_sleep_on)
    return 1; /* em->sleep_enabled == 0 & no children/platform children -> zero Lua. */
  if (can_sleep == 0u && is_sleeping == 0u && !same_spawn_tick)
    return 1; /* SleepPred -> SetSleeping(0) early-returns (is_sleeping==0 && spawn_tick!=current_tick). */
  return -1;
}

static inline int sj_dir_ent_setparent_check_linux(const uint8_t *ent,
                                                   const void *parent_ent,
                                                   int allow_post_flush)
{
  const uint8_t *sim, *em;
  int has_platform, has_plat_children, has_children, em_sleep_on, same_spawn_tick;
  if (!ent)
    return 0;
  if (!allow_post_flush && ent[0x1b1] != 0u) {
    /* Post-flush direct SetParent disabled: still allow pure no-op, bail otherwise. */
    return (*(void *const *)(ent + 0x88) == parent_ent) ? 0 : -1;
  }
  sim = *(const uint8_t *const *)(ent + 0xc8);
  em  = sim ? *(const uint8_t *const *)(sim + 0xa0) : NULL;
  has_platform      = (*(void *const *)(ent + 0xa8) != NULL) ? 1 : 0;
  has_plat_children = (*(void *const *)(ent + 0x90) != *(void *const *)(ent + 0x98)) ? 1 : 0;
  has_children      = (*(void *const *)(ent + 0x70) != *(void *const *)(ent + 0x78)) ? 1 : 0;
  em_sleep_on       = em ? (em[0x220] != 0u) : 1;
  same_spawn_tick   = (!sim || *(const uint32_t *)(ent + 0xfc) == *(const uint32_t *)(sim + 0xa8)) ? 1 : 0;
  return sj_dir_setparent_decide_v3(ent, *(void *const *)(ent + 0x88), parent_ent,
                                    ent[0x1f4], has_platform, has_plat_children,
                                    ent[0x1b1], em_sleep_on, ent[0x1ae], ent[0x1ac],
                                    has_children, same_spawn_tick);
}

/* =========================================================================
** Round 19 (Opts 62A-62D) Pure Unit-Testable Kernels
** ========================================================================= */

/* Opt 62A: Bounded read-only __index metatable-chain step decision kernel. */
SJ_OPT_API int sj_pw_ro_chain_decide_step(int has_key, int has_mt, int idx_kind,
                                          int depth, int max_depth)
{
  if (has_key)
    return 0; /* Key present -> OnPhysicsWake may be defined -> fallback! */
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

/* Opt 62B-1: Exact ambient luminance matching cSimulation::0x19c6a0. */
SJ_OPT_API float sj_sim_ambient_lum_f32(uint8_t r, uint8_t g, uint8_t b)
{
  float fr = (float)r / 255.0f;
  float fg = (float)g / 255.0f;
  float fb = (float)b / 255.0f;
  float s = fr * fr + fg * fg + fb * fb;
  return (s > 0.0f) ? sqrtf(s) : 0.0f;
}

/* Opt 62B-3: GCstr-keyed 256-slot tag-hash cache (validated on ptr + lua_hash + len). */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_FE_STR_HASH_CACHE_SIZE 256u
#define SJ_FE_STR_HASH_CACHE_MASK (SJ_FE_STR_HASH_CACHE_SIZE - 1u)

typedef struct SjFeStrHashSlot {
  const void *str_ptr;
  uint32_t    lua_hash;
  uint32_t    len;
  uint32_t    tag_hash;
  uint8_t     valid;
} SjFeStrHashSlot;
#endif

SJ_OPT_API int sj_fe_str_hash_lookup(const SjFeStrHashSlot *cache,
                                     const void *str_ptr, uint32_t lua_hash,
                                     uint32_t len, uint32_t *out_tag)
{
  uint32_t idx;
  const SjFeStrHashSlot *sl;
  if (!cache || !str_ptr || !out_tag)
    return 0;
  idx = (uint32_t)(((uintptr_t)str_ptr >> 4) ^ ((uintptr_t)str_ptr >> 12)) &
        SJ_FE_STR_HASH_CACHE_MASK;
  sl = &cache[idx];
  if (sl->valid && sl->str_ptr == str_ptr && sl->lua_hash == lua_hash &&
      sl->len == len) {
    *out_tag = sl->tag_hash;
    return 1;
  }
  return 0;
}

SJ_OPT_API void sj_fe_str_hash_store(SjFeStrHashSlot *cache,
                                     const void *str_ptr, uint32_t lua_hash,
                                     uint32_t len, uint32_t tag_hash)
{
  uint32_t idx;
  SjFeStrHashSlot *sl;
  if (!cache || !str_ptr)
    return;
  idx = (uint32_t)(((uintptr_t)str_ptr >> 4) ^ ((uintptr_t)str_ptr >> 12)) &
        SJ_FE_STR_HASH_CACHE_MASK;
  sl = &cache[idx];
  sl->str_ptr  = str_ptr;
  sl->lua_hash = lua_hash;
  sl->len      = len;
  sl->tag_hash = tag_hash;
  sl->valid    = 1u;
}

/* Opt 62C: Homogeneous ComponentList no-op skip & server Transform WallUpdate skip. */
SJ_OPT_API int sj_em_complist_is_noop_vfn(void *const *beg, void *const *end,
                                          size_t vtbl_off, const void *noop_fn)
{
  size_t slot;
  void *const *v0;
  if (!beg || !end || beg >= end)
    return 1;
  if (!noop_fn)
    return 0;
  slot = vtbl_off / sizeof(void *);
  v0 = *(void *const *const *)beg[0];
  if (!v0 || v0[slot] != noop_fn)
    return 0;
  if (end - beg > 1) {
    void *const *v1 = *(void *const *const *)end[-1];
    if (!v1 || v1[slot] != noop_fn)
      return 0;
  }
  return 1;
}

SJ_OPT_API int sj_transform_wall_update_is_noop(const uint8_t *tr)
{
  if (!tr)
    return 1;
  /* Exact match to cTransform::WallUpdate (0x1512e0..0x15132e):
     client-only interpolation queues at +0x1a8 and +0x1a0 are NULL on server. */
  return (*(void *const *)(tr + 0x1a8) == NULL &&
          *(void *const *)(tr + 0x1a0) == NULL) ? 1 : 0;
}

/* Opt 62D: Exact clean-component & clean-entity checks for SendSerializeIfChanged
   (incremental sync, is_initial == 0). Verified against Build 765779 ELF64. */
SJ_OPT_API int sj_netcomp_comp_is_clean_r19(const uint8_t *comp, uintptr_t pie_base)
{
  void *const *vtbl;
  uintptr_t v_rva;
  if (!comp)
    return 0;
  vtbl = *(void *const *const *)comp;
  if (!vtbl)
    return 0;
  if (vtbl[0x88 / sizeof(void *)] == (void *)(pie_base + DST_OFF_COMP_GETNET_NULL))
    return 1; /* 32/42 components return NULL from GetNetworkInterface(). */
  if ((uintptr_t)vtbl < pie_base)
    return 0;
  v_rva = (uintptr_t)vtbl - pie_base;
  if (v_rva == DST_OFF_VTBL_COMP_TRANSFORM) {
    /* 0x14ea6b..0x14ec63: dirty u16 at +0x1ba, plus parent-override check at +0x30. */
    const uint8_t *p30 = *(const uint8_t *const *)(comp + 0x30);
    if (*(const uint16_t *)(comp + 0x1ba) != 0u)
      return 0;
    if (p30 != NULL && *(void *const *)(p30 + 0x50) != NULL)
      return 0;
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_ANIMSTATE)
    return (*(const uint32_t *)(comp + 0xa0) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_PHYSICS)
    return (*(const uint16_t *)(comp + 0xb4) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_MINIMAP)
    return (comp[0x3a] == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_LIGHT)
    return (comp[0x38] == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_NET7148)
    return (comp[0x4d] == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_NET7BF8)
    return ((comp[0x20] & 0x02u) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_NET6C28)
    return (comp[0x158] == 0u) ? 1 : 0;
  return 0; /* Unknown/other networked component -> fall through to stock! */
}

SJ_OPT_API int sj_netcomp_comp_is_clean_r20(const uint8_t *comp, uintptr_t pie_base);

SJ_OPT_API int sj_netcomp_entity_is_clean_r19(const uint8_t *ent, uintptr_t pie_base)
{
  void *const *cbeg;
  void *const *cend;
  if (!ent)
    return 0;
  /* Exact match to sj_ent_serialize_hook (Opt 10) for fullSync == 0:
     e[0x168] (tags dirty) == 0 and (e[0x1a9] & 0xfe) (NetVars/entity dirty) == 0. */
  if (ent[0x168] != 0u || (ent[0x1a9] & 0xfeu) != 0u)
    return 0;
  cbeg = *(void *const *const *)(ent + 0xd0);
  cend = *(void *const *const *)(ent + 0xd8);
  for (; cbeg < cend; cbeg++) {
    int clean = g_opt_rm3_ser_v2
        ? sj_netcomp_comp_is_clean_r20((const uint8_t *)(*cbeg), pie_base)
        : sj_netcomp_comp_is_clean_r19((const uint8_t *)(*cbeg), pie_base);
    if (!clean)
      return 0;
  }
  return 1;
}

/* =========================================================================
** Round 20 (Opts 63A-63D) Pure Unit-Testable Kernels
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjMmapZipEntry {
  uint32_t hash;
  uint32_t name_off;
  uint16_t name_len;
  uint16_t method;
  uint16_t flags;
  uint16_t pad;
  uint32_t lhdr_off;
  uint32_t comp_size;
  uint32_t uncomp_size;
} SjMmapZipEntry;

typedef struct SjMmapZipIndex {
  const uint8_t  *map_base;
  size_t          map_size;
  SjMmapZipEntry *slots;
  uint32_t        mask;
  uint32_t        count;
} SjMmapZipIndex;
#endif

static inline uint16_t sj_rd_le16(const uint8_t *p)
{
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t sj_rd_le32(const uint8_t *p)
{
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint32_t sj_zip_fnv1a(const char *s, size_t n)
{
  uint32_t h = 2166136261u;
  size_t i;
  for (i = 0; i < n; i++) {
    h ^= (uint8_t)s[i];
    h *= 16777619u;
  }
  return (h == 0u) ? 1u : h;
}

/* Opt 63A: Pure mmap ZIP EOCD + Central Directory parser (rejects ZIP64 / truncated). */
SJ_OPT_API int sj_mmap_zip_parse_index(const uint8_t *buf, size_t len,
                                       SjMmapZipIndex *out)
{
  size_t min_eocd, pos, cd_off, cd_size, cur, cd_end;
  int found = 0;
  uint16_t disk_no, cd_disk, n_disk, n_total;
  uint32_t cap, mask, i;
  SjMmapZipEntry *slots;

  if (!out)
    return 0;
  memset(out, 0, sizeof(*out));
  if (!buf || len < 22u || len > (size_t)UINT32_MAX)
    return 0;

  min_eocd = (len > 65557u) ? (len - 65557u) : 0u;
  for (pos = len - 22u; ; pos--) {
    if (buf[pos] == 0x50u && buf[pos + 1] == 0x4bu &&
        buf[pos + 2] == 0x05u && buf[pos + 3] == 0x06u) {
      uint16_t cmt_len = sj_rd_le16(buf + pos + 20u);
      if (pos + 22u + (size_t)cmt_len == len) {
        found = 1;
        break;
      }
    }
    if (pos == min_eocd)
      break;
  }
  if (!found)
    return 0;

  disk_no = sj_rd_le16(buf + pos + 4u);
  cd_disk = sj_rd_le16(buf + pos + 6u);
  n_disk  = sj_rd_le16(buf + pos + 8u);
  n_total = sj_rd_le16(buf + pos + 10u);
  cd_size = (size_t)sj_rd_le32(buf + pos + 12u);
  cd_off  = (size_t)sj_rd_le32(buf + pos + 16u);

  /* Reject multi-disk or ZIP64 archives (fallback cleanly to libzip). */
  if (disk_no != 0u || cd_disk != 0u || n_disk != n_total ||
      n_total == 0xffffu || cd_size == 0xffffffffu || cd_off == 0xffffffffu)
    return 0;
  if (cd_off > len || cd_size > len - cd_off || cd_off + cd_size > pos)
    return 0;

  cap = 64u;
  while (cap < (uint32_t)n_total * 2u && cap < (1u << 22))
    cap <<= 1;
  if (cap < (uint32_t)n_total + 1u)
    return 0;
  slots = (SjMmapZipEntry *)calloc(cap, sizeof(SjMmapZipEntry));
  if (!slots)
    return 0;
  mask = cap - 1u;

  cur = cd_off;
  cd_end = cd_off + cd_size;
  for (i = 0; i < (uint32_t)n_total; i++) {
    uint16_t gp_flags, method, name_len, extra_len, cmt_len;
    uint32_t comp_sz, uncomp_sz, lhdr_off, h, idx;
    size_t name_off, rec_end;

    if (cur + 46u > cd_end) {
      free(slots);
      return 0;
    }
    if (buf[cur] != 0x50u || buf[cur + 1] != 0x4bu ||
        buf[cur + 2] != 0x01u || buf[cur + 3] != 0x02u) {
      free(slots);
      return 0;
    }
    gp_flags  = sj_rd_le16(buf + cur + 8u);
    method    = sj_rd_le16(buf + cur + 10u);
    comp_sz   = sj_rd_le32(buf + cur + 20u);
    uncomp_sz = sj_rd_le32(buf + cur + 24u);
    name_len  = sj_rd_le16(buf + cur + 28u);
    extra_len = sj_rd_le16(buf + cur + 30u);
    cmt_len   = sj_rd_le16(buf + cur + 32u);
    lhdr_off  = sj_rd_le32(buf + cur + 42u);

    name_off = cur + 46u;
    rec_end = name_off + (size_t)name_len + (size_t)extra_len + (size_t)cmt_len;
    if (rec_end > cd_end) {
      free(slots);
      return 0;
    }
    /* Reject ZIP64 sentinel sizes/offsets. */
    if (comp_sz == 0xffffffffu || uncomp_sz == 0xffffffffu || lhdr_off == 0xffffffffu) {
      free(slots);
      return 0;
    }
    if (name_len > 0u) {
      h = sj_zip_fnv1a((const char *)(buf + name_off), (size_t)name_len);
      idx = h & mask;
      while (slots[idx].hash != 0u) {
        if (slots[idx].hash == h && slots[idx].name_len == name_len &&
            memcmp(buf + slots[idx].name_off, buf + name_off, name_len) == 0)
          break; /* Later duplicate overwrites (matches libzip). */
        idx = (idx + 1u) & mask;
      }
      slots[idx].hash        = h;
      slots[idx].name_off    = (uint32_t)name_off;
      slots[idx].name_len    = name_len;
      slots[idx].method      = method;
      slots[idx].flags       = gp_flags;
      slots[idx].pad         = 0u;
      slots[idx].lhdr_off    = lhdr_off;
      slots[idx].comp_size   = comp_sz;
      slots[idx].uncomp_size = uncomp_sz;
    }
    cur = rec_end;
  }

  out->map_base = buf;
  out->map_size = len;
  out->slots    = slots;
  out->mask     = mask;
  out->count    = (uint32_t)n_total;
  return 1;
}

SJ_OPT_API const SjMmapZipEntry *sj_mmap_zip_lookup(const SjMmapZipIndex *idx,
                                                    const char *name,
                                                    size_t name_len)
{
  uint32_t h, pos;
  if (!idx || !idx->slots || !idx->map_base || !name || name_len == 0u ||
      name_len > 0xffffu)
    return NULL;
  h = sj_zip_fnv1a(name, name_len);
  pos = h & idx->mask;
  for (;;) {
    const SjMmapZipEntry *e = &idx->slots[pos];
    if (e->hash == 0u)
      return NULL;
    if (e->hash == h && (size_t)e->name_len == name_len &&
        memcmp(idx->map_base + e->name_off, name, name_len) == 0)
      return e;
    pos = (pos + 1u) & idx->mask;
  }
}

SJ_OPT_API int sj_mmap_zip_resolve_data(const SjMmapZipIndex *idx,
                                        const SjMmapZipEntry *ent,
                                        const uint8_t **out_data,
                                        uint32_t *out_comp_size)
{
  size_t loff, nlen, xlen, data_off;
  const uint8_t *lh;
  if (!idx || !idx->map_base || !ent || !out_data || !out_comp_size)
    return 0;
  /* Encrypted entry or unsupported compression method -> fallback to libzip. */
  if ((ent->flags & 0x0001u) != 0u)
    return 0;
  if (ent->method != 0u && ent->method != 8u)
    return 0;
  if (ent->method == 0u && ent->comp_size != ent->uncomp_size)
    return 0;
  loff = (size_t)ent->lhdr_off;
  if (loff > idx->map_size || idx->map_size - loff < 30u)
    return 0;
  lh = idx->map_base + loff;
  if (lh[0] != 0x50u || lh[1] != 0x4bu || lh[2] != 0x03u || lh[3] != 0x04u)
    return 0;
  nlen = (size_t)sj_rd_le16(lh + 26u);
  xlen = (size_t)sj_rd_le16(lh + 28u);
  if (30u + nlen + xlen > idx->map_size - loff)
    return 0;
  data_off = loff + 30u + nlen + xlen;
  if ((size_t)ent->comp_size > idx->map_size - data_off)
    return 0;
  *out_data = idx->map_base + data_off;
  *out_comp_size = ent->comp_size;
  return 1;
}

SJ_OPT_API void sj_mmap_zip_free(SjMmapZipIndex *idx)
{
  if (!idx)
    return;
  free(idx->slots);
  memset(idx, 0, sizeof(*idx));
}

/* Opt 63B: Scalar NetVar value-apply & net_string unchanged fast-check kernels. */
SJ_OPT_API int sj_nv_scalar_apply_num(uint8_t *nv, int nv_kind, double v)
{
  int changed = 0;
  if (!nv)
    return 0;
  switch (nv_kind) {
  case 0: { /* net_float */
    float fv = (float)v;
    float old = *(const float *)(nv + 0x38);
    if (!(fv == old)) {
      *(float *)(nv + 0x38) = fv;
      changed = 1;
    }
    break;
  }
  case 1: { /* net_byte / net_tinybyte / net_smallbyte */
    uint8_t val = (uint8_t)(int32_t)v;
    if (nv[0x38] != val) {
      nv[0x38] = val;
      changed = 1;
    }
    break;
  }
  case 2: { /* net_shortint */
    int16_t val = (int16_t)(int32_t)v;
    if (*(const int16_t *)(nv + 0x38) != val) {
      *(int16_t *)(nv + 0x38) = val;
      changed = 1;
    }
    break;
  }
  case 3: { /* net_ushortint */
    uint16_t val = (uint16_t)(int32_t)v;
    if (*(const uint16_t *)(nv + 0x38) != val) {
      *(uint16_t *)(nv + 0x38) = val;
      changed = 1;
    }
    break;
  }
  case 4: { /* net_int */
    int32_t val = (int32_t)v;
    if (*(const int32_t *)(nv + 0x38) != val) {
      *(int32_t *)(nv + 0x38) = val;
      changed = 1;
    }
    break;
  }
  case 5: { /* net_uint */
    uint32_t val = (uint32_t)(int64_t)v;
    if (*(const uint32_t *)(nv + 0x38) != val) {
      *(uint32_t *)(nv + 0x38) = val;
      changed = 1;
    }
    break;
  }
  default:
    return -1;
  }
  return (changed || (nv[0x08] & 0x04u)) ? 1 : 0;
}

SJ_OPT_API int sj_nv_scalar_apply_bool(uint8_t *nv, int b)
{
  uint8_t val;
  int changed = 0;
  if (!nv)
    return 0;
  val = (b != 0) ? 1u : 0u;
  if (nv[0x38] != val) {
    nv[0x38] = val;
    changed = 1;
  }
  return (changed || (nv[0x08] & 0x04u)) ? 1 : 0;
}

SJ_OPT_API int sj_nv_scalar_apply_hash(uint8_t *nv, uint32_t hash)
{
  int changed = 0;
  if (!nv)
    return 0;
  if (*(const uint32_t *)(nv + 0x38) != hash) {
    *(uint32_t *)(nv + 0x38) = hash;
    *(uint32_t *)(nv + 0x3c) = 0u;
    *(uint64_t *)(nv + 0x40) = 0ULL;
    changed = 1;
  }
  return (changed || (nv[0x08] & 0x04u)) ? 1 : 0;
}

SJ_OPT_API int sj_nv_string_is_unchanged(const uint8_t *nv, const char *s)
{
  const uint8_t *ss;
  const char *cur;
  if (!nv || !s)
    return 0;
  ss = *(const uint8_t *const *)(nv + 0x38);
  if (!ss)
    return 0;
  cur = *(const char *const *)(ss + 0x20);
  if (!cur)
    return 0;
  return (strcmp(cur, s) == 0) ? 1 : 0;
}

/* Opt 63D: Full 11-class networked component clean & PostSerialize no-op kernels.
   Covers 100% of all concrete vtables with vtbl[0x88]==0x6ea40 in Build 765779! */
SJ_OPT_API int sj_netcomp_comp_is_clean_r20(const uint8_t *comp, uintptr_t pie_base)
{
  void *const *vtbl;
  uintptr_t v_rva;
  if (sj_netcomp_comp_is_clean_r19(comp, pie_base))
    return 1;
  if (!comp)
    return 0;
  vtbl = *(void *const *const *)comp;
  if (!vtbl || (uintptr_t)vtbl < pie_base)
    return 0;
  v_rva = (uintptr_t)vtbl - pie_base;
  if (v_rva == DST_OFF_VTBL_COMP_DYNSHADOW) {
    /* 0x1479ce..0x1479dd: when fullSync==0, comp[0x2a]==0 -> immediate ret. */
    return (comp[0x2a] == 0u) ? 1 : 0;
  }
  if (v_rva == DST_OFF_VTBL_COMP_SOUNDEMITTER) {
    /* 0xeca1b..0xecb44: when fullSync==0, pending-vec empty & comp[0x83]==0 -> ret. */
    const uint8_t *p88 = *(const uint8_t *const *)(comp + 0x88);
    if (p88 && *(void *const *)p88 == *(void *const *)(p88 + 8) &&
        comp[0x83] == 0u)
      return 1;
    return 0;
  }
  if (v_rva == DST_OFF_VTBL_COMP_SHARDCLIENT) {
    /* 0xf2f9e..0xf3080: when fullSync==0, comp[0x41]!=0 && comp[0x40]==0 -> ret (0 mutation). */
    return (comp[0x41] != 0u && comp[0x40] == 0u) ? 1 : 0;
  }
  return 0;
}

/* Opt 63D: Exact check for whether comp->PostSerialize() (vtbl[0xb0]) is a 100% no-op.
   Verified against all 11 networked component PostSerialize methods in Build 765779. */
SJ_OPT_API int sj_netcomp_comp_postser_is_noop_r20(const uint8_t *comp, uintptr_t pie_base)
{
  void *const *vtbl;
  uintptr_t v_rva;
  if (!comp)
    return 0;
  vtbl = *(void *const *const *)comp;
  if (!vtbl)
    return 0;
  if (vtbl[0x88 / sizeof(void *)] == (void *)(pie_base + DST_OFF_COMP_GETNET_NULL))
    return 1;
  if ((uintptr_t)vtbl < pie_base)
    return 0;
  v_rva = (uintptr_t)vtbl - pie_base;
  if (v_rva == DST_OFF_VTBL_COMP_TRANSFORM) {
    /* 0x14e958..0x14e982: no-op iff p30==NULL && dirty u16 at +0x1ba==0. */
    return (*(void *const *)(comp + 0x30) == NULL &&
            *(const uint16_t *)(comp + 0x1ba) == 0u) ? 1 : 0;
  }
  if (v_rva == DST_OFF_VTBL_COMP_ANIMSTATE) {
    /* 0xaf6c0..0xaf70e: no-op iff +0xa0==0 && ((+0x9c & 4) || +0x99!=0 || +0x90==2). */
    if (*(const uint32_t *)(comp + 0xa0) != 0u)
      return 0;
    return (((*(const uint32_t *)(comp + 0x9c) & 4u) != 0u) ||
            comp[0x99] != 0u ||
            *(const uint32_t *)(comp + 0x90) == 2u) ? 1 : 0;
  }
  if (v_rva == DST_OFF_VTBL_COMP_PHYSICS)
    return (*(const uint16_t *)(comp + 0xb4) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_SOUNDEMITTER)
    return (comp[0x83] == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_DYNSHADOW)
    return (comp[0x2a] == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_MINIMAP)
    return (comp[0x3a] == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_LIGHT)
    return (comp[0x38] == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_NET7148)
    return (comp[0x4d] == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_NET7BF8)
    return ((comp[0x20] & 0x02u) == 0u) ? 1 : 0;
  if (v_rva == DST_OFF_VTBL_COMP_NET6C28)
    return 1; /* MapExplorer::PostSerialize (0xbbcd0) is literally `ret`. */
  return 0; /* ShardClient or unknown -> call stock vtbl[0xb0]. */
}

/* =========================================================================
** Round 21 (Opts 64A-64D) Pure Unit-Testable Kernels
** ========================================================================= */

/* Opt 64A: Mandatory zero-Lua-reentry decision kernel for Direct-Bridge
   Transform:SetPosition (0x150cb0) & Physics:Teleport / SetPosition (0x1296b0).
   Disassembly proof (Build 765779):
   1. cTransform::SetPositionInternal (0x150bb0) calls cEntityManager::OnEntityMoved
      (0x1bb060), which can ONLY reach 0x1b3280 (OnEntityWake/OnEntitySleep -> 0x1a03a0)
      when ent[0x1b1] != 0 AND em[0x220] != 0 AND (world_pos_delta_sq > 1.0f).
      If has_parent != 0, world_pos != local_pos so we conservatively treat delta as > 1.0f.
   2. cPhysicsComponent::SetPosition (0x1296b0) calls cPhysicsComponent::CheckActive
      (0x129610, notify_lua=1), which can ONLY reach 0x1294e0(comp, 1) (OnPhysicsSleep)
      when body != NULL AND body->in_world != NULL AND !want_active AND (body[0xe0] & 1).
      (When want_active != 0, 0x129610 calls 0x1294e0(comp, 0) -> notify_lua=0 -> NO Lua.)
   Returns 1 ONLY when mathematically proven ZERO Lua re-entry can occur! */
SJ_OPT_API int sj_dir_setpos_is_leaf_safe(int ent_registered, int em_sleep_on,
                                          int has_parent, float dx, float dy, float dz,
                                          int has_phys, int phys_in_bullet,
                                          int phys_want_active, int phys_body_flag0)
{
  if (ent_registered && em_sleep_on) {
    if (has_parent)
      return 0;
    {
      float dsq = dx * dx + dy * dy + dz * dz;
      if (!(dsq <= 1.0f))
        return 0; /* > 1.0f or NaN -> could invoke 0x1b3280 -> Lua */
    }
  }
  if (has_phys && phys_in_bullet && !phys_want_active && phys_body_flag0)
    return 0; /* 0x129610 -> 0x1294e0(phys, 1) -> OnPhysicsSleep */
  return 1;
}

SJ_OPT_API int sj_dir_setpos_is_leaf_safe_v2(int ent_registered, int em_sleep_on,
                                             int has_parent, int has_platform_children,
                                             float dx, float dy, float dz,
                                             int has_phys, int phys_in_bullet,
                                             int phys_want_active, int phys_body_flag0)
{
  if (has_platform_children)
    return 0; /* 0x1bb060 -> 0x1bae60 platform children [ent+0x90..0x98] -> OnPhysicsSleep */
  return sj_dir_setpos_is_leaf_safe(ent_registered, em_sleep_on, has_parent,
                                    dx, dy, dz, has_phys, phys_in_bullet,
                                    phys_want_active, phys_body_flag0);
}

SJ_OPT_API int sj_phys_should_be_active(const uint8_t *phys);

static inline int sj_dir_ent_subtree_has_plat_children_linux(const uint8_t *ent)
{
  void *const *cbeg = *(void *const *const *)(ent + 0x70);
  void *const *cend = *(void *const *const *)(ent + 0x78);
  while (cbeg < cend) {
    const uint8_t *ch = (const uint8_t *)(*cbeg++);
    if (!ch) continue;
    /* Linux 0x1bae60 recurses into mChildren (+0x70/+0x78) and loops each
       child's mPlatformChildren (+0x90/+0x98). */
    if (*(void *const *)(ch + 0x90) != *(void *const *)(ch + 0x98) ||
        *(void *const *)(ch + 0x70) != *(void *const *)(ch + 0x78))
      return 1;
  }
  return 0;
}

static inline int sj_dir_setpos_check_leaf_safe_impl(const uint8_t *tr,
                                                     const uint8_t *phys,
                                                     float fx, float fy, float fz)
{
  const uint8_t *ent = tr ? *(const uint8_t *const *)(tr + 0x18) : NULL;
  int ent_reg = 0, em_sleep_on = 0, has_parent = 0, has_plat_children = 0;
  float dx = 0.0f, dy = 0.0f, dz = 0.0f;
  int has_phys = (phys != NULL), in_bullet = 0, want_act = 0, body_flag0 = 0;

  if (!tr || !ent)
    return 0;
  /* STARVEJIT-31: Linux OnEntityMoved (0x1bb060) -> 0x1bae60 loops platform
     children [ent+0x90..ent+0x98] even when delta_sq <= 1.0f -> OffsetPosition
     (0x1298e0) -> UpdateActiveState -> OnPhysicsSleep. */
  if (*(void *const *)(ent + 0x90) != *(void *const *)(ent + 0x98))
    return 0;
  if (*(void *const *)(ent + 0xb0) != *(void *const *)(ent + 0xb8))
    return 0; /* STARVEJIT-AY: Linux ent->mFollowers [ent+0xb0..0xb8] -> UpdatePosition -> Lua */
  if (ent[0x1b1] != 0u) {
    const uint8_t *sim = *(const uint8_t *const *)(ent + 0xc8);
    const uint8_t *em  = sim ? *(const uint8_t *const *)(sim + 0xa0) : NULL;
    ent_reg = 1;
    if (sj_dir_ent_subtree_has_plat_children_linux(ent))
      has_plat_children = 1;
    em_sleep_on = (em && em[0x220] != 0u) ? 1 : 0;
    if (em_sleep_on) {
      has_parent = (*(void *const *)(ent + 0x88) != NULL) ? 1 : 0;
      if (!has_parent) {
        const float *oldp = (const float *)(tr + 0x50);
        dx = fx - oldp[0];
        dy = fy - oldp[1];
        dz = fz - oldp[2];
      }
    }
  }
  if (phys) {
    const uint8_t *body = *(const uint8_t *const *)(phys + 0x78);
    if (body && *(void *const *)(body + 0xc0) != NULL) {
      in_bullet = 1;
      want_act = sj_phys_should_be_active(phys);
      body_flag0 = ((body[0xe0] & 1u) != 0u) ? 1 : 0;
    }
  }
  return sj_dir_setpos_is_leaf_safe_v2(ent_reg, em_sleep_on, has_parent,
                                       has_plat_children, dx, dy, dz,
                                       has_phys, in_bullet, want_act, body_flag0);
}

/* Opt 64A: Mandatory zero-Lua-reentry decision kernel for Physics velocity/damping
   Direct-Bridge wrappers (SetVel, Stop, SetMotorVel, SetMotorVelOverride,
   ClearMotorVelOverride, SetDamping). All tail-call 0x128750 -> 0x1440e0
   (cPhysicsWaker), which returns immediately at 0x1440e4 iff !has_waker || !waker_enabled;
   otherwise it can call 0x143d00 -> 0x12ac30 -> OnPhysicsWake (0x1a03a0). */
SJ_OPT_API int sj_phys_vel_is_leaf_safe_decide(int has_waker, int waker_enabled)
{
  return (!has_waker || !waker_enabled) ? 1 : 0;
}

/* v1.1.7 (Verifier #3): Mandatory leaf-C zero-Lua-reentry guard for Linux
   Transform:SetRotation (0x150e80) and SetFacingModel (0x151250 -> 0x150e80).
   Three Lua re-entry paths exist inside cTransformComponent::SetRotation:
     1. ent->mPlatformChildren [ent+0x90..ent+0x98] non-empty ->
        cPhysicsComponent::OffsetPosition (0x1298e0) -> UpdateActiveState -> OnPhysicsSleep
     2. ent->mPlatformChildren [ent+0x90..ent+0x98] non-empty ->
        cTransformComponent::OffsetPosition (0x150cd0) -> OnEntityMoved -> OnEntityWake/Sleep
     3. ent's cPhysicsComponent (cached at tr+0x28) -> cPhysicsComponent::SetRotation (0x128e20) ->
        WakePhysicsWaker (0x128750) -> cPhysicsWaker (0x1440e0) -> OnPhysicsWake
        (only when phys->mWaker [phys+0x20] != NULL && waker->mEnabled [waker+0x68] != 0). */
SJ_OPT_API int sj_dir_setrot_is_leaf_safe(int has_platform_children,
                                          int has_phys,
                                          int phys_vel_safe)
{
  if (has_platform_children)
    return 0;
  if (has_phys && !phys_vel_safe)
    return 0;
  return 1;
}

static inline int sj_dir_setrot_check_leaf_safe_impl(const uint8_t *tr)
{
  const uint8_t *ent = tr ? *(const uint8_t *const *)(tr + 0x18) : NULL;
  const uint8_t *phys;
  int has_plat_children, has_phys, vel_safe;
  if (!tr || !ent)
    return 0;
  if (*(void *const *)(ent + 0xb0) != *(void *const *)(ent + 0xb8))
    return 0; /* STARVEJIT-AY: Linux ent->mFollowers [ent+0xb0..0xb8] -> UpdatePosition -> Lua */
  has_plat_children = (*(void *const *)(ent + 0x90) != *(void *const *)(ent + 0x98)) ? 1 : 0;
  phys = *(const uint8_t *const *)(tr + 0x28);
  has_phys = (phys != NULL) ? 1 : 0;
  if (phys) {
    const uint8_t *waker = *(const uint8_t *const *)(phys + 0x20);
    vel_safe = sj_phys_vel_is_leaf_safe_decide(waker != NULL,
                                               (waker && waker[0x68] != 0u) ? 1 : 0);
  } else {
    vel_safe = 1;
  }
  return sj_dir_setrot_is_leaf_safe(has_plat_children, has_phys, vel_safe);
}

/* Returns: 0 = unchanged no-op (exact match to 0x151250), 1 = safe direct call, -1 = bailout. */
static inline int sj_dir_setfaced_decide_linux(const uint8_t *tr, int faced)
{
  if (!tr) return -1;
  if (*(const int32_t *)(tr + 0x194) == faced)
    return 0;
  return sj_dir_setrot_check_leaf_safe_impl(tr) ? 1 : -1;
}

/* EntityProxy::Resolve() matching 0x1af2b0 / 0x1af770 / 0x1af5d0.
   Macro form ensures always-inline across both normal and target("no-sse") leaves. */
#define SJ_RESOLVE_ENTITY_PROXY(proxy_ptr, ent_out) do { \
  uint8_t *_p = (uint8_t *)(proxy_ptr); \
  uint8_t *_ent = *(uint8_t **)(_p + 0x00); \
  uint8_t *_sim = *(uint8_t **)(_p + 0x08); \
  if (_sim) { \
    uint32_t _step = *(const uint32_t *)(_sim + 0xa8); \
    if (_step > *(const uint32_t *)(_p + 0x14)) { \
      if (_ent && *(const uint32_t *)(_ent + 0x08) == *(const uint32_t *)(_p + 0x10)) { \
        *(uint32_t *)(_p + 0x14) = _step; \
      } else { \
        *(uint8_t **)(_p + 0x00) = NULL; \
        *(uint32_t *)(_p + 0x14) = *(const uint32_t *)(_sim + 0xa8); \
        _ent = NULL; \
      } \
    } \
  } \
  (ent_out) = _ent; \
} while (0)

/* v1.1.7 (Verifier #3): Mandatory decision kernel for Linux
   Entity:FlushLocalDirtyNetVars (0x1afc00 -> 0x1ae2e0 -> PushEntityEvent -> lua_pcall).
   Returns 0 (pure inline no-op matching 0x1afc00) when !ent || !netcomp || !has_dirty_nv;
   returns -1 (clean bailout to stock Lua C-call) when a dirty netvar flush would fire Lua. */
SJ_OPT_API int sj_dir_ent_flush_local_dirty_nv_decide(int has_ent,
                                                      int has_netcomp,
                                                      uint8_t has_dirty_nv)
{
  if (has_ent && has_netcomp && has_dirty_nv != 0u)
    return -1;
  return 0;
}

static inline int32_t sj_dir_ent_flush_local_dirty_nv_impl(void *proxy)
{
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  return (int32_t)sj_dir_ent_flush_local_dirty_nv_decide(
      ent != NULL,
      (ent && *(void *const *)(ent + 0x1b8) != NULL) ? 1 : 0,
      ent ? ent[0x1b3] : 0u);
}

/* STARVEJIT-2R: Shared Linux Direct-Bridge Entity:Retire implementation with
   same-tick stale-proxy GUID verification (ent+0x08 == proxy+0x10). */
static inline int32_t sj_dir_ent_retire_impl_linux(void *proxy,
                                                   void (*fn_ent_retire)(void *))
{
  uint8_t *ent;
  uint8_t *sim = *(uint8_t **)((uint8_t *)proxy + 0x08);
  uint8_t *st;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0; /* Dead entity -> stock Retire returns immediately. */
  if (*(const uint32_t *)(ent + 0x08) !=
      *(const uint32_t *)((const uint8_t *)proxy + 0x10)) {
    *(void **)proxy = NULL;
    return 0;
  }
  /* A-06: Match Entity::Retire (0x1af115): skip if sim->mGameState (sim+0xe0)->+0x38 == 2. */
  st = sim ? *(uint8_t **)(sim + 0xe0) : NULL;
  if (st && *(const uint32_t *)(st + 0x38) == 2u)
    return 0;
  /* CRITICAL SOUNDNESS GUARD: cEntity::Retire (0x1acac0) can re-enter Lua
     via cNetworkComponent (+0x1b8), children (+0x70/+0x78), followers
     (+0xb0/+0xb8), or cPhysicsWaker::Disable (0x1439d0 -> OnPhysicsSleep). */
  if (!sj_dir_ent_retire_check_linux(ent))
    return -1;
  fn_ent_retire(ent);
  return 0;
}

/* STARVEJIT-2R: Shared Linux Luna-thunk Entity:Retire implementation with
   same-tick stale-proxy GUID verification and stack-reallocation-safe pop. */
static inline int sj_luna_ent_retire_impl_linux(lua_State *L, void *proxy,
                                                void (*fn_ent_retire)(void *))
{
  uint8_t *ent;
  uint8_t *sim = *(uint8_t **)((uint8_t *)proxy + 0x08);
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (ent) {
    /* Klei increments sim->current_tick (+0xa8) only AFTER cEntityManager::PostUpdate
       returns; always verify ent->mGUID (+0x08) == proxy->expected_guid (+0x10) so
       same-tick PostUpdate stale proxies cannot double-free or retire a reused slot. */
    if (*(const uint32_t *)(ent + 0x08) !=
        *(const uint32_t *)((const uint8_t *)proxy + 0x10)) {
      *(void **)proxy = NULL;
    } else {
      /* Match Entity::Retire (0x1af115): skip if sim->mGameState (sim+0xe0)->+0x38 == 2. */
      uint8_t *st = sim ? *(uint8_t **)(sim + 0xe0) : NULL;
      if (!st || *(const uint32_t *)(st + 0x38) != 2u)
        fn_ent_retire(ent);
    }
  }
  /* Pop after fn_ent_retire using live L->base (stack-reallocation safe,
     keeps self userdata rooted across Lua re-entry). */
  L->top = L->base;
  return 0;
}

SJ_OPT_API uint8_t sj_tagset_has_tag_u32(const uint32_t *arr, uint32_t n,
                                         uint32_t tag);

/* Opt 64B: Multi-tag match kernel matching Build 765779 EntityProxy::HasAnyTag
   (0x1af8c0) and EntityProxy::HasAllTags (0x1afa60) exact semantics.
   Note: nq == 0 returns 0 (false) for BOTH HasAnyTag and HasAllTags (0x1afbd2)! */
SJ_OPT_API int sj_tagset_match_multi(const uint32_t *beg, const uint32_t *end,
                                     const uint32_t *query, size_t nq,
                                     int require_all)
{
  uint32_t n;
  size_t i;
  if (!query || nq == 0u)
    return 0;
  n = (beg && end && end > beg) ? (uint32_t)(end - beg) : 0u;
  if (n == 0u)
    return 0;
  if (require_all) {
    for (i = 0; i < nq; i++) {
      if (!sj_tagset_has_tag_u32(beg, n, query[i]))
        return 0;
    }
    return 1;
  } else {
    for (i = 0; i < nq; i++) {
      if (sj_tagset_has_tag_u32(beg, n, query[i]))
        return 1;
    }
    return 0;
  }
}

/* Opt 62D: Decision kernel for Connection_RM3::SendSerializeIfChanged fast-skip.
   Returns: 1 = immediate return 1 (already mode=2 & bs_bits==0),
            2 = set mode=2 & immediate return 1 (mode=0, bs_bits==0, all_clean==1),
            0 = fall through to stock SendSerializeIfChanged. */
SJ_OPT_API int sj_rm3_send_serialize_decide(int is_netcomp_vtbl, int has_net_id,
                                            int force_send, int is_initial,
                                            int nm_shutting_down, int ent_invalid,
                                            uint32_t last_mode, uint32_t bs_bits,
                                            int all_clean)
{
  if (!is_netcomp_vtbl || !has_net_id || force_send || is_initial ||
      nm_shutting_down || ent_invalid)
    return 0;
  if (last_mode == 2u && bs_bits == 0u)
    return 1;
  if (last_mode == 0u && bs_bits == 0u && all_clean)
    return 2;
  return 0;
}

/* Round 16 (Opts 59A + 59B-2): Zero-interning direct GCtab* read/clear helpers
   matching StarveJIT's exact LJ_GC64 + sj_str_bloom + SJShape + hashnum ABI. */
#if defined(STARVEJIT) && LJ_GC64
static inline int32_t sj_opt_shape_find_slot(const SJShape *sh, const GCstr *key)
{
  uint32_t mask, idx;
  uint8_t ent;
  if (!sh || sh->nkeys == 0)
    return -1;
  mask = (uint32_t)sh->hash_mask;
  idx = key->sid & mask;
  while ((ent = sh->slot_hash[idx]) != 0) {
    uint32_t slot = (uint32_t)ent - 1u;
    if (sh->keys[slot] == key)
      return (int32_t)slot;
    idx = (idx + 1u) & mask;
  }
  return -1;
}
#endif

static inline cTValue *sj_lj_tab_getstr_fast(const GCtab *t, const GCstr *key)
{
  const Node *n;
  uint64_t ktv;
  if (!t || !key) return NULL;
#if defined(STARVEJIT) && LJ_GC64
  if (!(t->sj_str_bloom & (1u << (key->sid & 31u))))
    return NULL;
  if (sj_tab_is_shaped(t)) {
    int32_t slot = sj_opt_shape_find_slot(sj_tab_shape(t), key);
    return (slot >= 0) ? &tvref(t->array)[slot] : NULL;
  }
#endif
  n = hashstr(t, key);
  ktv = ((uint64_t)LJ_TSTR << 47) | (uint64_t)(uintptr_t)key;
  do {
    if (n->key.u64 == ktv)
      return &n->val;
  } while ((n = nextnode(n)));
  return NULL;
}

static inline int sj_lj_tab_is_empty_fast(const GCtab *t)
{
  uint32_t i;
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(t)) {
    const SJShape *sh = sj_tab_shape(t);
    const TValue *slots = tvref(t->array);
    uint32_t nk = (uint32_t)sh->nkeys;
    for (i = 0; i < nk; i++) {
      if (!tvisnil(&slots[i])) return 0;
    }
    return 1;
  }
#endif
  {
    uint32_t asz = t->asize, hm = t->hmask;
    if (asz > 0) {
      const TValue *arr = tvref(t->array);
      for (i = 0; i < asz; i++) {
        if (!tvisnil(&arr[i])) return 0;
      }
    }
    if (hm > 0) {
      const Node *nd = noderef(t->node);
      for (i = 0; i <= hm; i++) {
        if (!tvisnil(&nd[i].val)) return 0;
      }
    } else {
      const Node *nd = noderef(t->node);
      if (!tvisnil(&nd[0].val)) return 0;
    }
  }
  return 1;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API cTValue *sj_opt_ut_tab_getstr_fast(const GCtab *t, const GCstr *key)
{
  return sj_lj_tab_getstr_fast(t, key);
}

SJ_OPT_API int sj_opt_ut_tab_is_empty_fast(const GCtab *t)
{
  return sj_lj_tab_is_empty_fast(t);
}

SJ_OPT_API int sj_opt_ut_ent_has_phys_waker(const uint8_t *ent)
{
  return sj_dir_ent_has_phys_waker_linux(ent);
}

SJ_OPT_API int sj_opt_ut_ent_retire_check(const uint8_t *ent)
{
  return sj_dir_ent_retire_check_linux(ent);
}

SJ_OPT_API int sj_opt_ut_ent_setparent_check(const uint8_t *ent,
                                             const void *parent_ent,
                                             int allow_post_flush)
{
  return sj_dir_ent_setparent_check_linux(ent, parent_ent, allow_post_flush);
}

SJ_OPT_API int sj_opt_ut_setpos_check_leaf_safe(const uint8_t *tr,
                                                const uint8_t *phys,
                                                float fx, float fy, float fz)
{
  return sj_dir_setpos_check_leaf_safe_impl(tr, phys, fx, fy, fz);
}

SJ_OPT_API int sj_opt_ut_setrot_check_leaf_safe(const uint8_t *tr)
{
  return sj_dir_setrot_check_leaf_safe_impl(tr);
}

SJ_OPT_API int sj_opt_ut_setfaced_decide_linux(const uint8_t *tr, int faced)
{
  return sj_dir_setfaced_decide_linux(tr, faced);
}

SJ_OPT_API int32_t sj_opt_ut_dir_ent_flush_local_dirty_nv(void *proxy)
{
  return sj_dir_ent_flush_local_dirty_nv_impl(proxy);
}

SJ_OPT_API int32_t sj_opt_ut_dir_ent_retire(void *proxy, void (*fn_ent_retire)(void *))
{
  return sj_dir_ent_retire_impl_linux(proxy, fn_ent_retire);
}

SJ_OPT_API int sj_opt_ut_luna_ent_retire(lua_State *L, void *proxy,
                                         void (*fn_ent_retire)(void *))
{
  return sj_luna_ent_retire_impl_linux(L, proxy, fn_ent_retire);
}
#endif

