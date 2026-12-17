/* =========================================================================
** Opt 10: cEntity NetVar Dirty Bitset + Fix Forced 0x1a9=0x02
**         + ComponentWallUpdate O(1) Dedup
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_NV_MAX_VARS         256u
#define SJ_NV_MASK_WORDS       (SJ_NV_MAX_VARS / 64u)
#define SJ_NV_EV_DIRTY_MAX     32u
#define SJ_NV_EV_DIRTY_INLINE  4u

typedef struct SjEntNetCache {
  void *ent;
  uint8_t **vars;
  uint64_t dirty_mask[SJ_NV_MASK_WORDS];
  uint64_t nondefault_mask[SJ_NV_MASK_WORDS];
  uint64_t event_mask[SJ_NV_MASK_WORDS];
  uint32_t layout_gen;
  uint16_t count;
  uint16_t vars_cap;
  uint8_t mask_words;
  uint8_t layout_dirty;
  uint8_t has_unknown_dirty;
  uint8_t in_wall_queue;
  uint8_t ev_dirty_cnt;
  uint8_t ev_dirty_overflow;
  uint8_t ev_dirty_pad[2];
  uint8_t *inline_vars[4];
  uint8_t *ev_dirty_inline[SJ_NV_EV_DIRTY_INLINE];
  uint8_t **ev_dirty_list;
} SjEntNetCache;
#endif

typedef struct SjRbNode {
  int32_t color;
  int32_t pad;
  struct SjRbNode *parent;
  struct SjRbNode *left;
  struct SjRbNode *right;
  uint32_t hash;
  uint32_t pad2;
  uint8_t *val;
} SjRbNode;

typedef struct SjEntCacheSlot {
  uintptr_t key; /* 0 = empty, 1 = tombstone, else cEntity* */
  SjEntNetCache *val;
} SjEntCacheSlot;

typedef int (*nv_lua_fn)(void *nv, void *L);
typedef uint8_t (*nv_ser_fn)(void *nv, void *bs);
typedef void (*ent_ser_fn)(void *ent, void *bs, uint8_t fullSync);
typedef uint8_t (*ent_ser_lua_fn)(void *ent, void *bs, uint8_t fullSync);
typedef void (*ent_void_fn)(void *ent);
typedef void (*ent_reg_nv_fn)(void *ent, uint32_t hash, void *nv);
typedef void (*sim_push_ev_fn)(void *sim, const char *name, uint32_t guid);

#define SJ_ENT_CACHE_FREELIST_MAX 2048u
#define SJ_EV_DIRTY_SLAB_FREELIST_MAX 1024u
static SjEntCacheSlot *g_ent_cache_slots = NULL;
static size_t g_ent_cache_cap = 0;
static size_t g_ent_cache_size = 0;
static size_t g_ent_cache_used = 0;
static SjEntNetCache *g_ent_cache_freelist = NULL;
static size_t g_ent_cache_freelist_cnt = 0;
/* Opt 75A-1: 1-based dense pool indexed directly by cEntity+0x1fc (0 = none). */
static SjEntNetCache **g_ent_cache_dense_r34 = NULL;
static uint32_t g_ent_cache_dense_cap_r34 = 0u;
static uint32_t g_ent_cache_dense_used_r34 = 0u;
static uint32_t *g_ent_cache_free_ids_r34 = NULL;
static uint32_t g_ent_cache_free_ids_cnt_r34 = 0u;
static uint32_t g_ent_cache_free_ids_cap_r34 = 0u;
#ifndef STARVEJIT_OPT_UNIT_TEST
static uint8_t **g_ev_dirty_slab_freelist = NULL;
static size_t g_ev_dirty_slab_freelist_cnt = 0;
#endif
static uint32_t g_nv_layout_gen = 1u;
static int g_opt_netvar_evfast = 1;

#define SJ_NV_NUM_TYPES 15
static nv_lua_fn      g_orig_nv_set[SJ_NV_NUM_TYPES];
static nv_lua_fn      g_orig_nv_set_local[SJ_NV_NUM_TYPES];
static ent_ser_fn     g_orig_ent_serialize        = NULL;
static ent_ser_lua_fn g_orig_ent_serialize_lua    = NULL;
static ent_void_fn    g_orig_ent_post_serialize   = NULL;
static ent_void_fn    g_orig_ent_set_pristine     = NULL;
static ent_void_fn    g_orig_ent_mark_all_dirty   = NULL;
static ent_reg_nv_fn  g_orig_ent_register_nv      = NULL;
static ent_void_fn    g_orig_ent_push_dirty_ev    = NULL;
static ent_void_fn    g_orig_ent_dtor             = NULL;

static inline const SjRbNode *sj_rb_next(const SjRbNode *x)
{
  if (x->right != NULL) {
    x = x->right;
    while (x->left != NULL) x = x->left;
    return x;
  }
  const SjRbNode *y = x->parent;
  while (x == y->right) {
    x = y;
    y = y->parent;
  }
  if (x->right != y)
    x = y;
  return x;
}

SJ_OPT_API void sj_bs_write_zero_bits_raw(uint32_t *bits_used, uint8_t *data,
                                          uint32_t count)
{
  uint32_t bit_pos, end_bit, first_byte, last_byte_excl;
  if (count == 0) return;
  bit_pos = *bits_used;
  end_bit = bit_pos + count;
  first_byte = (bit_pos + 7u) >> 3;
  last_byte_excl = (end_bit + 7u) >> 3;
  if (last_byte_excl > first_byte)
    memset(data + first_byte, 0, (size_t)(last_byte_excl - first_byte));
  *bits_used = end_bit;
}

static inline void sj_bs_write_zero_bits(void *bs, uint32_t count)
{
  typedef void (*bs_add_bits_fn)(void *bs, uint32_t nbits);
  uint8_t *b = (uint8_t *)bs;
  if (count == 0) return;
  ((bs_add_bits_fn)(g_opt_pie + DST_OFF_BS_ADD_BITS_REALLOC))(bs, count);
  uint32_t *bits_used = (uint32_t *)b;
  uint32_t bits_alloc = *(const uint32_t *)(b + 0x04);
  uint8_t *data = *(uint8_t **)(b + 0x10);
  if (!data || (uint64_t)(*bits_used) + (uint64_t)count > (uint64_t)bits_alloc)
    return;
  sj_bs_write_zero_bits_raw(bits_used, data, count);
}

static uint8_t **sj_ev_dirty_slab_alloc(void)
{
#ifndef STARVEJIT_OPT_UNIT_TEST
  if (g_ev_dirty_slab_freelist) {
    uint8_t **slab = g_ev_dirty_slab_freelist;
    g_ev_dirty_slab_freelist = (uint8_t **)slab[0];
    if (g_ev_dirty_slab_freelist_cnt > 0) g_ev_dirty_slab_freelist_cnt--;
    return slab;
  }
#endif
  return (uint8_t **)malloc(SJ_NV_EV_DIRTY_MAX * sizeof(uint8_t *));
}

static void sj_ev_dirty_slab_free(uint8_t **slab)
{
  if (!slab) return;
#ifndef STARVEJIT_OPT_UNIT_TEST
  if (g_ev_dirty_slab_freelist_cnt < SJ_EV_DIRTY_SLAB_FREELIST_MAX) {
    slab[0] = (uint8_t *)g_ev_dirty_slab_freelist;
    g_ev_dirty_slab_freelist = slab;
    g_ev_dirty_slab_freelist_cnt++;
    return;
  }
#endif
  free(slab);
}

SJ_OPT_API void sj_ent_cache_clear_ev_dirty(SjEntNetCache *c)
{
  if (c->ev_dirty_list && c->ev_dirty_list != c->ev_dirty_inline) {
    sj_ev_dirty_slab_free(c->ev_dirty_list);
  }
  c->ev_dirty_list = NULL;
  c->ev_dirty_cnt = 0;
  c->ev_dirty_overflow = 0;
}

SJ_OPT_API void sj_ent_cache_free_vars(SjEntNetCache *c)
{
  if (c->vars && c->vars != c->inline_vars)
    free(c->vars);
  c->vars = NULL;
  c->vars_cap = 0;
  sj_ent_cache_clear_ev_dirty(c);
}

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjEntCacheMru {
  const void *ent[2];
  void       *val[2];
  const void *miss_ent;
  uint32_t    next_evict;
} SjEntCacheMru;
#endif

static SjEntCacheMru g_ent_cache_mru;

/* Opt 61A-2: 2-slot MRU + negative-miss cache for SjEntNetCache lookups.
   Returns 1 on definitive hit (or definitive NULL miss when create==0), 0 on miss. */
SJ_OPT_API int sj_ent_cache_mru_lookup(const SjEntCacheMru *mru, const void *ent,
                                       int create, void **out_val)
{
  if (!mru || !ent)
    return 0;
  if (mru->ent[0] == ent) {
    *out_val = mru->val[0];
    return 1;
  }
  if (mru->ent[1] == ent) {
    *out_val = mru->val[1];
    return 1;
  }
  if (!create && mru->miss_ent == ent) {
    *out_val = NULL;
    return 1;
  }
  return 0;
}

SJ_OPT_API void sj_ent_cache_mru_record(SjEntCacheMru *mru, const void *ent, void *val)
{
  if (!mru || !ent)
    return;
  if (!val) {
    if (mru->ent[0] != ent && mru->ent[1] != ent)
      mru->miss_ent = ent;
    return;
  }
  if (mru->miss_ent == ent)
    mru->miss_ent = NULL;
  if (mru->ent[0] == ent) { mru->val[0] = val; return; }
  if (mru->ent[1] == ent) { mru->val[1] = val; return; }
  {
    uint32_t s = mru->next_evict & 1u;
    mru->next_evict = s + 1u;
    mru->ent[s] = ent;
    mru->val[s] = val;
  }
}

SJ_OPT_API void sj_ent_cache_mru_invalidate(SjEntCacheMru *mru, const void *ent)
{
  if (!mru)
    return;
  if (!ent) {
    memset(mru, 0, sizeof(*mru));
    return;
  }
  if (mru->ent[0] == ent) { mru->ent[0] = NULL; mru->val[0] = NULL; }
  if (mru->ent[1] == ent) { mru->ent[1] = NULL; mru->val[1] = NULL; }
  if (mru->miss_ent == ent) mru->miss_ent = NULL;
}

static void sj_ent_cache_rehash(size_t min_cap)
{
  sj_ent_cache_mru_invalidate(&g_ent_cache_mru, NULL);
  size_t cap = 1024;
  while (cap < min_cap) cap <<= 1;
  SjEntCacheSlot *ns = (SjEntCacheSlot *)calloc(cap, sizeof(SjEntCacheSlot));
  if (!ns) return;

  size_t mask = cap - 1;
  if (g_ent_cache_slots) {
    size_t i;
    for (i = 0; i < g_ent_cache_cap; i++) {
      uintptr_t k = g_ent_cache_slots[i].key;
      if (k > 1u) {
        size_t idx = sj_ptr_hash_idx(k, mask);
        while (ns[idx].key != 0) idx = (idx + 1) & mask;
        ns[idx].key = k;
        ns[idx].val = g_ent_cache_slots[i].val;
      }
    }
    free(g_ent_cache_slots);
  }
  g_ent_cache_slots = ns;
  g_ent_cache_cap = cap;
  g_ent_cache_used = g_ent_cache_size;
}

static inline void sj_ent_cache_prefetch(const void *ent)
{
  if (g_opt_opt75a_r34 && g_ent_pad_idx_ok_r34) {
    if ((uintptr_t)ent > 1u) {
      uint32_t idx = *(const uint32_t *)((const uint8_t *)ent + 0x1fc);
      if (idx != 0u && idx <= g_ent_cache_dense_used_r34 &&
          g_ent_cache_dense_r34[idx - 1u])
        __builtin_prefetch(g_ent_cache_dense_r34[idx - 1u], 0, 1);
    }
    return;
  }
  if (g_ent_cache_slots && (uintptr_t)ent > 1u) {
    size_t idx = sj_ptr_hash_idx((uintptr_t)ent, g_ent_cache_cap - 1u);
    __builtin_prefetch(&g_ent_cache_slots[idx], 0, 1);
  }
}

static inline void sj_ent_cache_prefetch_val(const void *ent)
{
  if (g_opt_opt75a_r34 && g_ent_pad_idx_ok_r34) {
    if ((uintptr_t)ent > 1u) {
      uint32_t idx = *(const uint32_t *)((const uint8_t *)ent + 0x1fc);
      if (idx != 0u && idx <= g_ent_cache_dense_used_r34 &&
          g_ent_cache_dense_r34[idx - 1u])
        __builtin_prefetch(g_ent_cache_dense_r34[idx - 1u], 1, 1);
    }
    return;
  }
  if (g_ent_cache_slots && (uintptr_t)ent > 1u) {
    size_t idx = sj_ptr_hash_idx((uintptr_t)ent, g_ent_cache_cap - 1u);
    SjEntCacheSlot *slot = &g_ent_cache_slots[idx];
    if (slot->key == (uintptr_t)ent && slot->val)
      __builtin_prefetch(slot->val, 1, 1);
  }
}

static SjEntNetCache *sj_ent_cache_dense_create_r34(void *ent)
{
  SjEntNetCache *c;
  uint32_t new_idx;
  if (g_ent_cache_free_ids_cnt_r34 > 0u) {
    new_idx = g_ent_cache_free_ids_r34[--g_ent_cache_free_ids_cnt_r34];
  } else {
    if (g_ent_cache_dense_used_r34 >= g_ent_cache_dense_cap_r34) {
      uint32_t ncap = g_ent_cache_dense_cap_r34 ? (g_ent_cache_dense_cap_r34 * 2u) : 1024u;
      SjEntNetCache **na = (SjEntNetCache **)realloc(
          g_ent_cache_dense_r34, (size_t)ncap * sizeof(SjEntNetCache *));
      if (!na) return NULL;
      g_ent_cache_dense_r34 = na;
      g_ent_cache_dense_cap_r34 = ncap;
    }
    new_idx = ++g_ent_cache_dense_used_r34;
  }
  if (g_ent_cache_freelist) {
    c = g_ent_cache_freelist;
    g_ent_cache_freelist = (SjEntNetCache *)c->ent;
    if (g_ent_cache_freelist_cnt > 0) g_ent_cache_freelist_cnt--;
    memset(c, 0, sizeof(*c));
  } else {
    c = (SjEntNetCache *)calloc(1, sizeof(SjEntNetCache));
    if (!c) {
      if (new_idx == g_ent_cache_dense_used_r34)
        g_ent_cache_dense_used_r34--;
      else if (g_ent_cache_free_ids_cnt_r34 < g_ent_cache_free_ids_cap_r34)
        g_ent_cache_free_ids_r34[g_ent_cache_free_ids_cnt_r34++] = new_idx;
      return NULL;
    }
  }
  c->ent = ent;
  c->layout_dirty = 1;
  g_ent_cache_dense_r34[new_idx - 1u] = c;
  *(uint32_t *)((uint8_t *)ent + 0x1fc) = new_idx;
  return c;
}

static SjEntNetCache *sj_ent_cache_get_hash_slow(void *ent, int create)
{
  uintptr_t k = (uintptr_t)ent;
  size_t mask, idx;
  SjEntCacheSlot *first_tomb = NULL;

  if (k <= 1u) return NULL;
  if (g_opt_spawn_r18) {
    void *mru_val = NULL;
    if (sj_ent_cache_mru_lookup(&g_ent_cache_mru, ent, create, &mru_val))
      return (SjEntNetCache *)mru_val;
  }
  if (!g_ent_cache_slots) {
    if (!create) {
      if (g_opt_spawn_r18) sj_ent_cache_mru_record(&g_ent_cache_mru, ent, NULL);
      return NULL;
    }
    sj_ent_cache_rehash(1024);
    if (!g_ent_cache_slots) return NULL;
  } else if (create && (g_ent_cache_used + 1u) * 10u >= g_ent_cache_cap * 7u) {
    sj_ent_cache_rehash(g_ent_cache_size * 2u + 1024u);
    if (!g_ent_cache_slots) return NULL;
  }

  mask = g_ent_cache_cap - 1;
  idx = sj_ptr_hash_idx(k, mask);
  for (;;) {
    SjEntCacheSlot *slot = &g_ent_cache_slots[idx];
    if (slot->key == k) {
      if (g_opt_spawn_r18) sj_ent_cache_mru_record(&g_ent_cache_mru, ent, slot->val);
      return slot->val;
    }
    if (slot->key == 1u) {
      if (!first_tomb) first_tomb = slot;
    } else if (slot->key == 0) {
      if (!create) {
        if (g_opt_spawn_r18) sj_ent_cache_mru_record(&g_ent_cache_mru, ent, NULL);
        return NULL;
      }
      SjEntNetCache *c;
      if (g_ent_cache_freelist) {
        c = g_ent_cache_freelist;
        g_ent_cache_freelist = (SjEntNetCache *)c->ent;
        if (g_ent_cache_freelist_cnt > 0) g_ent_cache_freelist_cnt--;
        memset(c, 0, sizeof(*c));
      } else {
        c = (SjEntNetCache *)calloc(1, sizeof(SjEntNetCache));
        if (!c) return NULL;
      }
      c->ent = ent;
      c->layout_dirty = 1;
      if (first_tomb) {
        first_tomb->key = k;
        first_tomb->val = c;
        g_ent_cache_size++;
      } else {
        slot->key = k;
        slot->val = c;
        g_ent_cache_size++;
        g_ent_cache_used++;
      }
      if (g_opt_spawn_r18) sj_ent_cache_mru_record(&g_ent_cache_mru, ent, c);
      return c;
    }
    idx = (idx + 1) & mask;
  }
}

static inline __attribute__((always_inline)) SjEntNetCache *
sj_ent_cache_get(void *ent, int create)
{
  if (__builtin_expect(g_opt_opt75a_r34 && g_ent_pad_idx_ok_r34, 1)) {
    SjEntNetCache *c;
    if (__builtin_expect(!ent, 0))
      return NULL;
    c = (SjEntNetCache *)sj_ent_dense_pad_get_r34(
        (const uint8_t *)ent, (void *const *)g_ent_cache_dense_r34,
        g_ent_cache_dense_used_r34);
    if (c)
      return c;
    if (!create)
      return NULL;
    return sj_ent_cache_dense_create_r34(ent);
  }
  return sj_ent_cache_get_hash_slow(ent, create);
}

static void sj_ent_cache_remove(void *ent)
{
  uintptr_t k = (uintptr_t)ent;
  size_t mask, idx;
  if (g_opt_opt75a_r34 && g_ent_pad_idx_ok_r34) {
    uint32_t pidx;
    if (k <= 1u) return;
    pidx = *(const uint32_t *)((const uint8_t *)ent + 0x1fc);
    *(uint32_t *)((uint8_t *)ent + 0x1fc) = 0u;
    if (pidx > 0u && pidx <= g_ent_cache_dense_used_r34) {
      SjEntNetCache *c = g_ent_cache_dense_r34[pidx - 1u];
      if (c && c->ent == ent) {
        g_ent_cache_dense_r34[pidx - 1u] = NULL;
        if (g_ent_cache_free_ids_cnt_r34 >= g_ent_cache_free_ids_cap_r34) {
          uint32_t ncap = g_ent_cache_free_ids_cap_r34 ? (g_ent_cache_free_ids_cap_r34 * 2u) : 512u;
          uint32_t *nf = (uint32_t *)realloc(g_ent_cache_free_ids_r34, (size_t)ncap * sizeof(uint32_t));
          if (nf) {
            g_ent_cache_free_ids_r34 = nf;
            g_ent_cache_free_ids_cap_r34 = ncap;
          }
        }
        if (g_ent_cache_free_ids_cnt_r34 < g_ent_cache_free_ids_cap_r34)
          g_ent_cache_free_ids_r34[g_ent_cache_free_ids_cnt_r34++] = pidx;
        sj_ent_cache_free_vars(c);
        if (g_ent_cache_freelist_cnt < SJ_ENT_CACHE_FREELIST_MAX) {
          c->ent = (void *)g_ent_cache_freelist;
          g_ent_cache_freelist = c;
          g_ent_cache_freelist_cnt++;
        } else {
          free(c);
        }
      }
    }
    return;
  }
  sj_ent_cache_mru_invalidate(&g_ent_cache_mru, ent);
  if (!g_ent_cache_slots || g_ent_cache_size == 0 || k <= 1u) return;
  mask = g_ent_cache_cap - 1;
  idx = sj_ptr_hash_idx(k, mask);
  for (;;) {
    SjEntCacheSlot *slot = &g_ent_cache_slots[idx];
    if (slot->key == k) {
      SjEntNetCache *c = slot->val;
      slot->key = 1u;
      slot->val = NULL;
      g_ent_cache_size--;
      if (c) {
        sj_ent_cache_free_vars(c);
        if (g_ent_cache_freelist_cnt < SJ_ENT_CACHE_FREELIST_MAX) {
          c->ent = (void *)g_ent_cache_freelist;
          g_ent_cache_freelist = c;
          g_ent_cache_freelist_cnt++;
        } else {
          free(c);
        }
      }
      return;
    }
    if (slot->key == 0) return;
    idx = (idx + 1) & mask;
  }
}

SJ_OPT_API int sj_ent_cache_rebuild(uint8_t *ent, SjEntNetCache *c)
{
  uint64_t node_count = *(const uint64_t *)(ent + 0x1a0);
  if (node_count == 0 || node_count > SJ_NV_MAX_VARS)
    return 0;

  if (node_count <= sizeof(c->inline_vars)/sizeof(c->inline_vars[0])) {
    if (c->vars && c->vars != c->inline_vars)
      free(c->vars);
    c->vars = c->inline_vars;
    c->vars_cap = sizeof(c->inline_vars)/sizeof(c->inline_vars[0]);
  } else if (c->vars == NULL || c->vars == c->inline_vars ||
             c->vars_cap < (uint16_t)node_count) {
    uint16_t new_cap = (c->vars_cap >= 8u) ? c->vars_cap : 8u;
    while (new_cap < (uint16_t)node_count) new_cap = (uint16_t)(new_cap * 2u);
    uint8_t **nv_buf;
    if (c->vars && c->vars != c->inline_vars)
      nv_buf = (uint8_t **)realloc(c->vars, (size_t)new_cap * sizeof(uint8_t *));
    else
      nv_buf = (uint8_t **)malloc((size_t)new_cap * sizeof(uint8_t *));
    if (!nv_buf) return 0;
    c->vars = nv_buf;
    c->vars_cap = new_cap;
  }

  uint32_t nw = (uint32_t)((node_count + 63u) >> 6);
  memset(c->dirty_mask, 0, nw * sizeof(uint64_t));
  memset(c->nondefault_mask, 0, nw * sizeof(uint64_t));
  memset(c->event_mask, 0, nw * sizeof(uint64_t));

  uint32_t gen = ++g_nv_layout_gen;
  if (gen == 0) gen = ++g_nv_layout_gen;
  c->layout_gen = gen;

  const SjRbNode *header = (const SjRbNode *)(ent + 0x180);
  const SjRbNode *node = *(const SjRbNode *const *)(ent + 0x190);
  uint32_t idx = 0;

  while (node && node != header && idx < (uint32_t)node_count) {
    uint8_t *nv = node->val;
    if (!nv) return 0;
    c->vars[idx] = nv;
    uint16_t sidx = (uint16_t)idx;
    memcpy(nv + 0x0a, &sidx, sizeof(sidx));
    memcpy(nv + 0x0c, &gen, sizeof(gen));

    uint8_t f = nv[0x08];
    uint64_t bit = 1ULL << (idx & 63u);
    uint32_t w = idx >> 6;
    if (f & 0x02u) c->dirty_mask[w]      |= bit;
    if (f != 0x00u) c->nondefault_mask[w] |= bit;
    if (f & 0x01u) c->event_mask[w]      |= bit;

    node = sj_rb_next(node);
    idx++;
  }

  if (node != header || idx != (uint32_t)node_count)
    return 0;

  c->count = (uint16_t)idx;
  c->mask_words = (uint8_t)nw;
  c->layout_dirty = 0;
  c->has_unknown_dirty = 0;
  /* Layout is now clean; event_mask holds exact dirty-event set, so drop slab. */
  sj_ent_cache_clear_ev_dirty(c);
  return 1;
}

static void sj_ent_cache_record_ev_dirty_nv(SjEntNetCache *c, uint8_t *nv)
{
  uint8_t i;
  if (c->ev_dirty_overflow)
    return;
  if (!c->ev_dirty_list) {
    /* Opt 56: Use 4-slot inline buffer inside SjEntNetCache (zero slab alloc/free
       for >99% of spawned entities that only dirty actioncomponentsdirty/namedirty!). */
    if (g_opt_net_wall_fast) {
      c->ev_dirty_list = c->ev_dirty_inline;
      c->ev_dirty_inline[0] = nv;
      c->ev_dirty_cnt = 1;
      return;
    }
    c->ev_dirty_list = sj_ev_dirty_slab_alloc();
    if (!c->ev_dirty_list) {
      c->ev_dirty_overflow = 1;
      return;
    }
    c->ev_dirty_list[0] = nv;
    c->ev_dirty_cnt = 1;
    return;
  }
  for (i = 0; i < c->ev_dirty_cnt; i++) {
    if (c->ev_dirty_list[i] == nv)
      return;
  }
  if (c->ev_dirty_list == c->ev_dirty_inline) {
    if (c->ev_dirty_cnt < SJ_NV_EV_DIRTY_INLINE) {
      c->ev_dirty_inline[c->ev_dirty_cnt++] = nv;
      return;
    }
    /* Promote from 4-slot inline buffer to 32-slot slab. */
    {
      uint8_t **slab = sj_ev_dirty_slab_alloc();
      if (!slab) {
        c->ev_dirty_overflow = 1;
        return;
      }
      memcpy(slab, c->ev_dirty_inline, SJ_NV_EV_DIRTY_INLINE * sizeof(uint8_t *));
      c->ev_dirty_list = slab;
      c->ev_dirty_list[c->ev_dirty_cnt++] = nv;
      return;
    }
  }
  if (c->ev_dirty_cnt < SJ_NV_EV_DIRTY_MAX) {
    c->ev_dirty_list[c->ev_dirty_cnt++] = nv;
  } else {
    c->ev_dirty_overflow = 1;
  }
}

SJ_OPT_API void sj_ent_cache_on_register_nv(SjEntNetCache *c)
{
  if (!c) return;
  if (!c->layout_dirty) {
    /* Preserve any pending event_mask bits before marking layout_dirty so
       PushDirtyEvents never misses a previously dirty-event netvar. */
    uint32_t w, nw = c->mask_words;
    if (nw > SJ_NV_MASK_WORDS) nw = SJ_NV_MASK_WORDS;
    for (w = 0; w < nw; w++) {
      uint64_t bits = c->event_mask[w];
      while (bits != 0) {
        uint32_t b = (uint32_t)__builtin_ctzll(bits);
        bits &= bits - 1;
        uint32_t idx = (w << 6) + b;
        if (idx < c->count && c->vars && c->vars[idx])
          sj_ent_cache_record_ev_dirty_nv(c, c->vars[idx]);
        else
          c->ev_dirty_overflow = 1;
      }
    }
    c->layout_dirty = 1;
  }
}

SJ_OPT_API int sj_nv_has_event_name(const uint8_t *nv)
{
  if (!nv) return 0;
  return (*(const uint64_t *)(nv + 0x18) != 0ULL) ? 1 : 0;
}

SJ_OPT_API int sj_ent_cache_has_pending_events(const SjEntNetCache *c,
                                               uint64_t node_count,
                                               int evfast_on)
{
  if (node_count == 0)
    return 0;
  if (!evfast_on || !c || c->ev_dirty_overflow)
    return 1;
  if (!c->layout_dirty && !c->has_unknown_dirty &&
      c->count == (uint16_t)node_count && c->vars) {
    uint32_t w, nw = c->mask_words;
    uint64_t any_ev = 0;
    if (nw > SJ_NV_MASK_WORDS) nw = SJ_NV_MASK_WORDS;
    for (w = 0; w < nw; w++)
      any_ev |= c->event_mask[w];
    return (any_ev != 0 || c->ev_dirty_cnt > 0) ? 1 : 0;
  }
  return (c->ev_dirty_cnt > 0) ? 1 : 0;
}

SJ_OPT_API void sj_ent_cache_on_set(SjEntNetCache *c, uint8_t *nv)
{
  uint16_t idx;
  uint32_t gen;
  int has_ev = sj_nv_has_event_name(nv);
  memcpy(&idx, nv + 0x0a, sizeof(idx));
  memcpy(&gen, nv + 0x0c, sizeof(gen));
  if (!c->layout_dirty && gen == c->layout_gen && gen != 0 &&
      idx < c->count && c->vars[idx] == nv) {
    uint64_t bit = 1ULL << (idx & 63u);
    uint32_t w = idx >> 6;
    c->dirty_mask[w]      |= bit;
    c->nondefault_mask[w] |= bit;
    if (has_ev)
      c->event_mask[w]    |= bit;
  } else {
    c->has_unknown_dirty = 1;
    if (has_ev) {
      if (g_opt_netvar_evfast)
        sj_ent_cache_record_ev_dirty_nv(c, nv);
      else
        c->ev_dirty_overflow = 1;
    }
  }
}

SJ_OPT_API void sj_ent_cache_on_set_local(SjEntNetCache *c, uint8_t *nv)
{
  uint16_t idx;
  uint32_t gen;
  memcpy(&idx, nv + 0x0a, sizeof(idx));
  memcpy(&gen, nv + 0x0c, sizeof(gen));
  if (!c->layout_dirty && gen == c->layout_gen && gen != 0 &&
      idx < c->count && c->vars[idx] == nv) {
    c->nondefault_mask[idx >> 6] |= (1ULL << (idx & 63u));
  } else {
    c->has_unknown_dirty = 1;
  }
}

SJ_OPT_API void sj_ent_cache_on_post_serialize_fast(SjEntNetCache *c,
                                                    uint8_t *ent_dirty,
                                                    uint8_t *ent_ever)
{
  uint8_t dirty = *ent_dirty;
  if (dirty & 0x02u) {
    uint32_t w, nw = c->mask_words;
    dirty &= (uint8_t)~0x02u;
    for (w = 0; w < nw; w++) {
      uint64_t bits = c->dirty_mask[w];
      if (!bits) continue;
      c->dirty_mask[w] = 0;
      while (bits != 0) {
        uint32_t b = (uint32_t)__builtin_ctzll(bits);
        bits &= bits - 1;
        uint8_t *nv = c->vars[(w << 6) + b];
        if (nv[0x08] & 0x02u) {
          dirty |= 0x02u;
          nv[0x08] &= (uint8_t)~0x02u;
        }
      }
    }
  }
  *ent_dirty = 0x00;
  *ent_ever = (uint8_t)((*ent_ever | (dirty & (uint8_t)~0x04u)) ^ (dirty & 0x04u));
}

SJ_OPT_API void sj_ent_cache_on_set_pristine(SjEntNetCache *c)
{
  memset(c->dirty_mask, 0, sizeof(c->dirty_mask));
  memset(c->nondefault_mask, 0, sizeof(c->nondefault_mask));
  memset(c->event_mask, 0, sizeof(c->event_mask));
  c->has_unknown_dirty = 0;
  c->in_wall_queue = 0;
  sj_ent_cache_clear_ev_dirty(c);
}

static int sj_nv_set_common(void *nv, void *L, nv_lua_fn orig_fn)
{
  void ***q_beg = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_BEGIN);
  void ***q_end = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_END);
  ptrdiff_t old_cnt = *q_end - *q_beg;
  int rc = orig_fn(nv, L);

  if (*q_end - *q_beg > old_cnt) {
    uint8_t *n = (uint8_t *)nv;
    uint8_t *owner = *(uint8_t **)(n + 0x30);
    if (!owner) {
      if (*q_end > *q_beg && *(*q_end - 1) == NULL)
        (*q_end)--;
      return rc;
    }
    owner[0x1a9] |= 0x02u;
    /* Opt 47A: Eventless NetVars (event_name.len == 0) never fire events ->
       clear bit 0x01 (keep 0x02/0x08 replication bits), pop owner from
       dirty_nv_vec, and never lazily allocate SjEntNetCache or ev_dirty_list! */
    if (g_opt_netvar_evfast && !sj_nv_has_event_name(n)) {
      SjEntNetCache *c;
      n[0x08] &= (uint8_t)~0x01u;
      if (*q_end > *q_beg && *(*q_end - 1) == (void *)owner)
        (*q_end)--;
      c = sj_ent_cache_get(owner, 0);
      if (c)
        sj_ent_cache_on_set(c, n);
      return rc;
    }
    {
      SjEntNetCache *c = sj_ent_cache_get(owner, 1);
      if (c) {
        if (c->in_wall_queue) {
          if (*q_end > *q_beg && *(*q_end - 1) == (void *)owner)
            (*q_end)--;
        } else {
          c->in_wall_queue = 1;
        }
        sj_ent_cache_on_set(c, n);
      }
    }
  }
  return rc;
}

static int sj_nv_set_local_common(void *nv, void *L, nv_lua_fn orig_fn)
{
  int rc = orig_fn(nv, L);
  uint8_t *n = (uint8_t *)nv;
  uint8_t *owner = *(uint8_t **)(n + 0x30);
  if (owner) {
    owner[0x1a8] |= 0x02u;
    SjEntNetCache *c = sj_ent_cache_get(owner, 0);
    if (c) sj_ent_cache_on_set_local(c, n);
  }
  return rc;
}

/* Opt 34C: Pure uint16_t array diff kernel (unit-tested in r8). */
SJ_OPT_API int sj_ushort_vec_diff(const uint16_t *old_arr, size_t old_n,
                                  const uint16_t *new_arr, size_t new_n)
{
  if (old_n != new_n)
    return 1;
  if (old_n == 0)
    return 0;
  return (memcmp(old_arr, new_arr, old_n * sizeof(uint16_t)) != 0) ? 1 : 0;
}

/* Opt 53D: Lock-free 32B (<=16 u16) & 64B (<=32 u16) backing-buffer slabs for
   net_ushortarray (eliminating ~10,000 operator new/delete pairs on F#35). */
SJ_OPT_API void *sj_u16vec_slab_alloc(SjSlabPool *s16, SjSlabPool *s32,
                                      size_t need_elems, size_t *out_cap,
                                      void *(*fallback_alloc)(size_t))
{
  if (need_elems <= 16u && s16) {
    void *p = sj_slab_alloc(s16);
    if (p) {
      if (out_cap) *out_cap = 16u;
      return p;
    }
  }
  if (need_elems <= 32u && s32) {
    void *p = sj_slab_alloc(s32);
    if (p) {
      if (out_cap) *out_cap = 32u;
      return p;
    }
  }
  if (fallback_alloc) {
    size_t cap = (need_elems < 8u) ? 8u : need_elems;
    void *p = fallback_alloc(cap * sizeof(uint16_t));
    if (p) {
      if (out_cap) *out_cap = cap;
      return p;
    }
  }
  if (out_cap) *out_cap = 0;
  return NULL;
}

SJ_OPT_API void sj_u16vec_slab_free(SjSlabPool *s16, SjSlabPool *s32, void *ptr,
                                    void (*fallback_free)(void *))
{
  if (!ptr)
    return;
  if (s16 && sj_slab_free(s16, ptr))
    return;
  if (s32 && sj_slab_free(s32, ptr))
    return;
  if (fallback_free)
    fallback_free(ptr);
}

static SjSlabPool g_slab_u16vec16;
static SjSlabPool g_slab_u16vec32;
static int g_slab_u16vec_active = 0;

static void *sj_u16vec_op_new_wrap(size_t sz)
{
  typedef void *(*op_new_fn)(size_t s);
  return ((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(sz);
}

static void sj_u16vec_op_del_wrap(void *p)
{
  typedef void (*op_del_fn)(void *ptr);
  ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(p);
}

static void sj_nv_u16vec_free_buf(void *buf)
{
  if (!buf)
    return;
  if (g_slab_u16vec_active) {
    sj_u16vec_slab_free(&g_slab_u16vec16, &g_slab_u16vec32, buf,
                        sj_u16vec_op_del_wrap);
    return;
  }
  sj_u16vec_op_del_wrap(buf);
}

/* Migrate slab-owned u16vec buffer to operator new before invoking any stock
   fallback (g_orig_nv_set[13], set_local, Deserialize) so operator delete NEVER
   receives a slab pointer. */
static void sj_nv_u16vec_unslab(uint8_t *n)
{
  uint16_t *beg;
  if (!g_slab_u16vec_active || !n)
    return;
  beg = *(uint16_t **)(n + 0x40);
  if (!beg)
    return;
  if (!sj_slab_owns(&g_slab_u16vec16, beg) &&
      !sj_slab_owns(&g_slab_u16vec32, beg))
    return;
  {
    uint16_t *end = *(uint16_t **)(n + 0x48);
    size_t len = (end > beg) ? (size_t)(end - beg) : 0;
    size_t new_cap = (len < 8u) ? 8u : len;
    uint16_t *nbuf = (uint16_t *)sj_u16vec_op_new_wrap(new_cap * sizeof(uint16_t));
    if (!nbuf)
      return;
    if (len > 0)
      memcpy(nbuf, beg, len * sizeof(uint16_t));
    sj_nv_u16vec_free_buf(beg);
    *(uint16_t **)(n + 0x40) = nbuf;
    *(uint16_t **)(n + 0x48) = nbuf + len;
    *(uint16_t **)(n + 0x50) = nbuf + new_cap;
  }
}

typedef void (*nv_dtor0_fn)(void *nv);
typedef void (*nv_deser_fn)(void *nv, void *bs, uint8_t flag);
static nv_dtor0_fn g_orig_nv_dtor0_13 = NULL;
static nv_deser_fn g_orig_nv_deser_13 = NULL;

/* Opt 71D: 64B slab for long (16..63B) cNetVar::mEventName strings (forward-visible to dtor0_13). */
static SjSlabPool g_slab_nv_evstr64;
static int g_slab_nv_evstr_active = 0;

static void sj_nv_dtor0_13_hook(void *nv)
{
  sj_nv_u16vec_unslab((uint8_t *)nv);
  if (g_slab_nv_evstr_active)
    (void)sj_nv_evstr_free_if_slab_r28((uint8_t *)nv, &g_slab_nv_evstr64);
  g_orig_nv_dtor0_13(nv);
}

static void sj_nv_deser_13_hook(void *nv, void *bs, uint8_t flag)
{
  sj_nv_u16vec_unslab((uint8_t *)nv);
  g_orig_nv_deser_13(nv, bs, flag);
}

#ifndef STARVEJIT_OPT_UNIT_TEST
static int sj_nv_ushortarray_apply_u16s(uint8_t *n, const uint16_t *tmp,
                                        size_t len)
{
  uint16_t *beg   = *(uint16_t **)(n + 0x40);
  uint16_t *end   = *(uint16_t **)(n + 0x48);
  uint16_t *cap_p = *(uint16_t **)(n + 0x50);
  size_t old_n = (size_t)(end - beg);
  size_t cap   = (size_t)(cap_p - beg);
  int changed  = sj_ushort_vec_diff(beg, old_n, tmp, len);

  if (changed) {
    if (len > cap) {
      uint16_t *nbuf;
      size_t new_cap = 0;
      if (g_slab_u16vec_active && len <= 32u) {
        nbuf = (uint16_t *)sj_u16vec_slab_alloc(
            &g_slab_u16vec16, &g_slab_u16vec32, len, &new_cap,
            sj_u16vec_op_new_wrap);
      } else {
        new_cap = (cap == 0) ? 8u : cap * 2u;
        if (new_cap < len) new_cap = len;
        nbuf = (uint16_t *)sj_u16vec_op_new_wrap(new_cap * sizeof(uint16_t));
      }
      if (!nbuf)
        return -1;
      if (len > 0)
        memcpy(nbuf, tmp, len * sizeof(uint16_t));
      if (beg)
        sj_nv_u16vec_free_buf(beg);
      *(uint16_t **)(n + 0x40) = nbuf;
      *(uint16_t **)(n + 0x48) = nbuf + len;
      *(uint16_t **)(n + 0x50) = nbuf + new_cap;
    } else {
      if (len > 0)
        memcpy(beg, tmp, len * sizeof(uint16_t));
      *(uint16_t **)(n + 0x48) = beg + len;
    }
  }
  return changed;
}

/* Fast dense-array reader for net_ushortarray:set / set_local (0x197fd0).
   Returns >= 0 (1=changed, 0=unchanged) on fast-path completion, or -1 to
   fall back cleanly to stock 0x198110/0x198170 with zero mutation. */
static int sj_nv_ushortarray_read_dense(uint8_t *n, lua_State *L)
{
  uint16_t tmp[64];
  size_t len, i;
  int top;

  if (!g_opt_fast_addnet || lua_type(L, 1) != LUA_TTABLE)
    return -1;

#ifdef STARVEJIT_HAS_R12_TABLE_HELPERS
  if (g_opt_nv_direct_v2) {
    int rlen = starvejit_read_dense_u16_array(L, 1, tmp, 64);
    if (rlen < 0)
      return -1;
    return sj_nv_ushortarray_apply_u16s(n, tmp, (size_t)rlen);
  }
#endif

  len = lua_objlen(L, 1);
  if (len > 64u)
    return -1;

  top = lua_gettop(L);

  /* Verify key 0 is absent (LuaJIT visits array[0] before array[1] in lua_next). */
  lua_rawgeti(L, 1, 0);
  if (!lua_isnil(L, -1)) {
    lua_settop(L, top);
    return -1;
  }
  lua_settop(L, top);

  /* Gather 1..len in batches of 16 (within LUA_MINSTACK=20) with one settop per batch. */
  for (i = 0; i < len; ) {
    size_t chunk_end = i + 16u;
    size_t j;
    if (chunk_end > len) chunk_end = len;
    for (j = i; j < chunk_end; j++) {
      lua_rawgeti(L, 1, (int)(j + 1u));
      if (lua_type(L, -1) != LUA_TNUMBER) {
        lua_settop(L, top);
        return -1;
      }
      tmp[j] = (uint16_t)(int32_t)lua_tonumber(L, -1);
    }
    lua_settop(L, top);
    i = chunk_end;
  }

  /* Prove no extra keys exist past 1..len (no sparse tail or hash keys). */
  if (len == 0)
    lua_pushnil(L);
  else
    lua_pushinteger(L, (lua_Integer)len);
  if (lua_next(L, 1) != 0) {
    lua_settop(L, top);
    return -1;
  }
  lua_settop(L, top);

  return sj_nv_ushortarray_apply_u16s(n, tmp, len);
}

#endif /* STARVEJIT_OPT_UNIT_TEST */

