/* =========================================================================
** Round 33B (Opt 74E + Idle-Frame Pre-Fault Reserve) Pure Unit-Testable Helpers
** ========================================================================= */
SJ_OPT_API void sj_map_tile_coords_pack_r33(float rx, float rz, double out[2])
{
  out[0] = (double)rx;
  out[1] = (double)rz;
}

SJ_OPT_API void sj_map_tile_xy_pack_r33(int32_t tx, int32_t ty, double out[2])
{
  out[0] = (double)tx;
  out[1] = (double)ty;
}

SJ_OPT_API int sj_dir_addcomp_precheck_r28(int has_ents_tab, int ents_has_mt,
                                           int has_inst_tab, int can_set_norehash,
                                           int has_mt_ref, int has_mgr_cache);

SJ_OPT_API int sj_dir_addcomp_precheck_r33(int ents_tab_ok, int ents_has_mt,
                                           int inst_tab_ok, int can_norehash,
                                           int allow_nothrow_rehash, int mt_ref_ok,
                                           int mgr_cache_ok, int *out_need_rehash)
{
  if (out_need_rehash) *out_need_rehash = 0;
  if (sj_dir_addcomp_precheck_r28(ents_tab_ok, ents_has_mt, inst_tab_ok,
                                  can_norehash, mt_ref_ok, mgr_cache_ok))
    return 1;
  if (allow_nothrow_rehash &&
      sj_dir_addcomp_precheck_r28(ents_tab_ok, ents_has_mt, inst_tab_ok,
                                  1, mt_ref_ok, mgr_cache_ok)) {
    if (out_need_rehash) *out_need_rehash = 1;
    return 1;
  }
  return 0;
}

SJ_OPT_API int sj_idle_prefault_should_run_r33(int enabled,
                                               uint64_t frame_elapsed_ns,
                                               uint32_t frames_since_refill,
                                               int init_done,
                                               uint64_t max_frame_ns,
                                               uint32_t cadence_frames)
{
  if (!enabled)
    return 0;
  if (frame_elapsed_ns >= max_frame_ns)
    return 0;
  if (!init_done)
    return 1;
  return (frames_since_refill >= cadence_frames) ? 1 : 0;
}

/* =========================================================================
** Round 34B (Opts 75A..D) Pure Unit-Testable Helpers
** ========================================================================= */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_GCSTR_HASH_CACHE_SIZE_R34 1024u
#define SJ_GCSTR_HASH_CACHE_MASK_R34 (SJ_GCSTR_HASH_CACHE_SIZE_R34 - 1u)
#define SJ_GCSTR_HASH_KEY_MAX_R34    44u

typedef struct SjGcstrHashSlotR34 {
  const void *gs;
  uint32_t    lj_hash;
  uint32_t    len;
  uint32_t    klei_hash;
  char        key[SJ_GCSTR_HASH_KEY_MAX_R34];
} SjGcstrHashSlotR34;

typedef struct SjRm3PreSerDirtyR34 {
  void   **items;
  uint32_t cnt;
  uint32_t cap;
  int      any_set;
  int      overflow;
} SjRm3PreSerDirtyR34;
#endif

SJ_OPT_API uint32_t sj_string_hash_fast_len(const char *s, size_t len);
SJ_OPT_API uint64_t sj_fe_tag_bloom_hash_r31(uint32_t tag);

SJ_OPT_API void *sj_ent_dense_pad_get_r34(const uint8_t *ent,
                                          void *const *dense,
                                          uint32_t dense_used)
{
  uint32_t idx;
  if (!ent || !dense)
    return NULL;
  idx = *(const uint32_t *)(ent + 0x1fc);
  if (idx == 0u || idx > dense_used)
    return NULL;
  {
    void *c = dense[idx - 1u];
    if (c && *(const void *const *)c == (const void *)ent)
      return c;
  }
  return NULL;
}

SJ_OPT_API int sj_set_pristine_can_skip_nv_r34(uint64_t node_count,
                                               uint8_t ever_dirty,
                                               uint8_t cur_dirty)
{
  return (node_count == 0ULL || (ever_dirty == 0u && cur_dirty == 0u)) ? 1 : 0;
}

SJ_OPT_API int sj_rm_gen_stamp_is_present_r34(const uint8_t *replica,
                                              uint32_t cur_gen)
{
  if (!replica || cur_gen == 0u)
    return 0;
  return (*(const uint32_t *)(replica + 0x18c) == cur_gen) ? 1 : 0;
}

SJ_OPT_API uint32_t sj_gcstr_hash_cache_lookup_r34(SjGcstrHashSlotR34 *cache,
                                                   const void *gs_ptr,
                                                   uint32_t lj_hash,
                                                   uint32_t len,
                                                   const char *s)
{
  uint32_t h;
  if (!s || len == 0u || s[0] == '\0')
    return 0u;
  if (!cache || len > SJ_GCSTR_HASH_KEY_MAX_R34)
    return sj_string_hash_fast_len(s, (size_t)len);
  {
    SjGcstrHashSlotR34 *sl = &cache[lj_hash & SJ_GCSTR_HASH_CACHE_MASK_R34];
    if (__builtin_expect(sl->gs == gs_ptr && sl->lj_hash == lj_hash &&
                         sl->len == len && memcmp(sl->key, s, len) == 0, 1))
      return sl->klei_hash;
    h = sj_string_hash_fast_len(s, (size_t)len);
    sl->gs = gs_ptr;
    sl->lj_hash = lj_hash;
    sl->len = len;
    sl->klei_hash = h;
    memcpy(sl->key, s, len);
    return h;
  }
}

SJ_OPT_API uint32_t sj_fe_pos_epoch_idx_r34(int32_t cx, int32_t cz)
{
  uint32_t h = ((uint32_t)cx * 73856093u) ^ ((uint32_t)cz * 19349663u);
  return h & SJ_FE_POS_EPOCH_MASK_R34;
}

SJ_OPT_API int sj_fe_bloom_add_tag_r34(uint64_t *added_bloom,
                                       uint64_t *global_epoch,
                                       uint32_t tag_hash)
{
  uint64_t next;
  if (!added_bloom || !global_epoch)
    return 0;
  next = (*added_bloom) | sj_fe_tag_bloom_hash_r31(tag_hash);
  if (__builtin_popcountll(next) >= 8) {
    *added_bloom = 0ULL;
    (*global_epoch)++;
    return 1;
  }
  *added_bloom = next;
  return 0;
}

SJ_OPT_API uint64_t sj_fe_bloom_eff_r34(uint64_t ent_bloom, uint64_t added_bloom)
{
  return ent_bloom | added_bloom;
}

SJ_OPT_API int sj_postupdate_should_use_ent_driven_r34(size_t fcnt,
                                                       size_t total_pool_ents,
                                                       int only_sound_follower,
                                                       int n_active_pools)
{
  if (!only_sound_follower || n_active_pools <= 0 || fcnt == 0u)
    return 0;
  return (fcnt * 2u < total_pool_ents) ? 1 : 0;
}

SJ_OPT_API void sj_rm3_preser_record_r34(SjRm3PreSerDirtyR34 *st, void *rep)
{
  if (!st || !rep)
    return;
  st->any_set = 1;
  if (st->overflow)
    return;
  if (!st->items || st->cnt >= st->cap) {
    st->overflow = 1;
    return;
  }
  st->items[st->cnt++] = rep;
}

SJ_OPT_API void sj_rm3_preser_remove_r34(SjRm3PreSerDirtyR34 *st, void *rep)
{
  uint32_t i;
  if (!st || !rep || !st->items || st->cnt == 0u)
    return;
  for (i = 0u; i < st->cnt; i++) {
    if (st->items[i] == rep) {
      st->cnt--;
      st->items[i] = st->items[st->cnt];
      return;
    }
  }
}

SJ_OPT_API uint32_t sj_rm3_preser_drain_r34(SjRm3PreSerDirtyR34 *st,
                                            void *const *all_reps,
                                            uint32_t all_cnt)
{
  uint32_t i, cleared = 0u;
  if (!st || !st->any_set)
    return 0u;
  if (!st->overflow && st->items) {
    for (i = 0u; i < st->cnt; i++) {
      uint8_t *r = (uint8_t *)st->items[i];
      if (r) {
        r[0x178] = 0u;
        cleared++;
      }
    }
  } else if (all_reps) {
    for (i = 0u; i < all_cnt; i++) {
      uint8_t *r = (uint8_t *)all_reps[i];
      if (r) {
        r[0x178] = 0u;
        cleared++;
      }
    }
  }
  st->cnt = 0u;
  st->any_set = 0;
  st->overflow = 0;
  return cleared;
}

SJ_OPT_API double sj_sim_realtime_ms_r34(int64_t ticks)
{
  float secs = (float)ticks / 1000000.0f;
  int32_t whole = (int32_t)secs;
  return (double)(whole * 1000);
}

SJ_OPT_API void sj_pf_tile_index_pack_r34(int32_t tx, int32_t tz, double out[2])
{
  out[0] = (double)tx;
  out[1] = (double)tz;
}

SJ_OPT_API int sj_klei_malloc_can_fast_r34(uint8_t track_flag)
{
  return (track_flag == 0u) ? 1 : 0;
}

/* =========================================================================
** Round 22 (Opt 64A-Fix + Opts 65A-65D) Pure Unit-Testable Kernels
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_BUILD_IDX_CACHE_SIZE 1024u
#define SJ_BUILD_IDX_CACHE_MASK (SJ_BUILD_IDX_CACHE_SIZE - 1u)
#define SJ_ANIM_IDX_CACHE_SIZE  2048u
#define SJ_ANIM_IDX_CACHE_MASK  (SJ_ANIM_IDX_CACHE_SIZE - 1u)

typedef struct SjBuildIdxCache {
  uint32_t idx[SJ_BUILD_IDX_CACHE_SIZE];
} SjBuildIdxCache;

typedef struct SjAnimIdxCache {
  uint32_t bank_idx[SJ_ANIM_IDX_CACHE_SIZE];
  uint32_t anim_idx[SJ_ANIM_IDX_CACHE_SIZE];
} SjAnimIdxCache;
#endif

/* Opt 64A-Fix: Physics sleep-skip mode decision kernel.
   Returns: 0 = already inactive (return immediately, 0 work),
            1 = empty components (instant skip),
            2 = inside FlushPendingEntities batch (use O(1) MT-cached scan),
            3 = outside batch with non-empty components (let JIT OnPhysicsSleep run). */
SJ_OPT_API int sj_phys_sleep_skip_mode_decide(int in_bullet, int in_defer,
                                              int in_flush_batch,
                                              int comps_empty)
{
  if (!in_bullet && !in_defer)
    return 0;
  if (comps_empty)
    return 1;
  if (in_flush_batch)
    return 2;
  return 3;
}

/* Opt 65A-1: Self-verifying O(1) direct-mapped index cache for cAnimManager::FindBuild.
   Entries in [beg, end) are sorted 24B structs: +0x00 uint32_t hash, +0x10 void *build.
   Always live-verifies hash directly against [beg, end) -> zero stale pointers possible. */
SJ_OPT_API void *sj_anim_find_build_lookup(const uint8_t *beg, const uint8_t *end,
                                           uint32_t hash, SjBuildIdxCache *cache,
                                           int *out_found)
{
  size_t n, lo, hi;
  uint32_t slot = 0;

  if (out_found) *out_found = 0;
  if (!beg || !end || end <= beg)
    return NULL;
  n = (size_t)(end - beg) / 24u;
  if (n == 0u)
    return NULL;

  if (cache) {
    uint32_t idx;
    slot = (hash * 2654435761u) & SJ_BUILD_IDX_CACHE_MASK;
    idx = cache->idx[slot];
    if ((size_t)idx < n) {
      const uint8_t *e = beg + (size_t)idx * 24u;
      if (*(const uint32_t *)e == hash) {
        if (out_found) *out_found = 1;
        return *(void *const *)(e + 16u);
      }
    }
  }

  lo = 0u;
  hi = n;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    uint32_t kh = *(const uint32_t *)(beg + mid * 24u);
    if (kh < hash)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo < n) {
    const uint8_t *e = beg + lo * 24u;
    if (*(const uint32_t *)e == hash) {
      if (cache)
        cache->idx[slot] = (uint32_t)lo;
      if (out_found) *out_found = 1;
      return *(void *const *)(e + 16u);
    }
  }
  return NULL;
}

/* Opt 65A-2: Self-verifying O(1) direct-mapped index cache for cAnimManager::FindAnim.
   Banks in [banks_beg, banks_end) are sorted 40B structs (+0x00 hash, +0x10 ab, +0x18 ae).
   Anims in [ab, ae) are sorted 80B structs (+0x00 hash, +0x10..+0x48 facing ptrs).
   Facing offset table verified against Build 765779 jump table at 0x44edec (facing 0..8). */
SJ_OPT_API void *sj_anim_find_anim_lookup(const uint8_t *banks_beg,
                                          const uint8_t *banks_end,
                                          uint32_t bank_hash, uint32_t anim_hash,
                                          uint32_t facing, SjAnimIdxCache *cache,
                                          int *out_found)
{
  static const uint8_t k_facing_off[9] = {
    0x30u, 0x18u, 0x10u, 0x38u, 0x28u, 0x20u, 0x48u, 0x40u, 0x30u
  };
  size_t nb, bi, na, ai, lo, hi;
  const uint8_t *be = NULL;
  const uint8_t *ab, *ae;
  uint32_t slot = 0;

  if (out_found) *out_found = 0;
  if (facing > 8u || !banks_beg || !banks_end || banks_end <= banks_beg)
    return NULL;
  nb = (size_t)(banks_end - banks_beg) / 40u;
  if (nb == 0u)
    return NULL;

  if (cache) {
    slot = ((bank_hash * 2654435761u) ^ (anim_hash * 2246822519u)) & SJ_ANIM_IDX_CACHE_MASK;
    bi = (size_t)cache->bank_idx[slot];
    if (bi < nb) {
      const uint8_t *cand_b = banks_beg + bi * 40u;
      if (*(const uint32_t *)cand_b == bank_hash) {
        be = cand_b;
        ab = *(const uint8_t *const *)(be + 0x10u);
        ae = *(const uint8_t *const *)(be + 0x18u);
        na = (ab && ae > ab) ? (size_t)(ae - ab) / 80u : 0u;
        ai = (size_t)cache->anim_idx[slot];
        if (ai < na) {
          const uint8_t *an = ab + ai * 80u;
          if (*(const uint32_t *)an == anim_hash) {
            if (out_found) *out_found = 1;
            return *(void *const *)(an + k_facing_off[facing]);
          }
        }
      }
    }
  }

  if (!be) {
    lo = 0u;
    hi = nb;
    while (lo < hi) {
      size_t mid = lo + ((hi - lo) >> 1);
      uint32_t kh = *(const uint32_t *)(banks_beg + mid * 40u);
      if (kh < bank_hash)
        lo = mid + 1u;
      else
        hi = mid;
    }
    if (lo >= nb || *(const uint32_t *)(banks_beg + lo * 40u) != bank_hash)
      return NULL;
    bi = lo;
    be = banks_beg + bi * 40u;
  }

  ab = *(const uint8_t *const *)(be + 0x10u);
  ae = *(const uint8_t *const *)(be + 0x18u);
  if (!ab || !ae || ae <= ab)
    return NULL;
  na = (size_t)(ae - ab) / 80u;
  lo = 0u;
  hi = na;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    uint32_t kh = *(const uint32_t *)(ab + mid * 80u);
    if (kh < anim_hash)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo >= na)
    return NULL;
  {
    const uint8_t *an = ab + lo * 80u;
    if (*(const uint32_t *)an != anim_hash)
      return NULL;
    if (cache) {
      cache->bank_idx[slot] = (uint32_t)bi;
      cache->anim_idx[slot] = (uint32_t)lo;
    }
    if (out_found) *out_found = 1;
    return *(void *const *)(an + k_facing_off[facing]);
  }
}

/* Opt 65C: Exact FindEntities_Registered uint16 tag-registration ID coercion
   matching Build 765779 0x1ce58b..0x1ce5a7 & 0x1ce6e8 (0.0 <= d < 65535.0). */
SJ_OPT_API uint16_t sj_find_ent_reg_id_from_double(double d)
{
  if (d >= 0.0 && d < 65535.0)
    return (uint16_t)(int32_t)d;
  return 0xffffu;
}

/* Opt 65D: Exact PathfinderProxy::IsClear option StringHash -> flags[0..5] slot
   matching Build 765779 0x0aae90..0x0aafb4. Returns -1 for unknown keys. */
SJ_OPT_API int sj_pathfinder_opt_hash_to_slot(uint32_t h)
{
  switch (h) {
    case 0x2583a46fu: return 0; /* ignorecreep -> flags[0] (0x22(%rsp)) */
    case 0x6080a217u: return 1; /* ignorewalls -> flags[1] (0x23(%rsp)) */
    case 0xdb2e7e95u: return 2; /* allowocean  -> flags[2] (0x24(%rsp)) */
    case 0x9390a778u: return 3; /* flags[3] (0x25(%rsp)) */
    case 0x173fbd9du: return 4; /* ignoreland  -> flags[4] (0x26(%rsp)) */
    case 0x5784f61fu: return 5; /* flags[5] (0x27(%rsp)) */
    default:          return -1;
  }
}

/* =========================================================================
** Round 23 (Opts 66A-66C) Pure Unit-Testable Kernels
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_BT_SLAB_NUM_CLASSES 5u
#define SJ_BT_SLAB_MAX_CHUNKS  64u

typedef struct SjBtSlabChunk {
  uintptr_t base;
  uintptr_t end;
} SjBtSlabChunk;

typedef struct SjBtSlabClass {
  size_t        slot_size;
  size_t        chunk_slots;
  void         *freelist;
  uint8_t      *bump;
  uint8_t      *bump_end;
  uint32_t      nchunks;
  uintptr_t     min_addr;
  uintptr_t     max_addr;
  SjBtSlabChunk chunks[SJ_BT_SLAB_MAX_CHUNKS];
} SjBtSlabClass;

typedef struct SjBtAlignedSlab {
  volatile int  lock;
  uintptr_t     global_min;
  uintptr_t     global_max;
  SjBtSlabClass cls[SJ_BT_SLAB_NUM_CLASSES];
} SjBtAlignedSlab;
#endif

/* Opt 66A: Map (size, alignment) to one of 5 aligned-16 Bullet slab classes,
   or -1 to fall through to Bullet's stock allocator. */
SJ_OPT_API int sj_bt_slab_class_for_size(size_t size, int alignment)
{
  if (size == 0u || alignment <= 0 || alignment > 16)
    return -1;
  if (size <= 64u)  return 0; /* btDbvtNode (48B), btDbvtProxy (56B), small arrays */
  if (size <= 80u)  return 1; /* btCapsuleShape (72B), btSphereShape, btCylinderShape */
  if (size <= 128u) return 2; /* btCompoundShape (120B), child arrays */
  if (size <= 256u) return 3; /* collision algorithms */
  if (size <= 672u) return 4; /* btRigidBody (664B = 0x298) */
  return -1;
}

static inline void sj_bt_slab_lock(SjBtAlignedSlab *s)
{
  while (__atomic_test_and_set(&s->lock, __ATOMIC_ACQUIRE)) {
    while (__atomic_load_n(&s->lock, __ATOMIC_RELAXED))
      __builtin_ia32_pause();
  }
}

static inline void sj_bt_slab_unlock(SjBtAlignedSlab *s)
{
  __atomic_clear(&s->lock, __ATOMIC_RELEASE);
}

SJ_OPT_API void sj_bt_slab_init(SjBtAlignedSlab *s)
{
  static const size_t k_slot_sizes[SJ_BT_SLAB_NUM_CLASSES]  = { 64u, 80u, 128u, 256u, 672u };
  static const size_t k_chunk_slots[SJ_BT_SLAB_NUM_CLASSES] = { 4096u, 2048u, 2048u, 1024u, 2048u };
  uint32_t i;
  if (!s) return;
  memset(s, 0, sizeof(*s));
  for (i = 0u; i < SJ_BT_SLAB_NUM_CLASSES; i++) {
    s->cls[i].slot_size   = k_slot_sizes[i];
    s->cls[i].chunk_slots = k_chunk_slots[i];
  }
}

static _Atomic int g_bt_workers_active_r31 = 0;

SJ_OPT_API void sj_bt_slab_set_workers_active_r31(int active)
{
  atomic_store_explicit(&g_bt_workers_active_r31, active ? 1 : 0, memory_order_release);
}

SJ_OPT_API void *sj_bt_slab_alloc(SjBtAlignedSlab *s, size_t size, int alignment)
{
  int ci;
  SjBtSlabClass *c;
  void *slot;

  if (!s) return NULL;
  ci = sj_bt_slab_class_for_size(size, alignment);
  if (ci < 0) return NULL;

  /* The physics pool cannot vouch for callers on other engine threads.
  ** Protect the free list and chunk metadata even when that pool is idle. */
  sj_bt_slab_lock(s);
  c = &s->cls[ci];
  slot = c->freelist;
  if (slot) {
    c->freelist = *(void **)slot;
    sj_bt_slab_unlock(s);
    return slot;
  }
  if (c->bump < c->bump_end) {
    uint8_t *r = c->bump;
    c->bump += c->slot_size;
    sj_bt_slab_unlock(s);
    return (void *)r;
  }
  if (c->nchunks >= SJ_BT_SLAB_MAX_CHUNKS) {
    sj_bt_slab_unlock(s);
    return NULL;
  }
  {
    size_t bytes = c->slot_size * c->chunk_slots;
    void *mem = NULL;
    uintptr_t b, e;
    if (posix_memalign(&mem, 64u, bytes) != 0 || !mem) {
      sj_bt_slab_unlock(s);
      return NULL;
    }
    b = (uintptr_t)mem;
    e = b + bytes;
    c->chunks[c->nchunks].base = b;
    c->chunks[c->nchunks].end  = e;
    c->nchunks++;
    if (c->min_addr == 0u || b < c->min_addr) c->min_addr = b;
    if (e > c->max_addr) c->max_addr = e;
    if (s->global_min == 0u || b < s->global_min) s->global_min = b;
    if (e > s->global_max) s->global_max = e;
    c->bump = (uint8_t *)mem + c->slot_size;
    c->bump_end = (uint8_t *)mem + bytes;
    sj_bt_slab_unlock(s);
    return mem;
  }
}

SJ_OPT_API int sj_bt_slab_free(SjBtAlignedSlab *s, void *ptr)
{
  uintptr_t a;
  uint32_t ci, k;

  if (!s || !ptr) return 0;
  a = (uintptr_t)ptr;
  sj_bt_slab_lock(s);
  if (s->global_min == 0u || a < s->global_min || a >= s->global_max) {
    sj_bt_slab_unlock(s);
    return 0;
  }
  for (ci = 0u; ci < SJ_BT_SLAB_NUM_CLASSES; ci++) {
    SjBtSlabClass *c = &s->cls[ci];
    if (c->nchunks == 0u || a < c->min_addr || a >= c->max_addr)
      continue;
    for (k = 0u; k < c->nchunks; k++) {
      if (a >= c->chunks[k].base && a < c->chunks[k].end) {
        *(void **)ptr = c->freelist;
        c->freelist = ptr;
        sj_bt_slab_unlock(s);
        return 1;
      }
    }
  }
  sj_bt_slab_unlock(s);
  return 0;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API void sj_bt_slab_destroy(SjBtAlignedSlab *s)
{
  uint32_t ci, k;
  if (!s) return;
  sj_bt_slab_lock(s);
  for (ci = 0u; ci < SJ_BT_SLAB_NUM_CLASSES; ci++) {
    SjBtSlabClass *c = &s->cls[ci];
    for (k = 0u; k < c->nchunks; k++)
      free((void *)c->chunks[k].base);
    c->nchunks = 0u;
    c->freelist = NULL;
    c->bump = c->bump_end = NULL;
    c->min_addr = c->max_addr = 0u;
  }
  s->global_min = s->global_max = 0u;
  sj_bt_slab_unlock(s);
}
#endif

/* Opt 66B: Exact Itanium C++ pointer-to-member-function resolver matching
   Luna's dispatch sequence (0x1ca600..0x1ca620). Returns 1 on valid target. */
SJ_OPT_API int sj_luna_resolve_mfunc(uintptr_t mfunc_raw, intptr_t adj,
                                     void *proxy, uintptr_t *out_fn,
                                     void **out_this)
{
  uint8_t *this_ptr;
  uintptr_t fn;
  if (!proxy || mfunc_raw == 0u || !out_fn || !out_this)
    return 0;
  this_ptr = (uint8_t *)proxy + adj;
  if ((mfunc_raw & 1u) != 0u) {
    const uint8_t *vtbl = *(const uint8_t *const *)this_ptr;
    if (!vtbl)
      return 0;
    fn = *(const uintptr_t *)(vtbl + (mfunc_raw - 1u));
  } else {
    fn = mfunc_raw;
  }
  if (fn == 0u)
    return 0;
  *out_fn = fn;
  *out_this = (void *)this_ptr;
  return 1;
}

/* Opt 66C: Inline libstdc++ SSO fast path for cEntity::SetPrefabName (0x1a9c30).
   ent+0x30: std::string (SSO when ptr == ent+0x40, len at +0x38, buf[16] at +0x40).
   ent+0x50: HashedString { uint32_t hash; uint32_t pad; const char *str=NULL; }.
   Returns 1 if handled inline, 0 to fall back to stock 0x1a9c30. */
SJ_OPT_API int sj_ent_set_prefab_sso_fast(uint8_t *ent, const char *name,
                                          uint32_t hash)
{
  size_t len;
  if (!ent || !name)
    return 0;
  if (*(uint8_t *const *)(ent + 0x30) != (ent + 0x40))
    return 0; /* Already heap-allocated std::string -> let stock handle it */
  len = 0u;
  while (len <= 15u && name[len] != '\0')
    len++;
  if (len > 15u)
    return 0; /* Exceeds 15-byte SSO capacity -> let stock allocate */
  memcpy(ent + 0x40, name, len + 1u);
  *(uint64_t *)(ent + 0x38) = (uint64_t)len;
  *(uint32_t *)(ent + 0x50) = hash;
  *(uint64_t *)(ent + 0x58) = 0u;
  return 1;
}

/* =========================================================================
** Round 24 (Opts 67A-67D) Pure Unit-Testable Kernels
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_BT_DAMP_CACHE_SIZE 8u

typedef struct SjBtDampCacheSlot {
  uint32_t damp_bits;
  uint32_t dt_bits;
  float    factor;
  uint32_t valid;
} SjBtDampCacheSlot;

typedef struct SjBtDampCache {
  SjBtDampCacheSlot slots[SJ_BT_DAMP_CACHE_SIZE];
} SjBtDampCache;

typedef struct SjBtUfElem {
  int32_t m_id;
  int32_t m_sz;
} SjBtUfElem;
#endif

/* Opt 67A: Zero-virtual-call inlined PostSerialize for 10/11 networked component
   classes (exact disassembly match against Build 765779). Returns 1 if handled
   inline, 0 to fall back to stock vtbl[0x88]/vtbl[0xb0]. */
SJ_OPT_API int sj_netcomp_comp_postser_inline_r24(uint8_t *comp,
                                                  uintptr_t pie_base)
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
    /* 0x14e950: inline when p30 == NULL; otherwise stock calls 0xc8a40(p30). */
    uint16_t d;
    if (*(void *const *)(comp + 0x30) != NULL)
      return 0;
    d = *(const uint16_t *)(comp + 0x1ba);
    if (d != 0u) {
      *(uint16_t *)(comp + 0x1b8) |= (uint16_t)(d & 0xef9fu);
      *(uint16_t *)(comp + 0x1ba) = 0u;
    }
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_ANIMSTATE) {
    /* 0x0af6c0: exact bitwise update of +0x9c and clear of +0xa0. */
    uint32_t d = *(const uint32_t *)(comp + 0xa0);
    uint32_t s = *(const uint32_t *)(comp + 0x9c);
    uint32_t r = ((d & 0x9efeffdfu) | s) ^ (d & 0x61010020u);
    if ((r & 4u) == 0u && comp[0x99] == 0u && *(const uint32_t *)(comp + 0x90) != 2u)
      r |= 4u;
    *(uint32_t *)(comp + 0x9c) = r;
    *(uint32_t *)(comp + 0xa0) = 0u;
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_PHYSICS) {
    /* 0x1281f0 */
    uint16_t d = *(const uint16_t *)(comp + 0xb4);
    if (d != 0u) {
      uint16_t s = *(const uint16_t *)(comp + 0xb2);
      *(uint16_t *)(comp + 0xb2) = (uint16_t)(((d & 0xfbfcu) | s) ^ (d & 0x0403u));
      *(uint16_t *)(comp + 0xb4) = 0u;
    }
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_SOUNDEMITTER) {
    /* 0x0ec040 */
    uint8_t d = comp[0x83];
    if (d != 0u) {
      comp[0x83] = 0u;
      comp[0x82] ^= (uint8_t)(d & 0x02u);
    }
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_DYNSHADOW) {
    /* 0x147970 */
    uint8_t d = comp[0x2a];
    if (d != 0u) {
      comp[0x2a] = 0u;
      comp[0x29] = (uint8_t)(((d & 0xfeu) | comp[0x29]) ^ (d & 0x01u));
    }
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_MINIMAP) {
    /* 0x0dc870 */
    uint8_t d = comp[0x3a];
    if (d != 0u) {
      comp[0x3a] = 0u;
      comp[0x39] = (uint8_t)(((d & 0xfcu) | comp[0x39]) ^ (d & 0x03u));
    }
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_LIGHT) {
    /* 0x13f710 */
    uint8_t d = comp[0x38];
    if (d != 0u) {
      comp[0x38] = 0u;
      comp[0x37] = (uint8_t)(((d & 0xbcu) | comp[0x37]) ^ (d & 0x43u));
    }
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_NET7148) {
    /* 0x0cb4f0 */
    uint8_t d = comp[0x4d];
    if (d != 0u) {
      comp[0x4d] = 0u;
      comp[0x4c] |= d;
    }
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_NET7BF8) {
    /* 0x1015e0 */
    comp[0x20] &= 0xfdu;
    return 1;
  }
  if (v_rva == DST_OFF_VTBL_COMP_NET6C28)
    return 1; /* 0x0bbcd0: literal ret */
  return 0; /* ShardClient or unknown -> call stock */
}

/* Opt 67A: Exact Uses32BitSize check for known networked components.
   Returns 1 for Net6C28 (0x0bbcc0), 0 for the other 10 classes (0x06ea50),
   or -1 if unknown. */
SJ_OPT_API int sj_netcomp_comp_uses_u32_size_r24(const uint8_t *comp,
                                                 uintptr_t pie_base)
{
  void *const *vtbl;
  void *fn;
  if (!comp)
    return -1;
  vtbl = *(void *const *const *)comp;
  if (!vtbl)
    return -1;
  fn = vtbl[0x98 / sizeof(void *)];
  if (fn == (void *)(pie_base + DST_OFF_COMP_USES32_FALSE))
    return 0;
  if (fn == (void *)(pie_base + DST_OFF_COMP_USES32_TRUE))
    return 1;
  return -1;
}

/* Opt 67A: Write 16-bit or 32-bit length header at byte-aligned bit_ofs
   matching RakNet BitStream endianness (is_net_order==0 => big-endian). */
SJ_OPT_API void sj_rm3_bitstream_write_len_hdr(uint8_t *buf, uint32_t bit_ofs,
                                               uint32_t len_bits, int is32,
                                               int is_net_order)
{
  uint8_t *p = buf + (bit_ofs >> 3);
  if (is32) {
    if (is_net_order) {
      p[0] = (uint8_t)(len_bits & 0xffu);
      p[1] = (uint8_t)((len_bits >> 8) & 0xffu);
      p[2] = (uint8_t)((len_bits >> 16) & 0xffu);
      p[3] = (uint8_t)((len_bits >> 24) & 0xffu);
    } else {
      p[0] = (uint8_t)((len_bits >> 24) & 0xffu);
      p[1] = (uint8_t)((len_bits >> 16) & 0xffu);
      p[2] = (uint8_t)((len_bits >> 8) & 0xffu);
      p[3] = (uint8_t)(len_bits & 0xffu);
    }
  } else {
    if (is_net_order) {
      p[0] = (uint8_t)(len_bits & 0xffu);
      p[1] = (uint8_t)((len_bits >> 8) & 0xffu);
    } else {
      p[0] = (uint8_t)((len_bits >> 8) & 0xffu);
      p[1] = (uint8_t)(len_bits & 0xffu);
    }
  }
}

/* Opt 67B-1: Cached powf(1.0f - damp, dt) for btRigidBody::applyDamping (0x36e6e0). */
SJ_OPT_API float sj_bt_damping_factor_cached(SjBtDampCache *c, float damp,
                                             float dt)
{
  uint32_t db = 0u, tb = 0u, idx;
  float factor;
  if (damp == 0.0f && isfinite(dt))
    return 1.0f;
  memcpy(&db, &damp, sizeof(db));
  memcpy(&tb, &dt, sizeof(tb));
  if (c) {
    idx = (db ^ (tb * 2654435761u)) & (SJ_BT_DAMP_CACHE_SIZE - 1u);
    if (c->slots[idx].valid &&
        c->slots[idx].damp_bits == db &&
        c->slots[idx].dt_bits == tb) {
      return c->slots[idx].factor;
    }
    factor = powf(1.0f - damp, dt);
    c->slots[idx].damp_bits = db;
    c->slots[idx].dt_bits = tb;
    c->slots[idx].factor = factor;
    c->slots[idx].valid = 1u;
    return factor;
  }
  return powf(1.0f - damp, dt);
}

/* Opt 67B-2: Zero-angular-velocity fast path for btRigidBody::predictIntegratedTransform
   (0x36d5d0). Skips Matrix->Quat->Mul->Norm->Matrix (~150 FP ops + 2 sqrt + 2 div)
   when angular velocity is (0, 0, 0). Returns 1 if handled, 0 to call stock. */
SJ_OPT_API int sj_bt_predict_integrated_zero_angvel(const uint8_t *body,
                                                    float dt, uint8_t *out_tr)
{
  uint32_t ax, ay, az;
  float b00, b01, b02, b10, b11, b12, b20, b21, b22;
  float ox, oy, oz, vx, vy, vz;
  if (!body || !out_tr)
    return 0;
  memcpy(&ax, body + 0x164, 4u);
  memcpy(&ay, body + 0x168, 4u);
  memcpy(&az, body + 0x16c, 4u);
  if (((ax | ay | az) & 0x7fffffffu) != 0u)
    return 0;
  /* Copy 3x3 basis rows first (safe even if out_tr aliases body+0x08). */
  memcpy(&b00, body + 0x08, 4u); memcpy(&b01, body + 0x0c, 4u); memcpy(&b02, body + 0x10, 4u);
  memcpy(&b10, body + 0x18, 4u); memcpy(&b11, body + 0x1c, 4u); memcpy(&b12, body + 0x20, 4u);
  memcpy(&b20, body + 0x28, 4u); memcpy(&b21, body + 0x2c, 4u); memcpy(&b22, body + 0x30, 4u);
  memcpy(&ox, body + 0x38, 4u);  memcpy(&oy, body + 0x3c, 4u);  memcpy(&oz, body + 0x40, 4u);
  memcpy(&vx, body + 0x154, 4u); memcpy(&vy, body + 0x158, 4u); memcpy(&vz, body + 0x15c, 4u);
  *(float *)(out_tr + 0x00) = b00; *(float *)(out_tr + 0x04) = b01;
  *(float *)(out_tr + 0x08) = b02; *(uint32_t *)(out_tr + 0x0c) = 0u;
  *(float *)(out_tr + 0x10) = b10; *(float *)(out_tr + 0x14) = b11;
  *(float *)(out_tr + 0x18) = b12; *(uint32_t *)(out_tr + 0x1c) = 0u;
  *(float *)(out_tr + 0x20) = b20; *(float *)(out_tr + 0x24) = b21;
  *(float *)(out_tr + 0x28) = b22; *(uint32_t *)(out_tr + 0x2c) = 0u;
  *(float *)(out_tr + 0x30) = ox + vx * dt;
  *(float *)(out_tr + 0x34) = oy + vy * dt;
  *(float *)(out_tr + 0x38) = oz + vz * dt;
  *(uint32_t *)(out_tr + 0x3c) = 0u;
  return 1;
}

/* Opt 67B-4: O(N) path-compression + already-sorted check + counting sort
   replacing O(N log N) quicksort in btUnionFind::sortIslands (0x3c5830). */
SJ_OPT_API int sj_bt_uf_sort_islands_kernel(SjBtUfElem *elems, int n,
                                            int32_t *counts, SjBtUfElem *tmp)
{
  int i, sorted = 1, prev = 0;
  int32_t acc;
  if (!elems || n <= 0)
    return 1;
  /* Pass 1: exact path compression + bounds validation + sorted check. */
  for (i = 0; i < n; i++) {
    int32_t x = i;
    int32_t p = elems[x].m_id;
    if (p < 0 || p >= n)
      return 0;
    while (p != x) {
      int32_t gp = elems[p].m_id;
      if (gp < 0 || gp >= n)
        return 0;
      elems[x].m_id = gp;
      x = gp;
      p = elems[x].m_id;
      if (p < 0 || p >= n)
        return 0;
    }
    elems[i].m_id = x;
    if (i > 0 && x < prev)
      sorted = 0;
    prev = x;
  }
  if (sorted || n <= 1)
    return 1;
  if (!counts || !tmp)
    return 0;
  memset(counts, 0, (size_t)n * sizeof(int32_t));
  for (i = 0; i < n; i++)
    counts[elems[i].m_id]++;
  acc = 0;
  for (i = 0; i < n; i++) {
    int32_t c = counts[i];
    counts[i] = acc;
    acc += c;
  }
  for (i = 0; i < n; i++) {
    int32_t dst = counts[elems[i].m_id]++;
    tmp[dst] = elems[i];
  }
  memcpy(elems, tmp, (size_t)n * sizeof(SjBtUfElem));
  return 1;
}

/* =========================================================================
** Round 25 (Opts 68A-68D) Pure Unit-Testable Kernels
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_TAG_ADD_CACHE_SIZE 2048u
#define SJ_TAG_ADD_CACHE_MASK (SJ_TAG_ADD_CACHE_SIZE - 1u)
#define SJ_TAG_ADD_KEY_MAX    48u

typedef struct SjTagAddSlot {
  const char *ptr;
  const char *interned;
  uint32_t    hash;
  uint32_t    len;
  char        key[SJ_TAG_ADD_KEY_MAX];
} SjTagAddSlot;
#endif

/* Opt 68A: Map known component vtable address to verified Build 765779 TypeID
   (eliminates virtual vtbl[0x38]() calls in Entity:Add* duplicate check and
   inlined AttachComponent). Returns 0 for unknown/subclass vtables. */
SJ_OPT_API uint32_t sj_ent_comp_vtable_to_tid_r25(uintptr_t comp_vtbl,
                                                  uintptr_t pie_base)
{
  uintptr_t rva;
  if (comp_vtbl < pie_base)
    return 0u;
  rva = comp_vtbl - pie_base;
  if (rva == DST_OFF_VTBL_COMP_TRANSFORM)    return DST_COMP_TYPEID_TRANSFORM;
  if (rva == DST_OFF_VTBL_COMP_ANIMSTATE)    return DST_COMP_TYPEID_ANIMSTATE;
  if (rva == DST_OFF_NETCOMP_VTBL)           return DST_COMP_TYPEID_NETWORK;
  if (rva == DST_OFF_VTBL_COMP_PHYSICS)      return DST_COMP_TYPEID_PHYSICS;
  if (rva == DST_OFF_VTBL_COMP_SOUNDEMITTER) return DST_COMP_TYPEID_SOUND;
  if (rva == DST_OFF_VTBL_COMP_FOLLOWER)     return DST_COMP_TYPEID_FOLLOWER;
  if (rva == DST_OFF_VTBL_COMP_MINIMAP)      return DST_COMP_TYPEID_MINIMAP;
  if (rva == DST_OFF_VTBL_COMP_LIGHT)        return DST_COMP_TYPEID_LIGHT;
  if (rva == DST_OFF_VTBL_COMP_DYNSHADOW)    return DST_COMP_TYPEID_DYNSHADOW;
  if (rva == DST_OFF_VTBL_COMP_NET7148)      return DST_COMP_TYPEID_NET7148;
  if (rva == DST_OFF_VTBL_COMP_NET7BF8)      return DST_COMP_TYPEID_NET7BF8;
  if (rva == DST_OFF_VTBL_COMP_NET6C28)      return DST_COMP_TYPEID_NET6C28;
  return 0u;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
/* Opt 68A: Find sorted insertion position for new_tid in sorted tids[0..n-1].
   Sets *out_exists = 1 iff tids[pos] == new_tid. */
SJ_OPT_API size_t sj_ent_attach_sorted_pos_u32(const uint32_t *tids, size_t n,
                                               uint32_t new_tid,
                                               int *out_exists)
{
  size_t lo = 0, hi = n;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    if (tids[mid] < new_tid)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (out_exists)
    *out_exists = (lo < n && tids[lo] == new_tid) ? 1 : 0;
  return lo;
}
#endif

/* Opt 68B: Unified 2048-slot NUL-safe pointer-indexed (hash + interned str)
   cache for Entity:AddTag. Avoids both SDBM re-hashing AND the second
   g_hs_intern_cache lookup on every cached Lua string literal! */
SJ_OPT_API int sj_tag_add_cache_lookup_r25(const SjTagAddSlot *cache,
                                           const char *s,
                                           uint32_t *out_hash,
                                           const char **out_interned)
{
  uint32_t idx;
  const SjTagAddSlot *sl;
  const char *a, *b;
  size_t k;

  if (!cache || !s || !s[0])
    return 0;
  idx = (uint32_t)((((uintptr_t)s >> 4) ^ ((uintptr_t)s >> 12)) &
                   SJ_TAG_ADD_CACHE_MASK);
  sl = &cache[idx];
  if (sl->ptr != s || !sl->interned)
    return 0;
  a = sl->key;
  b = s;
  k = 0;
  while (a[k] == b[k]) {
    if (a[k] == '\0') {
      if (out_hash) *out_hash = sl->hash;
      if (out_interned) *out_interned = sl->interned;
      return 1;
    }
    k++;
  }
  return 0;
}

SJ_OPT_API void sj_tag_add_cache_store_r25(SjTagAddSlot *cache, const char *s,
                                           size_t len, uint32_t hash,
                                           const char *interned)
{
  uint32_t idx;
  SjTagAddSlot *sl;
  if (!cache || !s || !interned || len == 0 || len >= SJ_TAG_ADD_KEY_MAX)
    return;
  idx = (uint32_t)((((uintptr_t)s >> 4) ^ ((uintptr_t)s >> 12)) &
                   SJ_TAG_ADD_CACHE_MASK);
  sl = &cache[idx];
  sl->ptr = s;
  sl->interned = interned;
  sl->hash = hash;
  sl->len = (uint32_t)len;
  memcpy(sl->key, s, len + 1u);
}

/* Opt 68B: Single-binary-search merged presence check + inline sorted insert
   for cTagSet (ent + 0x120).
   Returns: 1 = already present (caller skips tag-cache invalidation!),
            2 = inserted inline (dirty=1 set; caller invalidates ent+0x100/0x108),
            0 = SBO/heap full (caller calls stock 0x3463f0 + invalidates). */
SJ_OPT_API int sj_tagset_add_merged_u32(uint8_t *tagset, uint32_t hash)
{
  uint32_t *ptr = *(uint32_t **)(tagset + 0x30);
  uint32_t *heap = *(uint32_t **)(tagset + 0x38);
  uint32_t n = *(uint32_t *)(tagset + 0x40);
  uint32_t cap = *(uint32_t *)(tagset + 0x44);
  uint32_t lo = 0, hi = n, i;

  if (!ptr)
    return 0;

  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    if (ptr[mid] < hash)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo < n && ptr[lo] == hash)
    return 1; /* already present, dirty untouched */

  if (ptr == (uint32_t *)tagset) {
    if (n >= 12u)
      return 0; /* SBO full -> spill via 0x3463f0 */
  } else if (ptr == heap) {
    if (n >= cap)
      return 0; /* heap full -> grow via 0x3463f0 */
  } else {
    return 0;
  }

  for (i = n; i > lo; i--)
    ptr[i] = ptr[i - 1u];
  ptr[lo] = hash;
  *(uint32_t *)(tagset + 0x40) = n + 1u;
  tagset[0x48] = 1u;
  return 2;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
/* Opt 68C-1: Bit-exact CF_STATIC_OBJECT (bit 0) update matching
   btRigidBody::setMassProps (0x36ebe0): sets bit 0 iff (!isnan(mass) && mass == 0.0f),
   clears bit 0 otherwise (including NaN and ±inf). */
SJ_OPT_API uint32_t sj_phys_setshape_fix_flags_r25(uint32_t cur_flags,
                                                   float mass)
{
  uint32_t flags = cur_flags & ~1u;
  if (mass == 0.0f)
    flags |= 1u;
  return flags;
}
#endif

/* Opt 68C-2: Bit-exact btCompoundShape::calculateLocalInertia (0x3a03e0)
   for non-empty compound shapes with default getAabb/getMargin using cached
   m_localAabbMin (+0x38), m_localAabbMax (+0x48), and m_collisionMargin (+0x64). */
SJ_OPT_API void sj_bt_compound_calc_inertia_r25(const float local_aabb_min[3],
                                                const float local_aabb_max[3],
                                                float margin, float mass,
                                                float out_inertia[3])
{
  float hx = (local_aabb_max[0] - local_aabb_min[0]) * 0.5f + margin;
  float hy = (local_aabb_max[1] - local_aabb_min[1]) * 0.5f + margin;
  float hz = (local_aabb_max[2] - local_aabb_min[2]) * 0.5f + margin;
  float cx = (local_aabb_max[0] + local_aabb_min[0]) * 0.5f;
  float cy = (local_aabb_max[1] + local_aabb_min[1]) * 0.5f;
  float cz = (local_aabb_max[2] + local_aabb_min[2]) * 0.5f;
  float ax_min = cx - hx, ax_max = cx + hx;
  float ay_min = cy - hy, ay_max = cy + hy;
  float az_min = cz - hz, az_max = cz + hz;
  float lx = (ax_max - ax_min) * 0.5f;
  float ly = (ay_max - ay_min) * 0.5f;
  float lz = (az_max - az_min) * 0.5f;
  float m12 = mass / 12.0f;
  float lx2, ly2, lz2;

  lx = lx + lx;
  ly = ly + ly;
  lz = lz + lz;
  lx2 = lx * lx;
  ly2 = ly * ly;
  lz2 = lz * lz;
  out_inertia[0] = m12 * (ly2 + lz2);
  out_inertia[1] = m12 * (lx2 + lz2);
  out_inertia[2] = m12 * (lx2 + ly2);
}

/* =========================================================================
** Round 26 (Opts 69A-69E) Pure Unit-Testable Kernels
** ========================================================================= */

/* Opt 69B-1: Fused zero-angVel/no-CCD integrateTransforms + proceedToTransform
   body kernel. Matches 0x36d5d0 + 0x36f730 bit-for-bit while skipping
   updateInertiaTensor (0x36ed70) since m_worldTransform.basis is unchanged! */
SJ_OPT_API int sj_bt_integrate_body_zero_angvel_r26(uint8_t *body, float dt,
                                                    int use_ccd)
{
  uint32_t wx, wy, wz;
  float nx, ny, nz;

  /* Require non-static/non-kinematic (already checked by loop, defensive here). */
  if ((*(const uint32_t *)(body + 0xe0) & 3u) != 0u)
    return 0;

  /* Require CCD inactive on this body. */
  if (use_ccd) {
    float ccd = *(const float *)(body + 0x118);
    if ((ccd * ccd) != 0.0f)
      return 0;
  }

  /* Check angVel (+0x164..+0x16c) == (0, 0, 0) (both +0.0f and -0.0f). */
  memcpy(&wx, body + 0x164, 4);
  memcpy(&wy, body + 0x168, 4);
  memcpy(&wz, body + 0x16c, 4);
  if (((wx | wy | wz) & 0x7fffffffu) != 0u)
    return 0;

  /* Compute predicted origin: origin + linVel * dt (exact match 0x36d5d0). */
  nx = *(const float *)(body + 0x38) + *(const float *)(body + 0x154) * dt;
  ny = *(const float *)(body + 0x3c) + *(const float *)(body + 0x158) * dt;
  nz = *(const float *)(body + 0x40) + *(const float *)(body + 0x15c) * dt;

  /* proceedToTransform (0x36f7b0 for non-kinematic):
     1. m_interpolationWorldTransform (+0x48..+0x7f) = newTransform
     2. m_interpolationLinearVelocity (+0x88) = m_linearVelocity (+0x154)
     3. m_interpolationAngularVelocity (+0x98) = m_angularVelocity (+0x164)
     4. m_worldTransform.origin (+0x38..+0x47) = newOrigin (basis unchanged!) */
  memcpy(body + 0x48, body + 0x08, 48u);
  *(float *)(body + 0x78) = nx;
  *(float *)(body + 0x7c) = ny;
  *(float *)(body + 0x80) = nz;
  *(uint32_t *)(body + 0x84) = 0u;
  memcpy(body + 0x88, body + 0x154, 16u);
  memcpy(body + 0x98, body + 0x164, 16u);
  *(float *)(body + 0x38) = nx;
  *(float *)(body + 0x3c) = ny;
  *(float *)(body + 0x40) = nz;
  *(uint32_t *)(body + 0x44) = 0u;
  return 1;
}

/* Opt 69B-2: Fast path for btRigidBody::updateInertiaTensor (0x36ed70) when
   m_worldTransform.basis == Identity (100% of DST bodies since SetShape sets
   m_angularFactor = 0) and m_invInertiaLocal is finite. */
SJ_OPT_API int sj_bt_update_inertia_tensor_fast_r26(uint8_t *body)
{
  uint32_t b00, b01, b02, b10, b11, b12, b20, b21, b22;
  float ix, iy, iz;

  memcpy(&b00, body + 0x08, 4);
  memcpy(&b01, body + 0x0c, 4);
  memcpy(&b02, body + 0x10, 4);
  memcpy(&b10, body + 0x18, 4);
  memcpy(&b11, body + 0x1c, 4);
  memcpy(&b12, body + 0x20, 4);
  memcpy(&b20, body + 0x28, 4);
  memcpy(&b21, body + 0x2c, 4);
  memcpy(&b22, body + 0x30, 4);

  if (b00 != 0x3f800000u || b11 != 0x3f800000u || b22 != 0x3f800000u)
    return 0;
  if (((b01 | b02 | b10 | b12 | b20 | b21) & 0x7fffffffu) != 0u)
    return 0;

  ix = *(const float *)(body + 0x1a8);
  iy = *(const float *)(body + 0x1ac);
  iz = *(const float *)(body + 0x1b0);
  if (!(fabsf(ix) <= FLT_MAX && fabsf(iy) <= FLT_MAX && fabsf(iz) <= FLT_MAX))
    return 0;

  memset(body + 0x124, 0, 48u);
  *(float *)(body + 0x124) = ix;
  *(float *)(body + 0x138) = iy;
  *(float *)(body + 0x14c) = iz;
  return 1;
}

/* Opt 69B-3: Bit-exact single-body btDiscreteDynamicsWorld::updateActivationState
   kernel (0x364240..0x364420) with inlined setActivationState (0x38e530). */
static inline void sj_bt_set_act_state_inline(uint8_t *body, int32_t new_state)
{
  int32_t cur = *(const int32_t *)(body + 0xec);
  if ((uint32_t)(cur - 4) > 1u)
    *(int32_t *)(body + 0xec) = new_state;
}

SJ_OPT_API void sj_bt_update_activation_body_r26(uint8_t *body, float dt,
                                                 uint8_t disable_deact,
                                                 float deact_time)
{
  int32_t state = *(const int32_t *)(body + 0xec);

  if (((uint32_t)(state - 2) & ~2u) != 0u) {
    float vx = *(const float *)(body + 0x154);
    float vy = *(const float *)(body + 0x158);
    float vz = *(const float *)(body + 0x15c);
    float lt = *(const float *)(body + 0x1f4);
    float lv2 = vx * vx + vy * vy + vz * vz;
    if (lt * lt > lv2) {
      float wx = *(const float *)(body + 0x164);
      float wy = *(const float *)(body + 0x168);
      float wz = *(const float *)(body + 0x16c);
      float at = *(const float *)(body + 0x1f8);
      float av2 = wx * wx + wy * wy + wz * wz;
      if (at * at > av2) {
        *(float *)(body + 0xf0) += dt;
      } else {
        *(float *)(body + 0xf0) = 0.0f;
        sj_bt_set_act_state_inline(body, 0);
        state = *(const int32_t *)(body + 0xec);
      }
    } else {
      *(float *)(body + 0xf0) = 0.0f;
      sj_bt_set_act_state_inline(body, 0);
      state = *(const int32_t *)(body + 0xec);
    }
  }

  if (state == 4)
    return;

  if (!disable_deact && !(deact_time == 0.0f)) {
    if ((uint32_t)(state - 2) <= 1u || *(const float *)(body + 0xf0) > deact_time) {
      if ((*(const uint32_t *)(body + 0xe0) & 3u) != 0u) {
        sj_bt_set_act_state_inline(body, 2);
      } else if (state == 1) {
        sj_bt_set_act_state_inline(body, 3);
      } else if (*(const int32_t *)(body + 0xec) == 2) {
        *(int32_t *)(body + 0x120) += 2;
        memset(body + 0x154, 0, 32u);
      }
      return;
    }
  }
  sj_bt_set_act_state_inline(body, 1);
}

/* Exclusion-only area queries. A constant inner bound lets the compiler
   keep all tag splats in registers. The last vector may overlap its
   predecessor, but never reads beyond ecnt or observes a tag twice in
   any result. The operation is simply a membership test. */
static inline __attribute__((always_inline)) int
sj_find_ent_excludes(const uint32_t *tags, uint32_t ecnt,
                     const uint32_t *cant, uint32_t n)
{
  uint32_t i, j;
  for (i = 0; ; i += 4u) {
    __m128i v, hit;
    if (i > ecnt - 4u) i = ecnt - 4u;
    v = _mm_loadu_si128((const __m128i *)(const void *)(tags + i));
    hit = _mm_cmpeq_epi32(v, _mm_set1_epi32((int)cant[0]));
    for (j = 1u; j < n; j++)
      hit = _mm_or_si128(hit, _mm_cmpeq_epi32(v, _mm_set1_epi32((int)cant[j])));
    if (_mm_movemask_epi8(hit)) return 0;
    if (i == ecnt - 4u) return 1;
  }
}

/* Opt 69D-3: Single-pass SSE2 register-resident tag matcher for Sim::FindEntities.
   Loads each 4-tag chunk of etags ONCE and compares against all pre-splatted
   must/cant/oneof tags in XMM registers (eliminates repeated etags reloads for
   multi-tag queries like wateryprotection's 5 cant tags!). */
SJ_OPT_API int sj_find_ent_match_tags_sse2_r26(const uint32_t *etags, uint32_t ecnt,
                                               const uint32_t *must, uint32_t n_must,
                                               const uint32_t *cant, uint32_t n_cant,
                                               const uint32_t *oneof, uint32_t n_oneof)
{
  uint32_t i, j;
  uint32_t must_mask, oneof_hit;

  if (n_oneof > 0 && ecnt == 0)
    return 0;
  if (n_must > ecnt)
    return 0;
  if (n_must == 0 && n_cant == 0 && n_oneof == 0)
    return 1;
  if (ecnt == 0)
    return 1; /* n_oneof == 0 && n_must == 0 guaranteed above */

  if (n_must == 0 && n_oneof == 0 && ecnt >= 4u) {
    switch (n_cant) {
    case 1: return sj_find_ent_excludes(etags, ecnt, cant, 1);
    case 2: return sj_find_ent_excludes(etags, ecnt, cant, 2);
    case 3: return sj_find_ent_excludes(etags, ecnt, cant, 3);
    case 4: return sj_find_ent_excludes(etags, ecnt, cant, 4);
    case 5: return sj_find_ent_excludes(etags, ecnt, cant, 5);
    }
  }

  /* Fast single-pass SSE2 path for common query shapes (<=4 must, <=8 cant, <=4 oneof). */
  if (n_must <= 4u && n_cant <= 8u && n_oneof <= 4u) {
    __m128i vm[4], vc[8], vo[4];
    uint32_t want_must = (n_must > 0) ? ((1u << n_must) - 1u) : 0u;
    must_mask = 0u;
    oneof_hit = (n_oneof == 0) ? 1u : 0u;

    for (j = 0; j < n_must; j++)  vm[j] = _mm_set1_epi32((int)must[j]);
    for (j = 0; j < n_cant; j++)  vc[j] = _mm_set1_epi32((int)cant[j]);
    for (j = 0; j < n_oneof; j++) vo[j] = _mm_set1_epi32((int)oneof[j]);

    i = 0;
    for (; i + 4u <= ecnt; i += 4u) {
      __m128i v = _mm_loadu_si128((const __m128i *)(const void *)(etags + i));
      if (n_cant > 0) {
        __m128i acc = _mm_cmpeq_epi32(v, vc[0]);
        for (j = 1u; j < n_cant; j++)
          acc = _mm_or_si128(acc, _mm_cmpeq_epi32(v, vc[j]));
        if (_mm_movemask_epi8(acc) != 0)
          return 0;
      }
      if (must_mask != want_must) {
        for (j = 0; j < n_must; j++) {
          if ((must_mask & (1u << j)) == 0u &&
              _mm_movemask_epi8(_mm_cmpeq_epi32(v, vm[j])) != 0)
            must_mask |= (1u << j);
        }
      }
      if (!oneof_hit) {
        __m128i acc = _mm_cmpeq_epi32(v, vo[0]);
        for (j = 1u; j < n_oneof; j++)
          acc = _mm_or_si128(acc, _mm_cmpeq_epi32(v, vo[j]));
        if (_mm_movemask_epi8(acc) != 0)
          oneof_hit = 1u;
      }
    }
    for (; i < ecnt; i++) {
      uint32_t t = etags[i];
      for (j = 0; j < n_cant; j++) {
        if (t == cant[j])
          return 0;
      }
      if (must_mask != want_must) {
        for (j = 0; j < n_must; j++) {
          if (t == must[j])
            must_mask |= (1u << j);
        }
      }
      if (!oneof_hit) {
        for (j = 0; j < n_oneof; j++) {
          if (t == oneof[j]) {
            oneof_hit = 1u;
            break;
          }
        }
      }
    }
    return (must_mask == want_must && oneof_hit != 0u) ? 1 : 0;
  }

  /* General fallback for unusually large tag queries (>4 must, >8 cant, >4 oneof). */
  for (j = 0; j < n_cant; j++) {
    uint32_t lo = 0, hi = ecnt, key = cant[j];
    while (lo < hi) {
      uint32_t mid = lo + ((hi - lo) >> 1);
      if (etags[mid] < key) lo = mid + 1u;
      else hi = mid;
    }
    if (lo < ecnt && etags[lo] == key)
      return 0;
  }
  for (j = 0; j < n_must; j++) {
    uint32_t lo = 0, hi = ecnt, key = must[j];
    while (lo < hi) {
      uint32_t mid = lo + ((hi - lo) >> 1);
      if (etags[mid] < key) lo = mid + 1u;
      else hi = mid;
    }
    if (!(lo < ecnt && etags[lo] == key))
      return 0;
  }
  if (n_oneof > 0) {
    for (j = 0; j < n_oneof; j++) {
      uint32_t lo = 0, hi = ecnt, key = oneof[j];
      while (lo < hi) {
        uint32_t mid = lo + ((hi - lo) >> 1);
        if (etags[mid] < key) lo = mid + 1u;
        else hi = mid;
      }
      if (lo < ecnt && etags[lo] == key)
        return 1;
    }
    return 0;
  }
  return 1;
}

/* =========================================================================
** Round 27 (Opts 70A-70E) Pure Unit-Testable Kernels
** ========================================================================= */

/* Opt 70A-1: Single-body predictUnconstrainedMotion fast path (0x364150).
   Skips powf when linDamp==0, memoizes non-zero linDamp via SjBtDampCache,
   and inlines zero-angVel predictIntegratedTransform. */
SJ_OPT_API int sj_bt_predict_unconstrained_body_r27(uint8_t *body, float dt,
                                                    SjBtDampCache *dc)
{
  float avx, avy, avz;
  float lin_damp, ang_damp;

  if (!body || !dc)
    return 0;
  /* m_additionalDamping (+0x1e0) -> delegate to stock applyDamping. */
  if (body[0x1e0] != 0u)
    return 0;
  /* Non-finite or negative dt -> delegate to stock. */
  if (!(dt >= 0.0f && dt < 1e30f))
    return 0;
  /* Non-zero angular velocity -> delegate to stock (needs axis-angle quat). */
  avx = *(const float *)(body + 0x164);
  avy = *(const float *)(body + 0x168);
  avz = *(const float *)(body + 0x16c);
  if (avx != 0.0f || avy != 0.0f || avz != 0.0f)
    return 0;

  lin_damp = *(const float *)(body + 0x1d8);
  ang_damp = *(const float *)(body + 0x1dc);
  /* Guard NaN or >1.0 damping (1 - damp < 0 -> powf domain edge). */
  if (!(lin_damp >= 0.0f && lin_damp <= 1.0f) ||
      !(ang_damp >= 0.0f && ang_damp <= 1.0f))
    return 0;

  if (lin_damp != 0.0f) {
    float f = sj_bt_damping_factor_cached(dc, lin_damp, dt);
    *(float *)(body + 0x154) *= f;
    *(float *)(body + 0x158) *= f;
    *(float *)(body + 0x15c) *= f;
  }
  /* angVel is identically (0, 0, 0) and ang_damp in [0, 1] -> 0 * factor == 0
     (preserves +0.0f cleanly without calling powf). */
  return sj_bt_predict_integrated_zero_angvel(body, dt, body + 0x48);
}

/* Opt 74B-1: Check whether every child in ent+0x70..0x78 is a transformless
   classified child (e.g., inventoryitem_classified) skipped by UpdateTransform
   (0x15092f: ch+0x1c0 == NULL) and free of grandchildren/followers/scene_node/
   platform-walk tag. */
SJ_OPT_API int sj_ent_children_all_classified_r31(const uint8_t *ent)
{
  void *const *cbeg;
  void *const *cend;
  void *const *it;
  if (!ent) return 0;
  cbeg = *(void *const *const *)(ent + 0x70);
  cend = *(void *const *const *)(ent + 0x78);
  if (cbeg == cend) return 1;
  if (!cbeg || cend < cbeg) return 0;
  for (it = cbeg; it < cend; it++) {
    const uint8_t *ch = (const uint8_t *)(*it);
    uint32_t n;
    if (!ch || ch[0x1f4] != 0u)
      return 0;
    if (*(const void *const *)(ch + 0x1c0) != NULL)
      return 0;
    if (*(const void *const *)(ch + 0x70) != *(const void *const *)(ch + 0x78))
      return 0;
    if (*(const void *const *)(ch + 0x90) != *(const void *const *)(ch + 0x98))
      return 0;
    if (*(const void *const *)(ch + 0x1d0) != NULL)
      return 0;
    n = *(const uint32_t *)(ch + 0x160);
    if (n > 0u) {
      const uint32_t *tags = *(const uint32_t *const *)(ch + 0x150);
      uint32_t lo = 0u, hi = n;
      if (!tags) return 0;
      while (lo < hi) {
        uint32_t mid = lo + ((hi - lo) >> 1);
        if (tags[mid] < DST_TAG_HASH_PLATFORM_WALK) lo = mid + 1u;
        else hi = mid;
      }
      if (lo < n && tags[lo] == DST_TAG_HASH_PLATFORM_WALK)
        return 0;
    }
  }
  return 1;
}

/* Opt 70A-3: Guard kernel for cEntityManager::UpdateEntityPosition (0x1bb060)
   root-entity fast path (same-cell SpatialHash O(1) + inline tag 0x383225a1
   check + dist_sq <= 1.0f). */
SJ_OPT_API int sj_em_update_pos_can_fast_r27(const uint8_t *ent,
                                             uint8_t em_wake_enabled,
                                             float dx, float dy, float dz)
{
  const uint32_t *tags;
  uint32_t n, lo, hi;
  float dist_sq;

  if (!ent)
    return 0;
  /* Must have no platform children (+0x90..+0x98) and no children (+0x70..+0x78). */
  if (*(const void *const *)(ent + 0x90) != *(const void *const *)(ent + 0x98))
    return 0;
  if (*(const void *const *)(ent + 0x70) != *(const void *const *)(ent + 0x78))
    return 0;
  /* If entity has map/ocean node (+0x1d0) and is active (+0x1ac == 0), stock updates it. */
  if (*(const void *const *)(ent + 0x1d0) != NULL && ent[0x1ac] == 0u)
    return 0;
  /* If em wake-blast enabled (+0x220 != 0) and dist_sq > 1.0f (or NaN), fall back. */
  if (em_wake_enabled != 0u) {
    dist_sq = dx * dx + dy * dy + dz * dz;
    if (!(dist_sq <= 1.0f))
      return 0;
  }
  /* Inline sorted binary search for DST_TAG_HASH_PLATFORM_WALK (0x383225a1) in ent+0x120. */
  n = *(const uint32_t *)(ent + 0x160);
  if (n > 0u) {
    tags = *(const uint32_t *const *)(ent + 0x150);
    if (!tags)
      return 0;
    lo = 0u;
    hi = n;
    while (lo < hi) {
      uint32_t mid = lo + ((hi - lo) >> 1);
      if (tags[mid] < DST_TAG_HASH_PLATFORM_WALK) lo = mid + 1u;
      else hi = mid;
    }
    if (lo < n && tags[lo] == DST_TAG_HASH_PLATFORM_WALK)
      return 0;
  }
  return 1;
}

/* Opt 70A-4: SSE2 AABB overlap test matching btDbvtBroadphase cleanup loop
   (0x3949ff..0x394a3d `comiss; jb`) bit-for-bit including NaN semantics.
   Returns 1 iff overlapping on X,Y,Z (keep pair); 0 if separated/NaN (remove). */
SJ_OPT_API int sj_bt_dbvt_aabb_overlap_sse2_r27(const float a_min[4],
                                                const float a_max[4],
                                                const float b_min[4],
                                                const float b_max[4])
{
  __m128 amin = _mm_loadu_ps(a_min);
  __m128 amax = _mm_loadu_ps(a_max);
  __m128 bmin = _mm_loadu_ps(b_min);
  __m128 bmax = _mm_loadu_ps(b_max);
  /* _mm_cmpnge_ps(x, y) is true iff !(x >= y), i.e., x < y OR NaN —
     bit-exact to x86 `comiss y, x; jb remove`. */
  __m128 sep = _mm_or_ps(_mm_cmpnge_ps(amax, bmin),
                         _mm_cmpnge_ps(bmax, amin));
  return (_mm_movemask_ps(sep) & 0x7) == 0 ? 1 : 0;
}

/* Opt 70A-4: Branchless modular increment replacing `idiv` in dbvt cleanup. */
SJ_OPT_API int32_t sj_bt_dbvt_next_idx_r27(int32_t idx, int32_t cnt)
{
  if (cnt <= 0)
    return 0;
  idx++;
  return (idx >= cnt) ? 0 : idx;
}

/* Opt 70C: Pre-flush NetVar zero-cache guard & O(1) pristine tail-pop. */
SJ_OPT_API int sj_nv_preflush_should_skip_cache_r27(uint8_t post_flushed,
                                                    int has_existing_cache)
{
  return (post_flushed == 0u && !has_existing_cache) ? 1 : 0;
}

SJ_OPT_API int sj_nv_pristine_tail_pop_r27(void **q_beg, void ***q_end_ptr,
                                           const void *ent)
{
  int popped = 0;
  if (!q_beg || !q_end_ptr || !ent)
    return 0;
  while (*q_end_ptr > q_beg && *(*q_end_ptr - 1) == ent) {
    (*q_end_ptr)--;
    popped++;
  }
  return popped;
}

/* Opt 70D: Mutation-safe validation kernel for cached Luna registry MT Node*. */
SJ_OPT_API int sj_luna_cached_mt_valid_r27(const void *reg_tab,
                                           const void *cached_reg_tab,
                                           uint32_t reg_hmask,
                                           uint32_t cached_reg_hmask,
                                           const void *cached_node,
                                           const void *node_key_str,
                                           const void *cn_str,
                                           int node_val_istab,
                                           const void *node_val_tab,
                                           const void *mt)
{
  if (!reg_tab || reg_tab != cached_reg_tab)
    return 0;
  if (reg_hmask != cached_reg_hmask)
    return 0;
  if (!cached_node || !cn_str || node_key_str != cn_str)
    return 0;
  if (!node_val_istab || !mt || node_val_tab != mt)
    return 0;
  return 1;
}

/* Opt 70E: Direct-Bridge Entity:Retire Lua-reentry safety guard. */
SJ_OPT_API int sj_dir_ent_retire_is_nonreentrant_r27(const void *netcomp,
                                                     const void *ch_beg,
                                                     const void *ch_end,
                                                     const void *fl_beg,
                                                     const void *fl_end)
{
  if (netcomp != NULL)
    return 0;
  if (ch_beg != ch_end)
    return 0;
  if (fl_beg != fl_end)
    return 0;
  return 1;
}

#define SJ_LIN_COMP_TYPEID_PHYSICS_WAKER 0x248c82c7u

/* Verified on Build 765779 Linux Server (cEntity::Retire 0x1acac0 ->
   0x1acb50..0x1acb99, cPhysicsWaker::StaticTypeId 0x1438f0):
   mComponents is [ent+0xd0..ent+0xd8), sorted ascending by Itanium ABI
   vtable[+0x38] (slot 7) GetTypeId() vs 0x248c82c7u. */
static inline int sj_dir_ent_has_phys_waker_linux(const uint8_t *ent)
{
  typedef uint32_t (*get_tid_fn)(void *);
  void *const *beg = *(void *const *const *)(ent + 0xd0);
  void *const *end = *(void *const *const *)(ent + 0xd8);
  size_t lo = 0, hi;
  if (!beg || !end || end <= beg)
    return 0;
  hi = (size_t)(end - beg);
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    void *c = beg[mid];
    uint32_t tid;
    if (!c) return 1;
    tid = ((get_tid_fn)(*(void *const *const *)c)[7])(c);
    if (tid < SJ_LIN_COMP_TYPEID_PHYSICS_WAKER)
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo < (size_t)(end - beg)) {
    void *c = beg[lo];
    if (!c) return 1;
    if (((get_tid_fn)(*(void *const *const *)c)[7])(c) == SJ_LIN_COMP_TYPEID_PHYSICS_WAKER)
      return 1;
  }
  return 0;
}

SJ_OPT_API int sj_dir_ent_retire_is_nonreentrant_v2(const void *netcomp,
                                                    const void *ch_beg,
                                                    const void *ch_end,
                                                    const void *fl_beg,
                                                    const void *fl_end,
                                                    int has_phys_waker)
{
  if (has_phys_waker)
    return 0;
  return sj_dir_ent_retire_is_nonreentrant_r27(netcomp, ch_beg, ch_end, fl_beg, fl_end);
}

static inline int sj_dir_ent_retire_check_linux(const uint8_t *ent)
{
  if (!ent)
    return 1;
  if (!sj_dir_ent_retire_is_nonreentrant_r27(
          *(void *const *)(ent + 0x1b8),
          *(void *const *)(ent + 0x70), *(void *const *)(ent + 0x78),
          *(void *const *)(ent + 0xb0), *(void *const *)(ent + 0xb8)))
    return 0;
  if (sj_dir_ent_has_phys_waker_linux(ent))
    return 0;
  return 1;
}

/* =========================================================================
** Round 28 (Opts 71B-71F + 71A-Part1) Pure Unit-Testable Kernels
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_FLUSH_CLIENT_SNAP_MAX 64u

typedef struct SjFlushClientEntry {
  const void *player_ent;
  float       px;
  float       pz;
  uint64_t    client_bit;
} SjFlushClientEntry;

typedef struct SjFlushClientSnap {
  int                valid;
  uint32_t           count;
  SjFlushClientEntry entries[SJ_FLUSH_CLIENT_SNAP_MAX];
} SjFlushClientSnap;

#define SJ_BT_SOLVER_MAX_COLORS_128 128u

typedef struct SjBtColorPlan128 {
  int32_t n_colors;
  int32_t color_off[SJ_BT_SOLVER_MAX_COLORS_128 + 1u];
  int32_t overflow_off;
  int32_t overflow_cnt;
  int32_t fric_overflow_cnt;
} SjBtColorPlan128;
#endif

/* Opt 71B: Exact hoisted ServerSleepPred::operator() (0x2747c0 + 0x1b2a40)
   distance & vismask evaluation against pre-snapshotted connected clients. */
SJ_OPT_API int sj_server_sleep_pred_eval_r28(const SjFlushClientSnap *snap,
                                             const void *ent,
                                             const void *root_ent,
                                             float root_x, float root_z,
                                             int has_net,
                                             uint64_t cur_vismask,
                                             uint8_t cur_sleeping,
                                             int (*is_descendant_of)(const void *ent, const void *anc),
                                             uint64_t *out_awake_mask,
                                             uint8_t *out_should_sleep)
{
  static const float k_wake_r2  = 4096.0f;          /* 0x44980c: 64.0^2 */
  static const float k_sleep_r2 = 5898.240234375f;  /* 0x449810: 76.8^2 */
  uint64_t awake_mask = 0ULL;
  uint8_t should_sleep;
  uint32_t i;

  if (!snap || !snap->valid || !out_awake_mask || !out_should_sleep)
    return 0;
  (void)root_ent;

  if (snap->count == 0u) {
    /* Exact match to 0x27484e..0x2748f9 when connected-client map is empty:
       cl stays 1 (ent[0x1b1] == 1), r14 stays 0! */
    *out_awake_mask = 0ULL;
    *out_should_sleep = 1u;
    return 1;
  }

  if (has_net) {
    for (i = 0u; i < snap->count; i++) {
      const SjFlushClientEntry *ce = &snap->entries[i];
      if (is_descendant_of && is_descendant_of(ent, ce->player_ent)) {
        awake_mask |= ce->client_bit;
        continue;
      }
      {
        int is_sleeping_for_c = ((cur_vismask & ce->client_bit) != 0ULL) ? 1 : 0;
        float thresh = is_sleeping_for_c ? k_wake_r2 : k_sleep_r2;
        float dx = root_x - ce->px;
        float dz = root_z - ce->pz;
        float d2 = dx * dx + dz * dz;
        /* Exact match to 0x1b2a9c `comiss %xmm2, %xmm0; seta %al`:
           sleeps iff d2 > thresh; awake iff !(d2 > thresh). */
        if (!(d2 > thresh))
          awake_mask |= ce->client_bit;
      }
    }
    should_sleep = (awake_mask == 0ULL) ? 1u : 0u;
  } else {
    should_sleep = 1u;
    for (i = 0u; i < snap->count; i++) {
      const SjFlushClientEntry *ce = &snap->entries[i];
      float thresh = cur_sleeping ? k_wake_r2 : k_sleep_r2;
      float dx = root_x - ce->px;
      float dz = root_z - ce->pz;
      float d2 = dx * dx + dz * dz;
      if (!(d2 > thresh)) {
        should_sleep = 0u;
        break;
      }
    }
  }

  *out_awake_mask = awake_mask;
  *out_should_sleep = should_sleep;
  return 1;
}

/* Opt 71C-1: Stack-based SSE2 btDbvt::collideTV matching createProxy
   (0x393540..0x393790) + addOverlappingPair filter (0x397540) + prev_gid dedup. */
SJ_OPT_API int sj_bt_dbvt_collide_tv_sse2_r28(const uint8_t *root,
                                              const uint8_t *self_proxy,
                                              const uint8_t *self_leaf,
                                              const float q_min[4],
                                              const float q_max[4],
                                              int32_t prev_gid,
                                              int check_filter,
                                              void **out_other_proxies,
                                              int max_out)
{
  const uint8_t *stack[256];
  int sp = 0;
  int cnt = 0;
  uint16_t s_grp, s_msk;
  int32_t self_uid;
  __m128 qmin, qmax;

  if (!root || !self_proxy || !q_min || !q_max)
    return 0;

  s_grp = *(const uint16_t *)(self_proxy + 0x08);
  s_msk = *(const uint16_t *)(self_proxy + 0x0a);
  self_uid = *(const int32_t *)(self_proxy + 0x18);
  qmin = _mm_loadu_ps(q_min);
  qmax = _mm_loadu_ps(q_max);

  stack[sp++] = root;
  while (sp > 0) {
    const uint8_t *nd = stack[--sp];
    __m128 nmin = _mm_loadu_ps((const float *)(nd + 0x00));
    __m128 nmax = _mm_loadu_ps((const float *)(nd + 0x10));
    /* Bit-exact to 0x393540..0x3935a1 `comiss; jb` including NaN! */
    __m128 sep = _mm_or_ps(_mm_cmpnge_ps(qmax, nmin),
                           _mm_cmpnge_ps(nmax, qmin));
    if ((_mm_movemask_ps(sep) & 0x7) != 0)
      continue;

    if (*(const void *const *)(nd + 0x30) != NULL) {
      /* Internal node: push children[0] (+0x28) then children[1] (+0x30) matching 0x3935b5..0x3935d9. */
      if (sp + 2 > 256)
        return -1;
      stack[sp++] = *(const uint8_t *const *)(nd + 0x28);
      stack[sp++] = *(const uint8_t *const *)(nd + 0x30);
    } else if (nd != self_leaf) {
      uint8_t *other = *(uint8_t *const *)(nd + 0x28);
      if (!other || other == self_proxy)
        continue;
      /* Dedup new-vs-new pairs in bulk flush via uniqueId > prev_gid:
         emit iff other is pre-existing (<= prev_gid) OR self_uid > other_uid. */
      {
        int32_t other_uid = *(const int32_t *)(other + 0x18);
        if (other_uid > prev_gid && self_uid <= other_uid)
          continue;
      }
      if (check_filter) {
        uint16_t o_grp = *(const uint16_t *)(other + 0x08);
        uint16_t o_msk = *(const uint16_t *)(other + 0x0a);
        if ((s_grp & o_msk) == 0u || (o_grp & s_msk) == 0u)
          continue;
      }
      if (cnt >= max_out)
        return -1;
      out_other_proxies[cnt++] = other;
    }
  }
  return cnt;
}

/* Opt 71E-1: Clean-replica PostSerialize O(1) skip decision kernel. */
SJ_OPT_API int sj_netcomp_postser_can_skip_clean_r28(uint32_t last_mode,
                                                     uint32_t bs_bits,
                                                     uint8_t tag_dirty,
                                                     uint8_t nv_ever_dirty)
{
  return (last_mode == 2u && bs_bits == 0u &&
          tag_dirty == 0u && nv_ever_dirty == 0u) ? 1 : 0;
}

/* Opt 71E-3: Bit-writer helpers matching RakNet::BitStream (MSB-first within byte,
   rightAlignedBits=1 for WriteBits(u8, 6, 1) and WriteBits(u32_be, 32, 1)). */
static inline void sj_bs_buf_write_bit(uint8_t *buf, uint32_t *bit_pos, int bit)
{
  uint32_t bp = *bit_pos;
  uint32_t byte_i = bp >> 3;
  uint32_t bit_mod = bp & 7u;
  if (bit_mod == 0u)
    buf[byte_i] = 0u;
  if (bit)
    buf[byte_i] |= (uint8_t)(0x80u >> bit_mod);
  *bit_pos = bp + 1u;
}

static inline void sj_bs_buf_write_bits_u8_ra(uint8_t *buf, uint32_t *bit_pos,
                                              uint8_t val, uint32_t nbits)
{
  uint32_t k;
  for (k = 0u; k < nbits; k++) {
    uint32_t shift = (nbits - 1u) - k;
    sj_bs_buf_write_bit(buf, bit_pos, (int)((val >> shift) & 1u));
  }
}

static inline void sj_bs_buf_write_u32_wire(uint8_t *buf, uint32_t *bit_pos,
                                            uint32_t val, int is_net_order)
{
  uint32_t w = is_net_order ? val : __builtin_bswap32(val);
  uint32_t bp = *bit_pos;
  uint32_t byte_i = bp >> 3;
  uint32_t bit_mod = bp & 7u;
  if (bit_mod == 0u) {
    memcpy(buf + byte_i, &w, 4u);
    *bit_pos = bp + 32u;
  } else {
    /* MSB-first unaligned 32-bit write matching RakNet WriteBits(src, 32, true). */
    const uint8_t *sb = (const uint8_t *)&w;
    uint32_t rshift = bit_mod;
    uint32_t lshift = 8u - bit_mod;
    buf[byte_i + 0u] |= (uint8_t)(sb[0] >> rshift);
    buf[byte_i + 1u]  = (uint8_t)((sb[0] << lshift) | (sb[1] >> rshift));
    buf[byte_i + 2u]  = (uint8_t)((sb[1] << lshift) | (sb[2] >> rshift));
    buf[byte_i + 3u]  = (uint8_t)((sb[2] << lshift) | (sb[3] >> rshift));
    buf[byte_i + 4u]  = (uint8_t)(sb[3] << lshift);
    *bit_pos = bp + 32u;
  }
}

/* Opt 71E-3: Zero-alloc bit-exact cEntity::SerializeTags (0x1aa7e0) encoder.
   Reproduces EVERY branch of Build 765779 0x1aa7e0..0x1ab060 bit-for-bit! */
SJ_OPT_API int sj_ent_serialize_tags_encode_r28(const uint32_t *cur, uint32_t n_cur,
                                                const uint32_t *prev, uint32_t n_prev,
                                                int has_prev_vec,
                                                uint8_t dirty_flag, uint8_t ever_tags_bit,
                                                uint8_t full_sync, int is_net_order,
                                                uint8_t *out_buf, uint32_t out_cap_bits,
                                                uint32_t *io_bit_pos)
{
  uint32_t bp;
  if (!out_buf || !io_bit_pos)
    return -1;
  bp = *io_bit_pos;

  /* 0x1aa80e..0x1aa825 & 0x1aaa00..0x1aaa30: clean & not full-sync with ever_tags */
  if ((ever_tags_bit == 0u || full_sync == 0u) && dirty_flag == 0u) {
    if (bp + 3u > out_cap_bits) return -1;
    sj_bs_buf_write_bit(out_buf, &bp, 0);
    sj_bs_buf_write_bit(out_buf, &bp, 0);
    sj_bs_buf_write_bit(out_buf, &bp, 0);
    *io_bit_pos = bp;
    return 0;
  }

  /* 0x1aa82c: >63 tags triggers assertion/fallback in stock. */
  if (n_cur > 63u || n_prev > 63u)
    return -1;

  /* 0x1aa868..0x1aa89c & 0x1aabe0..0x1aaee0: empty / full-sync fast cases. */
  if (!has_prev_vec || n_prev == 0u) {
    if (n_cur == 0u) {
      if (full_sync) {
        /* 0x1aaee0: Write0, Write1, return 1 */
        if (bp + 2u > out_cap_bits) return -1;
        sj_bs_buf_write_bit(out_buf, &bp, 0);
        sj_bs_buf_write_bit(out_buf, &bp, 1);
        *io_bit_pos = bp;
        return 1;
      } else {
        /* 0x1aad67: Write0, Write0, Write0, return 0 */
        if (bp + 3u > out_cap_bits) return -1;
        sj_bs_buf_write_bit(out_buf, &bp, 0);
        sj_bs_buf_write_bit(out_buf, &bp, 0);
        sj_bs_buf_write_bit(out_buf, &bp, 0);
        *io_bit_pos = bp;
        return 0;
      }
    }
    /* Fall through to full dump (0x1aabf0) */
    {
      uint32_t i;
      if (bp + 8u + n_cur * 32u > out_cap_bits) return -1;
      sj_bs_buf_write_bit(out_buf, &bp, 1);
      sj_bs_buf_write_bit(out_buf, &bp, 1);
      sj_bs_buf_write_bits_u8_ra(out_buf, &bp, (uint8_t)n_cur, 6u);
      for (i = 0u; i < n_cur; i++)
        sj_bs_buf_write_u32_wire(out_buf, &bp, cur[i], is_net_order);
      *io_bit_pos = bp;
      return 1;
    }
  }

  /* has_prev_vec && n_prev > 0 */
  if (n_cur == 0u) {
    /* 0x1aaee0: Write0, Write1, return 1 */
    if (bp + 2u > out_cap_bits) return -1;
    sj_bs_buf_write_bit(out_buf, &bp, 0);
    sj_bs_buf_write_bit(out_buf, &bp, 1);
    *io_bit_pos = bp;
    return 1;
  }

  if (full_sync) {
    /* 0x1aabf0: Write1, Write1, WriteBits(n_cur, 6, 1), all cur[0..n_cur) */
    uint32_t i;
    if (bp + 8u + n_cur * 32u > out_cap_bits) return -1;
    sj_bs_buf_write_bit(out_buf, &bp, 1);
    sj_bs_buf_write_bit(out_buf, &bp, 1);
    sj_bs_buf_write_bits_u8_ra(out_buf, &bp, (uint8_t)n_cur, 6u);
    for (i = 0u; i < n_cur; i++)
      sj_bs_buf_write_u32_wire(out_buf, &bp, cur[i], is_net_order);
    *io_bit_pos = bp;
    return 1;
  }

  /* Incremental sync with n_prev > 0 && n_cur > 0 (0x1aa89d..0x1aaf91):
     Exact match to stock Build 765779 Loop 1 (cur \ prev) + Loop 2 (cur & prev).
     Because 0x1aa8cb sets f=n_prev and 0x1aa8e8 does f++ on match, 2*f >= n_prev
     always holds for n_prev<=63, so stock emits added tags followed by common
     tags (total == n_cur) with header (1, 1, 6-bit n_cur)! */
  {
    uint32_t out_tags[64];
    uint32_t n_out = 0u;
    uint32_t ic = 0u, ip = 0u;
    uint32_t k;

    /* Loop 1 (0x1aa8f6..0x1aa95e): emit added tags (cur \ prev). */
    while (ic < n_cur) {
      if (ip < n_prev && cur[ic] >= prev[ip]) {
        if (cur[ic] == prev[ip])
          ic++;
        ip++;
      } else {
        out_tags[n_out++] = cur[ic++];
      }
    }
    /* Loop 2 (0x1aa9b9..0x1aa9f0): if n_out < n_cur, emit common tags (cur & prev). */
    if (n_out < n_cur) {
      ic = 0u;
      ip = 0u;
      while (ic < n_cur && ip < n_prev) {
        if (cur[ic] < prev[ip]) {
          ic++;
        } else if (cur[ic] > prev[ip]) {
          ip++;
        } else {
          out_tags[n_out++] = cur[ic++];
          ip++;
        }
      }
    }
    /* 0x1aaf58: n_out == n_cur -> Write1, Write1, WriteBits(n_out, 6, 1), out_tags[0..n_out). */
    if (bp + 8u + n_out * 32u > out_cap_bits) return -1;
    sj_bs_buf_write_bit(out_buf, &bp, 1);
    sj_bs_buf_write_bit(out_buf, &bp, 1);
    sj_bs_buf_write_bits_u8_ra(out_buf, &bp, (uint8_t)n_out, 6u);
    for (k = 0u; k < n_out; k++)
      sj_bs_buf_write_u32_wire(out_buf, &bp, out_tags[k], is_net_order);
    *io_bit_pos = bp;
    return 1;
  }
}

/* Opt 71E-4: Fast byte-aligned Reset+Copy for RakNet::BitStream when dst is
   reset (*dst_bits_used == 0) and *src_read_off == 0 with sufficient capacity. */
SJ_OPT_API int sj_bs_fast_copy_reset_r28(uint8_t *dst_data, uint32_t dst_alloc_bits,
                                         uint32_t *dst_bits_used, uint32_t *dst_read_off,
                                         const uint8_t *src_data, uint32_t src_bits_used,
                                         uint32_t *src_read_off)
{
  uint32_t nbytes;
  if (!dst_data || !dst_bits_used || !dst_read_off || !src_read_off)
    return 0;
  if (*dst_bits_used != 0u || *src_read_off != 0u)
    return 0;
  if (src_bits_used == 0u)
    return 1;
  if (!src_data || src_bits_used > dst_alloc_bits)
    return 0;
  nbytes = (src_bits_used + 7u) >> 3;
  memcpy(dst_data, src_data, nbytes);
  if ((src_bits_used & 7u) != 0u) {
    /* Zero unused low padding bits in final byte to match bit-by-bit Write. */
    uint8_t mask = (uint8_t)(0xffu << (8u - (src_bits_used & 7u)));
    dst_data[nbytes - 1u] &= mask;
  }
  *dst_bits_used = src_bits_used;
  *src_read_off = src_bits_used;
  return 1;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
/* Opt 71F-1: Variadic Physics:SetCollisionMask (1..6 masks) combiner. */
SJ_OPT_API int16_t sj_phys_pack_coll_mask_r28(const uint32_t *masks, int count)
{
  uint32_t m = 0u;
  int i;
  if (!masks || count <= 0)
    return 0;
  for (i = 0; i < count; i++)
    m |= masks[i];
  return (int16_t)m;
}
#endif

/* Opt 71A-Part2: Pure pre-mutation & decision kernels for Direct-Bridge
   Entity:Add*, Sim:CreateEntity, Entity:SetParent(ent), and net_entity:set(inst). */
SJ_OPT_API int sj_dir_addcomp_precheck_r28(int has_ents_tab, int ents_has_mt,
                                           int has_inst_tab, int can_setstr,
                                           int has_mt_ref, int has_factory_clist)
{
  if (!has_ents_tab || ents_has_mt || !has_inst_tab || !can_setstr ||
      !has_mt_ref || !has_factory_clist)
    return 0;
  return 1;
}

SJ_OPT_API int sj_dir_createent_precheck_r28(int has_ents_tab, int ents_has_mt,
                                             uint32_t next_guid, int can_setint,
                                             int has_mt_ref, int has_str_entity)
{
  if (!has_ents_tab || ents_has_mt || !has_mt_ref || !has_str_entity)
    return 0;
  if (next_guid > (uint32_t)INT32_MAX || !can_setint)
    return 0;
  return 1;
}

SJ_OPT_API int sj_dir_setparent_decide_r28(const void *ent, const void *cur_parent,
                                           const void *new_parent, uint8_t pre_flush_flag)
{
  if (!ent || cur_parent == new_parent)
    return 0; /* No-op (zero Lua possible). */
  if (pre_flush_flag == 0u || ent == new_parent)
    return -1; /* Post-flush (0x1b2ff0 could re-enter Lua) or self-parent -> bail! */
  return 1; /* Pre-flush & distinct parent -> mathematically zero Lua re-entry. */
}

SJ_OPT_API uint64_t sj_nv_entity_extract_netid_r28(const uint8_t *ent)
{
  const uint8_t *net;
  if (!ent)
    return UINT64_MAX;
  net = *(const uint8_t *const *)(ent + 0x1b8);
  if (!net)
    return UINT64_MAX;
  return *(const uint64_t *)(net + 0x28);
}

