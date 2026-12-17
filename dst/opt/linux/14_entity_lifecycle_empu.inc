/* =========================================================================
** Opt 14: cSimulation::FixedUpdate 1-Sim-Tick / 60Hz-Frame Backlog Pacing
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjFixedUpdatePacer {
  void *last_sim;
  float backlog;
} SjFixedUpdatePacer;
#endif

#define SJ_FU_TICK_DT          0.03333333507180214f /* 1/30 s (0x43f4c4) */
#define SJ_FU_MAX_INCOMING_DT  0.13333334028720856f /* 4/30 s (0x448de8) */
#define SJ_FU_MAX_BACKLOG      0.2666666805744171f  /* 8/30 s max buffered */
#define SJ_FU_MAX_STEP_SCALED  0.033330f            /* strictly < TICK_DT -> <=1 Physics step */

typedef uint8_t (*sim_fixed_update_fn)(void *sim, float dt, uint8_t arg2);
static sim_fixed_update_fn g_orig_fixed_update = NULL;
static SjFixedUpdatePacer  g_fixed_update_pacer = { NULL, 0.0f };

SJ_OPT_API float sj_fixed_update_pace(SjFixedUpdatePacer *pacer, void *sim,
                                      float dt, float time_scale,
                                      float sim_acc, float static_acc,
                                      int paused_or_reset)
{
  float max_acc, max_scaled, avail_scaled, step;

  if (sim != pacer->last_sim) {
    pacer->last_sim = sim;
    pacer->backlog = 0.0f;
  }

  if (paused_or_reset || !(time_scale > 0.0f) || time_scale > 1.01f ||
      !(dt >= 0.0f && dt < 1e6f)) {
    pacer->backlog = 0.0f;
    return dt;
  }

  if (dt > SJ_FU_MAX_INCOMING_DT)
    dt = SJ_FU_MAX_INCOMING_DT;

  pacer->backlog += dt;
  if (pacer->backlog > SJ_FU_MAX_BACKLOG)
    pacer->backlog = SJ_FU_MAX_BACKLOG;

  max_acc = (sim_acc > static_acc) ? sim_acc : static_acc;
  max_scaled = (2.0f * SJ_FU_TICK_DT - 1e-4f) - max_acc;
  if (max_scaled > SJ_FU_MAX_STEP_SCALED)
    max_scaled = SJ_FU_MAX_STEP_SCALED;
  if (max_scaled < 0.0f)
    max_scaled = 0.0f;

  avail_scaled = pacer->backlog * time_scale;
  if (avail_scaled <= max_scaled) {
    step = pacer->backlog;
    pacer->backlog = 0.0f;
    return step;
  }

  step = max_scaled / time_scale;
  if (step >= pacer->backlog) {
    step = pacer->backlog;
    pacer->backlog = 0.0f;
  } else {
    pacer->backlog -= step;
  }
  return step;
}

static uint8_t sj_fixed_update_hook(void *sim, float dt, uint8_t arg2)
{
  const uint8_t *s = (const uint8_t *)sim;
  const uint8_t *nm = *(const uint8_t *const *)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  int paused_or_reset = (s[0x78] != 0 || s[0x79] != 0 || s[0x7a] != 0 ||
                         s[0x2b8] != 0 || (nm != NULL && nm[0x1a48] != 0));
  float time_scale = *(const float *)(s + 0x74);
  float sim_acc    = *(const float *)(s + 0x2a0);
  float static_acc = *(const float *)(s + 0x2a4);
  float paced_dt = sj_fixed_update_pace(&g_fixed_update_pacer, sim, dt,
                                        time_scale, sim_acc, static_acc,
                                        paused_or_reset);
  return g_orig_fixed_update(sim, paced_dt, arg2);
}

static int install_opt_fixed_update(void)
{
  /* 0x1a2b50: endbr64; push r15; mov r15d, esi (5B stolen) */
  static const uint8_t p_fu[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x89,0xf7,0x41,0x56,0x41,0x55,0x41,0x54,0x55
  };
  void *orig_fn = NULL;
  if (!opt_verify_bytes(DST_OFF_SIM_FIXED_UPDATE, p_fu, sizeof(p_fu), "fixed_update"))
    return 0;
  if (!opt_install_callorig(DST_OFF_SIM_FIXED_UPDATE, p_fu, 5,
                            (void *)sj_fixed_update_hook, &orig_fn,
                            "fixed_update"))
    return 0;
  g_orig_fixed_update = (sim_fixed_update_fn)orig_fn;
  return 1;
}

/* =========================================================================
** Mid-function JMP rel32 patch helper (used by Opts 15, 16, 17)
** ========================================================================= */

static int opt_patch_mid_jmp(uintptr_t site_rva, const uint8_t *expected,
                             size_t expected_len, const uint8_t *stub,
                             size_t nop_to_len, const char *name)
{
  uint8_t patch[16];
  uint8_t *site = (uint8_t *)(g_opt_pie + site_rva);
  intptr_t rel;
  int32_t rel32;
  size_t k;

  if (nop_to_len < 5 || nop_to_len > sizeof(patch) || nop_to_len > expected_len)
    return 0;
  rel = (intptr_t)(stub - (site + 5));
  if (rel < INT32_MIN || rel > INT32_MAX)
    return 0;
  rel32 = (int32_t)rel;
  patch[0] = 0xe9;
  memcpy(patch + 1, &rel32, sizeof(rel32));
  for (k = 5; k < nop_to_len; k++)
    patch[k] = 0x90;
  return opt_patch_code_bytes(site_rva, expected, expected_len,
                              patch, nop_to_len, name);
}

/* =========================================================================
** Opt 15: RakNet::ReplicaManager3::ReferenceInternal O(1) Fast-Path
** ========================================================================= */

static int install_opt_ref_internal(void)
{
  static const uint8_t p_entry[16] = {
    0xf3,0x0f,0x1e,0xfa,0x55,0x0f,0xb6,0xd2,0x53,0x48,0x89,0xfb,0x48,0x89,0xf7,0x48
  };
  static const uint8_t p_scan[16] = {
    0x8b,0x45,0x18,0x48,0x8b,0x4d,0x10,0x85,0xc0,0x74,0x35,0x8d,0x70,0xff,0x31,0xc0
  };
  uint8_t *stub;
  uintptr_t dst_not_found = g_opt_pie + DST_OFF_RM3_REF_NOT_FOUND;
  uintptr_t dst_scan_cont = g_opt_pie + DST_OFF_RM3_REF_SCAN_CONT;
  intptr_t rel_nf, rel_cont;
  int32_t r32_nf, r32_cont;

  if (!opt_verify_bytes(DST_OFF_RM3_REF_INTERNAL, p_entry, sizeof(p_entry), "rm3_ref_entry") ||
      !opt_verify_bytes(DST_OFF_RM3_REF_SCAN, p_scan, sizeof(p_scan), "rm3_ref_scan"))
    return 0;

  stub = opt_tramp_alloc(32);
  if (!stub) return 0;

  /* Stub (23 bytes):
       cmp qword ptr [rdi+0x48], 0   ; replica->replicaManager == NULL?
       je  0x30d950                  ; brand-new replica -> skip O(N) scan!
       mov eax, dword ptr [rbp+0x18] ; stolen 0x30d910
       mov rcx, qword ptr [rbp+0x10] ; stolen 0x30d913
       jmp 0x30d917                  ; continue stock scan */
  rel_nf   = (intptr_t)(dst_not_found - (uintptr_t)(stub + 11));
  rel_cont = (intptr_t)(dst_scan_cont - (uintptr_t)(stub + 23));
  if (rel_nf < INT32_MIN || rel_nf > INT32_MAX ||
      rel_cont < INT32_MIN || rel_cont > INT32_MAX)
    return 0;
  r32_nf   = (int32_t)rel_nf;
  r32_cont = (int32_t)rel_cont;

  memset(stub, 0x90, 32);
  stub[0] = 0x48; stub[1] = 0x83; stub[2] = 0x7f; stub[3] = 0x48; stub[4] = 0x00;
  stub[5] = 0x0f; stub[6] = 0x84;
  memcpy(stub + 7, &r32_nf, sizeof(r32_nf));
  stub[11] = 0x8b; stub[12] = 0x45; stub[13] = 0x18;
  stub[14] = 0x48; stub[15] = 0x8b; stub[16] = 0x4d; stub[17] = 0x10;
  stub[18] = 0xe9;
  memcpy(stub + 19, &r32_cont, sizeof(r32_cont));

  return opt_patch_mid_jmp(DST_OFF_RM3_REF_SCAN, p_scan, sizeof(p_scan),
                           stub, 7, "rm3_ref_scan");
}

/* =========================================================================
** Opt 16: cEntityManager mAwakeEntities O(1) Hash Index
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjAwakeSlot {
  uintptr_t key; /* 0 = empty, 1 = tombstone, else cEntity* */
  uint32_t idx;
  uint32_t pad;
} SjAwakeSlot;

typedef struct SjAwakeIndex {
  void *mgr;
  SjAwakeSlot *slots;
  uint32_t cap;
  uint32_t size;
  uint32_t used;
  size_t tracked_count;
} SjAwakeIndex;
#endif

static SjAwakeIndex g_awake_idx = { NULL, NULL, 0, 0, 0, 0 };

static inline uint32_t sj_awake_hash(uintptr_t k, uint32_t mask)
{
  uint64_t h = (uint64_t)k * 11400714819323198485ULL;
  h ^= h >> 32;
  return (uint32_t)h & mask;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API void sj_awake_idx_init(SjAwakeIndex *ai, void *mgr)
{
  memset(ai, 0, sizeof(*ai));
  ai->mgr = mgr;
}

SJ_OPT_API void sj_awake_idx_free(SjAwakeIndex *ai)
{
  free(ai->slots);
  memset(ai, 0, sizeof(*ai));
}
#endif

SJ_OPT_API void sj_awake_idx_clear(SjAwakeIndex *ai)
{
  if (ai->slots)
    memset(ai->slots, 0, (size_t)ai->cap * sizeof(SjAwakeSlot));
  ai->size = 0;
  ai->used = 0;
  ai->tracked_count = 0;
}

static void sj_awake_idx_rehash(SjAwakeIndex *ai, uint32_t min_cap)
{
  uint32_t cap = g_opt_empu_v5 ? 1024u : 256u;
  SjAwakeSlot *ns;
  uint32_t mask, i;

  while (cap < min_cap && cap < (1u << 26)) cap <<= 1;
  ns = (SjAwakeSlot *)calloc(cap, sizeof(SjAwakeSlot));
  if (!ns) return;

  mask = cap - 1u;
  if (ai->slots) {
    for (i = 0; i < ai->cap; i++) {
      uintptr_t k = ai->slots[i].key;
      if (k > 1u) {
        uint32_t pos = sj_awake_hash(k, mask);
        while (ns[pos].key != 0) pos = (pos + 1u) & mask;
        ns[pos].key = k;
        ns[pos].idx = ai->slots[i].idx;
      }
    }
    free(ai->slots);
  }
  ai->slots = ns;
  ai->cap = cap;
  ai->used = ai->size;
}

static void sj_awake_map_set(SjAwakeIndex *ai, void *ent, uint32_t idx)
{
  uintptr_t k = (uintptr_t)ent;
  uint32_t mask, pos;
  SjAwakeSlot *first_tomb = NULL;

  if (k <= 1u) return;
  if (!ai->slots || (uint64_t)(ai->used + 1u) * 10ULL >= (uint64_t)ai->cap * 7ULL) {
    sj_awake_idx_rehash(ai, ai->size * 2u + 256u);
    if (!ai->slots) return;
  }

  mask = ai->cap - 1u;
  pos = sj_awake_hash(k, mask);
  for (;;) {
    SjAwakeSlot *s = &ai->slots[pos];
    if (s->key == k) {
      s->idx = idx;
      return;
    }
    if (s->key == 1u) {
      if (!first_tomb) first_tomb = s;
    } else if (s->key == 0) {
      if (first_tomb) {
        first_tomb->key = k;
        first_tomb->idx = idx;
        ai->size++;
      } else {
        s->key = k;
        s->idx = idx;
        ai->size++;
        ai->used++;
      }
      return;
    }
    pos = (pos + 1u) & mask;
  }
}

static int sj_awake_map_find(const SjAwakeIndex *ai, void *ent,
                             uint32_t *out_idx, uint32_t *out_pos)
{
  uintptr_t k = (uintptr_t)ent;
  uint32_t mask, pos;

  if (!ai->slots || ai->size == 0 || k <= 1u)
    return 0;
  mask = ai->cap - 1u;
  pos = sj_awake_hash(k, mask);
  for (;;) {
    uintptr_t sk = ai->slots[pos].key;
    if (sk == k) {
      if (out_idx) *out_idx = ai->slots[pos].idx;
      if (out_pos) *out_pos = pos;
      return 1;
    }
    if (sk == 0) return 0;
    pos = (pos + 1u) & mask;
  }
}

SJ_OPT_API void sj_awake_idx_rebuild(SjAwakeIndex *ai, void *const *begin,
                                     size_t len)
{
  size_t i;
  if (len > 0 && (!ai->slots || (uint64_t)len * 10ULL >= (uint64_t)ai->cap * 6ULL)) {
    uint32_t want = (uint32_t)(len * 2u + 256u);
    free(ai->slots);
    ai->slots = NULL;
    ai->cap = 0;
    ai->size = 0;
    ai->used = 0;
    sj_awake_idx_rehash(ai, want);
  } else {
    sj_awake_idx_clear(ai);
  }
  if (!ai->slots) {
    ai->tracked_count = 0;
    return;
  }
  for (i = 0; i < len; i++) {
    sj_awake_map_set(ai, begin[i], (uint32_t)i);
  }
  ai->tracked_count = len;
}

SJ_OPT_API int sj_awake_idx_remove(SjAwakeIndex *ai, void **vec_begin,
                                   void ***vec_end_ptr, void *ent)
{
  void **vec_end = *vec_end_ptr;
  size_t len = (vec_end > vec_begin) ? (size_t)(vec_end - vec_begin) : 0;
  uint32_t idx = 0, pos = 0;

  if (len == 0) {
    if (ai->tracked_count != 0) sj_awake_idx_clear(ai);
    return 0;
  }
  if (ai->tracked_count != len)
    sj_awake_idx_rebuild(ai, (void *const *)vec_begin, len);

  if (!ai->slots) {
    /* OOM fallback: linear scan + swap-pop */
    size_t i;
    for (i = 0; i < len; i++) {
      if (vec_begin[i] == ent) {
        vec_begin[i] = vec_begin[len - 1];
        *vec_end_ptr = vec_end - 1;
        return 1;
      }
    }
    return 0;
  }

  if (!sj_awake_map_find(ai, ent, &idx, &pos))
    return 0;

  if ((size_t)idx >= len || vec_begin[idx] != ent) {
    sj_awake_idx_rebuild(ai, (void *const *)vec_begin, len);
    if (!sj_awake_map_find(ai, ent, &idx, &pos) ||
        (size_t)idx >= len || vec_begin[idx] != ent)
      return 0;
  }

  ai->slots[pos].key = 1u;
  ai->slots[pos].idx = 0u;
  ai->size--;

  size_t last_idx = len - 1;
  void *moved = vec_begin[last_idx];
  vec_begin[idx] = moved;
  *vec_end_ptr = vec_end - 1;

  if ((size_t)idx != last_idx && moved != ent)
    sj_awake_map_set(ai, moved, idx);

  ai->tracked_count = last_idx;
  return 1;
}

SJ_OPT_API int sj_awake_idx_contains(const SjAwakeIndex *ai,
                                     void *const *vec_begin,
                                     size_t len, void *ent)
{
  uint32_t idx = 0;
  if (len == 0) return 0;
  if (!ai->slots || ai->tracked_count != len) {
    size_t i;
    for (i = 0; i < len; i++) {
      if (vec_begin[i] == ent) return 1;
    }
    return 0;
  }
  if (!sj_awake_map_find(ai, ent, &idx, NULL))
    return 0;
  return ((size_t)idx < len && vec_begin[idx] == ent) ? 1 : 0;
}

SJ_OPT_API void sj_awake_idx_record_add(SjAwakeIndex *ai, void *ent,
                                        uint32_t new_idx)
{
  sj_awake_map_set(ai, ent, new_idx);
  ai->tracked_count = (size_t)new_idx + 1u;
}

static void sj_awake_on_em_destroy(void *mgr)
{
  if (g_awake_idx.mgr == mgr) {
    sj_awake_idx_clear(&g_awake_idx);
    g_awake_idx.mgr = NULL;
  }
}

static void sj_awake_on_em_clear(void *mgr)
{
  if (g_awake_idx.mgr == mgr)
    sj_awake_idx_clear(&g_awake_idx);
}

static int sj_awake_remove_hook(void *mgr, void *ent)
{
  uint8_t *m = (uint8_t *)mgr;
  void **begin = *(void ***)(m + 0xf8);
  void ***end_ptr = (void ***)(m + 0x100);
  if (g_awake_idx.mgr != mgr) {
    sj_awake_idx_clear(&g_awake_idx);
    g_awake_idx.mgr = mgr;
  }
  return sj_awake_idx_remove(&g_awake_idx, begin, end_ptr, ent);
}

static int sj_awake_add_hook(void *mgr, void *ent)
{
  typedef void (*vec_realloc_ins_fn)(void *vec, void **pos, void **val_ptr);
  uint8_t *m = (uint8_t *)mgr;
  void **begin = *(void ***)(m + 0xf8);
  void **end   = *(void ***)(m + 0x100);
  void **cap   = *(void ***)(m + 0x108);
  size_t len = (end > begin) ? (size_t)(end - begin) : 0;

  if (g_awake_idx.mgr != mgr) {
    sj_awake_idx_clear(&g_awake_idx);
    g_awake_idx.mgr = mgr;
  }
  if (g_awake_idx.tracked_count != len)
    sj_awake_idx_rebuild(&g_awake_idx, (void *const *)begin, len);

  if (sj_awake_idx_contains(&g_awake_idx, (void *const *)begin, len, ent))
    return 0;

  if (end != cap) {
    *end = ent;
    *(void ***)(m + 0x100) = end + 1;
  } else {
    void *tmp = ent;
    ((vec_realloc_ins_fn)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_REALLOC))(
        (void *)(m + 0xf8), end, &tmp);
  }
  sj_awake_idx_record_add(&g_awake_idx, ent, (uint32_t)len);
  return 1;
}

static int install_opt_awake_index(void)
{
  static const uint8_t p_ss[16] = {
    0xf3,0x0f,0x1e,0xfa,0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x48,0x89,0xfd,0x48,0x89
  };
  static const uint8_t p_sleep_scan[16] = {
    0x48,0x85,0xd2,0x0f,0x8f,0xdf,0x01,0x00,0x00,0x0f,0x1f,0x00,0x48,0x83,0xf9,0x02
  };
  static const uint8_t p_wake_scan[16] = {
    0x48,0x85,0xd2,0x0f,0x8f,0x03,0x01,0x00,0x00,0x0f,0x1f,0x80,0x00,0x00,0x00,0x00
  };
  static const uint8_t p_flush_scan[16] = {
    0x49,0x8b,0xb6,0x00,0x01,0x00,0x00,0x49,0x8b,0x86,0xf8,0x00,0x00,0x00,0x48,0x89
  };
  static const uint8_t p_clear[12] = {
    0xf3,0x0f,0x1e,0xfa,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54
  };
  uint8_t *st_sleep, *st_wake, *st_flush;
  uintptr_t fn_rem = (uintptr_t)sj_awake_remove_hook;
  uintptr_t fn_add = (uintptr_t)sj_awake_add_hook;
  intptr_t rel;
  int32_t r32;

  if (!opt_verify_bytes(DST_OFF_EM_SET_SLEEPING, p_ss, sizeof(p_ss), "em_set_sleeping") ||
      !opt_verify_bytes(DST_OFF_EM_SLEEP_SCAN, p_sleep_scan, sizeof(p_sleep_scan), "em_sleep_scan") ||
      !opt_verify_bytes(DST_OFF_EM_WAKE_SCAN, p_wake_scan, sizeof(p_wake_scan), "em_wake_scan") ||
      !opt_verify_bytes(DST_OFF_EM_FLUSH_AWAKE_SCAN, p_flush_scan, sizeof(p_flush_scan), "em_flush_awake") ||
      (!g_em_clear_hooked &&
       !opt_verify_bytes(DST_OFF_EM_CLEAR, p_clear, sizeof(p_clear), "em_clear")))
    return 0;
  if (!g_em_dtor_hooked &&
      (!opt_verify_vtable_slot(DST_OFF_EM_VTBL + 0x00, DST_OFF_EM_DTOR, "em_dtor") ||
       !opt_verify_vtable_slot(DST_OFF_EM_VTBL + 0x08, DST_OFF_EM_DEL_DTOR, "em_del_dtor")))
    return 0;

  st_sleep = opt_tramp_alloc(48);
  st_wake  = opt_tramp_alloc(48);
  st_flush = opt_tramp_alloc(32);
  if (!st_sleep || !st_wake || !st_flush)
    return 0;

  /* Sleep stub (38 bytes):
       mov rdi, rbp; mov rsi, [rsp+8]; movabs rax, sj_awake_remove_hook; call rax;
       mov rdi, [rsp+8]; test eax, eax; jnz 0x1bb24d; jmp 0x1bb50a */
  memset(st_sleep, 0x90, 48);
  st_sleep[0] = 0x48; st_sleep[1] = 0x89; st_sleep[2] = 0xef;
  st_sleep[3] = 0x48; st_sleep[4] = 0x8b; st_sleep[5] = 0x74; st_sleep[6] = 0x24; st_sleep[7] = 0x08;
  st_sleep[8] = 0x48; st_sleep[9] = 0xb8;
  memcpy(st_sleep + 10, &fn_rem, sizeof(fn_rem));
  st_sleep[18] = 0xff; st_sleep[19] = 0xd0;
  st_sleep[20] = 0x48; st_sleep[21] = 0x8b; st_sleep[22] = 0x7c; st_sleep[23] = 0x24; st_sleep[24] = 0x08;
  st_sleep[25] = 0x85; st_sleep[26] = 0xc0;
  st_sleep[27] = 0x0f; st_sleep[28] = 0x85;
  rel = (intptr_t)((g_opt_pie + DST_OFF_EM_SLEEP_REMOVED) - (uintptr_t)(st_sleep + 33));
  if (rel < INT32_MIN || rel > INT32_MAX) return 0;
  r32 = (int32_t)rel;
  memcpy(st_sleep + 29, &r32, sizeof(r32));
  st_sleep[33] = 0xe9;
  rel = (intptr_t)((g_opt_pie + DST_OFF_EM_SLEEP_DONE) - (uintptr_t)(st_sleep + 38));
  if (rel < INT32_MIN || rel > INT32_MAX) return 0;
  r32 = (int32_t)rel;
  memcpy(st_sleep + 34, &r32, sizeof(r32));

  /* Wake stub (38 bytes):
       mov rdi, rbp; mov rsi, [rsp+8]; movabs rax, sj_awake_add_hook; call rax;
       mov rdi, [rsp+8]; test eax, eax; jnz 0x1bb440; jmp 0x1bb50a */
  memset(st_wake, 0x90, 48);
  st_wake[0] = 0x48; st_wake[1] = 0x89; st_wake[2] = 0xef;
  st_wake[3] = 0x48; st_wake[4] = 0x8b; st_wake[5] = 0x74; st_wake[6] = 0x24; st_wake[7] = 0x08;
  st_wake[8] = 0x48; st_wake[9] = 0xb8;
  memcpy(st_wake + 10, &fn_add, sizeof(fn_add));
  st_wake[18] = 0xff; st_wake[19] = 0xd0;
  st_wake[20] = 0x48; st_wake[21] = 0x8b; st_wake[22] = 0x7c; st_wake[23] = 0x24; st_wake[24] = 0x08;
  st_wake[25] = 0x85; st_wake[26] = 0xc0;
  st_wake[27] = 0x0f; st_wake[28] = 0x85;
  rel = (intptr_t)((g_opt_pie + DST_OFF_EM_WAKE_ADDED) - (uintptr_t)(st_wake + 33));
  if (rel < INT32_MIN || rel > INT32_MAX) return 0;
  r32 = (int32_t)rel;
  memcpy(st_wake + 29, &r32, sizeof(r32));
  st_wake[33] = 0xe9;
  rel = (intptr_t)((g_opt_pie + DST_OFF_EM_SLEEP_DONE) - (uintptr_t)(st_wake + 38));
  if (rel < INT32_MIN || rel > INT32_MAX) return 0;
  r32 = (int32_t)rel;
  memcpy(st_wake + 34, &r32, sizeof(r32));

  /* FlushPendingEntities awake-removal stub (23 bytes):
       mov rdi, r14; mov rsi, rbx; movabs rax, sj_awake_remove_hook; call rax;
       jmp 0x1b9b54 */
  memset(st_flush, 0x90, 32);
  st_flush[0] = 0x4c; st_flush[1] = 0x89; st_flush[2] = 0xf7;
  st_flush[3] = 0x48; st_flush[4] = 0x89; st_flush[5] = 0xde;
  st_flush[6] = 0x48; st_flush[7] = 0xb8;
  memcpy(st_flush + 8, &fn_rem, sizeof(fn_rem));
  st_flush[16] = 0xff; st_flush[17] = 0xd0;
  st_flush[18] = 0xe9;
  rel = (intptr_t)((g_opt_pie + DST_OFF_EM_FLUSH_AWAKE_DONE) - (uintptr_t)(st_flush + 23));
  if (rel < INT32_MIN || rel > INT32_MAX) return 0;
  r32 = (int32_t)rel;
  memcpy(st_flush + 19, &r32, sizeof(r32));

  if (!ensure_em_dtor_hooked() ||
      !ensure_em_clear_hooked() ||
      !opt_patch_mid_jmp(DST_OFF_EM_SLEEP_SCAN, p_sleep_scan, sizeof(p_sleep_scan), st_sleep, 9, "em_sleep_scan") ||
      !opt_patch_mid_jmp(DST_OFF_EM_WAKE_SCAN, p_wake_scan, sizeof(p_wake_scan), st_wake, 9, "em_wake_scan") ||
      !opt_patch_mid_jmp(DST_OFF_EM_FLUSH_AWAKE_SCAN, p_flush_scan, sizeof(p_flush_scan), st_flush, 7, "em_flush_awake"))
    return 0;

  return 1;
}

/* =========================================================================
** Opt 46B/46C: Fast cEntity::PostFlush (0x1a9d90), O(1) Component
**              RemoveFromAwakeList (0x1b3340) + AddToAwakeList (0x1b5870),
**              & Batched Phase D Pending-Removal Compaction (0x1b9a93)
** ========================================================================= */

SJ_OPT_API void sj_ent_post_flush_fast(void *ent, void *noop_fn)
{
  typedef void (*comp_pf_fn)(void *comp);
  uint8_t *e = (uint8_t *)ent;
  void **it = *(void ***)(e + 0xd0);
  void **end = *(void ***)(e + 0xd8);
  while (it < end) {
    void *comp = *it++;
    void *fn;
    if (it < end) {
      __builtin_prefetch(*it, 0, 1);
      if (it + 1 < end)
        __builtin_prefetch(*(it + 1), 0, 1);
    }
    fn = (*(void *const *const *)comp)[9];
    if (fn != noop_fn) {
      ((comp_pf_fn)fn)(comp);
      end = *(void ***)(e + 0xd8);
    }
  }
  e[0x1aa] = 1u;
}

static void sj_ent_post_flush_hook(void *ent)
{
  if (__builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0)) {
    uint64_t t0 = sj_prof_now_ns();
    g_prof_empu.n_postflush++;
    sj_ent_post_flush_fast(ent, (void *)(g_opt_pie + DST_OFF_COMP_NOOP_POSTFLUSH));
    g_prof_empu.ns_postflush += sj_prof_now_ns() - t0;
    return;
  }
  sj_ent_post_flush_fast(ent, (void *)(g_opt_pie + DST_OFF_COMP_NOOP_POSTFLUSH));
}

/* Opt 46C Part 1: Per-component-pool O(1) hash index for mAwakeList vectors. */
#define SJ_COMP_AWAKE_MAX_POOLS 64u

typedef struct SjCompAwakePool {
  void *vec;
  SjAwakeIndex idx;
} SjCompAwakePool;

static SjCompAwakePool g_comp_awake_pools[SJ_COMP_AWAKE_MAX_POOLS];
static uint32_t        g_comp_awake_pool_cnt = 0;

/* Opt 57A: 128-slot direct-mapped open-addressing pointer hash table replacing
   the O(64) linear scan in sj_comp_awake_get_index (~8,700 calls on F#35). */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_COMP_AWAKE_HT_SIZE 128u
#define SJ_COMP_AWAKE_HT_MASK (SJ_COMP_AWAKE_HT_SIZE - 1u)

typedef struct SjCompAwakeHtSlot {
  void    *vec;
  uint32_t pool_idx_plus1;
  uint32_t pad;
} SjCompAwakeHtSlot;
#endif

static SjCompAwakeHtSlot g_comp_awake_ht[SJ_COMP_AWAKE_HT_SIZE];

static inline uint32_t sj_comp_awake_ptr_hash(const void *vec)
{
  uintptr_t x = (uintptr_t)vec;
  x ^= x >> 16;
  x *= 0x45d9f3bu;
  return (uint32_t)((x >> 4) ^ (x >> 12)) & SJ_COMP_AWAKE_HT_MASK;
}

SJ_OPT_API uint32_t sj_comp_awake_ht_lookup(const SjCompAwakeHtSlot *ht,
                                            const void *vec)
{
  uint32_t pos;
  uint32_t probe;
  if (!ht || !vec)
    return 0u;
  pos = sj_comp_awake_ptr_hash(vec);
  for (probe = 0u; probe < SJ_COMP_AWAKE_HT_SIZE; probe++) {
    uint32_t idx = (pos + probe) & SJ_COMP_AWAKE_HT_MASK;
    if (ht[idx].vec == vec)
      return ht[idx].pool_idx_plus1;
    if (ht[idx].vec == NULL)
      return 0u;
  }
  return 0u;
}

SJ_OPT_API void sj_comp_awake_ht_insert(SjCompAwakeHtSlot *ht, void *vec,
                                        uint32_t pool_idx)
{
  uint32_t pos;
  uint32_t probe;
  if (!ht || !vec)
    return;
  pos = sj_comp_awake_ptr_hash(vec);
  for (probe = 0u; probe < SJ_COMP_AWAKE_HT_SIZE; probe++) {
    uint32_t idx = (pos + probe) & SJ_COMP_AWAKE_HT_MASK;
    if (ht[idx].vec == NULL || ht[idx].vec == vec) {
      ht[idx].vec = vec;
      ht[idx].pool_idx_plus1 = pool_idx + 1u;
      return;
    }
  }
}

typedef void (*comp_awake_fn)(void *mgr, void *comp);
static comp_awake_fn g_orig_comp_add_awake = NULL;

/* Opt 59B-3: 16-slot direct-mapped (mgr, comp_vtbl) -> (awake_vec, ai) cache
   so newly spawned components (comp->mAwakeVec == NULL) bind in O(1) without
   calling stock 0x1b5870's virtual GetTypeID + binary search! */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_COMP_VTBL_CACHE_SIZE 16u

typedef struct SjCompVtblAwakeSlot {
  const void   *mgr;
  const void   *vtbl;
  void         *vec;
  SjAwakeIndex *ai;
} SjCompVtblAwakeSlot;
#endif

static SjCompVtblAwakeSlot g_comp_vtbl_awake[SJ_COMP_VTBL_CACHE_SIZE];

static inline uint32_t sj_comp_vtbl_cache_hash(const void *mgr, const void *vtbl)
{
  uintptr_t x = ((uintptr_t)vtbl >> 3) ^ ((uintptr_t)mgr >> 6);
  x ^= x >> 8;
  return (uint32_t)x & (SJ_COMP_VTBL_CACHE_SIZE - 1u);
}

SJ_OPT_API const SjCompVtblAwakeSlot *sj_comp_vtbl_awake_lookup(
    const SjCompVtblAwakeSlot *slots, const void *mgr, const void *vtbl)
{
  uint32_t h;
  const SjCompVtblAwakeSlot *s;
  if (!slots || !mgr || !vtbl)
    return NULL;
  h = sj_comp_vtbl_cache_hash(mgr, vtbl);
  s = &slots[h];
  if (s->mgr == mgr && s->vtbl == vtbl && s->vec != NULL)
    return s;
  s = &slots[(h + 1u) & (SJ_COMP_VTBL_CACHE_SIZE - 1u)];
  if (s->mgr == mgr && s->vtbl == vtbl && s->vec != NULL)
    return s;
  return NULL;
}

SJ_OPT_API void sj_comp_vtbl_awake_insert(SjCompVtblAwakeSlot *slots,
                                          const void *mgr, const void *vtbl,
                                          void *vec, SjAwakeIndex *ai)
{
  uint32_t h, h2;
  if (!slots || !mgr || !vtbl || !vec)
    return;
  h = sj_comp_vtbl_cache_hash(mgr, vtbl);
  h2 = (h + 1u) & (SJ_COMP_VTBL_CACHE_SIZE - 1u);
  if (slots[h].vec == NULL ||
      (slots[h].mgr == mgr && slots[h].vtbl == vtbl)) {
    slots[h].mgr = mgr;
    slots[h].vtbl = vtbl;
    slots[h].vec = vec;
    slots[h].ai = ai;
  } else if (slots[h2].vec == NULL ||
             (slots[h2].mgr == mgr && slots[h2].vtbl == vtbl)) {
    slots[h2].mgr = mgr;
    slots[h2].vtbl = vtbl;
    slots[h2].vec = vec;
    slots[h2].ai = ai;
  } else {
    slots[h].mgr = mgr;
    slots[h].vtbl = vtbl;
    slots[h].vec = vec;
    slots[h].ai = ai;
  }
}

static void sj_comp_awake_clear_all(void)
{
  uint32_t i;
  for (i = 0; i < g_comp_awake_pool_cnt; i++) {
    sj_awake_idx_clear(&g_comp_awake_pools[i].idx);
    g_comp_awake_pools[i].vec = NULL;
  }
  g_comp_awake_pool_cnt = 0;
  memset(g_comp_awake_ht, 0, sizeof(g_comp_awake_ht));
  memset(g_comp_vtbl_awake, 0, sizeof(g_comp_vtbl_awake));
}

static SjAwakeIndex *sj_comp_awake_get_index(void *vec)
{
  if (g_opt_empu_v3) {
    uint32_t hit = sj_comp_awake_ht_lookup(g_comp_awake_ht, vec);
    if (hit != 0u)
      return &g_comp_awake_pools[hit - 1u].idx;
    if (g_comp_awake_pool_cnt < SJ_COMP_AWAKE_MAX_POOLS) {
      uint32_t pidx = g_comp_awake_pool_cnt++;
      SjCompAwakePool *p = &g_comp_awake_pools[pidx];
      p->vec = vec;
      if (!p->idx.slots) {
        memset(&p->idx, 0, sizeof(p->idx));
        p->idx.mgr = vec;
      } else {
        sj_awake_idx_clear(&p->idx);
        p->idx.mgr = vec;
      }
      sj_comp_awake_ht_insert(g_comp_awake_ht, vec, pidx);
      return &p->idx;
    }
    return NULL;
  }
  {
    uint32_t i;
    for (i = 0; i < g_comp_awake_pool_cnt; i++) {
      if (g_comp_awake_pools[i].vec == vec)
        return &g_comp_awake_pools[i].idx;
    }
    if (g_comp_awake_pool_cnt < SJ_COMP_AWAKE_MAX_POOLS) {
      uint32_t pidx = g_comp_awake_pool_cnt++;
      SjCompAwakePool *p = &g_comp_awake_pools[pidx];
      p->vec = vec;
      if (!p->idx.slots) {
        memset(&p->idx, 0, sizeof(p->idx));
        p->idx.mgr = vec;
      } else {
        sj_awake_idx_clear(&p->idx);
        p->idx.mgr = vec;
      }
      sj_comp_awake_ht_insert(g_comp_awake_ht, vec, pidx);
      return &p->idx;
    }
  }
  return NULL;
}

__attribute__((visibility("hidden"), used, noinline))
void sj_comp_remove_from_awake_hook(void *mgr, void *comp_ptr);
__attribute__((visibility("hidden"), used, noinline))
void sj_comp_remove_from_awake_hook(void *mgr, void *comp_ptr)
{
  uint8_t *comp = (uint8_t *)comp_ptr;
  uint8_t *vec;
  void **begin;
  void ***end_ptr;
  SjAwakeIndex *ai;
  (void)mgr;

  if (!comp || comp[0x08] == 0)
    return;
  vec = *(uint8_t **)(comp + 0x10);
  if (!vec) {
    comp[0x08] = 0;
    return;
  }
  begin   = *(void ***)(vec + 0x00);
  end_ptr = (void ***)(vec + 0x08);
  ai = sj_comp_awake_get_index(vec);
  if (ai) {
    sj_awake_idx_remove(ai, begin, end_ptr, comp_ptr);
  } else {
    void **end = *end_ptr;
    void **p;
    for (p = begin; p < end; p++) {
      if (*p == comp_ptr) {
        *p = *(end - 1);
        *end_ptr = end - 1;
        break;
      }
    }
  }
  comp[0x08] = 0;
}

/* Stock 0x1b3340 is a pure leaf function; Build 765779 callers (e.g. 0x1bb270)
   use GCC IPA-RA keeping r8/r9/r10/r11/rdx/xmm0-7 live across `call 0x1b3340`.
   Preserve all of them around the C hook. */
__attribute__((naked))
static void sj_comp_remove_from_awake_tramp(void)
{
  __asm__ volatile(
    "endbr64\n\t"
    "push %%rdx\n\t"
    "push %%r8\n\t"
    "push %%r9\n\t"
    "push %%r10\n\t"
    "push %%r11\n\t"
    "sub $0x80, %%rsp\n\t"
    "movdqu %%xmm0, 0x00(%%rsp)\n\t"
    "movdqu %%xmm1, 0x10(%%rsp)\n\t"
    "movdqu %%xmm2, 0x20(%%rsp)\n\t"
    "movdqu %%xmm3, 0x30(%%rsp)\n\t"
    "movdqu %%xmm4, 0x40(%%rsp)\n\t"
    "movdqu %%xmm5, 0x50(%%rsp)\n\t"
    "movdqu %%xmm6, 0x60(%%rsp)\n\t"
    "movdqu %%xmm7, 0x70(%%rsp)\n\t"
    "call sj_comp_remove_from_awake_hook\n\t"
    "movdqu 0x00(%%rsp), %%xmm0\n\t"
    "movdqu 0x10(%%rsp), %%xmm1\n\t"
    "movdqu 0x20(%%rsp), %%xmm2\n\t"
    "movdqu 0x30(%%rsp), %%xmm3\n\t"
    "movdqu 0x40(%%rsp), %%xmm4\n\t"
    "movdqu 0x50(%%rsp), %%xmm5\n\t"
    "movdqu 0x60(%%rsp), %%xmm6\n\t"
    "movdqu 0x70(%%rsp), %%xmm7\n\t"
    "add $0x80, %%rsp\n\t"
    "pop %%r11\n\t"
    "pop %%r10\n\t"
    "pop %%r9\n\t"
    "pop %%r8\n\t"
    "pop %%rdx\n\t"
    "ret\n\t"
    ::: "memory"
  );
}

SJ_OPT_API int sj_empu_should_defer_add_awake_r30(int in_flush_phase_a,
                                                  int phase_b_batch_ok,
                                                  uint8_t ent_flushed_1aa)
{
  return (in_flush_phase_a != 0 && phase_b_batch_ok != 0 && ent_flushed_1aa == 0u) ? 1 : 0;
}

static void sj_comp_add_to_awake_hook(void *mgr, void *comp_ptr)
{
  uint8_t *comp = (uint8_t *)comp_ptr;
  uint64_t pt0 = __builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0) ? sj_prof_now_ns() : 0;
  if (!comp || comp[0x08] != 0)
    return;
  /* Opt 73C-2: During FlushPendingEntities Phase A (mgr[0x220]==0), defer
     per-component AddToAwakeList for newly spawned entities (ent[0x1aa]==0)
     so Phase B sj_em_phase_b_batch_awake appends all components in one pass! */
  if (g_opt_empu_emwu_r30 && g_flush_wake_batch != NULL && mgr) {
    const uint8_t *ent = *(const uint8_t *const *)(comp + 0x18);
    if (ent && sj_empu_should_defer_add_awake_r30(
            ((const uint8_t *)mgr)[0x220] == 0u ? 1 : 0,
            g_opt_empu_v6_phase_b_ok,
            ent[0x1aa]))
      return;
  }
  if (__builtin_expect(pt0 != 0, 0)) g_prof_empu.n_add_awake++;
  /* Opt 57A + Opt 59B-3: Direct fast-append both when comp->mAwakeVec (+0x10)
     is already bound AND when newly spawned (NULL) via (mgr, vtbl) cache! */
  if (g_opt_empu_v3) {
    uint8_t *vec = *(uint8_t **)(comp + 0x10);
    SjAwakeIndex *cached_ai = NULL;
    int bound_from_cache = 0;
    if (!vec && g_opt_empu_v4 && mgr) {
      const void *vtbl = *(void *const *)comp;
      const SjCompVtblAwakeSlot *sl =
          sj_comp_vtbl_awake_lookup(g_comp_vtbl_awake, mgr, vtbl);
      if (sl) {
        vec = (uint8_t *)sl->vec;
        cached_ai = sl->ai;
        bound_from_cache = 1;
      }
    }
    if (vec) {
      void **end = *(void ***)(vec + 0x08);
      void **cap = *(void ***)(vec + 0x10);
      if (end < cap) {
        void **begin = *(void ***)(vec + 0x00);
        size_t old_len = (end >= begin) ? (size_t)(end - begin) : 0;
        SjAwakeIndex *ai;
        if (bound_from_cache)
          *(void **)(comp + 0x10) = vec;
        *end = comp_ptr;
        *(void ***)(vec + 0x08) = end + 1;
        comp[0x08] = 1;
        ai = cached_ai ? cached_ai : sj_comp_awake_get_index(vec);
        if (ai && ai->tracked_count == old_len) {
          if (g_opt_empu_v5 && !ai->slots) {
            size_t vec_cap = (cap > begin) ? (size_t)(cap - begin) : 0;
            uint32_t want = (vec_cap > 512u && vec_cap < (1u << 20))
                ? (uint32_t)(vec_cap * 2u) : 1024u;
            sj_awake_idx_rehash(ai, want);
          }
          sj_awake_idx_record_add(ai, comp_ptr, (uint32_t)old_len);
        }
        if (__builtin_expect(pt0 != 0, 0)) {
          g_prof_empu.n_add_awake_fast++;
          g_prof_empu.ns_add_awake += sj_prof_now_ns() - pt0;
        }
        return;
      }
    }
  }
  g_orig_comp_add_awake(mgr, comp_ptr);
  if (comp[0x08] != 0) {
    uint8_t *vec = *(uint8_t **)(comp + 0x10);
    if (vec) {
      SjAwakeIndex *ai = sj_comp_awake_get_index(vec);
      if (g_opt_empu_v4 && mgr)
        sj_comp_vtbl_awake_insert(g_comp_vtbl_awake, mgr, *(void *const *)comp,
                                  vec, ai);
      if (ai) {
        void **begin = *(void ***)(vec + 0x00);
        void **end   = *(void ***)(vec + 0x08);
        size_t len   = (end > begin) ? (size_t)(end - begin) : 0;
        if (len > 0 && begin[len - 1] == comp_ptr &&
            ai->tracked_count == len - 1u) {
          sj_awake_idx_record_add(ai, comp_ptr, (uint32_t)(len - 1u));
        }
      }
    }
  }
  if (__builtin_expect(pt0 != 0, 0))
    g_prof_empu.ns_add_awake += sj_prof_now_ns() - pt0;
}

/* Opt 46C Part 2 + Opt 59D-3: Sorted pointer-vector compaction with sparse
   binary-search + gap memmove (O(K log N) when K*32 < N) and early tail
   memmove as soon as all K removals are found! */
SJ_OPT_API size_t sj_phase_d_compact_sorted_ptrs(
    void **arr, size_t n,
    void *const *rem_sorted, size_t k,
    const void *(*get_ent)(const void *elem),
    void **out_removed, size_t *io_rem_cnt)
{
  uint32_t first_guid;
  size_t lo, hi, r, w, j;

  if (n == 0 || k == 0)
    return n;

  first_guid = *(const uint32_t *)((const uint8_t *)rem_sorted[0] + 0x08);
  lo = 0;
  hi = n;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    const uint8_t *e = (const uint8_t *)get_ent(arr[mid]);
    if (*(const uint32_t *)(e + 0x08) < first_guid)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo >= n)
    return n;

  if (k * 32u < (n - lo)) {
    w = lo;
    r = lo;
    j = 0;
    while (j < k && r < n) {
      uint32_t tg = *(const uint32_t *)((const uint8_t *)rem_sorted[j] + 0x08);
      size_t s_lo = r, s_hi = n;
      while (s_lo < s_hi) {
        size_t mid = s_lo + ((s_hi - s_lo) >> 1);
        const uint8_t *e = (const uint8_t *)get_ent(arr[mid]);
        if (*(const uint32_t *)(e + 0x08) < tg)
          s_lo = mid + 1u;
        else
          s_hi = mid;
      }
      if (s_lo > r) {
        size_t keep = s_lo - r;
        if (w != r)
          memmove(arr + w, arr + r, keep * sizeof(void *));
        w += keep;
        r = s_lo;
      }
      if (r >= n)
        break;
      {
        size_t j_end = j + 1u;
        while (j_end < k &&
               *(const uint32_t *)((const uint8_t *)rem_sorted[j_end] + 0x08) == tg) {
          j_end++;
        }
        while (r < n) {
          const uint8_t *e = (const uint8_t *)get_ent(arr[r]);
          uint32_t g = *(const uint32_t *)(e + 0x08);
          size_t jj;
          int matched = 0;
          if (g != tg)
            break;
          for (jj = j; jj < j_end; jj++) {
            if (rem_sorted[jj] == (const void *)e) {
              matched = 1;
              break;
            }
          }
          if (matched) {
            if (out_removed && io_rem_cnt)
              out_removed[(*io_rem_cnt)++] = arr[r];
          } else {
            if (w != r)
              arr[w] = arr[r];
            w++;
          }
          r++;
        }
        j = j_end;
      }
    }
    if (r < n) {
      size_t tail = n - r;
      if (w != r)
        memmove(arr + w, arr + r, tail * sizeof(void *));
      w += tail;
    }
    return w;
  }

  w = lo;
  j = 0;
  for (r = lo; r < n; r++) {
    const uint8_t *e = (const uint8_t *)get_ent(arr[r]);
    uint32_t g = *(const uint32_t *)(e + 0x08);
    while (j < k &&
           *(const uint32_t *)((const uint8_t *)rem_sorted[j] + 0x08) < g) {
      j++;
    }
    if (j >= k) {
      size_t tail = n - r;
      if (w != r)
        memmove(arr + w, arr + r, tail * sizeof(void *));
      return w + tail;
    }
    if (rem_sorted[j] == (const void *)e) {
      if (out_removed && io_rem_cnt)
        out_removed[(*io_rem_cnt)++] = arr[r];
    } else {
      size_t jj = j + 1u;
      int matched = 0;
      while (jj < k &&
             *(const uint32_t *)((const uint8_t *)rem_sorted[jj] + 0x08) == g) {
        if (rem_sorted[jj] == (const void *)e) {
          matched = 1;
          break;
        }
        jj++;
      }
      if (matched) {
        if (out_removed && io_rem_cnt)
          out_removed[(*io_rem_cnt)++] = arr[r];
      } else {
        if (w != r)
          arr[w] = arr[r];
        w++;
      }
    }
  }
  return w;
}

static const void *sj_pd_get_ent_self(const void *elem)
{
  return elem;
}

static const void *sj_pd_get_ent_from_comp(const void *elem)
{
  return *(const void *const *)((const uint8_t *)elem + 0x18);
}

static int sj_pd_ent_guid_cmp(const void *pa, const void *pb)
{
  const uint8_t *a = *(const uint8_t *const *)pa;
  const uint8_t *b = *(const uint8_t *const *)pb;
  uint32_t ga = *(const uint32_t *)(a + 0x08);
  uint32_t gb = *(const uint32_t *)(b + 0x08);
  if (ga < gb) return -1;
  if (ga > gb) return 1;
  return (a < b) ? -1 : ((a > b) ? 1 : 0);
}

static void sj_pd_remove_from_sh(uint8_t *sh, void *key,
                                 uintptr_t find_cell_rva,
                                 uintptr_t vec_erase_rva)
{
  typedef uint8_t *(*find_cell_fn)(void *beg, void *end, const uint64_t *cell_key);
  typedef void (*vec_erase_fn)(void *vec, void **pos);
  typedef void *(*rb_erase_fn)(void *node, void *header);
  typedef void (*op_del_fn)(void *p);

  uint8_t *header = sh + 0x20;
  uint8_t *node = *(uint8_t **)(sh + 0x28);
  uint8_t *y = header;
  g_sh_rb_hint_node_r31 = NULL;
  sj_fe_global_inval_r34();
  if (!node) return;

  while (node) {
    if (*(void **)(node + 0x20) >= key) {
      y = node;
      node = *(uint8_t **)(node + 0x10);
    } else {
      node = *(uint8_t **)(node + 0x18);
    }
  }
  if (y == header || *(void **)(y + 0x20) != key)
    return;

  {
    uint64_t cell_key = *(const uint64_t *)(y + 0x28);
    uint8_t *cell_beg = *(uint8_t **)(sh + 0x00);
    uint8_t *cell_end = *(uint8_t **)(sh + 0x08);
    uint8_t *cell;
    if (g_opt_empu_v5) {
      int32_t cx = (int32_t)(cell_key & 0xffffffffULL);
      int32_t cz = (int32_t)(cell_key >> 32);
      cell = g_opt_empu_flush_r29
          ? (uint8_t *)(uintptr_t)sj_sh_cell_ht64_find_r29(
                &g_sh_cell_ht64, sh,
                (const SjSpatialCell *)cell_beg, (const SjSpatialCell *)cell_end,
                cx, cz)
          : (uint8_t *)(uintptr_t)sj_sh_cell_mru_find(
                &g_sh_cell_mru, sh,
                (const SjSpatialCell *)cell_beg, (const SjSpatialCell *)cell_end,
                cx, cz);
      if (!cell) cell = cell_end;
    } else {
      cell = ((find_cell_fn)(g_opt_pie + find_cell_rva))(
          cell_beg, cell_end, &cell_key);
    }
    if (cell < cell_end) {
      if (g_opt_empu_emwu_r30 || g_opt_phys_empu_r18 || g_opt_empu_v6) {
        (void)sj_sh_cell_swap_erase(*(void ***)(cell + 0x08),
                                    (void ***)(cell + 0x10), key);
      } else {
        void **p = *(void ***)(cell + 0x08);
        void **e = *(void ***)(cell + 0x10);
        for (; p < e; p++) {
          if (*p == key) {
            ((vec_erase_fn)(g_opt_pie + vec_erase_rva))(cell + 0x08, p);
            break;
          }
        }
      }
    }
  }
  {
    void *erased = ((rb_erase_fn)(g_opt_pie + DST_OFF_RBTREE_ERASE_REBAL))(
        y, header);
    if (g_slab_sh_rbnode_active)
      sj_sh_rbnode_free(erased);
    else
      ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(erased);
    *(uint64_t *)(sh + 0x40) -= 1ULL;
  }
}

static void *sj_find_comp_factory(uint8_t *mgr, uint32_t type_id)
{
  /* Binary search mgr->mFactories ([mgr+0x160..+0x168], 24-byte entries: u32 id, pad, ptr, factory*). */
  const uint8_t *beg = *(const uint8_t *const *)(mgr + 0x160);
  const uint8_t *end = *(const uint8_t *const *)(mgr + 0x168);
  size_t lo = 0, hi = (size_t)(end - beg) / 24u;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    const uint8_t *e = beg + mid * 24u;
    uint32_t id = *(const uint32_t *)e;
    if (id < type_id)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo < (size_t)(end - beg) / 24u) {
    const uint8_t *e = beg + lo * 24u;
    if (*(const uint32_t *)e == type_id)
      return *(void *const *)(e + 0x10);
  }
  return NULL;
}

/* Opt 51B: O(N) sorted pointer list compaction & RM3::Dereference fast-path. */
SJ_OPT_API int sj_rm3_bsearch_ptr(void *const *sorted, size_t n, const void *key)
{
  size_t lo = 0, hi = n;
  uintptr_t kv = (uintptr_t)key;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    uintptr_t mv = (uintptr_t)sorted[mid];
    if (mv == kv) return 1;
    if (mv < kv) lo = mid + 1u;
    else         hi = mid;
  }
  return 0;
}

SJ_OPT_API uint32_t sj_rm3_compact_ptr_list(void **arr, uint32_t n,
                                            void *const *rem_sorted, size_t k)
{
  uint32_t r, w = 0;
  uintptr_t min_p, max_p;
  if (!arr || n == 0 || !rem_sorted || k == 0)
    return n;
  min_p = (uintptr_t)rem_sorted[0];
  max_p = (uintptr_t)rem_sorted[k - 1u];
  for (r = 0; r < n; r++) {
    void *elem = arr[r];
    uintptr_t ev = (uintptr_t)elem;
    if (ev >= min_p && ev <= max_p && sj_rm3_bsearch_ptr(rem_sorted, k, elem))
      continue;
    if (w != r)
      arr[w] = elem;
    w++;
  }
  return w;
}

/* Opt 57C: Single-pass O(N) compaction of a Connection_RM3 list of
   LastSerializationResult* (where *(void**)lsr == Replica3* replica).
   Collects removed lsr pointers into out_lsr[] (if capacity permits). */
SJ_OPT_API uint32_t sj_rm3_compact_lsr_list(void **arr, uint32_t n,
                                            void *const *rem_sorted, size_t k,
                                            void **out_lsr, size_t *io_lsr_cnt,
                                            size_t max_lsr)
{
  uint32_t r, w = 0;
  uintptr_t min_p, max_p;
  if (!arr || n == 0 || !rem_sorted || k == 0)
    return n;
  min_p = (uintptr_t)rem_sorted[0];
  max_p = (uintptr_t)rem_sorted[k - 1u];
  for (r = 0; r < n; r++) {
    void *lsr = arr[r];
    if (lsr != NULL) {
      void *rep = *(void *const *)lsr;
      uintptr_t rv = (uintptr_t)rep;
      if (rv >= min_p && rv <= max_p && sj_rm3_bsearch_ptr(rem_sorted, k, rep)) {
        if (out_lsr && io_lsr_cnt && *io_lsr_cnt < max_lsr)
          out_lsr[(*io_lsr_cnt)++] = lsr;
        continue;
      }
    }
    if (w != r)
      arr[w] = lsr;
    w++;
  }
  return w;
}

static int sj_pd_raw_ptr_cmp(const void *pa, const void *pb)
{
  uintptr_t a = *(const uintptr_t *)pa;
  uintptr_t b = *(const uintptr_t *)pb;
  return (a < b) ? -1 : ((a > b) ? 1 : 0);
}

SJ_OPT_API size_t sj_rm3_dedup_ptrs(void **ptrs, size_t n)
{
  size_t r, w;
  if (!ptrs || n <= 1u)
    return n;
  qsort(ptrs, n, sizeof(void *), sj_pd_raw_ptr_cmp);
  w = 1u;
  for (r = 1u; r < n; r++) {
    if (ptrs[r] != ptrs[w - 1u])
      ptrs[w++] = ptrs[r];
  }
  return w;
}

typedef void (*rm3_bcast_destruct_fn)(void *rm, void *rep, const void *excl);
static rm3_bcast_destruct_fn g_orig_rm3_bcast_destruct = NULL;
static int    g_rm3_bcast_hooked = 0;
static int    g_rm3_deref_hooked = 0;
static void  *g_pd_rm3 = NULL;
static void  *g_pd_bcast_rm = NULL;
static void **g_pd_reps = NULL;
static size_t g_pd_reps_cnt = 0;
static int    g_pd_rm3_conns_compacted = 0;

static void sj_rm3_bcast_destruct_hook(void *rm, void *rep, const void *excl)
{
  if (g_opt_empu_v3 && rm != NULL && rm == g_pd_bcast_rm &&
      g_pd_reps_cnt > 0 && sj_rm3_bsearch_ptr(g_pd_reps, g_pd_reps_cnt, rep))
    return;
  g_orig_rm3_bcast_destruct(rm, rep, excl);
}

static void sj_rm3_preser_on_deref_r34(void *rep);

static void sj_rm3_dereference_hook(void *rm_ptr, void *rep, uint8_t world_id)
{
  typedef void (*deref_conn_fn)(void *conn, void *replica, void *rm);
  uint8_t *rm = (uint8_t *)rm_ptr;
  uint8_t *world = *(uint8_t **)(rm + 0x88 + (size_t)world_id * 8u);
  uint32_t conn_cnt, i;
  int in_batch;

  sj_rm3_preser_on_deref_r34(rep);
  if (!world)
    return;

  in_batch = (world_id == 0 && rm_ptr == g_pd_rm3 && g_pd_reps_cnt > 0 &&
              sj_rm3_bsearch_ptr(g_pd_reps, g_pd_reps_cnt, rep)) ? 1 : 0;

  /* Opt 57C: When BOTH userReplicaList AND all connections' 4 LSR lists were
     already batch-compacted in Phase D Pass 3, return immediately in O(1)! */
  if (in_batch && g_pd_rm3_conns_compacted)
    return;

  /* Step 1: Remove rep from world->userReplicaList ([world+0x10], [world+0x18]).
     Skip O(N) scan completely when already batch-compacted in Phase D Pass 3! */
  if (!in_batch) {
    uint32_t n = *(uint32_t *)(world + 0x18);
    if (n > 0) {
      void **arr = *(void ***)(world + 0x10);
      uint32_t idx;
      for (idx = 0; idx < n; idx++) {
        if (arr[idx] == rep) {
          uint32_t tail = n - 1u - idx;
          if (tail > 0)
            memmove(arr + idx, arr + idx + 1u, (size_t)tail * sizeof(void *));
          *(uint32_t *)(world + 0x18) = n - 1u;
          break;
        }
      }
    }
  }

  /* Step 2: Dereference from every active connection's constructed list. */
  conn_cnt = *(uint32_t *)(world + 0x08);
  if (conn_cnt > 0) {
    deref_conn_fn deref_conn =
        (deref_conn_fn)(g_opt_pie + DST_OFF_RM3_DEREF_CONSTRUCTED);
    for (i = 0; i < conn_cnt; i++) {
      void **conns = *(void ***)(world + 0x00);
      deref_conn(conns[i], rep, rm_ptr);
      conn_cnt = *(uint32_t *)(world + 0x08);
    }
  }
}

static int install_opt_rm3_deref(void)
{
  /* 0x30c7f0: ReplicaManager3::Dereference (16B verified prologue) */
  static const uint8_t p_deref[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x0f,0xb6,0xd2,0x49,0x89,0xf5,0x41,0x54,0x49,0x89
  };
  /* 0x30deb0: ReplicaManager3::BroadcastDestruction (endbr64 + push r13 + mov ecx, 0x90f = 7B stolen) */
  static const uint8_t p_bcast[11] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55, 0xb9,0x0f,0x09,0x00,0x00
  };
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  /* Opt 59B-1: 0x30aeb0 (LSR destructor helper) starts with test rdi,rdi; je +0x1b (no endbr64). */
  static const uint8_t p_lsr_del[5] = { 0x48, 0x85, 0xff, 0x74, 0x1b };
  int ok = g_rm3_deref_hooked ? 1 : 0;

  if (!g_rm3_deref_hooked) {
    if (opt_verify_bytes(DST_OFF_RM3_DEREF_CONSTRUCTED, endbr64, 4, "rm3_deref_conn") &&
        opt_install_dropin(DST_OFF_RM3_DEREFERENCE, p_deref, sizeof(p_deref),
                           (void *)sj_rm3_dereference_hook, "rm3_dereference")) {
      g_rm3_deref_hooked = 1;
      ok = 1;
    }
  }
  if (g_opt_empu_v3 && !g_rm3_bcast_hooked &&
      opt_verify_bytes(DST_OFF_RM3_BCAST_DESTRUCT_LIST, endbr64, 4, "rm3_bcast_list") &&
      opt_verify_bytes(DST_OFF_RM3_LSR_DELETE, p_lsr_del, sizeof(p_lsr_del), "rm3_lsr_del") &&
      opt_verify_bytes(DST_OFF_NM_GET_SERVER_ADDR, endbr64, 4, "nm_get_srv_addr") &&
      opt_verify_bytes(DST_OFF_SYSADDR_NE, endbr64, 4, "sysaddr_ne")) {
    void *o_bcast = NULL;
    if (opt_install_callorig(DST_OFF_RM3_BCAST_DESTRUCT, p_bcast, 7,
                             (void *)sj_rm3_bcast_destruct_hook, &o_bcast,
                             "rm3_bcast_destruct")) {
      g_orig_rm3_bcast_destruct = (rm3_bcast_destruct_fn)o_bcast;
      g_rm3_bcast_hooked = 1;
    }
  }
  return ok;
}

/* Opt 69C-1: EMPU Phase B per-pool batched AddToAwakeList (replaces K per-comp
   calls to 0x1b5870 inside 0x1b99f8..0x1b9a48 with one (vec, ai) lookup +
   pre-sized linear append loop). */
static void sj_em_phase_b_batch_awake(void *mgr, void *cl_ptr)
{
  uint8_t *cl = (uint8_t *)cl_ptr;
  void **beg, **end, **it;
  uint8_t *vec = NULL;
  SjAwakeIndex *ai = NULL;
  size_t rem_cnt;

  if (!cl) return;
  beg = *(void ***)(cl + 0x08);
  end = *(void ***)(cl + 0x10);
  if (!beg || beg >= end) return;

  for (it = beg; it < end; it++) {
    uint8_t *comp = (uint8_t *)(*it);
    uint8_t *ent;
    if (!comp || comp[0x08] != 0)
      continue;
    ent = *(uint8_t **)(comp + 0x18);
    if (!ent || ent[0x1ac] != 0 || (g_opt_empu_emwu_r30 && ent[0x1f4] != 0))
      continue;

    /* Resolve (vec, ai) ONCE for the entire component pool. */
    if (!vec) {
      vec = *(uint8_t **)(comp + 0x10);
      if (!vec && mgr) {
        const SjCompVtblAwakeSlot *sl =
            sj_comp_vtbl_awake_lookup(g_comp_vtbl_awake, mgr, *(void *const *)comp);
        if (sl) {
          vec = (uint8_t *)sl->vec;
          ai = sl->ai;
        }
      }
      if (!vec) {
        sj_comp_add_to_awake_hook(mgr, comp);
        vec = *(uint8_t **)(comp + 0x10);
        if (vec) ai = sj_comp_awake_get_index(vec);
        continue;
      }
      if (!ai) ai = sj_comp_awake_get_index(vec);
      /* Pre-size awake hash index once for the remaining batch. */
      if (ai) {
        void **vb = *(void ***)(vec + 0x00);
        void **ve = *(void ***)(vec + 0x08);
        size_t cur_len = (ve >= vb) ? (size_t)(ve - vb) : 0;
        rem_cnt = (size_t)(end - it);
        if (ai->tracked_count == cur_len &&
            (!ai->slots || (cur_len + rem_cnt) * 2u >= ai->cap)) {
          uint32_t want = (uint32_t)((cur_len + rem_cnt) * 2u + 64u);
          if (want < 1024u) want = 1024u;
          if (want < (1u << 22))
            sj_awake_idx_rehash(ai, want);
        }
      }
    }

    {
      void **ve = *(void ***)(vec + 0x08);
      void **vc = *(void ***)(vec + 0x10);
      if (ve < vc) {
        void **vb = *(void ***)(vec + 0x00);
        size_t old_len = (ve >= vb) ? (size_t)(ve - vb) : 0;
        *(void **)(comp + 0x10) = vec;
        *ve = comp;
        *(void ***)(vec + 0x08) = ve + 1;
        comp[0x08] = 1;
        if (ai && ai->tracked_count == old_len)
          sj_awake_idx_record_add(ai, comp, (uint32_t)old_len);
      } else {
        sj_comp_add_to_awake_hook(mgr, comp);
      }
    }
  }
}

SJ_OPT_API int sj_em_phase_d_dispatch(void *mgr, void (*notify)(void *, uint32_t))
{
  typedef uint32_t (*comp_typeid_vfn)(void *comp);
  typedef void (*mutex_fn)(void *mtx);
  typedef void (*alloc_free_vfn)(void *alloc, void *comp);

  uint8_t *m = (uint8_t *)mgr;
  void **pend_beg = *(void ***)(m + 0xc0);
  void **pend_end = *(void ***)(m + 0xc8);
  size_t k = (pend_end > pend_beg) ? (size_t)(pend_end - pend_beg) : 0;
  void *stack_sorted[256];
  void *stack_tofree[256];
  void **rem_sorted = stack_sorted;
  void **to_free = stack_tofree;
  size_t buf_cap = 256u;
  int heap_bufs = 0;
  size_t i, unique_k = 0;

  if (k < (g_opt_empu_v2 ? 1u : 2u))
    return 0;

  uint64_t pd_t0 = 0, pd_p1_t0 = 0, pd_p2_t0 = 0, pd_p3_t0 = 0;
  if (__builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0)) {
    g_prof_empu.pd_calls++;
    pd_t0 = sj_prof_now_ns();
    pd_p1_t0 = pd_t0;
  }

  if (k > buf_cap) {
    size_t want = k + 64u;
    void **ns = (void **)malloc(want * sizeof(void *));
    void **nf = (void **)malloc(want * sizeof(void *));
    if (!ns || !nf) {
      free(ns);
      free(nf);
      return 0; /* Safe fallback BEFORE any mutation! */
    }
    rem_sorted = ns;
    to_free = nf;
    buf_cap = want;
    heap_bufs = 1;
  }

  /* Pass 1: Per-entity awake/SpatialHash/OnRemoveEntity teardown (re-reads
     [m+0xc0..0xc8] each step in case OnRemoveEntity appends more removals).
     Each notification can change the global handler or the entity tables. */
  {
    for (i = 0; ; i++) {
      uint8_t *ent;
      void *scene_node;
      pend_beg = *(void ***)(m + 0xc0);
      pend_end = *(void ***)(m + 0xc8);
      k = (pend_end > pend_beg) ? (size_t)(pend_end - pend_beg) : 0;
      if (i >= k) break;

      ent = (uint8_t *)pend_beg[i];
      if (!ent) continue;

      /* 1a. Remove scene node from awake SpatialHash [m+0x1b8] if awake. */
      scene_node = *(void **)(ent + 0x1d0);
      if (scene_node && ent[0x1ac] == 0) {
        uint8_t *sh_awake = *(uint8_t **)(m + 0x1b8);
        if (sh_awake)
          sj_pd_remove_from_sh(sh_awake, scene_node,
                               DST_OFF_SH_FIND_CELL_NODE, DST_OFF_VEC_ERASE_NODE);
      }

      /* 1b. Remove ent from mAwakeEntities [m+0xf8..0x100] in O(1). */
      sj_awake_remove_hook(mgr, ent);

      /* 1c. Remove all components from their awake lists in O(1). */
      {
        void **cbeg = *(void ***)(ent + 0xd0);
        void **cend = *(void ***)(ent + 0xd8);
        for (; cbeg < cend; cbeg++) {
          sj_comp_remove_from_awake_hook(mgr, *cbeg);
        }
      }

      /* 1d. Remove ent from main SpatialHash [m+0x1b0]. */
      {
        uint8_t *sh_main = *(uint8_t **)(m + 0x1b0);
        if (sh_main)
          sj_pd_remove_from_sh(sh_main, ent,
                               DST_OFF_SH_FIND_CELL_ENT, DST_OFF_VEC_ERASE_ENT);
      }

      /* Dispatch through Klei once per entry. Even an empty Ents slot
         can have a mod callback. Retrying a failed Lua call here could
         also execute its side effects twice. */
      notify(*(void **)(m + 0x10), *(const uint32_t *)(ent + 0x08));
    }
  }

  /* Snapshot final pending removal list and sort ascending by GUID. */
  if (__builtin_expect(pd_p1_t0 != 0, 0)) {
    pd_p2_t0 = sj_prof_now_ns();
    g_prof_empu.ns_pd_p1 += pd_p2_t0 - pd_p1_t0;
  }
  pend_beg = *(void ***)(m + 0xc0);
  pend_end = *(void ***)(m + 0xc8);
  k = (pend_end > pend_beg) ? (size_t)(pend_end - pend_beg) : 0;
  if (k == 0) {
    if (heap_bufs) { free(rem_sorted); free(to_free); }
    return 1;
  }

  if (k > buf_cap) {
    void **ns = (void **)malloc(k * sizeof(void *));
    void **nf = (void **)malloc(k * sizeof(void *));
    if (ns && nf) {
      if (heap_bufs) { free(rem_sorted); free(to_free); }
      rem_sorted = ns;
      to_free = nf;
      buf_cap = k;
      heap_bufs = 1;
    } else {
      free(ns);
      free(nf);
      k = buf_cap;
    }
  }

  for (i = 0; i < k; i++) {
    if (pend_beg[i])
      rem_sorted[unique_k++] = pend_beg[i];
  }
  if (unique_k > 1u) {
    qsort(rem_sorted, unique_k, sizeof(void *), sj_pd_ent_guid_cmp);
    /* Deduplicate identical entity pointers. */
    size_t w = 1u;
    for (i = 1u; i < unique_k; i++) {
      if (rem_sorted[i] != rem_sorted[w - 1u])
        rem_sorted[w++] = rem_sorted[i];
    }
    unique_k = w;
  }

  if (unique_k > 0) {
    if (__builtin_expect(pd_t0 != 0, 0))
      g_prof_empu.pd_k += (uint32_t)unique_k;
    /* Pass 2: Single-pass O(N) compaction of mEntities [m+0xa8..0xb0]. */
    void **ent_beg = *(void ***)(m + 0xa8);
    void **ent_end = *(void ***)(m + 0xb0);
    size_t ent_n = (ent_end > ent_beg) ? (size_t)(ent_end - ent_beg) : 0;
    if (ent_n > 0) {
      size_t new_n = sj_phase_d_compact_sorted_ptrs(
          ent_beg, ent_n, rem_sorted, unique_k, sj_pd_get_ent_self, NULL, NULL);
      *(void ***)(m + 0xb0) = ent_beg + new_n;
    }
    if (__builtin_expect(pd_p2_t0 != 0, 0)) {
      pd_p3_t0 = sj_prof_now_ns();
      g_prof_empu.ns_pd_p2 += pd_p3_t0 - pd_p2_t0;
    }

    /* Pass 3: Identify touched component pools ONLY from removed entities'
       actual mComponents vectors, then compact & destroy each touched pool
       in ascending pool order (exact match to stock Phase D pool order). */
    {
      uint8_t *const *pools_beg = *(uint8_t *const *const *)(m + 0x18);
      uint8_t *const *pools_end = *(uint8_t *const *const *)(m + 0x20);
      size_t n_pools = (pools_end > pools_beg) ? (size_t)(pools_end - pools_beg) : 0;
      uint64_t touched_mask = 0ULL;
      uint8_t touched_extra[256];
      int use_extra = (n_pools > 64u);
      size_t pi;

      if (use_extra && n_pools <= sizeof(touched_extra))
        memset(touched_extra, 0, n_pools);

      for (i = 0; i < unique_k; i++) {
        uint8_t *ent = (uint8_t *)rem_sorted[i];
        void **cbeg = *(void ***)(ent + 0xd0);
        void **cend = *(void ***)(ent + 0xd8);
        for (; cbeg < cend; cbeg++) {
          void *comp = *cbeg;
          uint32_t tid;
          size_t lo, hi;
          if (!comp) continue;
          tid = g_opt_empu_v6
              ? sj_ent_comp_vtable_to_tid_r25(*(const uintptr_t *)comp, g_opt_pie)
              : 0u;
          if (tid == 0u)
            tid = ((comp_typeid_vfn)(*(void *const *const *)comp)[7])(comp);
          /* Binary search pools_beg[0..n_pools) sorted by *(uint32_t*)pool. */
          lo = 0;
          hi = n_pools;
          while (lo < hi) {
            size_t mid = lo + ((hi - lo) >> 1);
            if (*(const uint32_t *)pools_beg[mid] < tid)
              lo = mid + 1u;
            else
              hi = mid;
          }
          if (lo < n_pools && *(const uint32_t *)pools_beg[lo] == tid) {
            if (lo < 64u)
              touched_mask |= (1ULL << lo);
            else if (lo < sizeof(touched_extra))
              touched_extra[lo] = 1u;
          }
        }
      }

      for (pi = 0; pi < n_pools; pi++) {
        uint8_t *pool;
        void **cbeg, **cend;
        size_t cn, new_cn, tf_cnt = 0;

        if (pi < 64u) {
          if ((touched_mask & (1ULL << pi)) == 0ULL) continue;
        } else if (pi < sizeof(touched_extra)) {
          if (!touched_extra[pi]) continue;
        }

        pool = (uint8_t *)pools_beg[pi];
        cbeg = *(void ***)(pool + 0x08);
        cend = *(void ***)(pool + 0x10);
        cn = (cend > cbeg) ? (size_t)(cend - cbeg) : 0;
        if (cn == 0) continue;

        /* Single-pass O(N) compaction collecting removed components into to_free[]. */
        new_cn = sj_phase_d_compact_sorted_ptrs(
            cbeg, cn, rem_sorted, unique_k, sj_pd_get_ent_from_comp,
            to_free, &tf_cnt);
        *(void ***)(pool + 0x10) = cbeg + new_cn;

        if (tf_cnt > 0) {
          uint32_t pool_tid = *(const uint32_t *)pool;
          void *alloc = sj_find_comp_factory(m, pool_tid);
          if (alloc) {
            alloc_free_vfn free_fn =
                (alloc_free_vfn)(*(void *const *const *)alloc)[3];
            mutex_fn mtx_lock   = (mutex_fn)(g_opt_pie + DST_OFF_MUTEX_LOCK);
            mutex_fn mtx_unlock = (mutex_fn)(g_opt_pie + DST_OFF_MUTEX_UNLOCK);
            size_t t;
            void *stack_reps[256];
            void **rep_ptrs = NULL;
            int rep_heap = 0;
            size_t n_reps = 0;
            void *batch_rm = NULL;

            /* Opt 51B + Opt 57C: When destroying >=2 cNetworkComponents:
               1. Call ReplicaManager3::BroadcastDestructionList ONCE for the
                  entire batch (while conn->constructedList is still intact!).
               2. Pre-compact world->userReplicaList AND all connections' 4
                  LastSerializationResult* lists (0x30/0x40/0x50/0x60) in one
                  O(N) pass each, freeing unique removed LSRs via 0x30aeb0! */
            if (g_opt_empu_v2 && g_rm3_deref_hooked && tf_cnt >= 2u &&
                to_free[0] != NULL &&
                *(void **)to_free[0] == (void *)(g_opt_pie + DST_OFF_NETCOMP_VTBL)) {
              uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
              void *rm = nm ? *(void **)(nm + 0x250) : NULL;
              uint8_t *world0 = rm ? *(uint8_t **)((uint8_t *)rm + 0x88) : NULL;
              if (world0 && *(uint32_t *)(world0 + 0x18) > 0) {
                if (tf_cnt <= 256u) {
                  rep_ptrs = stack_reps;
                } else {
                  rep_ptrs = (void **)malloc(tf_cnt * sizeof(void *));
                  if (rep_ptrs) rep_heap = 1;
                }
                if (rep_ptrs) {
                  int all_have_nidm = 1;
                  for (t = 0; t < tf_cnt; t++) {
                    uint8_t *net = (uint8_t *)to_free[t];
                    if (net && *(void **)(net + 0x68) == rm) {
                      rep_ptrs[n_reps++] = (void *)(net + 0x20);
                      if (*(void **)(net + 0x30) == NULL)
                        all_have_nidm = 0;
                    }
                  }
                  if (n_reps >= 2u) {
                    /* Step 1 (Opt 57C): Batch BroadcastDestructionList in exact
                       original destruction order BEFORE compacting conn lists! */
                    if (g_opt_empu_v3 && g_rm3_bcast_hooked && nm[0x2d1] != 0) {
                      typedef struct SjSysAddr16 { uint64_t lo; uint64_t hi; } SjSysAddr16;
                      typedef struct SjRakPtrList {
                        void **arr;
                        uint32_t size;
                        uint32_t alloc;
                      } SjRakPtrList;
                      typedef SjSysAddr16 (*get_srv_addr_fn)(void *nm_p);
                      typedef uint8_t (*sysaddr_ne_fn)(const SjSysAddr16 *a, const SjSysAddr16 *b);
                      typedef void (*bcast_list_fn)(void *rm_p, const SjRakPtrList *list,
                                                    const SjSysAddr16 *excl, uint8_t world_id);
                      SjSysAddr16 excl = ((get_srv_addr_fn)(g_opt_pie + DST_OFF_NM_GET_SERVER_ADDR))(nm);
                      const SjSysAddr16 *unass =
                          (const SjSysAddr16 *)(g_opt_pie + DST_OFF_UNASSIGNED_SYSADDR);
                      if (((sysaddr_ne_fn)(g_opt_pie + DST_OFF_SYSADDR_NE))(&excl, unass) != 0) {
                        SjRakPtrList blist;
                        uint64_t bt0 = __builtin_expect(pd_t0 != 0, 0) ? sj_prof_now_ns() : 0;
                        blist.arr = rep_ptrs;
                        blist.size = (uint32_t)n_reps;
                        blist.alloc = (uint32_t)n_reps;
                        ((bcast_list_fn)(g_opt_pie + DST_OFF_RM3_BCAST_DESTRUCT_LIST))(
                            rm, &blist, &excl, 0u);
                        g_pd_bcast_rm = rm;
                        if (__builtin_expect(bt0 != 0, 0)) {
                          g_prof_empu.pd_reps += (uint32_t)n_reps;
                          g_prof_empu.ns_pd_bcast += sj_prof_now_ns() - bt0;
                        }
                      }
                    }

                    /* Step 2: Sort rep_ptrs ascending and compact userReplicaList. */
                    {
                      uint32_t ul_n = *(uint32_t *)(world0 + 0x18);
                      void **ul_arr = *(void ***)(world0 + 0x10);
                      qsort(rep_ptrs, n_reps, sizeof(void *), sj_pd_raw_ptr_cmp);
                      *(uint32_t *)(world0 + 0x18) =
                          sj_rm3_compact_ptr_list(ul_arr, ul_n, rep_ptrs, n_reps);
                    }

                    /* Step 3 (Opt 57C): Pre-compact ALL connections' 4 LSR lists
                       (0x30/0x40/0x50/0x60) in one O(N) pass each and free unique
                       removed LastSerializationResult* objects once via 0x30aeb0! */
                    g_pd_rm3_conns_compacted = 0;
                    if (g_opt_empu_v3 && g_rm3_bcast_hooked && all_have_nidm) {
                      typedef void (*lsr_del_fn)(void *lsr);
                      lsr_del_fn lsr_del = (lsr_del_fn)(g_opt_pie + DST_OFF_RM3_LSR_DELETE);
                      uint32_t conn_cnt = *(uint32_t *)(world0 + 0x08);
                      void **conns = *(void ***)(world0 + 0x00);
                      void *stack_lsrs[512];
                      void **lsr_buf = stack_lsrs;
                      size_t lsr_cap = 512u;
                      int lsr_heap = 0;
                      int all_conns_ok = 1;
                      uint32_t ci;

                      if (conn_cnt > 0 && n_reps * 4u > lsr_cap) {
                        size_t need = n_reps * 4u;
                        void **nb = (void **)malloc(need * sizeof(void *));
                        if (nb) {
                          lsr_buf = nb;
                          lsr_cap = need;
                          lsr_heap = 1;
                        } else {
                          all_conns_ok = 0;
                        }
                      }

                      if (all_conns_ok) {
                        uint64_t lt0 = __builtin_expect(pd_t0 != 0, 0) ? sj_prof_now_ns() : 0;
                        static const size_t k_conn_list_offs[4] = { 0x30u, 0x40u, 0x50u, 0x60u };
                        for (ci = 0; ci < conn_cnt; ci++) {
                          uint8_t *conn = (uint8_t *)conns[ci];
                          size_t lsr_cnt = 0;
                          size_t li, ui, uniq;
                          if (!conn) continue;
                          for (li = 0; li < 4u; li++) {
                            size_t off = k_conn_list_offs[li];
                            uint32_t ln = *(uint32_t *)(conn + off + 0x08u);
                            if (ln > 0) {
                              void **larr = *(void ***)(conn + off);
                              *(uint32_t *)(conn + off + 0x08u) = sj_rm3_compact_lsr_list(
                                  larr, ln, rep_ptrs, n_reps,
                                  lsr_buf, &lsr_cnt, lsr_cap);
                            }
                          }
                          if (lsr_cnt > 0) {
                            uniq = sj_rm3_dedup_ptrs(lsr_buf, lsr_cnt);
                            for (ui = 0; ui < uniq; ui++)
                              lsr_del(lsr_buf[ui]);
                          }
                        }
                        g_pd_rm3_conns_compacted = 1;
                        if (__builtin_expect(lt0 != 0, 0))
                          g_prof_empu.ns_pd_lsr += sj_prof_now_ns() - lt0;
                      }
                      if (lsr_heap)
                        free(lsr_buf);
                    }

                    /* Opt 74C-2: Batch RM3 per-client OrderedList compaction across
                       all active client slots in one O(N) pass per list! */
                    g_pd_rm_maps_compacted = 0;
                    if (g_opt_empu_pd_rm3_r31 && n_reps >= 4u && rm == g_rm_ptr) {
                      uint64_t mask = g_rm_active_slots;
                      size_t rt;
                      for (rt = 0u; rt < n_reps; rt++)
                        sj_rm_set_remove(&g_rm_set, rep_ptrs[rt]);
                      while (mask != 0ULL) {
                        int slot = __builtin_ctzll(mask);
                        size_t off = (size_t)slot * 0x28u;
                        uint8_t *lists[3];
                        int li;
                        mask &= mask - 1ULL;
                        lists[0] = (uint8_t *)rm + 0x12a8u + off; /* l_cons */
                        lists[1] = (uint8_t *)rm + 0x08a8u + off; /* l_pend */
                        lists[2] = (uint8_t *)rm + 0x1ca8u + off; /* l_alr  */
                        for (li = 0; li < 3; li++) {
                          uint32_t ln = *(const uint32_t *)(lists[li] + 0x08);
                          if (ln > 0u) {
                            SjOrderedPair *arr = *(SjOrderedPair **)(lists[li] + 0x00);
                            if (arr) {
                              size_t nn = sj_rm3_ol_compact_sorted_r31(arr, (size_t)ln,
                                                                       rep_ptrs, n_reps);
                              *(uint32_t *)(lists[li] + 0x08) = (uint32_t)nn;
                            }
                          }
                        }
                      }
                      g_pd_rm3_maps_rm = rm;
                      g_pd_rm3_maps_reps = rep_ptrs;
                      g_pd_rm3_maps_cnt = n_reps;
                      g_pd_rm_maps_compacted = 1;
                    }

                    batch_rm = rm;
                    g_pd_rm3 = rm;
                    g_pd_reps = rep_ptrs;
                    g_pd_reps_cnt = n_reps;
                  }
                }
              }
            }

            {
              uint64_t ft0 = __builtin_expect(pd_t0 != 0, 0) ? sj_prof_now_ns() : 0;
            if (g_opt_empu_v2) {
              /* Opt 51B: Hoist mFactoryMutex outside the component free loop. */
              mtx_lock(m + 0x130);
              for (t = 0; t < tf_cnt; t++)
                free_fn(alloc, to_free[t]);
              mtx_unlock(m + 0x130);
            } else {
              for (t = 0; t < tf_cnt; t++) {
                mtx_lock(m + 0x130);
                free_fn(alloc, to_free[t]);
                mtx_unlock(m + 0x130);
              }
            }
            if (__builtin_expect(ft0 != 0, 0)) {
              uint64_t fdt = sj_prof_now_ns() - ft0;
              g_prof_empu.ns_pd_free += fdt;
              if (fdt > g_prof_empu.pd_top_free_ns) {
                g_prof_empu.pd_top_free_ns = fdt;
                g_prof_empu.pd_top_free_tid = pool_tid;
              }
            }
            }

            if (batch_rm) {
              g_pd_rm3 = NULL;
              g_pd_bcast_rm = NULL;
              g_pd_reps = NULL;
              g_pd_reps_cnt = 0;
              g_pd_rm3_conns_compacted = 0;
              g_pd_rm_maps_compacted = 0;
              g_pd_rm3_maps_rm = NULL;
              g_pd_rm3_maps_reps = NULL;
              g_pd_rm3_maps_cnt = 0u;
            }
            if (rep_heap)
              free(rep_ptrs);
          }
        }
      }
    }
  }

  if (heap_bufs) {
    free(rem_sorted);
    free(to_free);
  }
  if (__builtin_expect(pd_t0 != 0, 0)) {
    uint64_t pd_end = sj_prof_now_ns();
    if (pd_p3_t0 != 0)
      g_prof_empu.ns_pd_p3 += pd_end - pd_p3_t0;
    g_prof_empu.ns_pd_total += pd_end - pd_t0;
  }
  return 1;
}

static int sj_em_phase_d_batch(void *mgr)
{
  typedef void (*on_remove_ent_fn)(void *sim, uint32_t guid);
  return sj_em_phase_d_dispatch(mgr,
      (on_remove_ent_fn)(g_opt_pie + DST_OFF_SIM_ON_REMOVE_ENT));
}

static int install_opt_flush_fast(void)
{
  /* 0x1a9d90: cEntity::PostFlush */
  static const uint8_t p_pf[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x48,0x89,0xfd, 0x53,0x48,0x83,0xec,0x08, 0x48,0x8b,0x9f
  };
  /* 0x06e9c0: noop PostFlush */
  static const uint8_t p_noop_pf[5] = {
    0xf3,0x0f,0x1e,0xfa, 0xc3
  };
  /* 0x1b3340: RemoveFromAwakeList */
  static const uint8_t p_rem_awake[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x80,0x7e,0x08,0x00, 0x75,0x06,0xc3, 0x0f,0x1f,0x44,0x00,0x00
  };
  /* 0x1b5870: AddToAwakeList (8B stolen after endbr64: push r12/rbp/rbx; sub rsp,0x20) */
  static const uint8_t p_add_awake[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x53, 0x48,0x83,0xec,0x20
  };
  /* 0x1b9a93: FlushPendingEntities Phase D entry (24B) */
  static const uint8_t p_phase_d[24] = {
    0x48,0x8d,0x44,0x24,0x10,
    0x49,0x8b,0xae,0xc0,0x00,0x00,0x00,
    0x48,0x89,0x44,0x24,0x08,
    0x49,0x39,0xae,0xc8,0x00,0x00,0x00
  };
  static const uint8_t endbr64[4] = { 0xf3,0x0f,0x1e,0xfa };
  int ok = 0;

  /* Ensure FlushPendingEntities wrapper is installed for Opt 46A wake batching. */
  if (ensure_em_flush_hooked())
    ok |= 1;

  /* 46B: Fast cEntity::PostFlush skipping noop vtbl[9] == 0x6e9c0. */
  if (opt_verify_bytes(DST_OFF_COMP_NOOP_POSTFLUSH, p_noop_pf, sizeof(p_noop_pf), "noop_postflush") &&
      opt_install_dropin(DST_OFF_ENT_POSTFLUSH, p_pf, sizeof(p_pf),
                         (void *)sj_ent_post_flush_hook, "ent_postflush")) {
    ok |= 2;
  }

  /* 46C Part 1: O(1) component RemoveFromAwakeList + AddToAwakeList. */
  if (ensure_em_dtor_hooked() && ensure_em_clear_hooked()) {
    void *o_add = NULL;
    if (opt_verify_bytes(DST_OFF_COMP_REMOVE_AWAKE, p_rem_awake, sizeof(p_rem_awake), "comp_rem_awake") &&
        opt_install_callorig(DST_OFF_COMP_ADD_AWAKE, p_add_awake, 8,
                             (void *)sj_comp_add_to_awake_hook, &o_add, "comp_add_awake")) {
      g_orig_comp_add_awake = (comp_awake_fn)o_add;
      if (opt_install_dropin(DST_OFF_COMP_REMOVE_AWAKE, p_rem_awake, sizeof(p_rem_awake),
                             (void *)sj_comp_remove_from_awake_tramp, "comp_rem_awake")) {
        ok |= 4;
      }
    }
  }

  /* 46C Part 2: Batched Phase D pending_removal compaction (K >= 2). */
  if ((ok & 4) &&
      opt_verify_bytes(DST_OFF_EM_FLUSH_PHASE_D_SITE, p_phase_d, sizeof(p_phase_d), "em_phase_d") &&
      opt_verify_bytes(DST_OFF_SH_FIND_CELL_ENT, endbr64, 4, "sh_find_cell_ent") &&
      opt_verify_bytes(DST_OFF_SH_FIND_CELL_NODE, endbr64, 4, "sh_find_cell_node") &&
      opt_verify_bytes(DST_OFF_VEC_ERASE_ENT, endbr64, 4, "vec_erase_ent") &&
      opt_verify_bytes(DST_OFF_VEC_ERASE_NODE, endbr64, 4, "vec_erase_node") &&
      opt_verify_bytes(DST_OFF_SIM_ON_REMOVE_ENT, endbr64, 4, "sim_on_remove_ent") &&
      opt_verify_bytes(DST_OFF_RBTREE_ERASE_REBAL, endbr64, 4, "rbtree_erase_plt") &&
      opt_verify_bytes(DST_OFF_MUTEX_LOCK, endbr64, 4, "mutex_lock_pd") &&
      opt_verify_bytes(DST_OFF_MUTEX_UNLOCK, endbr64, 4, "mutex_unlock_pd")) {
    uint8_t *stub = opt_tramp_alloc(48);
    if (stub) {
      uintptr_t fn_batch = (uintptr_t)sj_em_phase_d_batch;
      intptr_t rel_loop2 = (intptr_t)((g_opt_pie + DST_OFF_EM_FLUSH_PHASE_D_LOOP2) - (uintptr_t)(stub + 31));
      intptr_t rel_cont  = (intptr_t)((g_opt_pie + DST_OFF_EM_FLUSH_PHASE_D_CONT)  - (uintptr_t)(stub + 41));
      if (rel_loop2 >= INT32_MIN && rel_loop2 <= INT32_MAX &&
          rel_cont  >= INT32_MIN && rel_cont  <= INT32_MAX) {
        int32_t r_loop2 = (int32_t)rel_loop2;
        int32_t r_cont  = (int32_t)rel_cont;
        memset(stub, 0x90, 48);
        /* 0..2: mov rdi, r14 */
        stub[0] = 0x4c; stub[1] = 0x89; stub[2] = 0xf7;
        /* 3..12: movabs rax, sj_em_phase_d_batch */
        stub[3] = 0x48; stub[4] = 0xb8;
        memcpy(stub + 5, &fn_batch, sizeof(fn_batch));
        /* 13..18: call rax; test eax, eax; jz +12 (-> offset 31) */
        stub[13] = 0xff; stub[14] = 0xd0;
        stub[15] = 0x85; stub[16] = 0xc0;
        stub[17] = 0x74; stub[18] = 0x0c;
        /* 19..25: mov rbp, QWORD PTR [r14+0xc8] */
        stub[19] = 0x49; stub[20] = 0x8b; stub[21] = 0xae;
        stub[22] = 0xc8; stub[23] = 0x00; stub[24] = 0x00; stub[25] = 0x00;
        /* 26..30: jmp 0x1b9dad (Loop 2) */
        stub[26] = 0xe9;
        memcpy(stub + 27, &r_loop2, sizeof(r_loop2));
        /* 31..35: original lea rax, [rsp+0x10] */
        stub[31] = 0x48; stub[32] = 0x8d; stub[33] = 0x44; stub[34] = 0x24; stub[35] = 0x10;
        /* 36..40: jmp 0x1b9a98 */
        stub[36] = 0xe9;
        memcpy(stub + 37, &r_cont, sizeof(r_cont));

        if (opt_patch_mid_jmp(DST_OFF_EM_FLUSH_PHASE_D_SITE, p_phase_d,
                              sizeof(p_phase_d), stub, 5, "em_phase_d_batch")) {
          ok |= 8;
        }
      }
    }
  }

  return ok;
}

/* =========================================================================
** Opt 69C: EMPU v6 (Phase B Batch Awake-Add + cComponentAllocator::Free
** Dead Chunk-Walk Bypass)
** ========================================================================= */
static int install_opt_empu_v6(int ok_flush_fast)
{
  /* 69C-1: 0x1b99f8..0x1b9a08 (16B): Phase B per-pool pending awake loop */
  static const uint8_t p_phase_b[16] = {
    0x49,0x8b,0x45,0x00,
    0x4c,0x8b,0x60,0x08,
    0x4c,0x8b,0x78,0x10,
    0x4d,0x39,0xe7,
    0x75
  };
  /* 69C-3: 0x1b1850..0x1b1874 (36B): dead O(chunks) walk inside cComponentAllocator::Free */
  static const uint8_t p_free_loop[36] = {
    0x8b,0x57,0x18,
    0x48,0x8b,0x4f,0x08,
    0x48,0xc1,0xe2,0x09,
    0xeb,0x07,
    0x0f,0x1f,0x00,
    0x48,0x8b,0x49,0x08,
    0x48,0x8b,0x01,
    0x48,0x39,0xc5,
    0x72,0xf4,
    0x48,0x01,0xd0,
    0x48,0x39,0xc5,
    0x73,0xec
  };
  static const uint8_t r_jmp_skip[2] = { 0xeb, 0x22 }; /* jmp 0x1b1874 */
  int ok = 0;

  if ((ok_flush_fast & 4) &&
      opt_verify_bytes(DST_OFF_EM_PHASE_B_LOOP_SITE, p_phase_b, sizeof(p_phase_b),
                       "em_phase_b_69c")) {
    uint8_t *stub = opt_tramp_alloc(32);
    if (stub) {
      uintptr_t fn_b = (uintptr_t)sj_em_phase_b_batch_awake;
      intptr_t rel_clr = (intptr_t)((g_opt_pie + DST_OFF_EM_PHASE_B_CLEAR_DST) -
                                    (uintptr_t)(stub + 24));
      if (rel_clr >= INT32_MIN && rel_clr <= INT32_MAX) {
        int32_t r_clr = (int32_t)rel_clr;
        memset(stub, 0x90, 32);
        /* 0..2: mov rdi, r14 (mgr) */
        stub[0] = 0x4c; stub[1] = 0x89; stub[2] = 0xf7;
        /* 3..6: mov rsi, [r13] (cl) */
        stub[3] = 0x49; stub[4] = 0x8b; stub[5] = 0x75; stub[6] = 0x00;
        /* 7..16: movabs rax, sj_em_phase_b_batch_awake */
        stub[7] = 0x48; stub[8] = 0xb8;
        memcpy(stub + 9, &fn_b, sizeof(fn_b));
        /* 17..18: call rax */
        stub[17] = 0xff; stub[18] = 0xd0;
        /* 19..23: jmp 0x1b9a48 (clear cl->mPending & advance r13) */
        stub[19] = 0xe9;
        memcpy(stub + 20, &r_clr, sizeof(r_clr));
        if (opt_patch_mid_jmp(DST_OFF_EM_PHASE_B_LOOP_SITE, p_phase_b,
                              sizeof(p_phase_b), stub, 5, "em_phase_b_69c"))
          ok |= 1;
      }
    }
  }

  if (opt_patch_code_bytes(DST_OFF_COMP_ALLOC_FREE_LOOP, p_free_loop,
                           sizeof(p_free_loop), r_jmp_skip, sizeof(r_jmp_skip),
                           "comp_alloc_free_69c"))
    ok |= 2;

  return ok;
}

/* Opt 70B: EMPU Wave 7 (Phase D Loop 2 dead chunk-walk bypass + SpatialHash 48B RB-node slab). */
static int install_opt_empu_v7(void)
{
  /* 70B-1: 0x1b9e47..0x1b9e74 (45B): dead O(chunks) linked-list walk inside
     cEntityManager::PostUpdate Phase D Loop 2 (%rcx/%rdx dead at 0x1b9e74). */
  static const uint8_t p_pd_loop2[45] = {
    0x41,0x8b,0x8e,0x90,0x01,0x00,0x00, /* mov 0x190(%r14), %ecx */
    0x49,0x8b,0x96,0x80,0x01,0x00,0x00, /* mov 0x180(%r14), %rdx */
    0x48,0xc1,0xe1,0x09,                /* shl $9, %rcx */
    0xeb,0x09,                          /* jmp +9 (0x1b9e64) */
    0x0f,0x1f,0x44,0x00,0x00,           /* nopl 0x0(%rax,%rax,1) */
    0x48,0x8b,0x52,0x08,                /* mov 0x8(%rdx), %rdx */
    0x48,0x8b,0x02,                     /* mov (%rdx), %rax */
    0x48,0x39,0xe8,                     /* cmp %rbp, %rax */
    0x77,0xf4,                          /* ja -12 (0x1b9e60) */
    0x48,0x01,0xc8,                     /* add %rcx, %rax */
    0x48,0x39,0xc5,                     /* cmp %rax, %rbp */
    0x73,0xec                           /* jae -20 (0x1b9e60) */
  };
  static const uint8_t r_pd_loop2_jmp[2] = { 0xeb, 0x2b }; /* jmp 0x1b9e74 */
  /* 70B-2: Both binary _ZdlPv call sites for entity SpatialHash (em+0x1b0) RB-nodes:
     0x1b43d8 inside _Rb_tree::_M_erase (0x1b43b0) and 0x1b9c94 inside stock Phase D. */
  static const uint8_t p_sh_del_erase[5]  = { 0xe8, 0x33, 0xfd, 0x16, 0x00 };
  static const uint8_t p_sh_del_phased[5] = { 0xe8, 0x77, 0xa4, 0x16, 0x00 };
  int ok = 0;

  if (opt_patch_code_bytes(DST_OFF_EM_PHASE_D_LOOP2_SITE, p_pd_loop2,
                           sizeof(p_pd_loop2), r_pd_loop2_jmp,
                           sizeof(r_pd_loop2_jmp), "em_phased_loop2_70b")) {
    g_opt_empu_v7_pd_loop2_patched = 1;
    ok |= 1;
  }

  if (opt_verify_bytes(DST_OFF_SH_ENT_RBTREE_ERASE_DEL, p_sh_del_erase, 5, "sh_del_erase_70b") &&
      opt_verify_bytes(DST_OFF_SH_ENT_PHASED_DEL, p_sh_del_phased, 5, "sh_del_phased_70b")) {
    sj_slab_init(&g_slab_sh_rbnode, 0x30u, 4096u);
    if (opt_patch_call_rel32(DST_OFF_SH_ENT_RBTREE_ERASE_DEL, p_sh_del_erase,
                             (void *)sj_sh_rbnode_free, "sh_del_erase_70b") &&
        opt_patch_call_rel32(DST_OFF_SH_ENT_PHASED_DEL, p_sh_del_phased,
                             (void *)sj_sh_rbnode_free, "sh_del_phased_70b")) {
      g_slab_sh_rbnode_active = 1;
      ok |= 2;
    }
  }
  return ok;
}

/* Opt 74C: Ensure Phase D Loop 2 dead chunk-walk at 0x1b9e47..0x1b9e74 is
   patched even if Opt 70B (empu-v7) was disabled, without double-patching. */
static int install_opt_empu_pd_rm3_r31(void)
{
  static const uint8_t p_pd_loop2[45] = {
    0x41,0x8b,0x8e,0x90,0x01,0x00,0x00,
    0x49,0x8b,0x96,0x80,0x01,0x00,0x00,
    0x48,0xc1,0xe1,0x09,
    0xeb,0x09,
    0x0f,0x1f,0x44,0x00,0x00,
    0x48,0x8b,0x52,0x08,
    0x48,0x8b,0x02,
    0x48,0x39,0xe8,
    0x77,0xf4,
    0x48,0x01,0xc8,
    0x48,0x39,0xc5,
    0x73,0xec
  };
  static const uint8_t r_pd_loop2_jmp[2] = { 0xeb, 0x2b };
  if (!g_opt_empu_pd_rm3_r31)
    return 0;
  if (!g_opt_empu_v7_pd_loop2_patched) {
    if (opt_patch_code_bytes(DST_OFF_EM_PHASE_D_LOOP2_SITE, p_pd_loop2,
                             sizeof(p_pd_loop2), r_pd_loop2_jmp,
                             sizeof(r_pd_loop2_jmp), "em_phased_loop2_74c")) {
      g_opt_empu_v7_pd_loop2_patched = 1;
    }
  }
  return 1;
}

/* Opt 74F-2: Skip redundant per-component SetComponentAwake loop inside
   cEntityManager::SetEntitySleeping (0x1bb440..0x1bb48f) during FlushPendingEntities
   Phase A (mgr[0x220]==0 && ent[0x1aa]==0) since Phase B batches all pending
   components immediately afterwards! */
static int install_opt_empu_rm3_r31(void)
{
  /* 0x1bb440..0x1bb458 (25B):
     mov 0xd0(%rdi),%rdx (7B); mov 0xd8(%rdi),%rax (7B); sub %rdx,%rax (3B);
     sar $3,%rax (4B); test %eax,%eax (2B); jle 0x1bb48f (2B). */
  static const uint8_t p_comp_loop[25] = {
    0x48,0x8b,0x97,0xd0,0x00,0x00,0x00,
    0x48,0x8b,0x87,0xd8,0x00,0x00,0x00,
    0x48,0x29,0xd0,
    0x48,0xc1,0xf8,0x03,
    0x85,0xc0,
    0x7e,0x36
  };
  uint8_t *stub;
  uintptr_t addr_batch = (uintptr_t)&g_flush_wake_batch;
  uintptr_t addr_flag  = (uintptr_t)&g_opt_empu_rm3_r31;
  intptr_t rel_done, rel_cont;
  int32_t r_done, r_cont;

  if (!g_opt_empu_rm3_r31 || !g_em_flush_hooked)
    return 0;
  if (!opt_verify_bytes(DST_OFF_EM_SETSLEEPING_COMP_LOOP, p_comp_loop,
                        sizeof(p_comp_loop), "em_setsleep_comploop_74f"))
    return 0;
  stub = opt_tramp_alloc(72);
  if (!stub)
    return 0;
  rel_done = (intptr_t)((g_opt_pie + DST_OFF_EM_SETSLEEPING_COMP_DONE) -
                        (uintptr_t)(stub + 54));
  rel_cont = (intptr_t)((g_opt_pie + DST_OFF_EM_SETSLEEPING_COMP_CONT) -
                        (uintptr_t)(stub + 66));
  if (rel_done < INT32_MIN || rel_done > INT32_MAX ||
      rel_cont < INT32_MIN || rel_cont > INT32_MAX)
    return 0;
  r_done = (int32_t)rel_done;
  r_cont = (int32_t)rel_cont;

  memset(stub, 0x90, 72);
  /* 0..6: cmpb $0x0, 0x1aa(%rdi)  [ent->mFlushed == 0?] */
  stub[0] = 0x80; stub[1] = 0xbf; stub[2] = 0xaa; stub[3] = 0x01;
  stub[4] = 0x00; stub[5] = 0x00; stub[6] = 0x00;
  /* 7..8: jne slow (54 - 9 = 0x2d) */
  stub[7] = 0x75; stub[8] = 0x2d;
  /* 9..15: cmpb $0x0, 0x220(%rbp) [mgr->mFlushingDone == 0?] */
  stub[9] = 0x80; stub[10] = 0xbd; stub[11] = 0x20; stub[12] = 0x02;
  stub[13] = 0x00; stub[14] = 0x00; stub[15] = 0x00;
  /* 16..17: jne slow (54 - 18 = 0x24) */
  stub[16] = 0x75; stub[17] = 0x24;
  /* 18..27: movabs rax, &g_flush_wake_batch */
  stub[18] = 0x48; stub[19] = 0xb8;
  memcpy(stub + 20, &addr_batch, sizeof(addr_batch));
  /* 28..31: cmpq $0x0, (%rax) */
  stub[28] = 0x48; stub[29] = 0x83; stub[30] = 0x38; stub[31] = 0x00;
  /* 32..33: je slow (54 - 34 = 0x14) */
  stub[32] = 0x74; stub[33] = 0x14;
  /* 34..43: movabs rax, &g_opt_empu_rm3_r31 */
  stub[34] = 0x48; stub[35] = 0xb8;
  memcpy(stub + 36, &addr_flag, sizeof(addr_flag));
  /* 44..46: cmpl $0x0, (%rax) */
  stub[44] = 0x83; stub[45] = 0x38; stub[46] = 0x00;
  /* 47..48: je slow (54 - 49 = 0x05) */
  stub[47] = 0x74; stub[48] = 0x05;
  /* 49..53: jmp 0x1bb48f (skip component awake loop) */
  stub[49] = 0xe9;
  memcpy(stub + 50, &r_done, sizeof(r_done));
  /* 54..60 (slow): mov 0xd0(%rdi), %rdx */
  stub[54] = 0x48; stub[55] = 0x8b; stub[56] = 0x97; stub[57] = 0xd0;
  stub[58] = 0x00; stub[59] = 0x00; stub[60] = 0x00;
  /* 61..65: jmp 0x1bb447 */
  stub[61] = 0xe9;
  memcpy(stub + 62, &r_cont, sizeof(r_cont));

  return opt_patch_mid_jmp(DST_OFF_EM_SETSLEEPING_COMP_LOOP, p_comp_loop,
                           sizeof(p_comp_loop), stub, 7,
                           "em_setsleep_comploop_74f") ? 1 : 0;
}

