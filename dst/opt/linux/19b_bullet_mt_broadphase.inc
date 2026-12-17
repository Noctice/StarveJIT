typedef void (*bt_sync_motion_fn)(void *world);
static bt_sync_motion_fn g_orig_bt_sync_motion = NULL;
static int g_bt_sync_motion_hooked = 0;

/* Opt 59D-1: Fast btDiscreteDynamicsWorld::synchronizeMotionStates (0x364c90).
   DST's cPhysicsMotionState::setWorldTransform (0x12b820) ONLY reads m_origin
   (discarding the 3x3 rotation matrix computed by 0x364430 via cosf/sqrtf/quat)
   and calls cTransformComponent::SetPosition (0x150bb0). For stationary/frozen
   bodies whose interpolated (x,y,z) is bit-identical to tr->local/world pos,
   we skip SetPosition completely; for moving bodies we compute (x,y,z) in 3
   FMAs and call SetPosition directly! */
/* Opt 72A-4: Fast inline translation-only Transform sync for parentless,
   childless, followerless rigid bodies inside synchronizeMotionStates. */
static inline void sj_bt_sync_setpos_fast_r29(uint8_t *tr, uint8_t *ent,
                                              const float pos[3],
                                              void (*set_pos)(void *, const float[3]))
{
  typedef void (*tr_listener_fn)(void *listener, const float *mat);
  typedef void (*em_upd_pos_fn)(void *em, void *ent, const float *old_pos, const float *new_pos);
  if (g_opt_bt_phys_r29 && ent &&
      *(void *const *)(ent + 0x88) == NULL && /* no parent */
      (*(void *const *)(ent + 0x70) == *(void *const *)(ent + 0x78) ||
       (g_opt_bt_sync_slab_r31 && sj_ent_children_all_classified_r31(ent))) &&
      *(void *const *)(ent + 0x90) == *(void *const *)(ent + 0x98) && /* no phys children */
      *(void *const *)(ent + 0xb0) == *(void *const *)(ent + 0xb8) && /* no followers */
      *(void *const *)(ent + 0x1d8) == (void *)tr) {
    uint8_t *sim = *(uint8_t **)(ent + 0xc8);
    uint8_t *em = sim ? *(uint8_t **)(sim + 0xa0) : NULL;
    float old_wpos[3];
    if (em && sj_bt_transform_translate_only_r29(tr, pos, old_wpos)) {
      void *listener = *(void **)(ent + 0xe8);
      float old_ex = *(const float *)(ent + 0x1e8);
      float old_ez = *(const float *)(ent + 0x1f0);
      /* Exact match to 0x1aa4d0 (UpdateCachedPos) + 0x1b2ab0 (MarkSleepDirty). */
      *(float *)(ent + 0x1e8) = pos[0];
      *(float *)(ent + 0x1ec) = pos[1];
      *(float *)(ent + 0x1f0) = pos[2];
      sj_fe_inval_pos_cells_r34(ent, *(const uint8_t *const *)(em + 0x1b0),
                                old_ex, old_ez, pos[0], pos[2]);
      em[0x221] = 1u;
      if (listener)
        ((tr_listener_fn)(g_opt_pie + DST_OFF_TRANSFORM_SET_LISTENER))(listener, (const float *)(tr + 0x90));
      ((em_upd_pos_fn)(g_opt_pie + DST_OFF_EM_UPDATE_ENT_POS_FN))(em, ent, old_wpos, (const float *)(tr + 0x50));
      return;
    }
  }
  set_pos(tr, pos);
}

static void sj_bt_sync_motion_states_hook(void *world)
{
  typedef void (*sync_single_fn)(void *world, void *body);
  typedef void (*tr_setpos_fn)(void *tr, const float pos[3]);
  uint64_t t0 = __builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0) ? sj_prof_now_ns() : 0;
  uint8_t *w = (uint8_t *)world;
  void *motion_vtbl = (void *)(g_opt_pie + DST_OFF_PHYS_MOTION_VTBL);
  uint8_t threaded = *(const uint8_t *)(g_opt_pie + DST_OFF_PHYS_THREADED_FLAG);
  sync_single_fn sync_single = (sync_single_fn)(g_opt_pie + DST_OFF_BT_SYNC_SINGLE_MOTION);
  tr_setpos_fn set_pos = (tr_setpos_fn)(g_opt_pie + DST_OFF_TRANSFORM_SETPOS_FN);
  float local_time = *(const float *)(w + 0x170);
  int lat_comp = (w[0x1a4] != 0);
  float fts = *(const float *)(w + 0x174);
  int use_base_dt = (lat_comp && fts != 0.0f);
  float base_dt = use_base_dt ? (local_time - fts) : local_time;
  uint32_t tot_cnt = 0, skip_cnt = 0;
  int prev_snap_valid = g_flush_client_snap.valid;

  /* Opt 72A-4: Snapshot connected clients once for O(1) ServerSleepPred inside
     UpdateEntityPosition when >= 32 active bodies exist. */
  {
    int approx_n = (w[0x17a] != 0) ? *(const int *)(w + 0x0c) : *(const int *)(w + 0x144);
    if (g_opt_bt_phys_r29 && g_opt_empu_phase_a_r28 && !prev_snap_valid && approx_n >= 32)
      sj_flush_snapshot_clients_r28();
  }

  if (w[0x17a] != 0) {
    int n = *(const int *)(w + 0x0c);
    int i;
    for (i = 0; i < n; i++) {
      uint8_t **arr = *(uint8_t ***)(w + 0x18);
      uint8_t *body = arr[i];
      uint8_t *ms;
      if (g_opt_bullet_v5 && i + 2 < n)
        __builtin_prefetch(arr[i + 2], 0, 1);
      if ((body[0x100] & 0x02u) == 0) continue;
      ms = *(uint8_t **)(body + 0x200);
      if (!ms || (body[0xe0] & 0x03u) != 0) continue;
      tot_cnt++;
      if (!threaded && *(void **)ms == motion_vtbl) {
        uint8_t *tr = *(uint8_t **)(ms + 0x08);
        if (tr) {
          float dt = use_base_dt ? base_dt : (local_time * *(const float *)(body + 0x110));
          float pos[3];
          uint8_t *ent = *(uint8_t **)(tr + 0x18);
          pos[0] = *(const float *)(body + 0x78) + dt * *(const float *)(body + 0x88);
          pos[1] = *(const float *)(body + 0x7c) + dt * *(const float *)(body + 0x8c);
          pos[2] = *(const float *)(body + 0x80) + dt * *(const float *)(body + 0x90);
          if (ent && sj_bt_sync_motion_can_skip_pos(
                  pos[0], pos[1], pos[2],
                  (const float *)(tr + 0x38), (const float *)(tr + 0x50),
                  *(const uint16_t *)(tr + 0x1ba),
                  *(void *const *)(ent + 0x88),
                  *(void *const *)(ent + 0xb0),
                  *(void *const *)(ent + 0xb8))) {
            skip_cnt++;
            continue;
          }
          sj_bt_sync_setpos_fast_r29(tr, ent, pos, set_pos);
        }
      } else {
        sync_single(world, body);
      }
      n = *(const int *)(w + 0x0c);
    }
  } else {
    int n = *(const int *)(w + 0x144);
    int i;
    for (i = 0; i < n; i++) {
      uint8_t **arr = *(uint8_t ***)(w + 0x150);
      uint8_t *body = arr[i];
      int act = *(const int *)(body + 0xec);
      uint8_t *ms;
      if (g_opt_bullet_v5 && i + 2 < n)
        __builtin_prefetch(arr[i + 2], 0, 1);
      if (act == 2 || act == 5) continue;
      ms = *(uint8_t **)(body + 0x200);
      if (!ms || (body[0xe0] & 0x03u) != 0) continue;
      tot_cnt++;
      if (!threaded && *(void **)ms == motion_vtbl) {
        uint8_t *tr = *(uint8_t **)(ms + 0x08);
        if (tr) {
          float dt = use_base_dt ? base_dt : (local_time * *(const float *)(body + 0x110));
          float pos[3];
          uint8_t *ent = *(uint8_t **)(tr + 0x18);
          pos[0] = *(const float *)(body + 0x78) + dt * *(const float *)(body + 0x88);
          pos[1] = *(const float *)(body + 0x7c) + dt * *(const float *)(body + 0x8c);
          pos[2] = *(const float *)(body + 0x80) + dt * *(const float *)(body + 0x90);
          if (ent && sj_bt_sync_motion_can_skip_pos(
                  pos[0], pos[1], pos[2],
                  (const float *)(tr + 0x38), (const float *)(tr + 0x50),
                  *(const uint16_t *)(tr + 0x1ba),
                  *(void *const *)(ent + 0x88),
                  *(void *const *)(ent + 0xb0),
                  *(void *const *)(ent + 0xb8))) {
            skip_cnt++;
            continue;
          }
          sj_bt_sync_setpos_fast_r29(tr, ent, pos, set_pos);
        }
      } else {
        sync_single(world, body);
      }
      n = *(const int *)(w + 0x144);
    }
  }
  if (g_opt_bt_phys_r29 && g_opt_empu_phase_a_r28 && !prev_snap_valid)
    g_flush_client_snap.valid = 0;
  if (__builtin_expect(t0 != 0, 0)) {
    g_prof_phys.ns_sync_m += sj_prof_now_ns() - t0;
    g_prof_phys.sync_total += tot_cnt;
    g_prof_phys.sync_skipped += skip_cnt;
  }
}

static int install_opt_bullet_mt(int ok_bullet_narrow, int num_threads,
                                 int min_pairs)
{
  /* 0x38d830: endbr64; sub rsp, 0x28 (4B); mov rax, fs:0x28 (9B) => 13B stolen after endbr64 */
  static const uint8_t p_disp[17] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x83,0xec,0x28, 0x64,0x48,0x8b,0x04,0x25,0x28,0x00,0x00,0x00
  };
  static const uint8_t p_near[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56
  };
  static const uint8_t p_mres[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x35
  };
  /* 0x3829b0: endbr64; push r15 (6B stolen) */
  static const uint8_t p_bpi[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x49,0x89,0xf4,0x55
  };
  static const uint8_t p_bi[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x49,0x89
  };
  static const uint8_t p_sctor[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x3d
  };
  static const uint8_t p_sdtor[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x8d,0x05,0x7d
  };
  static const uint8_t p_sg[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x49,0x89
  };
  int ok = 0;

  if (num_threads <= 1)
    return 0;
  if (num_threads > SJ_BT_POOL_MAX_THREADS)
    num_threads = SJ_BT_POOL_MAX_THREADS;
  if (min_pairs < 32)
    min_pairs = 32;

  g_bt_mt_min_pairs = min_pairs;

  /* Opt 48A: Verify btCompoundCompoundCollisionAlgorithm::removeChildAlgorithms (0x3c7c70). */
  {
    static const uint8_t p_cc_rem[16] = {
      0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x53, 0x4c,0x8b,0x77,0x10
    };
    if (opt_verify_bytes(DST_OFF_BT_CC_REMOVE_CHILDREN, p_cc_rem, sizeof(p_cc_rem),
                         "bt_cc_rem_children")) {
      g_bt_cc_rem_children_ok = 1;
    }
  }

  /* 42C: Parallel Narrowphase (requires Opt 21A/B analytical hooks verified). */
  if ((ok_bullet_narrow & 3) == 3 &&
      opt_verify_bytes(DST_OFF_BT_DEFAULT_NEAR_CB, p_near, sizeof(p_near), "bt_near_cb") &&
      opt_verify_bytes(DST_OFF_BT_MANIFOLD_RES_CTOR, p_mres, sizeof(p_mres), "bt_mres_ctor")) {
    void *orig_disp = NULL;
    if (opt_install_callorig(DST_OFF_BT_DISPATCH_ALL_PAIRS, p_disp, 13,
                             (void *)sj_bt_dispatch_all_pairs_hook, &orig_disp,
                             "bt_dispatch_all_pairs")) {
      g_orig_bt_dispatch_all_pairs = (bt_dispatch_all_pairs_fn)orig_disp;
      g_bt_mt_narrow_on = 1;
      ok |= 1;
    }
  }

  /* 42D: Parallel Island Solver. */
  if (opt_verify_bytes(DST_OFF_BT_BUILD_ISLANDS, p_bi, sizeof(p_bi), "bt_build_islands") &&
      opt_verify_bytes(DST_OFF_BT_SOLVER_CTOR, p_sctor, sizeof(p_sctor), "bt_solver_ctor") &&
      opt_verify_bytes(DST_OFF_BT_SOLVER_DTOR, p_sdtor, sizeof(p_sdtor), "bt_solver_dtor") &&
      opt_verify_bytes(DST_OFF_BT_SOLVER_SOLVE_GROUP, p_sg, sizeof(p_sg), "bt_solve_group")) {
    void *orig_bpi = NULL;
    if (opt_install_callorig(DST_OFF_BT_BUILD_PROC_ISLANDS, p_bpi, 6,
                             (void *)sj_bt_build_and_process_islands_hook, &orig_bpi,
                             "bt_build_process_islands")) {
      g_orig_bt_build_process_islands = (bt_build_process_islands_fn)orig_bpi;
      g_bt_mt_island_on = 1;
      ok |= 2;
    }
  }

  if (ok) {
    g_bt_mt_pool = sj_bt_pool_create(num_threads);
    if (!g_bt_mt_pool || g_bt_mt_pool->num_threads < 2) {
      sj_bt_mt_cleanup();
      g_bt_mt_narrow_on = 0;
      g_bt_mt_island_on = 0;
      return 0;
    }
    atexit(sj_bt_mt_cleanup);

    /* Opt 55D: Verify btSequentialImpulseConstraintSolver vtable & row resolvers. */
    if (g_opt_bullet_solver_mt && (ok & 2)) {
      static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
      if (opt_verify_vtable_slot(DST_OFF_BT_SOLVER_VTBL + 0x48, DST_OFF_BT_SOLVER_FINISH, "bt_solv_fin") &&
          opt_verify_vtable_slot(DST_OFF_BT_SOLVER_VTBL + 0x58, DST_OFF_BT_SOLVER_SETUP,  "bt_solv_set") &&
          opt_verify_vtable_slot(DST_OFF_BT_SOLVER_VTBL + 0x60, DST_OFF_BT_SOLVER_ITERS,  "bt_solv_itr") &&
          opt_verify_bytes(DST_OFF_BT_SOLVER_ROW_GENERIC, endbr64, 4, "bt_row_gen") &&
          opt_verify_bytes(DST_OFF_BT_SOLVER_ROW_LOWER,   endbr64, 4, "bt_row_low") &&
          opt_verify_bytes(DST_OFF_BT_SOLVER_SPLIT_IMPULSE, endbr64, 4, "bt_row_spl")) {
        g_bt_solver_mt_ok = 1;
        ok |= 8;
        if (g_opt_bt_phys_r29 &&
            opt_verify_vtable_slot(DST_OFF_BT_SOLVER_VTBL + 0x38, DST_OFF_BT_SOLVER_CONVERT_CONT, "bt_solv_conv_r29") &&
            opt_verify_bytes(DST_OFF_BT_SOLVER_GET_OR_INIT, endbr64, 4, "bt_solv_goi_r29")) {
          g_bt_solver_convert_ok = 1;
        }
      }
    }

    /* Opt 59D-1: Hook btDiscreteDynamicsWorld::synchronizeMotionStates (0x364c90). */
    if (g_opt_bullet_v4) {
      static const uint8_t p_sync_m[9] = {
        0xf3,0x0f,0x1e,0xfa, 0x55,0x53,0x48,0x89,0xfb
      };
      static const uint8_t p_setpos[8] = {
        0xf3,0x0f,0x1e,0xfa, 0x53,0x48,0x89,0xfb
      };
      void *orig_sm = NULL;
      if (opt_verify_bytes(DST_OFF_TRANSFORM_SETPOS_FN, p_setpos, sizeof(p_setpos), "tr_setpos") &&
          opt_install_callorig(DST_OFF_BT_SYNC_MOTION, p_sync_m, 5,
                               (void *)sj_bt_sync_motion_states_hook, &orig_sm,
                               "bt_sync_motion")) {
        g_orig_bt_sync_motion = (bt_sync_motion_fn)orig_sm;
        g_bt_sync_motion_hooked = 1;
        ok |= 16;
      }
    }

    /* Opt 55C: Hook btCollisionWorld::updateAabbs vtable slots (0x3884d0). */
    if (g_opt_bullet_mt_v3 && (ok_bullet_narrow & 8) &&
        opt_verify_vtable_slot(DST_OFF_BT_CW_UPDATE_AABBS_SL1, DST_OFF_BT_UPDATE_AABBS_FN, "bt_upd_aabbs1") &&
        opt_verify_vtable_slot(DST_OFF_BT_CW_UPDATE_AABBS_SL2, DST_OFF_BT_UPDATE_AABBS_FN, "bt_upd_aabbs2") &&
        opt_verify_vtable_slot(DST_OFF_BT_CW_UPDATE_AABBS_SL3, DST_OFF_BT_UPDATE_AABBS_FN, "bt_upd_aabbs3")) {
      void *orig_ua = NULL;
      if (opt_patch_vtable_slot(DST_OFF_BT_CW_UPDATE_AABBS_SL1, DST_OFF_BT_UPDATE_AABBS_FN,
                                (void *)sj_bt_update_aabbs_hook, &orig_ua, "bt_upd_aabbs1") &&
          opt_patch_vtable_slot(DST_OFF_BT_CW_UPDATE_AABBS_SL2, DST_OFF_BT_UPDATE_AABBS_FN,
                                (void *)sj_bt_update_aabbs_hook, NULL, "bt_upd_aabbs2") &&
          opt_patch_vtable_slot(DST_OFF_BT_CW_UPDATE_AABBS_SL3, DST_OFF_BT_UPDATE_AABBS_FN,
                                (void *)sj_bt_update_aabbs_hook, NULL, "bt_upd_aabbs3")) {
        g_orig_bt_update_aabbs = (bt_update_aabbs_fn)orig_ua;
        ok |= 4;
      }
    }
  }

  return ok;
}

/* Opt 55A: Parallel btDbvtBroadphase worker & deterministic commit. */
typedef struct SjBtDbvtJob {
  const SjDbvtStackPair *work;
  size_t n_work;
  const uint8_t *pairCache;
} SjBtDbvtJob;

static void sj_bt_dbvt_worker_fn(int tid, int nthreads, void *ctx)
{
  const SjBtDbvtJob *job = (const SjBtDbvtJob *)ctx;
  size_t n = job->n_work;
  size_t start = (n * (size_t)tid) / (size_t)nthreads;
  size_t end   = (n * (size_t)(tid + 1)) / (size_t)nthreads;
  SjBtBpWorkerOut *out = &g_bt_bp_new[tid];
  const uint8_t *pc = job->pairCache;
  SjDbvtStackPair inline_stk[1024];
  SjDbvtStackPair *stk = inline_stk;
  size_t cap = 1024;
  size_t w;

  out->cnt = 0;
  out->updates = 0;

  /* Opt 59C-4: Strided work distribution spreads dense root0-vs-root1 and
     root0-vs-root0 subtrees evenly across all workers (100% deterministic!). */
  (void)start;
  (void)end;
  for (w = (size_t)tid; w < n; w += (size_t)nthreads) {
    size_t sp = 0;
    stk[sp++] = job->work[w];
    while (sp > 0) {
      const SjDbvtNode *a = stk[--sp].a;
      const SjDbvtNode *b = stk[sp].b;

      if (sp + 4u > cap) {
        size_t ncap = cap * 2u;
        SjDbvtStackPair *nstk;
        if (stk == inline_stk) {
          nstk = (SjDbvtStackPair *)malloc(ncap * sizeof(SjDbvtStackPair));
          if (nstk) memcpy(nstk, inline_stk, sp * sizeof(SjDbvtStackPair));
        } else {
          nstk = (SjDbvtStackPair *)realloc(stk, ncap * sizeof(SjDbvtStackPair));
        }
        if (!nstk) break;
        stk = nstk;
        cap = ncap;
      }

      if (a == b) {
        if (a->child1 != NULL) {
          stk[sp].a = a->child0; stk[sp].b = a->child0; sp++;
          stk[sp].a = a->child1; stk[sp].b = a->child1; sp++;
          stk[sp].a = a->child0; stk[sp].b = a->child1; sp++;
        }
        continue;
      }

      if (!sj_bt_aabb_overlap_sse2(a->mins, a->maxs, b->mins, b->maxs))
        continue;

      if (a->child1 != NULL) {
        if (b->child1 != NULL) {
          stk[sp].a = a->child0; stk[sp].b = b->child0; sp++;
          stk[sp].a = a->child1; stk[sp].b = b->child0; sp++;
          stk[sp].a = a->child0; stk[sp].b = b->child1; sp++;
          stk[sp].a = a->child1; stk[sp].b = b->child1; sp++;
        } else {
          stk[sp].a = a->child0; stk[sp].b = b; sp++;
          stk[sp].a = a->child1; stk[sp].b = b; sp++;
        }
      } else if (b->child1 != NULL) {
        stk[sp].a = a; stk[sp].b = b->child0; sp++;
        stk[sp].a = a; stk[sp].b = b->child1; sp++;
      } else {
        uint8_t *p0 = (uint8_t *)a->child0;
        uint8_t *p1 = (uint8_t *)b->child0;
        int16_t g0 = *(const int16_t *)(p0 + 0x08);
        int16_t m0 = *(const int16_t *)(p0 + 0x0a);
        int16_t g1 = *(const int16_t *)(p1 + 0x08);
        int16_t m1 = *(const int16_t *)(p1 + 0x0a);
        if ((g0 & m1) == 0 || (g1 & m0) == 0)
          continue;
        out->updates += 1;
        /* Lock-free read-only probe: skip ~99% already-cached pairs! */
        if (sj_bt_paircache_contains_raw(pc, p0, p1))
          continue;
        if (out->cnt == out->cap) {
          size_t ncap = (out->cap > 0) ? (out->cap * 2u) : 64u;
          SjBtNewPair *ni = (SjBtNewPair *)realloc(
              out->items, ncap * sizeof(SjBtNewPair));
          if (!ni) continue;
          out->items = ni;
          out->cap = ncap;
        }
        out->items[out->cnt].p0 = p0;
        out->items[out->cnt].p1 = p1;
        out->cnt++;
      }
    }
  }

  if (stk != inline_stk)
    free(stk);
}

SJ_OPT_API size_t sj_bt_expand_dbvt_frontier(SjDbvtStackPair cur_q[512],
                                             size_t n_cur, size_t target)
{
  SjDbvtStackPair nxt_q[512];
  size_t i;
  int rounds;

  if (n_cur >= 512u)
    return 512u;

  /* Expand top tree levels BFS-style until >= target work items. */
  for (rounds = 0; rounds < 8 && n_cur < target; rounds++) {
    size_t n_nxt = 0;
    int any_split = 0;
    for (i = 0; i < n_cur; i++) {
      const SjDbvtNode *a = cur_q[i].a;
      const SjDbvtNode *b = cur_q[i].b;
      if (n_nxt + 4u + (n_cur - 1u - i) > 512u) {
        size_t rem = n_cur - i;
        memcpy(&nxt_q[n_nxt], &cur_q[i], rem * sizeof(SjDbvtStackPair));
        n_nxt += rem;
        break;
      }
      if (a == b) {
        if (a->child1 != NULL) {
          nxt_q[n_nxt].a = a->child0; nxt_q[n_nxt].b = a->child0; n_nxt++;
          nxt_q[n_nxt].a = a->child1; nxt_q[n_nxt].b = a->child1; n_nxt++;
          nxt_q[n_nxt].a = a->child0; nxt_q[n_nxt].b = a->child1; n_nxt++;
          any_split = 1;
        }
        continue;
      }
      if (!sj_bt_aabb_overlap_sse2(a->mins, a->maxs, b->mins, b->maxs))
        continue;
      if (a->child1 != NULL) {
        if (b->child1 != NULL) {
          nxt_q[n_nxt].a = a->child0; nxt_q[n_nxt].b = b->child0; n_nxt++;
          nxt_q[n_nxt].a = a->child1; nxt_q[n_nxt].b = b->child0; n_nxt++;
          nxt_q[n_nxt].a = a->child0; nxt_q[n_nxt].b = b->child1; n_nxt++;
          nxt_q[n_nxt].a = a->child1; nxt_q[n_nxt].b = b->child1; n_nxt++;
          any_split = 1;
        } else {
          nxt_q[n_nxt].a = a->child0; nxt_q[n_nxt].b = b; n_nxt++;
          nxt_q[n_nxt].a = a->child1; nxt_q[n_nxt].b = b; n_nxt++;
          any_split = 1;
        }
      } else if (b->child1 != NULL) {
        nxt_q[n_nxt].a = a; nxt_q[n_nxt].b = b->child0; n_nxt++;
        nxt_q[n_nxt].a = a; nxt_q[n_nxt].b = b->child1; n_nxt++;
        any_split = 1;
      } else {
        nxt_q[n_nxt++] = cur_q[i];
      }
    }
    memcpy(cur_q, nxt_q, n_nxt * sizeof(SjDbvtStackPair));
    n_cur = n_nxt;
    if (!any_split || n_cur == 0)
      break;
  }
  return n_cur;
}

static int sj_dbvt_collide_trees_mt(const SjDbvtNode *root0,
                                    const SjDbvtNode *root1,
                                    uint8_t *bp, uint8_t *pairCache,
                                    void *(*add_pair_fn)(void *, void *, void *))
{
  SjDbvtStackPair cur_q[512];
  size_t n_cur = 0, target;
  int nw, w;

  if (!g_bt_mt_pool || g_bt_mt_pool->num_threads < 2)
    return 0;
  nw = g_bt_mt_pool->num_threads;
  target = (size_t)nw * 32u;
  if (target > 256u) target = 256u;

  if (root1) {
    cur_q[n_cur].a = root0;
    cur_q[n_cur].b = root1;
    n_cur++;
  }
  cur_q[n_cur].a = root0;
  cur_q[n_cur].b = root0;
  n_cur++;

  n_cur = sj_bt_expand_dbvt_frontier(cur_q, n_cur, target);

  if (n_cur < 16u)
    return 0; /* Too few work items -> serial path avoids wakeup overhead. */

  {
    SjBtDbvtJob job;
    job.work = cur_q;
    job.n_work = n_cur;
    job.pairCache = pairCache;
    sj_bt_pool_run(g_bt_mt_pool, sj_bt_dbvt_worker_fn, &job);
  }

  {
    size_t total_new = 0u;
    int batch_raw = 0;
    for (w = 0; w < nw; w++) {
      *(int *)(bp + 0xfc) += g_bt_bp_new[w].updates;
      total_new += g_bt_bp_new[w].cnt;
      if (__builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0))
        g_prof_phys.bp_new_pairs += (uint32_t)g_bt_bp_new[w].cnt;
    }
    /* Opt 72D-2: When committing a true spawn burst (total_new >= 512 and at
       least half the existing pair count), bypass per-pair sj_bt_add_pair_hook
       adjacency updates and rebuild the adjacency index once after insert! */
    {
      int32_t old_sz = *(const int32_t *)(pairCache + 0x0c);
      if (g_opt_setparent_defer_r29 && total_new >= 512u &&
          (int32_t)total_new >= (old_sz >> 1) && g_orig_bt_add_pair != NULL &&
          *(void **)pairCache == (void *)(g_opt_pie + DST_OFF_BT_PAIRCACHE_VTBL)) {
        batch_raw = 1;
      }
    }
    for (w = 0; w < nw; w++) {
      size_t j, cnt = g_bt_bp_new[w].cnt;
      SjBtNewPair *items = g_bt_bp_new[w].items;
      if (batch_raw) {
        for (j = 0; j < cnt; j++) {
          if (j + 4u < cnt) {
            __builtin_prefetch(items[j + 4u].p0, 0, 1);
            __builtin_prefetch(items[j + 4u].p1, 0, 1);
          }
          g_orig_bt_add_pair(pairCache, items[j].p0, items[j].p1);
        }
      } else {
        for (j = 0; j < cnt; j++) {
          add_pair_fn(pairCache, items[j].p0, items[j].p1);
        }
      }
    }
    if (batch_raw) {
      SjBtAdjIndex *adj = sj_bt_get_adj(pairCache, 0);
      if (adj)
        sj_bt_adj_rebuild(adj, pairCache);
    }
  }
  if (__builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0))
    g_prof_phys.bp_work += (uint32_t)n_cur;
  return 1;
}

/* Opt 71C-1: Parallel btDbvtBroadphase bulk-flush for spawn/wake bursts.
   Sets bp->m_deferedcollide = 1 during deferred add-to-world so btDbvt::insert
   runs without per-body btAlignedAlloc(0x200) + collideTV, then restores
   m_deferedcollide immediately and runs 4-thread SSE2 collideTV across all
   newly inserted proxies with O(1) prev_gid dedup + serial addOverlappingPair! */
typedef struct SjBtBulkWorkerBuf {
  void **p0;
  void **p1;
  size_t cnt;
  size_t cap;
  void **ovf_proxies;
  size_t ovf_cnt;
  size_t ovf_cap;
} SjBtBulkWorkerBuf;

typedef struct SjBtBulkJob {
  const void *root0;
  const void *root1;
  void *const *proxies;
  size_t n_proxies;
  int32_t prev_gid;
  int use_filter;
  SjBtBulkWorkerBuf *wbufs;
} SjBtBulkJob;

static SjBtBulkWorkerBuf g_bt_bulk_wbufs[SJ_BT_POOL_MAX_THREADS];

static int sj_bt_bulk_wbuf_grow(SjBtBulkWorkerBuf *wb, size_t need)
{
  size_t ncap = (wb->cap > 0u) ? wb->cap : 512u;
  void **np0, **np1;
  while (ncap < need) ncap <<= 1;
  np0 = (void **)realloc(wb->p0, ncap * sizeof(void *));
  if (np0) wb->p0 = np0;
  np1 = (void **)realloc(wb->p1, ncap * sizeof(void *));
  if (np1) wb->p1 = np1;
  if (!np0 || !np1) return 0;
  wb->cap = ncap;
  return 1;
}

static void sj_bt_bulk_wbuf_push_ovf(SjBtBulkWorkerBuf *wb, void *proxy)
{
  if (wb->ovf_cnt >= wb->ovf_cap) {
    size_t ncap = (wb->ovf_cap > 0u) ? wb->ovf_cap * 2u : 32u;
    void **no = (void **)realloc(wb->ovf_proxies, ncap * sizeof(void *));
    if (!no) return;
    wb->ovf_proxies = no;
    wb->ovf_cap = ncap;
  }
  wb->ovf_proxies[wb->ovf_cnt++] = proxy;
}

static void sj_bt_bulk_collide_worker_r28(int tid, int nthreads, void *ctx)
{
  const SjBtBulkJob *job = (const SjBtBulkJob *)ctx;
  SjBtBulkWorkerBuf *wb = &job->wbufs[tid];
  size_t n = job->n_proxies;
  size_t s = (n * (size_t)tid) / (size_t)nthreads;
  size_t e = (n * (size_t)(tid + 1)) / (size_t)nthreads;
  size_t i;

  wb->cnt = 0u;
  wb->ovf_cnt = 0u;
  if (wb->cap < 512u)
    (void)sj_bt_bulk_wbuf_grow(wb, 512u);

  for (i = s; i < e; i++) {
    uint8_t *proxy = (uint8_t *)job->proxies[i];
    const uint8_t *leaf = *(const uint8_t *const *)(proxy + 0x40);
    int r;
    if (!leaf)
      continue;
    if (job->root0) {
      for (;;) {
        size_t avail = (wb->cap > wb->cnt) ? (wb->cap - wb->cnt) : 0u;
        r = sj_bt_dbvt_collide_tv_sse2_r28(
            (const uint8_t *)job->root0, proxy, leaf,
            (const float *)(leaf + 0x00), (const float *)(leaf + 0x10),
            job->prev_gid, job->use_filter,
            wb->p1 ? (wb->p1 + wb->cnt) : NULL, (int)avail);
        if (r >= 0) {
          int k;
          for (k = 0; k < r; k++)
            wb->p0[wb->cnt + (size_t)k] = proxy;
          wb->cnt += (size_t)r;
          break;
        }
        if (wb->cap < 65536u && sj_bt_bulk_wbuf_grow(wb, wb->cap ? wb->cap * 2u : 1024u))
          continue;
        sj_bt_bulk_wbuf_push_ovf(wb, proxy);
        break;
      }
    }
    if (job->root1) {
      for (;;) {
        size_t avail = (wb->cap > wb->cnt) ? (wb->cap - wb->cnt) : 0u;
        r = sj_bt_dbvt_collide_tv_sse2_r28(
            (const uint8_t *)job->root1, proxy, leaf,
            (const float *)(leaf + 0x00), (const float *)(leaf + 0x10),
            INT32_MAX, job->use_filter,
            wb->p1 ? (wb->p1 + wb->cnt) : NULL, (int)avail);
        if (r >= 0) {
          int k;
          for (k = 0; k < r; k++)
            wb->p0[wb->cnt + (size_t)k] = proxy;
          wb->cnt += (size_t)r;
          break;
        }
        if (wb->cap < 65536u && sj_bt_bulk_wbuf_grow(wb, wb->cap ? wb->cap * 2u : 1024u))
          continue;
        sj_bt_bulk_wbuf_push_ovf(wb, proxy);
        break;
      }
    }
  }
}

static void sj_bt_bulk_serial_fallback_tree(const void *root, uint8_t *proxy,
                                            int32_t prev_gid, int use_filter,
                                            void *pc,
                                            void *(*add_pair_fn)(void *, void *, void *))
{
  const uint8_t *leaf = *(const uint8_t *const *)(proxy + 0x40);
  const float *qmin, *qmax;
  int16_t qgrp, qmsk;
  int32_t self_uid;
  const uint8_t **stk;
  size_t sp = 0u, scap = 512u;
  if (!root || !leaf) return;
  stk = (const uint8_t **)malloc(scap * sizeof(const uint8_t *));
  if (!stk) return;
  qmin = (const float *)(leaf + 0x00);
  qmax = (const float *)(leaf + 0x10);
  qgrp = *(const int16_t *)(proxy + 0x08);
  qmsk = *(const int16_t *)(proxy + 0x0a);
  self_uid = *(const int32_t *)(proxy + 0x18);
  stk[sp++] = (const uint8_t *)root;
  while (sp > 0u) {
    const uint8_t *node = stk[--sp];
    const float *nmin = (const float *)(node + 0x00);
    const float *nmax = (const float *)(node + 0x10);
    if (!sj_bt_aabb_overlap_sse2(qmin, qmax, nmin, nmax))
      continue;
    if (*(const void *const *)(node + 0x30) != NULL) {
      if (sp + 2u > scap) {
        size_t ncap = scap * 2u;
        const uint8_t **ns = (const uint8_t **)realloc(stk, ncap * sizeof(const uint8_t *));
        if (!ns) break;
        stk = ns;
        scap = ncap;
      }
      stk[sp++] = *(const uint8_t *const *)(node + 0x28);
      stk[sp++] = *(const uint8_t *const *)(node + 0x30);
    } else {
      uint8_t *other = *(uint8_t *const *)(node + 0x28);
      if (other && other != proxy) {
        int32_t ouid = *(const int32_t *)(other + 0x18);
        if (!(ouid > prev_gid && self_uid <= ouid)) {
          if (!use_filter ||
              (((int32_t)(uint16_t)qgrp & (int32_t)(uint16_t)(*(const int16_t *)(other + 0x0a))) != 0 &&
               ((int32_t)(uint16_t)(*(const int16_t *)(other + 0x08)) & (int32_t)(uint16_t)qmsk) != 0)) {
            add_pair_fn(pc, proxy, other);
          }
        }
      }
    }
  }
  free(stk);
}

static int sj_bt_bulk_flush_defer_r28(uint8_t *dw, void **batch, size_t n,
                                      uint32_t *io_dadd)
{
  typedef void *(*add_pair_fn_t)(void *, void *, void *);
  uint8_t *bp, *pc;
  void *const *pc_vtbl;
  add_pair_fn_t add_pair_fn;
  int32_t prev_gid;
  uint8_t old_def;
  void *stack_proxies[2048];
  void **proxies = stack_proxies;
  size_t pcap = 2048u, n_new = 0u, bi;
  int pheap = 0, use_filter, nw, w;

  if (!dw || !g_opt_pie || !g_bt_mt_pool || g_bt_mt_pool->num_threads < 2)
    return 0;
  bp = *(uint8_t **)(dw + 0x60);
  if (!bp || *(void **)bp != (void *)(g_opt_pie + DST_OFF_BT_DBVT_VTBL))
    return 0;
  old_def = bp[0x11d];
  if (old_def != 0u)
    return 0;
  pc = *(uint8_t **)(bp + 0xe0);
  if (!pc)
    return 0;
  pc_vtbl = *(void *const *const *)pc;
  add_pair_fn = (add_pair_fn_t)pc_vtbl[0x10 / sizeof(void *)];
  use_filter = (*(void *const *)(pc + 0x28) == NULL) ? 1 : 0;

  if (n > pcap) {
    void **np = (void **)malloc(n * sizeof(void *));
    if (!np) return 0;
    proxies = np;
    pcap = n;
    pheap = 1;
  }

  prev_gid = *(const int32_t *)(bp + 0x118);
  bp[0x11d] = 1u; /* Defer per-proxy collideTV during batch add-to-world. */
  for (bi = n; bi > 0; bi--) {
    void *comp = batch[bi - 1u];
    if (bi >= 3u)
      __builtin_prefetch(batch[bi - 3u], 0, 1);
    if (sj_phys_should_be_in_world((const uint8_t *)comp)) {
      uint8_t *rb, *prx;
      g_orig_phys_add_to_world(comp);
      (*io_dadd)++;
      rb = *(uint8_t **)((uint8_t *)comp + 0x78);
      prx = rb ? *(uint8_t **)(rb + 0xc0) : NULL;
      if (prx && *(const int32_t *)(prx + 0x18) > prev_gid && n_new < pcap)
        proxies[n_new++] = prx;
    }
  }
  bp[0x11d] = old_def; /* Always restore immediately! */

  if (n_new > 0u && !g_opt_setparent_defer_r29) {
    const void *root0 = *(const void *const *)(bp + 0x08);
    const void *root1 = *(const void *const *)(bp + 0x68);
    nw = g_bt_mt_pool->num_threads;
    if (nw > SJ_BT_POOL_MAX_THREADS) nw = SJ_BT_POOL_MAX_THREADS;
    if (n_new >= 16u && nw >= 2) {
      SjBtBulkJob job;
      job.root0 = root0;
      job.root1 = root1;
      job.proxies = proxies;
      job.n_proxies = n_new;
      job.prev_gid = prev_gid;
      job.use_filter = use_filter;
      job.wbufs = g_bt_bulk_wbufs;
      sj_bt_pool_run(g_bt_mt_pool, sj_bt_bulk_collide_worker_r28, &job);
      for (w = 0; w < nw; w++) {
        SjBtBulkWorkerBuf *wb = &g_bt_bulk_wbufs[w];
        size_t j;
        for (j = 0u; j < wb->cnt; j++)
          add_pair_fn(pc, wb->p0[j], wb->p1[j]);
        for (j = 0u; j < wb->ovf_cnt; j++) {
          uint8_t *ovp = (uint8_t *)wb->ovf_proxies[j];
          sj_bt_bulk_serial_fallback_tree(root0, ovp, prev_gid, use_filter, pc, add_pair_fn);
          sj_bt_bulk_serial_fallback_tree(root1, ovp, INT32_MAX, use_filter, pc, add_pair_fn);
        }
      }
    } else {
      size_t j;
      for (j = 0u; j < n_new; j++) {
        uint8_t *prx = (uint8_t *)proxies[j];
        sj_bt_bulk_serial_fallback_tree(root0, prx, prev_gid, use_filter, pc, add_pair_fn);
        sj_bt_bulk_serial_fallback_tree(root1, prx, INT32_MAX, use_filter, pc, add_pair_fn);
      }
    }
    *(uint32_t *)(bp + 0xfc) += (uint32_t)n_new;
  }

  if (pheap) free(proxies);
  return 1;
}

/* =========================================================================
** Opt 73A (phys-mask-inplace-r30): In-place collision filter update for
** cPhysicsComponent::SetCollisionMask (0x129340), SetCollides (0x1293d0),
** and SetCollisionGroup (0x129450), eliminating RemoveFromWorld + AddToWorld
** O(N) pair teardown & btDbvt remove/reinsert churn.
** ========================================================================= */
SJ_OPT_API int sj_phys_mask_pair_matches_r30(int16_t g0, int16_t m0,
                                             int16_t g1, int16_t m1)
{
  return ((((uint16_t)g0 & (uint16_t)m1) != 0u) &&
          (((uint16_t)g1 & (uint16_t)m0) != 0u)) ? 1 : 0;
}

SJ_OPT_API int sj_phys_mask_inplace_plan_r30(int16_t old_grp, int16_t old_msk,
                                             int16_t new_grp, int16_t new_msk,
                                             int *out_bits_cleared,
                                             int *out_bits_added)
{
  uint16_t og = (uint16_t)old_grp, om = (uint16_t)old_msk;
  uint16_t ng = (uint16_t)new_grp, nm = (uint16_t)new_msk;
  int cleared = (((og & (uint16_t)~ng) != 0u) || ((om & (uint16_t)~nm) != 0u)) ? 1 : 0;
  int added   = (((ng & (uint16_t)~og) != 0u) || ((nm & (uint16_t)~om) != 0u)) ? 1 : 0;
  if (out_bits_cleared) *out_bits_cleared = cleared;
  if (out_bits_added)   *out_bits_added = added;
  return (cleared || added) ? 1 : 0;
}

static int sj_phys_update_proxy_inplace_r30(uint8_t *comp, uint8_t *body,
                                            uint8_t *proxy, int stays_in_world)
{
  typedef void *(*add_pair_fn_t)(void *, void *, void *);
  uint8_t *pw, *dw, *bp, *pc;
  void *disp;
  const uint8_t *leaf;
  int16_t old_grp, old_msk, new_grp, new_msk;
  int bits_cleared = 0, bits_added = 0;

  if (!g_opt_phys_mask_inplace_r30 || !stays_in_world ||
      !g_orig_bt_add_pair || !g_orig_bt_rem_pair)
    return 0;
  if (*(void *const *)(comp + 0x90) != NULL)
    return 0; /* mConstraint present -> stock path */
  if ((*(const int32_t *)(body + 0xe0) & 1) != 0)
    return 0; /* CF_STATIC_OBJECT -> stock path */

  pw = *(uint8_t **)(comp + 0x40);
  if (!pw) return 0;
  dw = *(uint8_t **)(pw + 0x30);
  if (!dw) return 0;
  bp = *(uint8_t **)(dw + 0x60);
  if (!bp || *(void **)bp != (void *)(g_opt_pie + DST_OFF_BT_DBVT_VTBL))
    return 0;
  pc = *(uint8_t **)(bp + 0xe0);
  if (!pc || *(void **)pc != (void *)(g_opt_pie + DST_OFF_BT_PAIRCACHE_VTBL))
    return 0;
  if (*(void *const *)(pc + 0x28) != NULL)
    return 0; /* custom m_overlapFilterCallback -> stock path */
  disp = *(void **)(dw + 0x28);
  if (!disp) return 0;
  leaf = *(const uint8_t *const *)(proxy + 0x40);
  if (!leaf) return 0;

  old_grp = *(const int16_t *)(proxy + 0x08);
  old_msk = *(const int16_t *)(proxy + 0x0a);
  new_grp = *(const int16_t *)(comp + 0xb0);
  new_msk = (int16_t)((uint16_t)(*(const int16_t *)(comp + 0xac)) &
                      (uint16_t)(*(const int16_t *)(comp + 0xae)));

  *(int16_t *)(proxy + 0x08) = new_grp;
  *(int16_t *)(proxy + 0x0a) = new_msk;

  if (!sj_phys_mask_inplace_plan_r30(old_grp, old_msk, new_grp, new_msk,
                                     &bits_cleared, &bits_added))
    return 1;

  if (bits_cleared) {
    int32_t sz = *(const int32_t *)(pc + 0x0c);
    if (sz > 0) {
      SjBtAdjIndex *adj = sj_bt_get_adj(pc, 1);
      if (!adj) {
        *(int16_t *)(proxy + 0x08) = old_grp;
        *(int16_t *)(proxy + 0x0a) = old_msk;
        return 0;
      }
      if (adj->tracked_count != sz)
        sj_bt_adj_rebuild(adj, pc);

      {
        BtBroadphasePair *pairs = *(BtBroadphasePair **)(pc + 0x18);
        void *rem_stack[256];
        void **rem_list = rem_stack;
        size_t rem_cnt = 0u, rem_cap = 256u, ri;
        int rem_heap = 0;
        int32_t idx = sj_bt_adj_head(adj, proxy);
        while (idx != -1) {
          void *p0 = pairs[idx].pProxy0;
          void *p1 = pairs[idx].pProxy1;
          uint8_t *other = (uint8_t *)((p0 == proxy) ? p1 : p0);
          if (other) {
            int16_t o_grp = *(const int16_t *)(other + 0x08);
            int16_t o_msk = *(const int16_t *)(other + 0x0a);
            if (!sj_phys_mask_pair_matches_r30(new_grp, new_msk, o_grp, o_msk)) {
              if (rem_cnt == rem_cap) {
                size_t ncap = rem_cap * 2u;
                void **nl = rem_heap
                    ? (void **)realloc(rem_list, ncap * sizeof(void *))
                    : (void **)malloc(ncap * sizeof(void *));
                if (!nl) {
                  if (rem_heap) free(rem_list);
                  *(int16_t *)(proxy + 0x08) = old_grp;
                  *(int16_t *)(proxy + 0x0a) = old_msk;
                  return 0;
                }
                if (!rem_heap)
                  memcpy(nl, rem_stack, rem_cnt * sizeof(void *));
                rem_list = nl;
                rem_cap = ncap;
                rem_heap = 1;
              }
              rem_list[rem_cnt++] = other;
            }
          }
          idx = sj_bt_adj_next(adj, idx, proxy);
        }
        if (rem_cnt > 0u) {
          int32_t *g_overlap = (int32_t *)(g_opt_pie + DST_OFF_BT_G_OVERLAP_CNT);
          for (ri = 0u; ri < rem_cnt; ri++) {
            int32_t prev_sz = *(const int32_t *)(pc + 0x0c);
            sj_bt_rem_pair_hook(pc, proxy, rem_list[ri], disp);
            if (*(const int32_t *)(pc + 0x0c) < prev_sz)
              *g_overlap -= 1;
          }
        }
        if (rem_heap) free(rem_list);
      }
    }
  }

  if (bits_added) {
    /* When m_deferedcollide (bp[0x11d]) != 0, calculateOverlappingPairs already
       collides all of m_sets[0] (stage < 2) against m_sets[0] and m_sets[1] in
       parallel on the next step (exact parity with Opt 3 createProxy). Only run
       eager collideTV when m_deferedcollide == 0, or against m_sets[1] if proxy
       was demoted to stage >= 2 (fixed tree). */
    int32_t stage = *(const int32_t *)(proxy + 0x58);
    int defer = (bp[0x11d] != 0u) ? 1 : 0;
    if (!defer || stage >= 2) {
      const void *roots[2];
      void *cand[512];
      int t_start = defer ? 1 : 0;
      int t;
      add_pair_fn_t add_fn = (add_pair_fn_t)(*(void *const *const *)pc)[0x10 / sizeof(void *)];
      roots[0] = *(const void *const *)(bp + 0x08);
      roots[1] = *(const void *const *)(bp + 0x68);
      for (t = t_start; t < 2; t++) {
        int r, k;
        if (!roots[t]) continue;
        r = sj_bt_dbvt_collide_tv_sse2_r28(
            (const uint8_t *)roots[t], proxy, leaf,
            (const float *)(leaf + 0x00), (const float *)(leaf + 0x10),
            INT32_MAX, 1, cand, 512);
        if (r >= 0) {
          for (k = 0; k < r; k++) {
            uint8_t *other = (uint8_t *)cand[k];
            int16_t o_grp = *(const int16_t *)(other + 0x08);
            int16_t o_msk = *(const int16_t *)(other + 0x0a);
            if (!sj_phys_mask_pair_matches_r30(old_grp, old_msk, o_grp, o_msk))
              (void)add_fn(pc, proxy, other);
          }
        } else {
          sj_bt_bulk_serial_fallback_tree(roots[t], proxy, INT32_MAX, 1, pc, add_fn);
        }
      }
    }
  }
  return 1;
}

static inline void sj_phys_apply_filter_change_r30(uint8_t *comp)
{
  typedef void (*phys_world_fn)(void *comp);
  uint8_t *body = *(uint8_t **)(comp + 0x78);
  uint8_t *proxy;
  uint8_t *ent;
  int stays;

  if (!body) return;
  proxy = *(uint8_t **)(body + 0xc0);
  if (!proxy) return;
  ent = *(uint8_t **)(comp + 0x18);
  stays = (ent &&
           (*(const uint16_t *)(comp + 0xa6) != 0u ||
            ent[0x1ac] == 0u ||
            comp[0xa5] != 0u) &&
           *(void *const *)(ent + 0x88) == NULL) ? 1 : 0;

  if (sj_phys_update_proxy_inplace_r30(comp, body, proxy, stays))
    return;

  ((phys_world_fn)(g_opt_pie + DST_OFF_PHYS_REM_FROM_WORLD))(comp);
  if (stays)
    ((phys_world_fn)(g_opt_pie + DST_OFF_PHYS_ADD_TO_WORLD))(comp);
}

static void sj_phys_set_collision_mask_hook_r30(void *comp_ptr, int16_t mask)
{
  uint8_t *comp = (uint8_t *)comp_ptr;
  if (*(const int16_t *)(comp + 0xac) == mask)
    return;
  *(uint16_t *)(comp + 0xb4) |= 0x4u;
  *(int16_t *)(comp + 0xac) = mask;
  sj_phys_apply_filter_change_r30(comp);
}

static void sj_phys_set_collides_mask_hook_r30(void *comp_ptr, int16_t mask)
{
  uint8_t *comp = (uint8_t *)comp_ptr;
  if (*(const int16_t *)(comp + 0xae) == mask)
    return;
  *(int16_t *)(comp + 0xae) = mask;
  sj_phys_apply_filter_change_r30(comp);
}

static void sj_phys_set_collision_group_hook_r30(void *comp_ptr, int16_t grp)
{
  uint8_t *comp = (uint8_t *)comp_ptr;
  if (*(const int16_t *)(comp + 0xb0) == grp)
    return;
  *(uint16_t *)(comp + 0xb4) |= 0x8u;
  *(int16_t *)(comp + 0xb0) = grp;
  sj_phys_apply_filter_change_r30(comp);
}

static int install_opt_phys_mask_inplace_r30(void)
{
  static const uint8_t p_mask[13] = {
    0xf3,0x0f,0x1e,0xfa, 0x66,0x39,0xb7,0xac,0x00,0x00,0x00, 0x74,0x73
  };
  static const uint8_t p_coll[13] = {
    0xf3,0x0f,0x1e,0xfa, 0x66,0x39,0xb7,0xae,0x00,0x00,0x00, 0x74,0x63
  };
  static const uint8_t p_grp[13] = {
    0xf3,0x0f,0x1e,0xfa, 0x66,0x39,0xb7,0xb0,0x00,0x00,0x00, 0x74,0x73
  };
  static const uint8_t endbr64[4] = { 0xf3,0x0f,0x1e,0xfa };
  int ok = 0;

  if (!opt_verify_bytes(DST_OFF_PHYS_ADD_TO_WORLD, endbr64, 4, "phys_add_world_73a") ||
      !opt_verify_bytes(DST_OFF_PHYS_REM_FROM_WORLD, endbr64, 4, "phys_rem_world_73a"))
    return 0;

  if (opt_install_dropin(DST_OFF_PHYS_SETMASK_FN, p_mask, sizeof(p_mask),
                         (void *)sj_phys_set_collision_mask_hook_r30, "phys_setmask_73a"))
    ok |= 1;
  if (opt_install_dropin(DST_OFF_PHYS_SETCOLLIDES_MASK_FN, p_coll, sizeof(p_coll),
                         (void *)sj_phys_set_collides_mask_hook_r30, "phys_setcoll_73a"))
    ok |= 2;
  if (opt_install_dropin(DST_OFF_PHYS_SETGROUP_FN, p_grp, sizeof(p_grp),
                         (void *)sj_phys_set_collision_group_hook_r30, "phys_setgrp_73a"))
    ok |= 4;
  return ok;
}

/* Opt 55C: Parallel btCollisionWorld::updateAabbs (0x3884d0). */
typedef struct SjBtAabbJob {
  void *const *objs;
  uint8_t *status;
  size_t n_objs;
  uint8_t force_update_inactive;
  float thresh;
  float max_diag_sq;
} SjBtAabbJob;

static void sj_bt_aabb_worker_fn(int tid, int nthreads, void *ctx)
{
  const SjBtAabbJob *job = (const SjBtAabbJob *)ctx;
  size_t n = job->n_objs;
  size_t start = (n * (size_t)tid) / (size_t)nthreads;
  size_t end   = (n * (size_t)(tid + 1)) / (size_t)nthreads;
  float thresh = job->thresh;
  float max_diag_sq = job->max_diag_sq;
  uint8_t w_flag40 = job->force_update_inactive;
  size_t k;

  for (k = start; k < end; k++) {
    uint8_t *co = (uint8_t *)job->objs[k];
    uint8_t *proxy = *(uint8_t **)(co + 0xc0);
    uint8_t *shape = *(uint8_t **)(co + 0xc8);
    if (!proxy || !shape ||
        (!g_opt_bullet_v4 && w_flag40 != 0 && *(const int *)(co + 0x100) == 2)) {
      job->status[k] = 2u;
      continue;
    }
    {
      uint8_t *leaf = *(uint8_t **)(proxy + 0x40);
      int stage = *(const int *)(proxy + 0x58);
      if (!leaf || stage == 2) {
        job->status[k] = 3u;
        continue;
      }
      {
        float mn[4], mx[4];
        sj_bt_compute_body_aabb_ex(co, shape, w_flag40, thresh, mn, mx);

        if ((*(const int *)(co + 0xe0) & 1) == 0) {
          float dx = mx[0] - mn[0], dy = mx[1] - mn[1], dz = mx[2] - mn[2];
          float diag_sq = dx * dx + dy * dy + dz * dz;
          if (!(diag_sq < max_diag_sq)) {
            job->status[k] = 4u;
            continue;
          }
        }
        if (sj_bt_aabb_contains_sse2((const float *)(leaf + 0x00),
                                     (const float *)(leaf + 0x10), mn, mx)) {
          memcpy(proxy + 0x1c, mn, 16);
          memcpy(proxy + 0x2c, mx, 16);
          job->status[k] = 1u;
        } else {
          job->status[k] = 5u;
        }
      }
    }
  }
}

static void sj_bt_update_aabbs_hook(void *world)
{
  uint8_t *w = (uint8_t *)world;
  int n, i;
  void **objs;
  uint8_t force_all;
  uint8_t *bp;
  size_t active_cnt = 0;
  uint64_t ab_t0 = __builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0) ? sj_prof_now_ns() : 0;

  if (!w) return;
  n = *(const int *)(w + 0x0c);
  if (n <= 0) return;

  bp = *(uint8_t **)(w + 0x60);
  if (!g_opt_bullet_mt_v3 || !g_bt_mt_pool || g_bt_mt_pool->num_threads < 2 ||
      !g_orig_bt_upd_single_aabb || !bp ||
      *(void **)bp != (void *)(g_opt_pie + DST_OFF_BT_DBVT_VTBL)) {
    g_orig_bt_update_aabbs(world);
    if (__builtin_expect(ab_t0 != 0, 0)) {
      g_prof_phys.aabb_calls++;
      g_prof_phys.ns_aabb += sj_prof_now_ns() - ab_t0;
    }
    return;
  }

  objs = *(void ***)(w + 0x18);
  force_all = w[0x70];

  if ((size_t)n > g_bt_aabb_cap) {
    size_t ncap = (size_t)n + 256u;
    void **no = (void **)realloc(g_bt_aabb_objs, ncap * sizeof(void *));
    uint8_t *ns = (uint8_t *)realloc(g_bt_aabb_status, ncap * sizeof(uint8_t));
    if (!no || !ns) {
      if (no) g_bt_aabb_objs = no;
      if (ns) g_bt_aabb_status = ns;
      g_orig_bt_update_aabbs(world);
      return;
    }
    g_bt_aabb_objs = no;
    g_bt_aabb_status = ns;
    g_bt_aabb_cap = ncap;
  }

  for (i = 0; i < n; i++) {
    uint8_t *co = (uint8_t *)objs[i];
    if (!force_all) {
      int st = *(const int *)(co + 0xec);
      if (st == 2 || st == 5)
        continue;
    }
    g_bt_aabb_objs[active_cnt++] = co;
  }

  if (active_cnt == 0)
    return;

  if (active_cnt < 128u) {
    size_t k;
    for (k = 0; k < active_cnt; k++)
      sj_bt_upd_single_aabb_hook(world, g_bt_aabb_objs[k]);
    if (__builtin_expect(ab_t0 != 0, 0)) {
      g_prof_phys.aabb_calls++;
      g_prof_phys.aabb_active += (uint32_t)active_cnt;
      g_prof_phys.ns_aabb += sj_prof_now_ns() - ab_t0;
    }
    return;
  }

  {
    SjBtAabbJob job;
    job.objs = g_bt_aabb_objs;
    job.status = g_bt_aabb_status;
    job.n_objs = active_cnt;
    job.force_update_inactive = w[0x40];
    job.thresh = *(const float *)(g_opt_pie + DST_OFF_BT_CONTACT_THRESH_F32);
    job.max_diag_sq = *(const float *)(g_opt_pie + DST_OFF_BT_MAX_DIAG_SQ_F32);
    sj_bt_pool_run(g_bt_mt_pool, sj_bt_aabb_worker_fn, &job);
  }

  {
    int cur_stage = *(const int *)(bp + 0xec);
    size_t k;
    for (k = 0; k < active_cnt; k++) {
      uint8_t *co = (uint8_t *)g_bt_aabb_objs[k];
      if (g_bt_aabb_status[k] == 1u) {
        uint8_t *proxy = *(uint8_t **)(co + 0xc0);
        int stage = *(const int *)(proxy + 0x58);
        *(uint32_t *)(bp + 0x104) += 1u;
        if (stage != cur_stage) {
          void *prev = *(void **)(proxy + 0x48);
          void *next = *(void **)(proxy + 0x50);
          void *head;
          if (prev) *(void **)((uint8_t *)prev + 0x50) = next;
          else      *(void **)(bp + 0xc8 + (size_t)stage * 8u) = next;
          if (next) *(void **)((uint8_t *)next + 0x48) = prev;
          head = *(void **)(bp + 0xc8 + (size_t)cur_stage * 8u);
          *(void **)(proxy + 0x48) = NULL;
          *(void **)(proxy + 0x50) = head;
          *(int *)(proxy + 0x58) = cur_stage;
          if (head) *(void **)((uint8_t *)head + 0x48) = proxy;
          *(void **)(bp + 0xc8 + (size_t)cur_stage * 8u) = proxy;
        }
      } else {
        if (__builtin_expect(ab_t0 != 0, 0)) {
          uint8_t st = g_bt_aabb_status[k];
          g_prof_phys.aabb_escaped++;
          if (st == 2u) g_prof_phys.aabb_esc_null++;
          else if (st == 3u) g_prof_phys.aabb_esc_st2++;
          else if (st == 4u) g_prof_phys.aabb_esc_diag++;
          else g_prof_phys.aabb_esc_oob++;
        }
        g_orig_bt_upd_single_aabb(world, co);
      }
    }
  }
  if (__builtin_expect(ab_t0 != 0, 0)) {
    g_prof_phys.aabb_calls++;
    g_prof_phys.aabb_active += (uint32_t)active_cnt;
    g_prof_phys.aabb_mt_fired++;
    g_prof_phys.ns_aabb += sj_prof_now_ns() - ab_t0;
  }
}

/* Opt 48B: cPhysicsWorld::Update substep cap installer (shares 0x1bfa00 hook with Opt 18). */
static int install_opt_bullet_substep_cap(int max_substeps)
{
  static const uint8_t p_cc_rem[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x53, 0x4c,0x8b,0x77,0x10
  };
  if (!g_bt_cc_rem_children_ok &&
      opt_verify_bytes(DST_OFF_BT_CC_REMOVE_CHILDREN, p_cc_rem, sizeof(p_cc_rem),
                       "bt_cc_rem_children")) {
    g_bt_cc_rem_children_ok = 1;
  }
  if (max_substeps <= 0)
    return 0;
  if (!ensure_phys_world_update_hooked())
    return 0;
  g_opt_bt_max_substeps = max_substeps;
  return 1;
}

