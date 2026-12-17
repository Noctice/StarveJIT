/* =========================================================================
** Opt 74A (emwu-preflush-r31): Reusable per-tick O(1)-reset side-buffer for
** pre-flush dirty netvars (c == NULL), deduplicating g_dirty_nv_vec and
** letting EMWU Pass 2 reuse Pass 1.5 subs[i] with 0 RB-tree walks!
** ========================================================================= */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_PREFLUSH_EV_MAX_R31  32768u
#define SJ_PREFLUSH_HT_SIZE_R31 8192u
#define SJ_PREFLUSH_HT_MASK_R31 (SJ_PREFLUSH_HT_SIZE_R31 - 1u)

typedef struct SjPreflushEvNodeR31 {
  uint8_t *nv;
  int32_t  next;
} SjPreflushEvNodeR31;

typedef struct SjPreflushEntSlotR31 {
  uint8_t *ent;
  int32_t  head;
  uint32_t gen;
} SjPreflushEntSlotR31;

typedef struct SjPreflushDirtyBufR31 {
  SjPreflushEntSlotR31 ht[SJ_PREFLUSH_HT_SIZE_R31];
  SjPreflushEvNodeR31  nodes[SJ_PREFLUSH_EV_MAX_R31];
  uint32_t             node_cnt;
  uint32_t             ent_cnt;
  uint32_t             gen;
  int                  overflowed;
} SjPreflushDirtyBufR31;
#endif

static SjPreflushDirtyBufR31 g_preflush_ev_buf;

static inline uint32_t sj_preflush_ptr_hash_r31(const void *p)
{
  uintptr_t x = (uintptr_t)p;
  x ^= x >> 16;
  x *= 0x45d9f3bu;
  return (uint32_t)((x >> 4) ^ (x >> 13)) & SJ_PREFLUSH_HT_MASK_R31;
}

SJ_OPT_API void sj_preflush_buf_reset_r31(SjPreflushDirtyBufR31 *buf)
{
  if (!buf) return;
  buf->gen++;
  if (buf->gen == 0u) {
    memset(buf->ht, 0, sizeof(buf->ht));
    buf->gen = 1u;
  }
  buf->node_cnt = 0u;
  buf->ent_cnt = 0u;
  buf->overflowed = 0;
}

static void sj_preflush_buf_reset_global_r31(void)
{
  sj_preflush_buf_reset_r31(&g_preflush_ev_buf);
}

SJ_OPT_API int sj_preflush_buf_record_r31(SjPreflushDirtyBufR31 *buf,
                                          uint8_t *ent, uint8_t *nv,
                                          int *out_already_queued)
{
  uint32_t gen, pos, probe;
  SjPreflushEntSlotR31 *slot = NULL;
  int already = 0;

  if (out_already_queued) *out_already_queued = 0;
  if (!buf || !ent) return 0;
  if (buf->gen == 0u) buf->gen = 1u;
  if (buf->overflowed) return 0;

  gen = buf->gen;
  pos = sj_preflush_ptr_hash_r31(ent);
  for (probe = 0u; probe < SJ_PREFLUSH_HT_SIZE_R31; probe++) {
    SjPreflushEntSlotR31 *s = &buf->ht[(pos + probe) & SJ_PREFLUSH_HT_MASK_R31];
    if (s->gen != gen) {
      if (buf->ent_cnt >= (SJ_PREFLUSH_HT_SIZE_R31 * 3u) / 4u) {
        buf->overflowed = 1;
        return 0;
      }
      s->ent = ent;
      s->head = -1;
      s->gen = gen;
      buf->ent_cnt++;
      slot = s;
      already = 0;
      break;
    }
    if (s->ent == ent) {
      slot = s;
      already = 1;
      break;
    }
  }
  if (!slot) {
    buf->overflowed = 1;
    return 0;
  }
  if (out_already_queued) *out_already_queued = already;

  if (nv && *(const uint64_t *)(nv + 0x18) > 0u) {
    int32_t chk;
    for (chk = slot->head; chk >= 0; chk = buf->nodes[chk].next) {
      if (buf->nodes[chk].nv == nv)
        return 1; /* already recorded on this entity */
    }
    if (buf->node_cnt >= SJ_PREFLUSH_EV_MAX_R31) {
      buf->overflowed = 1;
      return 0;
    }
    {
      uint32_t idx = buf->node_cnt++;
      buf->nodes[idx].nv = nv;
      buf->nodes[idx].next = slot->head;
      slot->head = (int32_t)idx;
    }
  }
  return 1;
}

SJ_OPT_API int32_t sj_preflush_buf_find_head_r31(const SjPreflushDirtyBufR31 *buf,
                                                 const uint8_t *ent)
{
  uint32_t gen, pos, probe;
  if (!buf || !ent || buf->gen == 0u || buf->overflowed || buf->ent_cnt == 0u)
    return -2;
  gen = buf->gen;
  pos = sj_preflush_ptr_hash_r31(ent);
  for (probe = 0u; probe < SJ_PREFLUSH_HT_SIZE_R31; probe++) {
    const SjPreflushEntSlotR31 *s = &buf->ht[(pos + probe) & SJ_PREFLUSH_HT_MASK_R31];
    if (s->gen != gen)
      return -2;
    if (s->ent == ent)
      return s->head;
  }
  return -2;
}

#ifndef STARVEJIT_OPT_UNIT_TEST
static inline void sj_preflush_buf_drain_to_cache_r31(SjEntNetCache *c, uint8_t *owner)
{
  int32_t head;
  if (!g_opt_emwu_preflush_r31 || !c || !owner || g_preflush_ev_buf.ent_cnt == 0u)
    return;
  if (g_preflush_ev_buf.overflowed) {
    c->ev_dirty_overflow = 1u;
    return;
  }
  head = sj_preflush_buf_find_head_r31(&g_preflush_ev_buf, owner);
  if (head >= 0) {
    int32_t idx = head;
    while (idx >= 0) {
      uint8_t *nv = g_preflush_ev_buf.nodes[idx].nv;
      if (nv && (nv[0x08] & 0x01u))
        sj_ent_cache_on_set(c, nv);
      idx = g_preflush_ev_buf.nodes[idx].next;
    }
  }
}

static void sj_nv_enqueue_dirty_owner(uint8_t *owner, uint8_t *n)
{
  typedef void (*dirty_vec_realloc_fn)(void *vec, void **pos, void **elem);
  void ***q_beg = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_BEGIN);
  void ***q_end = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_END);
  void ***q_cap = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_CAP);
  SjEntNetCache *c;

  if (!owner)
    return;
  owner[0x1a9] |= 0x02u;
  c = sj_ent_cache_get(owner, 0);
  /* Opt 70C + Opt 74A: During pre-flush spawn (owner[0x1aa]==0), skip allocating
     SjEntNetCache, record event-bearing netvars into g_preflush_ev_buf, and
     deduplicate g_dirty_nv_vec across non-consecutive pushes! */
  if (g_opt_nv_spawn_r27 &&
      sj_nv_preflush_should_skip_cache_r27(owner[0x1aa], c != NULL)) {
    int already_q = 0;
    int tracked = g_opt_emwu_preflush_r31
        ? sj_preflush_buf_record_r31(&g_preflush_ev_buf, owner, n, &already_q)
        : 0;
    if (!tracked || !already_q) {
      void **beg = *q_beg;
      void **end = *q_end;
      if (end == beg || *(end - 1) != (void *)owner) {
        if (end != *q_cap) {
          *end = owner;
          *q_end = end + 1;
        } else {
          void *elem = owner;
          ((dirty_vec_realloc_fn)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_REALLOC))(
              (void *)q_beg, end, &elem);
        }
      }
    }
    return;
  }
  if (!c) {
    c = sj_ent_cache_get(owner, 1);
    if (c) sj_preflush_buf_drain_to_cache_r31(c, owner);
  }
  if (c) {
    if (!c->in_wall_queue) {
      void **end = *q_end;
      if (end != *q_cap) {
        *end = owner;
        *q_end = end + 1;
      } else {
        void *elem = owner;
        ((dirty_vec_realloc_fn)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_REALLOC))(
            (void *)q_beg, end, &elem);
      }
      c->in_wall_queue = 1;
    }
    sj_ent_cache_on_set(c, n);
  } else {
    void **end = *q_end;
    if (end != *q_cap) {
      *end = owner;
      *q_end = end + 1;
    } else {
      void *elem = owner;
      ((dirty_vec_realloc_fn)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_REALLOC))(
          (void *)q_beg, end, &elem);
    }
  }
}
#endif /* !STARVEJIT_OPT_UNIT_TEST */

static int sj_nv_set_13(void *nv, void *L)
{
#ifndef STARVEJIT_OPT_UNIT_TEST
  uint8_t *n = (uint8_t *)nv;
  int changed = sj_nv_ushortarray_read_dense(n, (lua_State *)L);
  if (changed >= 0) {
    if (changed || (n[0x08] & 0x04u)) {
      uint8_t *owner = *(uint8_t **)(n + 0x30);
      if (g_opt_netvar_evfast && !sj_nv_has_event_name(n)) {
        n[0x08] = 0x0au;
        if (owner) {
          SjEntNetCache *c;
          owner[0x1a9] |= 0x02u;
          c = sj_ent_cache_get(owner, 0);
          if (c) sj_ent_cache_on_set(c, n);
        }
      } else {
        n[0x08] = 0x0bu;
        sj_nv_enqueue_dirty_owner(owner, n);
      }
    }
    return 0;
  }
  sj_nv_u16vec_unslab(n);
#endif
  return sj_nv_set_common(nv, L, g_orig_nv_set[13]);
}

static int sj_nv_sl_13(void *nv, void *L)
{
#ifndef STARVEJIT_OPT_UNIT_TEST
  uint8_t *n = (uint8_t *)nv;
  int changed = sj_nv_ushortarray_read_dense(n, (lua_State *)L);
  if (changed >= 0) {
    uint8_t *owner;
    if (n[0x08] != 0x0bu)
      n[0x08] |= 0x0cu;
    owner = *(uint8_t **)(n + 0x30);
    if (owner) {
      owner[0x1a8] |= 0x02u;
      SjEntNetCache *c = sj_ent_cache_get(owner, 0);
      if (c) sj_ent_cache_on_set_local(c, n);
    }
    return 0;
  }
  sj_nv_u16vec_unslab(n);
#endif
  return sj_nv_set_local_common(nv, L, g_orig_nv_set_local[13]);
}

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS) && defined(STARVEJIT_HAS_DIRECT_CFUNC_R12)
/* Opt 53D: Direct-Bridge net_ushortarray:set & set_local via SJ_DARG_TAB_PTR. */
static int32_t sj_dir_nv_ushortarray_set(void *nv, void *tab_ptr)
{
  uint8_t *n = (uint8_t *)nv;
  uint16_t tmp[64];
  int len, changed;
  if (!n || !tab_ptr || !g_opt_nv_direct_v2)
    return -1;
  len = starvejit_read_dense_u16_table(tab_ptr, tmp, 64);
  if (len < 0)
    return -1;
  changed = sj_nv_ushortarray_apply_u16s(n, tmp, (size_t)len);
  if (changed < 0)
    return -1;
  if (changed || (n[0x08] & 0x04u)) {
    uint8_t *owner = *(uint8_t **)(n + 0x30);
    if (g_opt_netvar_evfast && !sj_nv_has_event_name(n)) {
      n[0x08] = 0x0au;
      if (owner) {
        SjEntNetCache *c;
        owner[0x1a9] |= 0x02u;
        c = sj_ent_cache_get(owner, 0);
        if (c) sj_ent_cache_on_set(c, n);
      }
    } else {
      n[0x08] = 0x0bu;
      sj_nv_enqueue_dirty_owner(owner, n);
    }
  }
  return 0;
}

static int32_t sj_dir_nv_ushortarray_set_local(void *nv, void *tab_ptr)
{
  uint8_t *n = (uint8_t *)nv;
  uint16_t tmp[64];
  int len, changed;
  uint8_t *owner;
  if (!n || !tab_ptr || !g_opt_nv_direct_v2)
    return -1;
  len = starvejit_read_dense_u16_table(tab_ptr, tmp, 64);
  if (len < 0)
    return -1;
  changed = sj_nv_ushortarray_apply_u16s(n, tmp, (size_t)len);
  if (changed < 0)
    return -1;
  if (n[0x08] != 0x0bu)
    n[0x08] |= 0x0cu;
  owner = *(uint8_t **)(n + 0x30);
  if (owner) {
    owner[0x1a8] |= 0x02u;
    SjEntNetCache *c = sj_ent_cache_get(owner, 0);
    if (c) sj_ent_cache_on_set_local(c, n);
  }
  return 0;
}
#endif

SJ_OPT_API uint32_t sj_string_hash_fast_len(const char *s, size_t len);
static SjFeStrHashSlot g_nv_str_hash_cache[SJ_FE_STR_HASH_CACHE_SIZE];

static inline uint32_t sj_nv_hash_gcstr_fast(const GCstr *gs)
{
  uint32_t h = 0u;
  if (sj_fe_str_hash_lookup(g_nv_str_hash_cache, gs, gs->hash, gs->len, &h))
    return h;
  h = sj_string_hash_fast_len(strdata(gs), (size_t)gs->len);
  sj_fe_str_hash_store(g_nv_str_hash_cache, gs, gs->hash, gs->len, h);
  return h;
}

#ifndef STARVEJIT_OPT_UNIT_TEST

static inline void sj_nv_mark_dirty_r20(uint8_t *n)
{
  uint8_t *owner = *(uint8_t **)(n + 0x30);
  if (g_opt_netvar_evfast && !sj_nv_has_event_name(n)) {
    n[0x08] = 0x0au;
    if (owner) {
      SjEntNetCache *c;
      owner[0x1a9] |= 0x02u;
      c = sj_ent_cache_get(owner, 0);
      if (c) sj_ent_cache_on_set(c, n);
    }
  } else {
    n[0x08] = 0x0bu;
    sj_nv_enqueue_dirty_owner(owner, n);
  }
}

static inline void sj_nv_mark_set_local_r20(uint8_t *n)
{
  uint8_t *owner;
  if (n[0x08] != 0x0bu)
    n[0x08] |= 0x0cu;
  owner = *(uint8_t **)(n + 0x30);
  if (owner) {
    SjEntNetCache *c;
    owner[0x1a8] |= 0x02u;
    c = sj_ent_cache_get(owner, 0);
    if (c) sj_ent_cache_on_set_local(c, n);
  }
}

static inline int sj_nv_lua_num_set_fast(void *nv, void *Lp, int nv_kind,
                                         nv_lua_fn orig_fn)
{
  if (g_opt_nv_lua_set_fast && nv && Lp) {
    lua_State *L = (lua_State *)Lp;
    const TValue *base = L->base;
    if (L->top > base && tvisnumber(&base[0])) {
      uint8_t *n = (uint8_t *)nv;
      if (sj_nv_scalar_apply_num(n, nv_kind, numberVnum(&base[0])) > 0)
        sj_nv_mark_dirty_r20(n);
      return 0;
    }
  }
  return sj_nv_set_common(nv, Lp, orig_fn);
}

static inline int sj_nv_lua_num_sl_fast(void *nv, void *Lp, int nv_kind,
                                        nv_lua_fn orig_fn)
{
  if (g_opt_nv_lua_set_fast && nv && Lp) {
    lua_State *L = (lua_State *)Lp;
    const TValue *base = L->base;
    if (L->top > base && tvisnumber(&base[0])) {
      uint8_t *n = (uint8_t *)nv;
      double v = numberVnum(&base[0]);
      switch (nv_kind) {
      case 0: *(float *)(n + 0x38)    = (float)v; break;
      case 1: n[0x38]                 = (uint8_t)(int32_t)v; break;
      case 2: *(int16_t *)(n + 0x38)  = (int16_t)(int32_t)v; break;
      case 3: *(uint16_t *)(n + 0x38) = (uint16_t)(int32_t)v; break;
      case 4: *(int32_t *)(n + 0x38)  = (int32_t)v; break;
      case 5: *(uint32_t *)(n + 0x38) = (uint32_t)(int64_t)v; break;
      default: return sj_nv_set_local_common(nv, Lp, orig_fn);
      }
      sj_nv_mark_set_local_r20(n);
      return 0;
    }
  }
  return sj_nv_set_local_common(nv, Lp, orig_fn);
}
#endif /* !STARVEJIT_OPT_UNIT_TEST */

#define DEFINE_NV_HOOKS(i) \
  static int sj_nv_set_##i(void *nv, void *L) { \
    return sj_nv_set_common(nv, L, g_orig_nv_set[i]); \
  } \
  static int sj_nv_sl_##i(void *nv, void *L) { \
    return sj_nv_set_local_common(nv, L, g_orig_nv_set_local[i]); \
  }

#ifndef STARVEJIT_OPT_UNIT_TEST
#define DEFINE_NV_NUM_HOOKS(i, kind) \
  static int sj_nv_set_##i(void *nv, void *L) { \
    return sj_nv_lua_num_set_fast(nv, L, (kind), g_orig_nv_set[i]); \
  } \
  static int sj_nv_sl_##i(void *nv, void *L) { \
    return sj_nv_lua_num_sl_fast(nv, L, (kind), g_orig_nv_set_local[i]); \
  }
DEFINE_NV_NUM_HOOKS(0, 0)  /* net_float */
DEFINE_NV_NUM_HOOKS(1, 1)  /* net_byte */
DEFINE_NV_NUM_HOOKS(2, 2)  /* net_shortint */
DEFINE_NV_NUM_HOOKS(3, 3)  /* net_ushortint */
DEFINE_NV_NUM_HOOKS(4, 4)  /* net_int */
DEFINE_NV_NUM_HOOKS(5, 5)  /* net_uint */
DEFINE_NV_NUM_HOOKS(10, 1) /* net_tinybyte */
DEFINE_NV_NUM_HOOKS(11, 1) /* net_smallbyte */
#undef DEFINE_NV_NUM_HOOKS

static int sj_nv_set_6(void *nv, void *Lp) /* net_bool */
{
  if (g_opt_nv_lua_set_fast && nv && Lp) {
    lua_State *L = (lua_State *)Lp;
    const TValue *base = L->base;
    if (L->top > base && (tvisbool(&base[0]) || tvisnil(&base[0]))) {
      uint8_t *n = (uint8_t *)nv;
      int b = tvisbool(&base[0]) ? boolV(&base[0]) : 0;
      if (sj_nv_scalar_apply_bool(n, b) > 0)
        sj_nv_mark_dirty_r20(n);
      return 0;
    }
  }
  return sj_nv_set_common(nv, Lp, g_orig_nv_set[6]);
}

static int sj_nv_sl_6(void *nv, void *Lp) /* net_bool:set_local */
{
  if (g_opt_nv_lua_set_fast && nv && Lp) {
    lua_State *L = (lua_State *)Lp;
    const TValue *base = L->base;
    if (L->top > base && (tvisbool(&base[0]) || tvisnil(&base[0]))) {
      uint8_t *n = (uint8_t *)nv;
      n[0x38] = (tvisbool(&base[0]) && boolV(&base[0])) ? 1u : 0u;
      sj_nv_mark_set_local_r20(n);
      return 0;
    }
  }
  return sj_nv_set_local_common(nv, Lp, g_orig_nv_set_local[6]);
}

static int sj_nv_set_7(void *nv, void *Lp) /* net_hash */
{
  if (g_opt_nv_lua_set_fast && nv && Lp) {
    lua_State *L = (lua_State *)Lp;
    const TValue *base = L->base;
    if (L->top > base) {
      uint32_t h;
      int ok = 0;
      if (tvisstr(&base[0])) {
        h = sj_nv_hash_gcstr_fast(strV(&base[0]));
        ok = 1;
      } else if (tvisnumber(&base[0])) {
        h = (uint32_t)(int64_t)numberVnum(&base[0]);
        ok = 1;
      }
      if (ok) {
        uint8_t *n = (uint8_t *)nv;
        if (sj_nv_scalar_apply_hash(n, h) > 0)
          sj_nv_mark_dirty_r20(n);
        return 0;
      }
    }
  }
  return sj_nv_set_common(nv, Lp, g_orig_nv_set[7]);
}

static int sj_nv_sl_7(void *nv, void *Lp) /* net_hash:set_local */
{
  if (g_opt_nv_lua_set_fast && nv && Lp) {
    lua_State *L = (lua_State *)Lp;
    const TValue *base = L->base;
    if (L->top > base) {
      uint32_t h;
      int ok = 0;
      if (tvisstr(&base[0])) {
        h = sj_nv_hash_gcstr_fast(strV(&base[0]));
        ok = 1;
      } else if (tvisnumber(&base[0])) {
        h = (uint32_t)(int64_t)numberVnum(&base[0]);
        ok = 1;
      }
      if (ok) {
        uint8_t *n = (uint8_t *)nv;
        *(uint32_t *)(n + 0x38) = h;
        *(uint32_t *)(n + 0x3c) = 0u;
        *(uint64_t *)(n + 0x40) = 0ULL;
        sj_nv_mark_set_local_r20(n);
        return 0;
      }
    }
  }
  return sj_nv_set_local_common(nv, Lp, g_orig_nv_set_local[7]);
}

static int sj_nv_set_8(void *nv, void *Lp) /* net_string */
{
  if (g_opt_nv_lua_set_fast && nv && Lp) {
    lua_State *L = (lua_State *)Lp;
    const TValue *base = L->base;
    if (L->top > base && tvisstr(&base[0])) {
      uint8_t *n = (uint8_t *)nv;
      const char *s = strdata(strV(&base[0]));
      if (sj_nv_string_is_unchanged(n, s)) {
        if (n[0x08] & 0x04u)
          sj_nv_mark_dirty_r20(n);
        return 0;
      }
    }
  }
  return sj_nv_set_common(nv, Lp, g_orig_nv_set[8]);
}

static int sj_nv_sl_8(void *nv, void *L)
{
  return sj_nv_set_local_common(nv, L, g_orig_nv_set_local[8]);
}
#else
DEFINE_NV_HOOKS(0)
DEFINE_NV_HOOKS(1)
DEFINE_NV_HOOKS(2)
DEFINE_NV_HOOKS(3)
DEFINE_NV_HOOKS(4)
DEFINE_NV_HOOKS(5)
DEFINE_NV_HOOKS(6)
DEFINE_NV_HOOKS(7)
DEFINE_NV_HOOKS(8)
DEFINE_NV_HOOKS(10)
DEFINE_NV_HOOKS(11)
#endif
DEFINE_NV_HOOKS(9)
DEFINE_NV_HOOKS(12)
DEFINE_NV_HOOKS(14)
#undef DEFINE_NV_HOOKS

static void sj_ent_serialize_hook(void *ent, void *bs, uint8_t fullSync)
{
  const uint8_t *e = (const uint8_t *)ent;
  if (!fullSync && e[0x168] == 0 && (e[0x1a9] & 0xfeu) == 0)
    return;
  g_orig_ent_serialize(ent, bs, fullSync);
}

static uint8_t sj_ent_serialize_lua_hook(void *ent, void *bs, uint8_t fullSync)
{
  typedef void (*bs_write1_fn)(void *bs);
  typedef void (*bs_set_off_fn)(void *bs, uint32_t off);
  uint8_t *e = (uint8_t *)ent;
  uint8_t cur = e[0x1a9];
  uint8_t eff = fullSync ? (uint8_t)(cur | e[0x1a8]) : cur;

  if ((eff & 0x02u) == 0)
    return 0;

  e[0x1a9] = (uint8_t)(cur & ~0x02u);

  uint64_t node_count = *(const uint64_t *)(e + 0x1a0);
  if (node_count == 0)
    return 0;

  if (node_count > SJ_NV_MAX_VARS) {
    e[0x1a9] = cur;
    return g_orig_ent_serialize_lua(ent, bs, fullSync);
  }

  SjEntNetCache *c = sj_ent_cache_get(e, 1);
  if (!c) {
    e[0x1a9] = cur;
    return g_orig_ent_serialize_lua(ent, bs, fullSync);
  }

  if (c->layout_dirty || c->has_unknown_dirty ||
      c->count != (uint16_t)node_count) {
    if (!sj_ent_cache_rebuild(e, c)) {
      e[0x1a9] = cur;
      return g_orig_ent_serialize_lua(ent, bs, fullSync);
    }
  }

  uint64_t m[SJ_NV_MASK_WORDS];
  uint64_t any_emit = 0;
  uint64_t any_dirty = 0;
  uint32_t w, nw = c->mask_words;

  for (w = 0; w < nw; w++) {
    uint64_t dm = c->dirty_mask[w];
    uint64_t em = fullSync ? (dm | c->nondefault_mask[w]) : dm;
    m[w] = em;
    any_emit |= em;
    any_dirty |= dm;
  }

  if (any_emit == 0)
    return 0;

  if (any_dirty != 0)
    e[0x1a9] |= 0x02u;

  bs_write1_fn write1 = (bs_write1_fn)(g_opt_pie + DST_OFF_BS_WRITE1);
  bs_set_off_fn set_off = (bs_set_off_fn)(g_opt_pie + DST_OFF_BS_SET_WRITE_OFFSET);
  uint32_t start_pos = *(const uint32_t *)bs;
  uint32_t last_good_pos = start_pos;
  uint32_t cur_idx = 0;

  for (w = 0; w < nw; w++) {
    uint64_t bits = m[w];
    while (bits != 0) {
      uint32_t b = (uint32_t)__builtin_ctzll(bits);
      bits &= bits - 1;
      uint32_t idx = (w << 6) + b;
      uint32_t gap = idx - cur_idx;
      if (gap > 0)
        sj_bs_write_zero_bits(bs, gap);
      cur_idx = idx + 1u;

      write1(bs);
      uint8_t *nv = c->vars[idx];
      void *const *vtbl = *(void *const *const *)nv;
      nv_ser_fn ser_fn = (nv_ser_fn)vtbl[2]; /* +0x10 */
      if (!ser_fn(nv, bs)) {
        set_off(bs, last_good_pos);
        return (uint8_t)(last_good_pos != start_pos);
      }
      last_good_pos = *(const uint32_t *)bs;
    }
  }

  return (uint8_t)(last_good_pos != start_pos);
}

static void sj_ent_post_serialize_hook(void *ent)
{
  uint8_t *e = (uint8_t *)ent;

  if (e[0x168] != 0) {
    g_orig_ent_post_serialize(ent);
    SjEntNetCache *c = sj_ent_cache_get(e, 0);
    if (c)
      memset(c->dirty_mask, 0, sizeof(c->dirty_mask));
    e[0x1a9] = 0x00;
    return;
  }

  uint8_t dirty = e[0x1a9];
  if (dirty == 0)
    return;

  if (dirty & 0x02u) {
    uint64_t node_count = *(const uint64_t *)(e + 0x1a0);
    if (node_count == 0) {
      dirty &= (uint8_t)~0x02u;
      e[0x1a9] = 0x00;
      e[0x1a8] = (uint8_t)((e[0x1a8] | (dirty & (uint8_t)~0x04u)) ^ (dirty & 0x04u));
      return;
    }
    SjEntNetCache *c = sj_ent_cache_get(e, 0);
    if (!c || c->layout_dirty || c->has_unknown_dirty ||
        c->count != (uint16_t)node_count || node_count > SJ_NV_MAX_VARS) {
      g_orig_ent_post_serialize(ent);
      if (c)
        memset(c->dirty_mask, 0, sizeof(c->dirty_mask));
      e[0x1a9] = 0x00;
      return;
    }
    sj_ent_cache_on_post_serialize_fast(c, &e[0x1a9], &e[0x1a8]);
    return;
  }

  e[0x1a9] = 0x00;
  e[0x1a8] = (uint8_t)((e[0x1a8] | (dirty & (uint8_t)~0x04u)) ^ (dirty & 0x04u));
}

/* Opt 39C: Pure RB-tree NetVar flag-clear kernel (inlined sj_rb_next,
   zero _Rb_tree_increment@plt calls). Unit-tested in r9. */
SJ_OPT_API uint64_t sj_set_pristine_clear_rbtree(void *header, void *leftmost,
                                                 uint64_t max_nodes)
{
  const SjRbNode *hdr = (const SjRbNode *)header;
  const SjRbNode *node = (const SjRbNode *)leftmost;
  uint64_t visited = 0;
  while (node && node != hdr && visited < max_nodes) {
    if (node->val)
      node->val[0x08] = 0u;
    node = sj_rb_next(node);
    visited++;
  }
  return visited;
}

static int g_opt_set_pristine_fast = 0;

static void sj_ent_set_pristine_hook(void *ent)
{
  uint8_t *e = (uint8_t *)ent;
  uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  if (e && g_opt_set_pristine_fast && nm && nm[0x2d1] != 0) {
    typedef void *(*comp_asnet_fn)(void *comp);
    typedef void (*comp_void_fn)(void *comp);
    typedef void *(*op_new_fn)(size_t sz);
    typedef void (*tag_copy_fn)(void *tagset, void *vec);
    void *null1 = (void *)(g_opt_pie + DST_OFF_COMP_ASNET_NULL1);
    void *null2 = (void *)(g_opt_pie + DST_OFF_COMP_ASNET_NULL2);
    void *this_fn = (void *)(g_opt_pie + DST_OFF_COMP_ASNET_THIS);
    void **it = *(void ***)(e + 0xd0);
    uint64_t node_count;
    SjEntNetCache *c;

    /* 1. Notify networked components (skipping 32/44 non-networked vtables). */
    while (it < *(void ***)(e + 0xd8)) {
      void *comp = *it;
      void *const *vt = *(void *const *const *)comp;
      void *as_fn = vt[0x88 / sizeof(void *)];
      if (as_fn != null1 && as_fn != null2) {
        void *nc = (as_fn == this_fn) ? comp : ((comp_asnet_fn)as_fn)(comp);
        if (nc) {
          void *const *nvt = *(void *const *const *)nc;
          ((comp_void_fn)nvt[0xb8 / sizeof(void *)])(nc);
        }
      }
      it++;
    }

    /* 2. Tag dirty copy (exact match to 0x1ab972..0x1ab9b9 & 0x1aba40..0x1aba89). */
    if (e[0x168] != 0) {
      uint32_t tag_cnt = *(const uint32_t *)(e + 0x160);
      void **vec = *(void ***)(e + 0x170);
      if (tag_cnt == 0) {
        if (vec && vec[0] != vec[1])
          vec[1] = vec[0];
      } else {
        if (!vec) {
          vec = (void **)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(0x18u);
          if (vec) {
            vec[0] = NULL;
            vec[1] = NULL;
            vec[2] = NULL;
            *(void ***)(e + 0x170) = vec;
          }
        } else if (vec[0] != vec[1]) {
          vec[1] = vec[0];
        }
        if (vec) {
          ((tag_copy_fn)(g_opt_pie + DST_OFF_SET_PRISTINE_TAGCOPY))(e + 0x120, vec);
        }
      }
      e[0x168] = 0;
    }

    /* 3. Clear all cNetVar dirty/event flags via flat cache or inlined sj_rb_next.
          Opt 75A-1: Skip RB-tree/flat-cache clear completely when e[0x1a8]==0 && e[0x1a9]==0. */
    node_count = *(const uint64_t *)(e + 0x1a0);
    c = sj_ent_cache_get(e, 0);
    if (node_count > 0 &&
        (!g_opt_opt75a_r34 || !sj_set_pristine_can_skip_nv_r34(node_count, e[0x1a8], e[0x1a9]))) {
      if (c && !c->layout_dirty && c->count == (uint16_t)node_count &&
          node_count <= SJ_NV_MAX_VARS) {
        uint16_t i;
        for (i = 0; i < c->count; i++)
          c->vars[i][0x08] = 0u;
      } else {
        sj_set_pristine_clear_rbtree(e + 0x180, *(void **)(e + 0x190), node_count);
      }
    }

    /* 4. Clear entity dirty/ever-dirty bytes (Opt 10 pristine state). */
    e[0x1a8] = 0x00;
    e[0x1a9] = 0x00;
    if (g_opt_nv_spawn_r27) {
      void ***q_beg = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_BEGIN);
      void ***q_end = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_END);
      int popped = sj_nv_pristine_tail_pop_r27(*q_beg, q_end, e);
      if (c && popped > 0)
        c->in_wall_queue = 0;
    }
    if (c) sj_ent_cache_on_set_pristine(c);
    return;
  }

  g_orig_ent_set_pristine(ent);
  if (nm && nm[0x2d1] != 0) {
    e[0x1a9] = 0x00;
    SjEntNetCache *c = sj_ent_cache_get(e, 0);
    if (c) sj_ent_cache_on_set_pristine(c);
  }
}

SJ_OPT_API void sj_ent_cache_on_mark_all_dirty(SjEntNetCache *c)
{
  if (!c)
    return;
  c->layout_dirty = 1;
  c->has_unknown_dirty = 1;
  c->ev_dirty_overflow = 1;
}

static void sj_ent_mark_all_dirty_hook(void *ent)
{
  uint8_t *e = (uint8_t *)ent;
  void ***q_beg = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_BEGIN);
  void ***q_end = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_END);
  ptrdiff_t old_cnt = *q_end - *q_beg;

  g_orig_ent_mark_all_dirty(ent);

  if (*(const uint64_t *)(e + 0x1a0) != 0) {
    e[0x1a9] |= 0x02u;
    SjEntNetCache *c = sj_ent_cache_get(e, 1);
    if (c) {
      sj_ent_cache_on_mark_all_dirty(c);
      if (*q_end - *q_beg > old_cnt) {
        void *pushed = *(*q_end - 1);
        *q_end = *q_beg + old_cnt;
        if (pushed != NULL && !c->in_wall_queue) {
          *(*q_end) = pushed;
          *q_end += 1;
          c->in_wall_queue = 1;
        }
      }
    }
  }
}

/* Opt 25A/B + Opt 26B state & helpers shared with Opt 10 */
static int g_opt_netvar_fast_reg = 0;
static int g_ent_register_nv_hooked = 0;
static int g_opt_event_wake_skip = 0;

/* Exact match to Klei StringHash (0x34bbf0): lowercase SDBM up to NUL,
   avoiding per-byte tolower@plt overhead for ASCII (99.99%+ of strings). */
SJ_OPT_API uint32_t sj_string_hash_fast(const char *s)
{
  uint32_t h = 0;
  const unsigned char *p = (const unsigned char *)s;
  if (!p) return 0;
  for (;;) {
    unsigned char uc = *p++;
    if (uc == 0) return h;
    if (__builtin_expect(uc >= 0x80u, 0)) {
      int c = tolower((int)(signed char)uc);
      h = (uint32_t)c + h * 65599u;
    } else {
      uint32_t c = (uint32_t)uc;
      c += ((c - (uint32_t)'A') < 26u) ? 32u : 0u;
      h = c + h * 65599u;
    }
  }
}

SJ_OPT_API uint32_t sj_string_hash_fast_len(const char *s, size_t len)
{
  uint32_t h = 0;
  const unsigned char *p = (const unsigned char *)s;
  size_t i;
  if (!p) return 0;
  for (i = 0; i < len; i++) {
    unsigned char uc = p[i];
    if (uc == 0) break;
    if (__builtin_expect(uc >= 0x80u, 0)) {
      int c = tolower((int)(signed char)uc);
      h = (uint32_t)c + h * 65599u;
    } else {
      uint32_t c = (uint32_t)uc;
      c += ((c - (uint32_t)'A') < 26u) ? 32u : 0u;
      h = c + h * 65599u;
    }
  }
  return h;
}

/* Opt 53A: 512-slot GC-safe interned-string SDBM hash cache (single 64B cache
   line per slot; exact byte verification guarantees zero GC-reuse collisions). */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_NV_HASH_CACHE_SIZE 512u
#define SJ_NV_HASH_CACHE_MASK (SJ_NV_HASH_CACHE_SIZE - 1u)
#define SJ_NV_HASH_KEY_MAX    56u

typedef struct SjNvHashSlot {
  const char *ptr;
  uint32_t len;
  uint32_t hash;
  char key[SJ_NV_HASH_KEY_MAX];
} SjNvHashSlot;

#define SJ_CSTR_HASH_CACHE_SIZE 512u
#define SJ_CSTR_HASH_CACHE_MASK (SJ_CSTR_HASH_CACHE_SIZE - 1u)
#define SJ_CSTR_HASH_KEY_MAX    56u

typedef struct SjCstrHashSlot {
  const char *ptr;
  uint32_t    hash;
  uint32_t    len;
  char        key[SJ_CSTR_HASH_KEY_MAX];
} SjCstrHashSlot;
#endif

#ifndef STARVEJIT_OPT_UNIT_TEST
static SjNvHashSlot        g_nv_hash_cache[SJ_NV_HASH_CACHE_SIZE];
static SjCstrHashSlot      g_cstr_hash_cache[SJ_CSTR_HASH_CACHE_SIZE];
static SjGcstrHashSlotR34  g_gcstr_hash_cache_r34[SJ_GCSTR_HASH_CACHE_SIZE_R34];
#endif

/* Opt 61A-1 + Opt 75A-3: Single-pass NUL-safe pointer-indexed SDBM hash cache
   (SIMD strcmp on hit, zero strlen!). */
SJ_OPT_API uint32_t sj_cstr_hash_cached(SjCstrHashSlot *cache, const char *s)
{
  uint32_t idx, h;
  SjCstrHashSlot *sl;
  size_t len;

  if (!s || s[0] == '\0')
    return 0u;
  if (!cache)
    return sj_string_hash_fast(s);
  idx = (uint32_t)((((uintptr_t)s >> 4) ^ ((uintptr_t)s >> 12)) &
                   SJ_CSTR_HASH_CACHE_MASK);
  sl = &cache[idx];
  if (sl->ptr == s && strcmp(sl->key, s) == 0)
    return sl->hash;
  {
    const unsigned char *p = (const unsigned char *)s;
    h = 0u;
    len = 0;
    for (;;) {
      unsigned char uc = p[len];
      if (uc == 0) break;
      if (__builtin_expect(uc >= 0x80u, 0)) {
        int c = tolower((int)(signed char)uc);
        h = (uint32_t)c + h * 65599u;
      } else {
        uint32_t c = (uint32_t)uc;
        c += ((c - (uint32_t)'A') < 26u) ? 32u : 0u;
        h = c + h * 65599u;
      }
      len++;
    }
  }
  if (len < SJ_CSTR_HASH_KEY_MAX) {
    sl->ptr = s;
    sl->hash = h;
    sl->len = (uint32_t)len;
    memcpy(sl->key, s, len + 1u);
  }
  return h;
}

#ifndef STARVEJIT_OPT_UNIT_TEST
/* Opt 75A-3: GCstr-aware O(1) flat hash cache for SJ_DARG_STR_PTR / strdata(GCstr*)
   arguments (word-compare memcmp, zero strlen, 100% GC/ASan-safe). */
static inline __attribute__((always_inline)) uint32_t
sj_gcstr_strdata_hash_r34(const char *s)
{
  if (__builtin_expect(!s || s[0] == '\0', 0))
    return 0u;
  if (__builtin_expect(g_opt_opt75a_r34, 1)) {
    const GCstr *gs = (const GCstr *)s - 1;
    return sj_gcstr_hash_cache_lookup_r34(g_gcstr_hash_cache_r34, gs,
                                          gs->hash, gs->len, s);
  }
  return sj_cstr_hash_cached(g_cstr_hash_cache, s);
}
#endif

/* Opt 71D: Pointer-indexed cached strlen reusing SjCstrHashSlot (zero extra RAM!). */
SJ_OPT_API size_t sj_cstr_len_cached_r28(SjCstrHashSlot *cache, const char *s)
{
  uint32_t idx;
  SjCstrHashSlot *sl;
  size_t len;
  if (!s || s[0] == '\0')
    return 0u;
  if (!cache)
    return strlen(s);
  idx = (uint32_t)((((uintptr_t)s >> 4) ^ ((uintptr_t)s >> 12)) &
                   SJ_CSTR_HASH_CACHE_MASK);
  sl = &cache[idx];
  if (sl->ptr == s) {
    uint32_t clen = sl->len;
    if (clen < SJ_CSTR_HASH_KEY_MAX && s[clen] == '\0' &&
        memcmp(sl->key, s, clen) == 0)
      return (size_t)clen;
  }
  len = strlen(s);
  if (len < SJ_CSTR_HASH_KEY_MAX) {
    sl->ptr = s;
    sl->hash = sj_string_hash_fast_len(s, len);
    sl->len = (uint32_t)len;
    memcpy(sl->key, s, len + 1u);
  }
  return len;
}

SJ_OPT_API uint32_t sj_nv_hash_cached(SjNvHashSlot *cache, const char *s,
                                      size_t len)
{
  uint32_t idx, h;
  SjNvHashSlot *sl;
  if (!s || len == 0)
    return 0u;
  if (!cache || len > SJ_NV_HASH_KEY_MAX)
    return sj_string_hash_fast_len(s, len);
  idx = (uint32_t)((((uintptr_t)s >> 4) ^ ((uintptr_t)s >> 12) ^
                    ((uint32_t)len * 2654435761u)) & SJ_NV_HASH_CACHE_MASK);
  sl = &cache[idx];
  if (sl->ptr == s && sl->len == (uint32_t)len &&
      memcmp(sl->key, s, len) == 0)
    return sl->hash;
  h = sj_string_hash_fast_len(s, len);
  sl->ptr = s;
  sl->len = (uint32_t)len;
  sl->hash = h;
  memcpy(sl->key, s, len);
  return h;
}

/* Opt 53B: Inline GNU libstdc++ std::_Rb_tree_insert_and_rebalance.
   Layout: +0x00 uint32_t color (0=red, 1=black), +0x08 parent, +0x10 left,
           +0x18 right. Header: +0x00 color=0, +0x08 root, +0x10 leftmost,
           +0x18 rightmost. */
typedef struct SjRbNodeBase {
  uint32_t color;
  uint32_t pad;
  struct SjRbNodeBase *parent;
  struct SjRbNodeBase *left;
  struct SjRbNodeBase *right;
} SjRbNodeBase;

static inline void sj_rb_rotate_left(SjRbNodeBase *x, SjRbNodeBase **root_ptr)
{
  SjRbNodeBase *y = x->right;
  x->right = y->left;
  if (y->left != NULL)
    y->left->parent = x;
  y->parent = x->parent;
  if (x == *root_ptr)
    *root_ptr = y;
  else if (x == x->parent->left)
    x->parent->left = y;
  else
    x->parent->right = y;
  y->left = x;
  x->parent = y;
}

static inline void sj_rb_rotate_right(SjRbNodeBase *x, SjRbNodeBase **root_ptr)
{
  SjRbNodeBase *y = x->left;
  x->left = y->right;
  if (y->right != NULL)
    y->right->parent = x;
  y->parent = x->parent;
  if (x == *root_ptr)
    *root_ptr = y;
  else if (x == x->parent->right)
    x->parent->right = y;
  else
    x->parent->left = y;
  y->right = x;
  x->parent = y;
}

SJ_OPT_API void sj_rbtree_insert_and_rebalance(int insert_left, void *x_ptr,
                                               void *p_ptr, void *header_ptr)
{
  SjRbNodeBase *x = (SjRbNodeBase *)x_ptr;
  SjRbNodeBase *p = (SjRbNodeBase *)p_ptr;
  SjRbNodeBase *hdr = (SjRbNodeBase *)header_ptr;
  SjRbNodeBase **root_ptr = &hdr->parent;

  x->parent = p;
  x->left = NULL;
  x->right = NULL;
  x->color = 0u; /* _S_red */

  if (insert_left) {
    p->left = x; /* Also sets hdr->left = x when p == hdr */
    if (p == hdr) {
      hdr->parent = x;
      hdr->right = x;
    } else if (p == hdr->left) {
      hdr->left = x;
    }
  } else {
    p->right = x;
    if (p == hdr->right)
      hdr->right = x;
  }

  while (x != *root_ptr && x->parent->color == 0u) {
    SjRbNodeBase *xpp = x->parent->parent;
    if (x->parent == xpp->left) {
      SjRbNodeBase *y = xpp->right;
      if (y && y->color == 0u) {
        x->parent->color = 1u;
        y->color = 1u;
        xpp->color = 0u;
        x = xpp;
      } else {
        if (x == x->parent->right) {
          x = x->parent;
          sj_rb_rotate_left(x, root_ptr);
        }
        x->parent->color = 1u;
        xpp->color = 0u;
        sj_rb_rotate_right(xpp, root_ptr);
      }
    } else {
      SjRbNodeBase *y = xpp->left;
      if (y && y->color == 0u) {
        x->parent->color = 1u;
        y->color = 1u;
        xpp->color = 0u;
        x = xpp;
      } else {
        if (x == x->parent->left) {
          x = x->parent;
          sj_rb_rotate_right(x, root_ptr);
        }
        x->parent->color = 1u;
        xpp->color = 0u;
        sj_rb_rotate_left(xpp, root_ptr);
      }
    }
  }
  (*root_ptr)->color = 1u; /* _S_black */
}

/* Opt 25B: Single-pass libstdc++ std::_Rb_tree<uint32_t, cNetVar*> lookup.
   header layout: +0x08 _M_parent (root), node +0x10 _M_left, +0x18 _M_right,
   +0x20 uint32_t key, +0x28 void *val. */
SJ_OPT_API void *sj_rbtree_find_insert_pos(void *header, uint32_t key,
                                          int *out_insert_left,
                                          int *out_duplicate)
{
  uint8_t *hdr = (uint8_t *)header;
  uint8_t *parent = hdr;
  uint8_t *cur = *(uint8_t **)(hdr + 0x08);
  int ins_left = 1;

  while (cur != NULL) {
    uint32_t k = *(const uint32_t *)(cur + 0x20);
    if (key == k) {
      if (out_duplicate) *out_duplicate = 1;
      if (out_insert_left) *out_insert_left = 0;
      return cur;
    }
    parent = cur;
    if (key < k) {
      cur = *(uint8_t **)(cur + 0x10);
      ins_left = 1;
    } else {
      cur = *(uint8_t **)(cur + 0x18);
      ins_left = 0;
    }
  }

  if (out_duplicate) *out_duplicate = 0;
  if (out_insert_left) *out_insert_left = (parent == hdr) ? 1 : ins_left;
  return parent;
}

/* Opt 39A: Lock-free main-thread slab pool for cEntity::mNetVars RB-tree nodes (0x30B).
   Activated ONLY after 0x1accc0 (_M_erase, sole caller ~cEntity 0x1ad2d1) is hooked. */
static SjSlabPool g_slab_rbnode;
static int g_slab_rbnode_active = 0;

static void sj_rbtree_mnetvars_erase_hook(void *tree, void *node_ptr)
{
  typedef void (*op_del_fn)(void *p);
  uint8_t *node = (uint8_t *)node_ptr;
  (void)tree;
  while (node != NULL) {
    uint8_t *right = *(uint8_t **)(node + 0x18);
    uint8_t *left = *(uint8_t **)(node + 0x10);
    if (right != NULL)
      sj_rbtree_mnetvars_erase_hook(tree, right);
    if (!sj_slab_free(&g_slab_rbnode, node)) {
      ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(node);
    }
    node = left;
  }
}

static void sj_ent_register_nv_fast(void *ent, uint32_t hash, void *nv)
{
  typedef void *(*op_new_fn)(size_t sz);
  typedef void (*rb_ins_rebal_fn)(uint8_t ins_left, void *x, void *p, void *hdr);
  uint8_t *e = (uint8_t *)ent;
  void *header = e + 0x180;
  int ins_left = 1, dup = 0;
  void *parent = sj_rbtree_find_insert_pos(header, hash, &ins_left, &dup);

  if (dup) {
    /* Preserve exact Klei duplicate warning log + overwrite path. */
    g_orig_ent_register_nv(ent, hash, nv);
  } else {
    uint8_t *node = g_slab_rbnode_active
        ? (uint8_t *)sj_slab_alloc(&g_slab_rbnode)
        : NULL;
    if (!node)
      node = (uint8_t *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(0x30u);
    if (!node) {
      g_orig_ent_register_nv(ent, hash, nv);
    } else {
      *(uint32_t *)(node + 0x20) = hash;
      *(void **)(node + 0x28) = nv;
      if (g_opt_nv_direct_v2) {
        sj_rbtree_insert_and_rebalance(ins_left ? 1 : 0, node, parent, header);
      } else {
        ((rb_ins_rebal_fn)(g_opt_pie + DST_OFF_RBTREE_INS_REBAL))(
            (uint8_t)(ins_left ? 1 : 0), node, parent, header);
      }
      *(uint64_t *)(e + 0x1a0) += 1u;
    }
  }
  {
    SjEntNetCache *c = sj_ent_cache_get(ent, 0);
    if (c) sj_ent_cache_on_register_nv(c);
  }
}

#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
SJ_OPT_API int sj_push_event_skip_decide(int stock_ok, int has_any_field,
                                         int has_listener_key)
{
  return (stock_ok && has_any_field == 0 && has_listener_key == 0) ? 1 : 0;
}

SJ_OPT_API int sj_push_all_events_skip_decide(int stock_ok, int has_any_field,
                                              int listeners_empty)
{
  return (stock_ok && has_any_field == 0 && listeners_empty == 1) ? 1 : 0;
}

/* Opt 37: SG/Brain-aware per-event skip decision kernel. */
SJ_OPT_API int sj_push_event_skip_decide_ex(int stock_ok,
                                            int has_method_override,
                                            int has_listener,
                                            int sg_listens,
                                            int brain_listens)
{
  return (stock_ok && has_method_override == 0 && has_listener == 0 &&
          sg_listens == 0 && brain_listens == 0) ? 1 : 0;
}

/* Opt 43: Klei Class(Base, ...) shallow-copy metatable verification decision.
   Returns 1 IFF the instance method resolves with zero metamethods to the exact
   verified stock function AND its events table is a plain table without a metatable. */
SJ_OPT_API int sj_ev_verify_class_method_decide(int raw_is_nil,
                                                int raw_matches_stock,
                                                int mt_is_table,
                                                int mt_index_is_self,
                                                int mt_method_matches_stock,
                                                int events_is_plain_table)
{
  if (!events_is_plain_table)
    return 0;
  if (raw_matches_stock)
    return 1;
  if (!raw_is_nil)
    return 0;
  return (mt_is_table && mt_index_is_self && mt_method_matches_stock) ? 1 : 0;
}
#endif

static int g_opt_netvar_evfast_sg = 1;

#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
enum {
  SJ_EVK_SG = 0,
  SJ_EVK_BRAIN,
  SJ_EVK_PUSH_EVENT,
  SJ_EVK_PUSH_EVENT_INT,
  SJ_EVK_IS_LISTENING,
  SJ_EVK_CURRENTSTATE,
  SJ_EVK_EVENTS,
  SJ_EVK_EVENT_LISTENERS,
  SJ_EVK_INDEX,
  SJ_EVK_NEWINDEX,
  SJ_EVK_ENTITYSCRIPT,
  SJ_EVK_STATEGRAPH_INST,
  SJ_EVK_BRAIN_CLS,
  SJ_EVK_ENTS,
  SJ_EVK_COUNT
};

static lua_State    *g_ev_stock_L = NULL;
static global_State *g_ev_stock_g = NULL;
static const void   *g_ev_stock_push_ent_fn = NULL;
static const void   *g_ev_stock_push_ev_fn = NULL;
static const void   *g_ev_stock_push_ev_int_fn = NULL;
static const void   *g_ev_stock_es_mt = NULL;
static const void   *g_ev_stock_sg_mt = NULL;
static const void   *g_ev_stock_sg_islist_fn = NULL;
static const void   *g_ev_stock_brain_mt = NULL;
static const void   *g_ev_stock_brain_push_fn = NULL;
static int           g_ev_key_refs[SJ_EVK_COUNT];
static const GCstr  *g_ev_key_gstrs[SJ_EVK_COUNT];
static int           g_ev_keys_ready = 0;
static int           g_ev_keys_inited = 0;

static void sj_ev_reset_stock_state(void)
{
  int i;
  g_ev_stock_L = NULL;
  g_ev_stock_g = NULL;
  g_ev_stock_push_ent_fn = NULL;
  g_ev_stock_push_ev_fn = NULL;
  g_ev_stock_push_ev_int_fn = NULL;
  g_ev_stock_es_mt = NULL;
  g_ev_stock_sg_mt = NULL;
  g_ev_stock_sg_islist_fn = NULL;
  g_ev_stock_brain_mt = NULL;
  g_ev_stock_brain_push_fn = NULL;
  g_ev_keys_ready = 0;
  for (i = 0; i < SJ_EVK_COUNT; i++) {
    g_ev_key_refs[i] = LUA_NOREF;
    g_ev_key_gstrs[i] = NULL;
  }
  g_ev_keys_inited = 1;
}

static int sj_ev_keys_ensure_cp(lua_State *L)
{
  static const char *const k_names[SJ_EVK_COUNT] = {
    "sg", "brain", "PushEvent", "PushEvent_Internal", "IsListeningForEvent",
    "currentstate", "events", "event_listeners", "__index", "__newindex",
    "EntityScript", "StateGraphInstance", "Brain", "Ents"
  };
  int i;
  if (!lua_checkstack(L, 4))
    return 0;
  for (i = 0; i < SJ_EVK_COUNT; i++) {
    if (g_ev_key_refs[i] == LUA_NOREF || g_ev_key_gstrs[i] == NULL) {
      const GCstr *gs;
      int ref;
      lua_pushstring(L, k_names[i]);
      gs = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
      ref = luaL_ref(L, LUA_REGISTRYINDEX);
      if (!gs || ref == LUA_NOREF)
        return 0;
      if (g_ev_key_refs[i] != LUA_NOREF)
        luaL_unref(L, LUA_REGISTRYINDEX, g_ev_key_refs[i]);
      g_ev_key_gstrs[i] = gs;
      g_ev_key_refs[i] = ref;
    }
  }
  g_ev_keys_ready = 1;
  return 0;
}

static int sj_ev_keys_ensure(lua_State *L)
{
  if (!L)
    return 0;
  if (!g_ev_keys_inited || G(L) != g_ev_stock_g) {
    sj_ev_reset_stock_state();
    g_ev_stock_L = L;
    g_ev_stock_g = G(L);
  }
  if (g_ev_keys_ready)
    return 1;
  if (lua_cpcall(L, sj_ev_keys_ensure_cp, NULL) != 0) {
    lua_pop(L, 1);
    return 0;
  }
  return g_ev_keys_ready;
}

static inline void sj_ev_push_key(lua_State *L, int key_id)
{
  lua_rawgeti(L, LUA_REGISTRYINDEX, g_ev_key_refs[key_id]);
}

static int sj_verify_stock_push_event(lua_State *L, const uint8_t *sim,
                                      int *out_sg_brain_ok)
{
  int top = lua_gettop(L);
  int push_ref = *(const int *)(sim + 0x200);
  int es_idx;
  int ok = 0;
  int sg_brain_ok = 0;

  if (out_sg_brain_ok) *out_sg_brain_ok = 0;

  if (G(L) != g_ev_stock_g || L != g_ev_stock_L) {
    if (G(L) != g_ev_stock_g) {
      sj_ev_reset_stock_state();
      g_ev_stock_g = G(L);
    }
    g_ev_stock_L = L;
    g_ev_stock_push_ent_fn = NULL;
    g_ev_stock_push_ev_fn = NULL;
    g_ev_stock_push_ev_int_fn = NULL;
    g_ev_stock_es_mt = NULL;
    g_ev_stock_sg_mt = NULL;
    g_ev_stock_sg_islist_fn = NULL;
    g_ev_stock_brain_mt = NULL;
    g_ev_stock_brain_push_fn = NULL;
  }

  if (!sj_ev_keys_ensure(L) || !lua_checkstack(L, 8))
    goto done;

  lua_rawgeti(L, LUA_REGISTRYINDEX, push_ref);
  if (!lua_isfunction(L, -1) ||
      tabref(funcV(L->top - 1)->c.env) != tabref(L->env) ||
      !sj_verify_fn_source(L, -1, "scripts/mainfunctions.lua", &g_ev_stock_push_ent_fn))
    goto done;

  sj_ev_push_key(L, SJ_EVK_ENTITYSCRIPT);
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (!lua_istable(L, -1))
    goto done;
  es_idx = lua_gettop(L);

  /* Verify rawget(EntityScript, "__index") == EntityScript, no parent MT __index,
     rawget(EntityScript, "__newindex") == nil, and nil class-level data fields. */
  sj_ev_push_key(L, SJ_EVK_INDEX);
  lua_rawget(L, es_idx);
  if (!lua_rawequal(L, -1, es_idx))
    goto done;
  lua_pop(L, 1);

  if (lua_getmetatable(L, es_idx)) {
    sj_ev_push_key(L, SJ_EVK_INDEX);
    lua_rawget(L, -2);
    if (!lua_isnil(L, -1))
      goto done;
    lua_pop(L, 2);
  }

  sj_ev_push_key(L, SJ_EVK_NEWINDEX);
  lua_rawget(L, es_idx);
  if (!lua_isnil(L, -1))
    goto done;
  lua_pop(L, 1);

  sj_ev_push_key(L, SJ_EVK_EVENT_LISTENERS);
  lua_rawget(L, es_idx);
  if (!lua_isnil(L, -1))
    goto done;
  lua_pop(L, 1);

  sj_ev_push_key(L, SJ_EVK_SG);
  lua_rawget(L, es_idx);
  if (!lua_isnil(L, -1))
    goto done;
  lua_pop(L, 1);

  sj_ev_push_key(L, SJ_EVK_BRAIN);
  lua_rawget(L, es_idx);
  if (!lua_isnil(L, -1))
    goto done;
  lua_pop(L, 1);

  sj_ev_push_key(L, SJ_EVK_PUSH_EVENT);
  lua_rawget(L, es_idx);
  if (!sj_verify_fn_source(L, -1, "scripts/entityscript.lua", &g_ev_stock_push_ev_fn))
    goto done;
  lua_pop(L, 1);

  sj_ev_push_key(L, SJ_EVK_PUSH_EVENT_INT);
  lua_rawget(L, es_idx);
  if (!sj_verify_fn_source(L, -1, "scripts/entityscript.lua", &g_ev_stock_push_ev_int_fn))
    goto done;
  lua_pop(L, 1);

  g_ev_stock_es_mt = lua_topointer(L, es_idx);
  ok = 1;

  /* Opt 37 + Opt 43: Also verify StateGraphInstance:IsListeningForEvent &
     Brain:PushEvent are stock (strict.lua-safe rawget only). */
  if (g_opt_netvar_evfast_sg) {
    int sg_ok = 0, br_ok = 0;

    sj_ev_push_key(L, SJ_EVK_STATEGRAPH_INST);
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
      int sgi_idx = lua_gettop(L);
      const void *sg_mt = lua_topointer(L, sgi_idx);
      int sgi_clean = 1;
      sj_ev_push_key(L, SJ_EVK_INDEX);
      lua_rawget(L, sgi_idx);
      if (!lua_rawequal(L, -1, sgi_idx))
        sgi_clean = 0;
      lua_pop(L, 1);
      if (sgi_clean && lua_getmetatable(L, sgi_idx)) {
        sj_ev_push_key(L, SJ_EVK_INDEX);
        lua_rawget(L, -2);
        if (!lua_isnil(L, -1))
          sgi_clean = 0;
        lua_pop(L, 2);
      }
      if (sgi_clean) {
        sj_ev_push_key(L, SJ_EVK_PUSH_EVENT);
        lua_rawget(L, sgi_idx);
        if (!lua_isnil(L, -1))
          sgi_clean = 0;
        lua_pop(L, 1);
      }
      if (sgi_clean) {
        sj_ev_push_key(L, SJ_EVK_IS_LISTENING);
        lua_rawget(L, sgi_idx);
        if (sj_verify_fn_source(L, -1, "scripts/stategraph.lua", &g_ev_stock_sg_islist_fn)) {
          g_ev_stock_sg_mt = sg_mt;
          sg_ok = 1;
        }
        lua_pop(L, 1);
      }
    }
    lua_pop(L, 1);

    sj_ev_push_key(L, SJ_EVK_BRAIN_CLS);
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
      int br_idx = lua_gettop(L);
      const void *br_mt = lua_topointer(L, br_idx);
      int br_clean = 1;
      sj_ev_push_key(L, SJ_EVK_INDEX);
      lua_rawget(L, br_idx);
      if (!lua_rawequal(L, -1, br_idx))
        br_clean = 0;
      lua_pop(L, 1);
      if (br_clean && lua_getmetatable(L, br_idx)) {
        sj_ev_push_key(L, SJ_EVK_INDEX);
        lua_rawget(L, -2);
        if (!lua_isnil(L, -1))
          br_clean = 0;
        lua_pop(L, 2);
      }
      if (br_clean) {
        sj_ev_push_key(L, SJ_EVK_PUSH_EVENT);
        lua_rawget(L, br_idx);
        if (sj_verify_fn_source(L, -1, "scripts/brain.lua", &g_ev_stock_brain_push_fn)) {
          g_ev_stock_brain_mt = br_mt;
          br_ok = 1;
        }
        lua_pop(L, 1);
      }
    }
    lua_pop(L, 1);

    if (sg_ok && br_ok)
      sg_brain_ok = 1;
  }

done:
  if (!ok)
    g_ev_stock_es_mt = NULL;
  lua_settop(L, top);
  if (out_sg_brain_ok) *out_sg_brain_ok = sg_brain_ok;
  return ok;
}

/* Opt 37 + Opt 43: Pure rawget/getmetatable check (zero metamethod calls, zero
   allocations, cached luaL_ref keys) that filters dirty events on entities with
   .sg and/or .brain (including Class(Brain, ...) shallow-copy subclasses).
   Marks skip_mask[i] = 1 ONLY when guaranteed zero observable effect on
   event_listeners, sg:IsListeningForEvent, AND brain:PushEvent. */
static void sj_ev_filter_with_sg_brain_inst(lua_State *L, int inst_idx,
                                            int sg_brain_ok,
                                            const char ev_names[][96],
                                            size_t ev_count,
                                            uint8_t *skip_mask)
{
  int top = lua_gettop(L);
  int el_idx = 0;      /* inst.event_listeners table, or 0 if nil/absent */
  int cs_ev_idx = 0;   /* sg.currentstate.events table, or 0 if no sg */
  int sg_ev_idx = 0;   /* sg.sg.events table, or 0 if no sg */
  int br_ev_idx = 0;   /* brain.events table, or 0 if no brain */
  const GCtab *inst_t;
  size_t i;

  if (!sj_ev_keys_ensure(L) || !lua_checkstack(L, 10))
    return;
  inst_t = (const GCtab *)lua_topointer(L, inst_idx);
  if (!inst_t || !g_ev_stock_es_mt ||
      (const void *)tabref(inst_t->metatable) != g_ev_stock_es_mt)
    goto bail;

  /* 1. Validate inst.sg (if truthy). Handles StateGraphInstance AND Class(SGI). */
  sj_ev_push_key(L, SJ_EVK_SG);
  lua_rawget(L, inst_idx);
  if (lua_toboolean(L, -1)) {
    int sg_idx = lua_gettop(L);
    int raw_nil, raw_stock, mt_tbl = 0, mt_self = 0, mt_stock = 0;
    if (!sg_brain_ok || !lua_istable(L, sg_idx))
      goto bail;

    /* Ensure no per-instance override of PushEvent. */
    sj_ev_push_key(L, SJ_EVK_PUSH_EVENT);
    lua_rawget(L, sg_idx);
    if (!lua_isnil(L, -1)) goto bail;
    lua_pop(L, 1);

    /* Check raw sg.IsListeningForEvent == nil or == stock. */
    sj_ev_push_key(L, SJ_EVK_IS_LISTENING);
    lua_rawget(L, sg_idx);
    raw_nil = lua_isnil(L, -1);
    raw_stock = (!raw_nil && lua_topointer(L, -1) == g_ev_stock_sg_islist_fn);
    lua_pop(L, 1);

    if (!raw_stock) {
      if (!raw_nil || !lua_getmetatable(L, sg_idx))
        goto bail;
      mt_tbl = lua_istable(L, -1);
      if (mt_tbl) {
        if (lua_topointer(L, -1) == g_ev_stock_sg_mt) {
          mt_self = 1;
          mt_stock = 1;
        } else {
          int mt_idx = lua_gettop(L);
          sj_ev_push_key(L, SJ_EVK_INDEX);
          lua_rawget(L, mt_idx);
          mt_self = lua_rawequal(L, -1, mt_idx);
          lua_pop(L, 1);
          if (mt_self) {
            sj_ev_push_key(L, SJ_EVK_IS_LISTENING);
            lua_rawget(L, mt_idx);
            mt_stock = (lua_topointer(L, -1) == g_ev_stock_sg_islist_fn);
            lua_pop(L, 1);
          }
        }
      }
      lua_pop(L, 1); /* pop mt */
    }
    if (!sj_ev_verify_class_method_decide(raw_nil, raw_stock, mt_tbl, mt_self,
                                          mt_stock, 1))
      goto bail;

    /* Extract sg.currentstate.events (must be a plain table with no metatable). */
    sj_ev_push_key(L, SJ_EVK_CURRENTSTATE);
    lua_rawget(L, sg_idx);
    if (!lua_istable(L, -1)) goto bail;
    sj_ev_push_key(L, SJ_EVK_EVENTS);
    lua_rawget(L, -2);
    if (!lua_istable(L, -1)) goto bail;
    if (lua_getmetatable(L, -1)) goto bail;
    cs_ev_idx = lua_gettop(L);

    /* Extract sg.sg.events (must be a plain table with no metatable). */
    sj_ev_push_key(L, SJ_EVK_SG);
    lua_rawget(L, sg_idx);
    if (!lua_istable(L, -1)) goto bail;
    sj_ev_push_key(L, SJ_EVK_EVENTS);
    lua_rawget(L, -2);
    if (!lua_istable(L, -1)) goto bail;
    if (lua_getmetatable(L, -1)) goto bail;
    sg_ev_idx = lua_gettop(L);
  } else {
    lua_pop(L, 1);
  }

  /* 2. Validate inst.brain (if truthy).
     Opt 43 fix: Klei's Class(Brain, ctor) shallow-copies Brain's methods into
     SubBrain and sets SubBrain.__index = SubBrain (with getmetatable(SubBrain)
     pointing to the constructor wrapper, NOT Brain). Checking mt.__index == mt
     AND rawget(mt, "PushEvent") == g_ev_stock_brain_push_fn verifies Brain AND
     100% of unmodified Class(Brain, ...) subclasses in O(1)! */
  sj_ev_push_key(L, SJ_EVK_BRAIN);
  lua_rawget(L, inst_idx);
  if (lua_toboolean(L, -1)) {
    int br_idx = lua_gettop(L);
    int raw_nil, raw_stock, mt_tbl = 0, mt_self = 0, mt_stock = 0, ev_plain = 0;
    if (!sg_brain_ok || !lua_istable(L, br_idx))
      goto bail;

    sj_ev_push_key(L, SJ_EVK_PUSH_EVENT);
    lua_rawget(L, br_idx);
    raw_nil = lua_isnil(L, -1);
    raw_stock = (!raw_nil && lua_topointer(L, -1) == g_ev_stock_brain_push_fn);
    lua_pop(L, 1);

    if (!raw_stock) {
      if (!raw_nil || !lua_getmetatable(L, br_idx))
        goto bail;
      mt_tbl = lua_istable(L, -1);
      if (mt_tbl) {
        int mt_idx = lua_gettop(L);
        sj_ev_push_key(L, SJ_EVK_INDEX);
        lua_rawget(L, mt_idx);
        mt_self = lua_rawequal(L, -1, mt_idx);
        lua_pop(L, 1);
        if (mt_self) {
          sj_ev_push_key(L, SJ_EVK_PUSH_EVENT);
          lua_rawget(L, mt_idx);
          mt_stock = (lua_topointer(L, -1) == g_ev_stock_brain_push_fn);
          lua_pop(L, 1);
        }
      }
      lua_pop(L, 1); /* pop mt */
    }

    sj_ev_push_key(L, SJ_EVK_EVENTS);
    lua_rawget(L, br_idx);
    if (lua_istable(L, -1)) {
      if (!lua_getmetatable(L, -1)) {
        ev_plain = 1;
        br_ev_idx = lua_gettop(L);
      } else {
        lua_pop(L, 1);
      }
    }
    if (!sj_ev_verify_class_method_decide(raw_nil, raw_stock, mt_tbl, mt_self,
                                          mt_stock, ev_plain))
      goto bail;
  } else {
    lua_pop(L, 1);
  }

  /* 3. Extract inst.event_listeners (may be nil or plain table). */
  sj_ev_push_key(L, SJ_EVK_EVENT_LISTENERS);
  lua_rawget(L, inst_idx);
  if (lua_istable(L, -1)) {
    if (lua_getmetatable(L, -1)) goto bail;
    el_idx = lua_gettop(L);
  } else if (lua_isnil(L, -1) || !lua_toboolean(L, -1)) {
    lua_pop(L, 1);
    el_idx = 0;
  } else {
    goto bail;
  }

  /* 4. Per-event exact listener check across event_listeners, sg, and brain. */
  for (i = 0; i < ev_count; i++) {
    int has_l = 0, sg_l = 0, br_l = 0;
    size_t elen = strlen(ev_names[i]);
    if (L->top >= tvref(L->maxstack) || tvref(G(L)->jit_base) != NULL)
      goto bail;
    if (!starvejit_find_interned_str_pin(L, ev_names[i], elen)) {
      skip_mask[i] = 1;
      continue;
    }
    if (el_idx) {
      lua_pushvalue(L, -1);
      lua_rawget(L, el_idx);
      has_l = lua_toboolean(L, -1) ? 1 : 0;
      lua_pop(L, 1);
    }
    if (!has_l && cs_ev_idx) {
      lua_pushvalue(L, -1);
      lua_rawget(L, cs_ev_idx);
      if (!lua_isnil(L, -1)) sg_l = 1;
      lua_pop(L, 1);
    }
    if (!has_l && !sg_l && sg_ev_idx) {
      lua_pushvalue(L, -1);
      lua_rawget(L, sg_ev_idx);
      if (!lua_isnil(L, -1)) sg_l = 1;
      lua_pop(L, 1);
    }
    if (!has_l && !sg_l && br_ev_idx) {
      lua_pushvalue(L, -1);
      lua_rawget(L, br_ev_idx);
      if (lua_toboolean(L, -1)) br_l = 1;
      lua_pop(L, 1);
    }
    lua_pop(L, 1); /* pop event name string */

    if (sj_push_event_skip_decide_ex(1, 0, has_l, sg_l, br_l))
      skip_mask[i] = 1;
  }

bail:
  lua_settop(L, top);
}

static void sj_ev_filter_with_sg_brain(lua_State *L, int ents_idx, uint32_t guid,
                                       int sg_brain_ok,
                                       const char ev_names[][96],
                                       size_t ev_count,
                                       uint8_t *skip_mask)
{
  int top = lua_gettop(L);
  lua_rawgeti(L, ents_idx, (int)guid);
  if (lua_istable(L, -1)) {
    sj_ev_filter_with_sg_brain_inst(L, lua_gettop(L), sg_brain_ok,
                                    ev_names, ev_count, skip_mask);
  }
  lua_settop(L, top);
}
#endif

static void sj_ent_register_nv_hook(void *ent, uint32_t hash, void *nv)
{
  if (g_opt_netvar_fast_reg) {
    sj_ent_register_nv_fast(ent, hash, nv);
    return;
  }
  g_orig_ent_register_nv(ent, hash, nv);
  SjEntNetCache *c = sj_ent_cache_get(ent, 0);
  if (c) sj_ent_cache_on_register_nv(c);
}

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_EMWU_EV_CACHE_SIZE 64u
#define SJ_EMWU_EV_HT_SIZE    128u
#define SJ_EMWU_EV_HT_MASK    (SJ_EMWU_EV_HT_SIZE - 1u)

typedef struct SjEmwuEvCache {
  const char *cstr[SJ_EMWU_EV_CACHE_SIZE];
  uint32_t    len[SJ_EMWU_EV_CACHE_SIZE];
  const void *gstr[SJ_EMWU_EV_CACHE_SIZE];
  uint8_t     ht[SJ_EMWU_EV_HT_SIZE];
  uint32_t    cnt;
} SjEmwuEvCache;
#endif

static inline uint32_t sj_emwu_ev_hash(const char *s, uint32_t len)
{
  uint32_t h = len * 2654435761u;
  if (len > 0) {
    h ^= (uint32_t)(uint8_t)s[0] * 16777619u;
    h ^= (uint32_t)(uint8_t)s[len - 1u] * 2166136261u;
    h ^= (uint32_t)(uint8_t)s[len >> 1] * 40503u;
  }
  return (h ^ (h >> 16)) & SJ_EMWU_EV_HT_MASK;
}

SJ_OPT_API const void *sj_emwu_ev_cache_lookup(const SjEmwuEvCache *cache,
                                               const char *s, uint32_t len)
{
  uint32_t slot, probes;
  if (!cache || !s || cache->cnt == 0)
    return NULL;
  slot = sj_emwu_ev_hash(s, len);
  for (probes = 0; probes < SJ_EMWU_EV_HT_SIZE; probes++) {
    uint8_t v = cache->ht[slot];
    if (v == 0)
      return NULL;
    {
      uint32_t idx = (uint32_t)v - 1u;
      if (cache->len[idx] == len &&
          (cache->cstr[idx] == s || memcmp(cache->cstr[idx], s, len) == 0))
        return cache->gstr[idx];
    }
    slot = (slot + 1u) & SJ_EMWU_EV_HT_MASK;
  }
  return NULL;
}

SJ_OPT_API int sj_emwu_ev_cache_insert(SjEmwuEvCache *cache,
                                       const char *s, uint32_t len,
                                       const void *gstr)
{
  uint32_t idx, slot, probes;
  if (!cache || !s || !gstr || cache->cnt >= SJ_EMWU_EV_CACHE_SIZE)
    return 0;
  slot = sj_emwu_ev_hash(s, len);
  for (probes = 0; probes < SJ_EMWU_EV_HT_SIZE; probes++) {
    uint8_t v = cache->ht[slot];
    if (v == 0) {
      idx = cache->cnt++;
      cache->cstr[idx] = s;
      cache->len[idx] = len;
      cache->gstr[idx] = gstr;
      cache->ht[slot] = (uint8_t)(idx + 1u);
      return 1;
    }
    {
      uint32_t cur = (uint32_t)v - 1u;
      if (cache->len[cur] == len &&
          (cache->cstr[cur] == s || memcmp(cache->cstr[cur], s, len) == 0)) {
        cache->gstr[cur] = gstr;
        return 1;
      }
    }
    slot = (slot + 1u) & SJ_EMWU_EV_HT_MASK;
  }
  return 0;
}

SJ_OPT_API uint64_t sj_fastmod_u32_compute_inv(uint32_t d)
{
  if (d == 0)
    return 0;
  return (UINT64_MAX / (uint64_t)d) + 1ULL;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
uint32_t sj_fastmod_u32(uint32_t n, uint64_t inv, uint32_t d)
{
  return sj_guid_remainder(n, inv, d);
}
#endif

#define SJ_EV_BRAIN_MT_CACHE_SIZE 32u
#define SJ_EV_BRAIN_MT_CACHE_MASK (SJ_EV_BRAIN_MT_CACHE_SIZE - 1u)
#define SJ_EV_SG_NOLIST_CACHE_SIZE 32u
#define SJ_EV_SG_NOLIST_CACHE_MASK (SJ_EV_SG_NOLIST_CACHE_SIZE - 1u)
#define SJ_EV_GSTR_ABSENT ((const GCstr *)(uintptr_t)1)

typedef struct SjEvBatchCtx {
  const void *sim;
#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
  lua_State *L;
  const GCtab *ents_tab;
  uint32_t ents_hmod;
  uint64_t ents_inv;
  int ev_stack_ok;
#else
  void *L;
#endif
  int saved_top;
  int ents_idx;
  int stock_ok;
  int sg_brain_ok;
  int active;
  uint32_t release_gen;
#if defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
  const void *brain_mt_cache[SJ_EV_BRAIN_MT_CACHE_SIZE];
  uint8_t     brain_mt_state[SJ_EV_BRAIN_MT_CACHE_SIZE];
  const void *sg_nl_tab[SJ_EV_SG_NOLIST_CACHE_SIZE];
  const void *sg_nl_sev[SJ_EV_SG_NOLIST_CACHE_SIZE];
  /* Opt 72B-4: 16-slot direct-mapped const char* -> GCstr* pointer cache. */
  const char  *ev_ptr_k[16];
  const GCstr *ev_ptr_v[16];
#endif
  SjEmwuEvCache ev_cache;
} SjEvBatchCtx;

static void sj_ev_batch_release(SjEvBatchCtx *b)
{
#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
  if (b && b->active && b->L) {
    lua_settop(b->L, b->saved_top);
  }
#endif
  if (b) {
    if (b->active)
      b->release_gen++;
    b->sim = NULL;
    b->L = NULL;
#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
    b->ents_tab = NULL;
    b->ents_hmod = 0;
    b->ents_inv = 0;
    b->ev_stack_ok = 0;
#endif
    b->saved_top = 0;
    b->ents_idx = 0;
    b->stock_ok = 0;
    b->sg_brain_ok = 0;
    b->active = 0;
#if defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
    memset(b->brain_mt_cache, 0, sizeof(b->brain_mt_cache));
    memset(b->brain_mt_state, 0, sizeof(b->brain_mt_state));
    memset(b->sg_nl_tab, 0, sizeof(b->sg_nl_tab));
    memset(b->sg_nl_sev, 0, sizeof(b->sg_nl_sev));
    memset(b->ev_ptr_k, 0, sizeof(b->ev_ptr_k));
    memset(b->ev_ptr_v, 0, sizeof(b->ev_ptr_v));
#endif
    memset(b->ev_cache.ht, 0, sizeof(b->ev_cache.ht));
    b->ev_cache.cnt = 0;
  }
}

#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
static int sj_ev_batch_ensure(SjEvBatchCtx *b, const void *sim)
{
  const uint8_t *sb;
  lua_State *L;
  const GCtab *ents_t;
  int sg_br_ok = 0;
  if (!b || !sim || !g_opt_event_wake_skip)
    return 0;
  if (b->active) {
    if (b->sim == sim)
      return b->stock_ok;
    sj_ev_batch_release(b);
  }
  sb = (const uint8_t *)sim;
  L = *(lua_State *const *)(sb + 0xd8);
  if (!L)
    return 0;
  if (!sj_verify_stock_push_event(L, sb, &sg_br_ok) || !g_ev_stock_es_mt ||
      !g_ev_keys_ready || !lua_checkstack(L, 4)) {
    b->sim = sim;
    b->L = NULL;
    b->ents_tab = NULL;
    b->ev_stack_ok = 0;
    b->stock_ok = 0;
    b->sg_brain_ok = 0;
    b->active = 1;
    return 0;
  }
  b->saved_top = lua_gettop(L);
  sj_ev_push_key(L, SJ_EVK_ENTS);
  lua_rawget(L, LUA_GLOBALSINDEX);
  ents_t = lua_istable(L, -1) ? (const GCtab *)lua_topointer(L, -1) : NULL;
  if (!ents_t || tabref(ents_t->metatable) != NULL) {
    lua_settop(L, b->saved_top);
    b->sim = sim;
    b->L = NULL;
    b->ents_tab = NULL;
    b->ev_stack_ok = 0;
    b->stock_ok = 0;
    b->sg_brain_ok = 0;
    b->active = 1;
    return 0;
  }
  b->sim = sim;
  b->L = L;
  b->ents_idx = lua_gettop(L);
  b->ents_tab = ents_t;
  b->ents_hmod = ents_t->hmask | 1u;
  b->ents_inv = sj_fastmod_u32_compute_inv(b->ents_hmod);
  b->ev_stack_ok = lua_checkstack(L, (int)SJ_EMWU_EV_CACHE_SIZE + 8) ? 1 : 0;
#if defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
  memset(b->ev_ptr_k, 0, sizeof(b->ev_ptr_k));
  memset(b->ev_ptr_v, 0, sizeof(b->ev_ptr_v));
#endif
  memset(b->ev_cache.ht, 0, sizeof(b->ev_cache.ht));
  b->ev_cache.cnt = 0;
  b->stock_ok = 1;
  b->sg_brain_ok = sg_br_ok;
  b->active = 1;
  return 1;
}

static inline void sj_lj_tab_prefetch_u32_fastmod(const GCtab *t, uint32_t k,
                                                  uint64_t inv, uint32_t hmod)
{
  if (!t) return;
  if (inarray(t, k)) {
    __builtin_prefetch(arrayslot(t, k), 0, 1);
  } else {
    TValue key;
    key.n = (lua_Number)k;
    __builtin_prefetch(sj_guid_hash(t, &key, inv, hmod), 0, 1);
  }
}

static inline const GCstr *sj_emwu_resolve_ev_gstr(SjEvBatchCtx *b,
                                                   const char *ep, uint32_t elen)
{
  const GCstr *sev;
  if (LJ_UNLIKELY(!ep && elen > 0u))
    return NULL;
  sev = (const GCstr *)sj_emwu_ev_cache_lookup(&b->ev_cache, ep, elen);
  if (sev)
    return sev;
  if (b->ev_stack_ok && b->ev_cache.cnt < SJ_EMWU_EV_CACHE_SIZE) {
    lua_State *L = b->L;
    if (LJ_UNLIKELY(!L || L->top >= tvref(L->maxstack) ||
                    tvref(G(L)->jit_base) != NULL))
      return NULL;
    sev = (const GCstr *)starvejit_find_interned_str_pin(L, ep, (size_t)elen);
    if (!sev)
      sev = SJ_EV_GSTR_ABSENT;
    (void)sj_emwu_ev_cache_insert(&b->ev_cache, ep, elen, sev);
    return sev;
  }
  return NULL;
}

/* Opt 72B-4: 1-cycle pointer-keyed event GCstr lookup backed by ev_cache. */
static inline const GCstr *sj_emwu_resolve_ev_ptr_r29(SjEvBatchCtx *b,
                                                      const char *ep,
                                                      uint32_t elen)
{
  if (g_opt_empu_flush_r29 && ep) {
    uint32_t h = (uint32_t)((((uintptr_t)ep >> 4) ^ ((uintptr_t)ep >> 10)) & 15u);
    if (b->ev_ptr_k[h] == ep && b->ev_ptr_v[h] != NULL)
      return b->ev_ptr_v[h];
    {
      const GCstr *gs = sj_emwu_resolve_ev_gstr(b, ep, elen);
      if (gs) {
        b->ev_ptr_k[h] = ep;
        b->ev_ptr_v[h] = gs;
      }
      return gs;
    }
  }
  return sj_emwu_resolve_ev_gstr(b, ep, elen);
}

/* Opt 59A + 59D-4: Zero-interning direct GCtab* dirty-event filter on an
   already-resolved inst GCtab* (with cached (cs,sev) / (sgdef,sev) no-listen
   table and bloom-filtered negative probes). */
static int sj_emwu_filter_inst_gctab_fast(SjEvBatchCtx *b, const GCtab *inst,
                                          int sg_brain_ok,
                                          const char *const *ev_ptrs,
                                          const uint32_t *ev_lens,
                                          size_t ev_count,
                                          uint8_t *skip_mask)
{
  const GCtab *el = NULL, *cs_ev = NULL, *sg_ev = NULL, *br_ev = NULL;
  const GCtab *cs_tab = NULL, *sgdef_tab = NULL;
  cTValue *tv;
  const GCstr *s_pe     = g_ev_key_gstrs[SJ_EVK_PUSH_EVENT];
  const GCstr *s_pe_int = g_ev_key_gstrs[SJ_EVK_PUSH_EVENT_INT];
  const GCstr *s_sg     = g_ev_key_gstrs[SJ_EVK_SG];
  const GCstr *s_ev     = g_ev_key_gstrs[SJ_EVK_EVENTS];
  const GCstr *s_br     = g_ev_key_gstrs[SJ_EVK_BRAIN];
  const GCstr *s_el     = g_ev_key_gstrs[SJ_EVK_EVENT_LISTENERS];
  const GCstr *s_idx    = g_ev_key_gstrs[SJ_EVK_INDEX];
  size_t i;

  if (!inst || !s_pe || !s_pe_int || !s_sg || !s_ev || !s_br || !s_el || !s_idx)
    return -1;
  if (!g_ev_stock_es_mt ||
      (const void *)tabref(inst->metatable) != g_ev_stock_es_mt)
    return 0;

  tv = sj_lj_tab_getstr_fast(inst, s_pe);
  if (tv && !tvisnil(tv))
    return 0;

  tv = sj_lj_tab_getstr_fast(inst, s_pe_int);
  if (tv && !tvisnil(tv))
    return 0;

  /* 1. Validate inst.sg if truthy. */
  tv = sj_lj_tab_getstr_fast(inst, s_sg);
  if (tv && tvistruecond(tv)) {
    const GCtab *sg;
    const GCstr *s_islist = g_ev_key_gstrs[SJ_EVK_IS_LISTENING];
    const GCstr *s_cs     = g_ev_key_gstrs[SJ_EVK_CURRENTSTATE];
    cTValue *v;
    int raw_nil, raw_stock;
    if (!sg_brain_ok || !tvistab(tv) || !s_islist || !s_cs)
      return 0;
    sg = tabV(tv);
    v = sj_lj_tab_getstr_fast(sg, s_pe);
    if (v && !tvisnil(v))
      return 0;
    v = sj_lj_tab_getstr_fast(sg, s_islist);
    raw_nil = (!v || tvisnil(v));
    raw_stock = (!raw_nil && g_ev_stock_sg_islist_fn != NULL && tvisfunc(v) &&
                 (const void *)funcV(v) == g_ev_stock_sg_islist_fn);
    if (!raw_stock) {
      const GCtab *mt;
      if (!raw_nil)
        return 0;
      mt = tabref(sg->metatable);
      if (!mt)
        return 0;
      if (g_ev_stock_sg_mt == NULL || (const void *)mt != g_ev_stock_sg_mt) {
        cTValue *idx_tv = sj_lj_tab_getstr_fast(mt, s_idx);
        cTValue *fn_tv;
        if (!idx_tv || !tvistab(idx_tv) || tabV(idx_tv) != mt)
          return 0;
        fn_tv = sj_lj_tab_getstr_fast(mt, s_islist);
        if (!fn_tv || !tvisfunc(fn_tv) || g_ev_stock_sg_islist_fn == NULL ||
            (const void *)funcV(fn_tv) != g_ev_stock_sg_islist_fn)
          return 0;
      }
    }
    v = sj_lj_tab_getstr_fast(sg, s_cs);
    if (!v || !tvistab(v))
      return 0;
    cs_tab = tabV(v);

    v = sj_lj_tab_getstr_fast(sg, s_sg);
    if (!v || !tvistab(v))
      return 0;
    sgdef_tab = tabV(v);
  }

  /* 2. Validate inst.brain if truthy. */
  tv = sj_lj_tab_getstr_fast(inst, s_br);
  if (tv && tvistruecond(tv)) {
    const GCtab *br;
    cTValue *v;
    int raw_nil, raw_stock;
    if (!sg_brain_ok || !tvistab(tv))
      return 0;
    br = tabV(tv);
    v = sj_lj_tab_getstr_fast(br, s_pe);
    raw_nil = (!v || tvisnil(v));
    raw_stock = (!raw_nil && g_ev_stock_brain_push_fn != NULL && tvisfunc(v) &&
                 (const void *)funcV(v) == g_ev_stock_brain_push_fn);
    if (!raw_stock) {
      const GCtab *mt;
      uint8_t st = 0u;
      uint32_t slot = 0u;
      if (!raw_nil)
        return 0;
      mt = tabref(br->metatable);
      if (!mt)
        return 0;
      slot = (uint32_t)((((uintptr_t)mt >> 4) ^ ((uintptr_t)mt >> 12)) &
                        SJ_EV_BRAIN_MT_CACHE_MASK);
      if (b->brain_mt_cache[slot] == (const void *)mt &&
          b->brain_mt_state[slot] != 0u)
        st = b->brain_mt_state[slot];
      if (st == 0u) {
        cTValue *idx_tv = sj_lj_tab_getstr_fast(mt, s_idx);
        cTValue *fn_tv = NULL;
        int ok = 0;
        if (idx_tv && tvistab(idx_tv) && tabV(idx_tv) == mt) {
          fn_tv = sj_lj_tab_getstr_fast(mt, s_pe);
          if (fn_tv && tvisfunc(fn_tv) && g_ev_stock_brain_push_fn != NULL &&
              (const void *)funcV(fn_tv) == g_ev_stock_brain_push_fn)
            ok = 1;
        }
        st = ok ? 1u : 2u;
        b->brain_mt_cache[slot] = (const void *)mt;
        b->brain_mt_state[slot] = st;
      }
      if (st != 1u)
        return 0;
    }
    v = sj_lj_tab_getstr_fast(br, s_ev);
    if (!v || !tvistab(v) || tabref(tabV(v)->metatable) != NULL)
      return 0;
    br_ev = tabV(v);
  }

  /* 3. Extract inst.event_listeners (nil/false or plain table). */
  tv = sj_lj_tab_getstr_fast(inst, s_el);
  if (tv && tvistruecond(tv)) {
    if (!tvistab(tv) || tabref(tabV(tv)->metatable) != NULL)
      return 0;
    el = tabV(tv);
  }

  if (ev_count == 0) {
    if (cs_tab || sgdef_tab || br_ev)
      return 0;
    if (el != NULL && !sj_lj_tab_is_empty_fast(el))
      return 0;
    return 1;
  }

  /* 4. Per-event exact listener check with batch-cached (cs_tab, sev) & (sgdef_tab, sev)
     no-listen hits (all mobs sharing SGpig/SGspider/idle skip repeated probes!). */
  for (i = 0; i < ev_count; i++) {
    const char *ep = ev_ptrs[i];
    uint32_t elen;
    const GCstr *sev;
    cTValue *v;
    if (!ep) {
      skip_mask[i] = 0;
      continue;
    }
    elen = ev_lens ? ev_lens[i] : (uint32_t)strlen(ep);
    sev = sj_emwu_resolve_ev_ptr_r29(b, ep, elen);
    if (!sev)
      return -1;
    if (sev == SJ_EV_GSTR_ABSENT) {
      if (cs_tab && !cs_ev) {
        cTValue *evv = sj_lj_tab_getstr_fast(cs_tab, s_ev);
        if (!evv || !tvistab(evv) || tabref(tabV(evv)->metatable) != NULL)
          return 0;
        cs_ev = tabV(evv);
      }
      if (sgdef_tab && !sg_ev) {
        cTValue *evv = sj_lj_tab_getstr_fast(sgdef_tab, s_ev);
        if (!evv || !tvistab(evv) || tabref(tabV(evv)->metatable) != NULL)
          return 0;
        sg_ev = tabV(evv);
      }
      skip_mask[i] = 1;
      continue;
    }
    if (el && (v = sj_lj_tab_getstr_fast(el, sev)) != NULL && tvistruecond(v))
      continue;
    if (cs_tab) {
      uint32_t h = (uint32_t)((((uintptr_t)cs_tab >> 4) ^ ((uintptr_t)sev >> 3)) &
                              SJ_EV_SG_NOLIST_CACHE_MASK);
      if (b->sg_nl_tab[h] != (const void *)cs_tab || b->sg_nl_sev[h] != (const void *)sev) {
        if (!cs_ev) {
          cTValue *evv = sj_lj_tab_getstr_fast(cs_tab, s_ev);
          if (!evv || !tvistab(evv) || tabref(tabV(evv)->metatable) != NULL)
            return 0;
          cs_ev = tabV(evv);
        }
        v = sj_lj_tab_getstr_fast(cs_ev, sev);
        if (v && !tvisnil(v))
          continue;
        b->sg_nl_tab[h] = (const void *)cs_tab;
        b->sg_nl_sev[h] = (const void *)sev;
      }
    }
    if (sgdef_tab) {
      uint32_t h = (uint32_t)((((uintptr_t)sgdef_tab >> 4) ^ ((uintptr_t)sev >> 3)) &
                              SJ_EV_SG_NOLIST_CACHE_MASK);
      if (b->sg_nl_tab[h] != (const void *)sgdef_tab || b->sg_nl_sev[h] != (const void *)sev) {
        if (!sg_ev) {
          cTValue *evv = sj_lj_tab_getstr_fast(sgdef_tab, s_ev);
          if (!evv || !tvistab(evv) || tabref(tabV(evv)->metatable) != NULL)
            return 0;
          sg_ev = tabV(evv);
        }
        v = sj_lj_tab_getstr_fast(sg_ev, sev);
        if (v && !tvisnil(v))
          continue;
        b->sg_nl_tab[h] = (const void *)sgdef_tab;
        b->sg_nl_sev[h] = (const void *)sev;
      }
    }
    if (br_ev && (v = sj_lj_tab_getstr_fast(br_ev, sev)) != NULL && tvistruecond(v))
      continue;
    skip_mask[i] = 1;
  }
  return 1;
}

/* Opt 59E: Direct filter using pre-extracted (sg, br, el) from Pass 1.5 so inst
   is never re-probed and sg/br/el + their node arrays are already hot in L1/L2! */
static int sj_emwu_filter_preextracted_fast(SjEvBatchCtx *b,
                                            const GCtab *sg,
                                            const GCtab *br,
                                            const GCtab *el,
                                            int sg_brain_ok,
                                            const char *const *ev_ptrs,
                                            const uint32_t *ev_lens,
                                            size_t ev_count,
                                            uint8_t *skip_mask)
{
  const GCtab *cs_ev = NULL, *sg_ev = NULL, *br_ev = NULL;
  const GCtab *cs_tab = NULL, *sgdef_tab = NULL;
  const GCstr *s_pe  = g_ev_key_gstrs[SJ_EVK_PUSH_EVENT];
  const GCstr *s_ev  = g_ev_key_gstrs[SJ_EVK_EVENTS];
  const GCstr *s_idx = g_ev_key_gstrs[SJ_EVK_INDEX];
  size_t i;

  if (!s_pe || !s_ev || !s_idx)
    return -1;

  if (sg) {
    const GCstr *s_islist = g_ev_key_gstrs[SJ_EVK_IS_LISTENING];
    const GCstr *s_cs     = g_ev_key_gstrs[SJ_EVK_CURRENTSTATE];
    const GCstr *s_sg     = g_ev_key_gstrs[SJ_EVK_SG];
    cTValue *v;
    int raw_nil, raw_stock;
    if (!sg_brain_ok || !s_islist || !s_cs || !s_sg)
      return 0;
    v = sj_lj_tab_getstr_fast(sg, s_pe);
    if (v && !tvisnil(v))
      return 0;
    v = sj_lj_tab_getstr_fast(sg, s_islist);
    raw_nil = (!v || tvisnil(v));
    raw_stock = (!raw_nil && g_ev_stock_sg_islist_fn != NULL && tvisfunc(v) &&
                 (const void *)funcV(v) == g_ev_stock_sg_islist_fn);
    if (!raw_stock) {
      const GCtab *mt;
      if (!raw_nil)
        return 0;
      mt = tabref(sg->metatable);
      if (!mt)
        return 0;
      if (g_ev_stock_sg_mt == NULL || (const void *)mt != g_ev_stock_sg_mt) {
        cTValue *idx_tv = sj_lj_tab_getstr_fast(mt, s_idx);
        cTValue *fn_tv;
        if (!idx_tv || !tvistab(idx_tv) || tabV(idx_tv) != mt)
          return 0;
        fn_tv = sj_lj_tab_getstr_fast(mt, s_islist);
        if (!fn_tv || !tvisfunc(fn_tv) || g_ev_stock_sg_islist_fn == NULL ||
            (const void *)funcV(fn_tv) != g_ev_stock_sg_islist_fn)
          return 0;
      }
    }
    v = sj_lj_tab_getstr_fast(sg, s_cs);
    if (!v || !tvistab(v))
      return 0;
    cs_tab = tabV(v);
    v = sj_lj_tab_getstr_fast(sg, s_sg);
    if (!v || !tvistab(v))
      return 0;
    sgdef_tab = tabV(v);
  }

  if (br) {
    cTValue *v;
    int raw_nil, raw_stock;
    if (!sg_brain_ok)
      return 0;
    v = sj_lj_tab_getstr_fast(br, s_pe);
    raw_nil = (!v || tvisnil(v));
    raw_stock = (!raw_nil && g_ev_stock_brain_push_fn != NULL && tvisfunc(v) &&
                 (const void *)funcV(v) == g_ev_stock_brain_push_fn);
    if (!raw_stock) {
      const GCtab *mt;
      uint8_t st = 0u;
      uint32_t slot = 0u;
      if (!raw_nil)
        return 0;
      mt = tabref(br->metatable);
      if (!mt)
        return 0;
      slot = (uint32_t)((((uintptr_t)mt >> 4) ^ ((uintptr_t)mt >> 12)) &
                        SJ_EV_BRAIN_MT_CACHE_MASK);
      if (b->brain_mt_cache[slot] == (const void *)mt &&
          b->brain_mt_state[slot] != 0u)
        st = b->brain_mt_state[slot];
      if (st == 0u) {
        cTValue *idx_tv = sj_lj_tab_getstr_fast(mt, s_idx);
        cTValue *fn_tv = NULL;
        int ok = 0;
        if (idx_tv && tvistab(idx_tv) && tabV(idx_tv) == mt) {
          fn_tv = sj_lj_tab_getstr_fast(mt, s_pe);
          if (fn_tv && tvisfunc(fn_tv) && g_ev_stock_brain_push_fn != NULL &&
              (const void *)funcV(fn_tv) == g_ev_stock_brain_push_fn)
            ok = 1;
        }
        st = ok ? 1u : 2u;
        b->brain_mt_cache[slot] = (const void *)mt;
        b->brain_mt_state[slot] = st;
      }
      if (st != 1u)
        return 0;
    }
    v = sj_lj_tab_getstr_fast(br, s_ev);
    if (!v || !tvistab(v) || tabref(tabV(v)->metatable) != NULL)
      return 0;
    br_ev = tabV(v);
  }

  for (i = 0; i < ev_count; i++) {
    const char *ep = ev_ptrs[i];
    uint32_t elen;
    const GCstr *sev;
    cTValue *v;
    if (!ep) {
      skip_mask[i] = 0;
      continue;
    }
    elen = ev_lens ? ev_lens[i] : (uint32_t)strlen(ep);
    sev = sj_emwu_resolve_ev_ptr_r29(b, ep, elen);
    if (!sev)
      return -1;
    if (sev == SJ_EV_GSTR_ABSENT) {
      if (cs_tab && !cs_ev) {
        cTValue *evv = sj_lj_tab_getstr_fast(cs_tab, s_ev);
        if (!evv || !tvistab(evv) || tabref(tabV(evv)->metatable) != NULL)
          return 0;
        cs_ev = tabV(evv);
      }
      if (sgdef_tab && !sg_ev) {
        cTValue *evv = sj_lj_tab_getstr_fast(sgdef_tab, s_ev);
        if (!evv || !tvistab(evv) || tabref(tabV(evv)->metatable) != NULL)
          return 0;
        sg_ev = tabV(evv);
      }
      skip_mask[i] = 1;
      continue;
    }
    if (el && (v = sj_lj_tab_getstr_fast(el, sev)) != NULL && tvistruecond(v))
      continue;
    if (cs_tab) {
      uint32_t h = (uint32_t)((((uintptr_t)cs_tab >> 4) ^ ((uintptr_t)sev >> 3)) &
                              SJ_EV_SG_NOLIST_CACHE_MASK);
      if (b->sg_nl_tab[h] != (const void *)cs_tab || b->sg_nl_sev[h] != (const void *)sev) {
        if (!cs_ev) {
          cTValue *evv = sj_lj_tab_getstr_fast(cs_tab, s_ev);
          if (!evv || !tvistab(evv) || tabref(tabV(evv)->metatable) != NULL)
            return 0;
          cs_ev = tabV(evv);
        }
        v = sj_lj_tab_getstr_fast(cs_ev, sev);
        if (v && !tvisnil(v))
          continue;
        b->sg_nl_tab[h] = (const void *)cs_tab;
        b->sg_nl_sev[h] = (const void *)sev;
      }
    }
    if (sgdef_tab) {
      uint32_t h = (uint32_t)((((uintptr_t)sgdef_tab >> 4) ^ ((uintptr_t)sev >> 3)) &
                              SJ_EV_SG_NOLIST_CACHE_MASK);
      if (b->sg_nl_tab[h] != (const void *)sgdef_tab || b->sg_nl_sev[h] != (const void *)sev) {
        if (!sg_ev) {
          cTValue *evv = sj_lj_tab_getstr_fast(sgdef_tab, s_ev);
          if (!evv || !tvistab(evv) || tabref(tabV(evv)->metatable) != NULL)
            return 0;
          sg_ev = tabV(evv);
        }
        v = sj_lj_tab_getstr_fast(sg_ev, sev);
        if (v && !tvisnil(v))
          continue;
        b->sg_nl_tab[h] = (const void *)sgdef_tab;
        b->sg_nl_sev[h] = (const void *)sev;
      }
    }
    if (br_ev && (v = sj_lj_tab_getstr_fast(br_ev, sev)) != NULL && tvistruecond(v))
      continue;
    skip_mask[i] = 1;
  }
  return 1;
}

static int sj_emwu_filter_gctab_fast(SjEvBatchCtx *b, uint32_t guid,
                                     int sg_brain_ok,
                                     const char *const *ev_ptrs,
                                     const uint32_t *ev_lens,
                                     size_t ev_count,
                                     uint8_t *skip_mask)
{
  const GCtab *ents_tab = b->ents_tab;
  cTValue *inst_tv;
  if (!ents_tab)
    return -1;
  inst_tv = sj_lj_tab_getu32_fastmod(ents_tab, guid, b->ents_inv, b->ents_hmod);
  if (!inst_tv || !tvistab(inst_tv))
    return -1;
  return sj_emwu_filter_inst_gctab_fast(b, tabV(inst_tv), sg_brain_ok,
                                        ev_ptrs, ev_lens, ev_count, skip_mask);
}
#endif

static void sj_ent_clear_all_event_bits_direct(uint8_t *e, SjEntNetCache *c,
                                               uint64_t node_count)
{
  if (c && !c->ev_dirty_overflow && c->ev_dirty_cnt > 0 && c->ev_dirty_list) {
    uint8_t i;
    for (i = 0; i < c->ev_dirty_cnt; i++) {
      uint8_t *nv = c->ev_dirty_list[i];
      if (nv) nv[0x08] &= (uint8_t)~0x01u;
    }
    sj_ent_cache_clear_ev_dirty(c);
    if (!c->layout_dirty) {
      uint32_t nw = c->mask_words;
      if (nw > SJ_NV_MASK_WORDS) nw = SJ_NV_MASK_WORDS;
      memset(c->event_mask, 0, nw * sizeof(uint64_t));
    }
    return;
  }
  if (c && !c->ev_dirty_overflow && !c->layout_dirty && !c->has_unknown_dirty &&
      c->count == (uint16_t)node_count && c->vars) {
    uint32_t w, nw = c->mask_words;
    if (nw > SJ_NV_MASK_WORDS) nw = SJ_NV_MASK_WORDS;
    for (w = 0; w < nw; w++) {
      uint64_t bits = c->event_mask[w];
      if (!bits) continue;
      c->event_mask[w] = 0;
      while (bits != 0) {
        uint32_t b = (uint32_t)__builtin_ctzll(bits);
        bits &= bits - 1;
        c->vars[(w << 6) + b][0x08] &= (uint8_t)~0x01u;
      }
    }
    sj_ent_cache_clear_ev_dirty(c);
    return;
  }
  /* Walk RB-tree directly without allocating or rebuilding SjEntNetCache. */
  {
    const SjRbNode *header = (const SjRbNode *)(e + 0x180);
    const SjRbNode *node = *(const SjRbNode *const *)(e + 0x190);
    uint64_t visited = 0;
    while (node && node != header && visited < node_count) {
      uint8_t *nv = node->val;
      if (nv && (nv[0x08] & 0x01u))
        nv[0x08] &= (uint8_t)~0x01u;
      node = sj_rb_next(node);
      visited++;
    }
    if (c) {
      sj_ent_cache_clear_ev_dirty(c);
      memset(c->event_mask, 0, sizeof(c->event_mask));
    }
  }
}

