/* =========================================================================
** Opt 7: GetEntityByGUID Fast Profiler-Free Interpolation Search
** ========================================================================= */

SJ_OPT_API void *sj_search_entity_vec(uint8_t *const *begin,
                                      uint8_t *const *end, uint32_t guid)
{
  size_t lo, hi;
  uint32_t lo_g, hi_g;
  int interp_steps;

  if (begin >= end) return NULL;
  lo = 0;
  hi = (size_t)(end - begin) - 1;
  lo_g = *(const uint32_t *)(begin[lo] + 0x8);
  if (guid <= lo_g) return (guid == lo_g) ? (void *)begin[lo] : NULL;
  if (lo == hi) return NULL;
  hi_g = *(const uint32_t *)(begin[hi] + 0x8);
  if (guid >= hi_g) return (guid == hi_g) ? (void *)begin[hi] : NULL;

  /* Safeguarded interpolation search: 1-2 probes for dense/monotonic GUIDs,
     strictly O(log N) worst case via binary midpoint fallback. */
  interp_steps = 3;
  while (lo + 1 < hi) {
    size_t mid;
    if (interp_steps > 0 && hi_g > lo_g && (hi - lo) > 8) {
      uint64_t span = (uint64_t)(hi - lo);
      uint64_t off = ((uint64_t)(guid - lo_g) * span) / (uint64_t)(hi_g - lo_g);
      mid = lo + (size_t)off;
      if (mid <= lo) mid = lo + 1;
      else if (mid >= hi) mid = hi - 1;
      interp_steps--;
    } else {
      mid = lo + ((hi - lo) >> 1);
    }
    uint8_t *ent = begin[mid];
    uint32_t g = *(const uint32_t *)(ent + 0x8);
    if (g == guid) return (void *)ent;
    if (g < guid) {
      lo = mid;
      lo_g = g;
    } else {
      hi = mid;
      hi_g = g;
    }
  }
  return NULL;
}

/* Opt 39A: Main-thread lock-free slab allocator + 1-entry GUID MRU cache. */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_SLAB_MAX_CHUNKS 64u

typedef struct SjSlabChunk {
  uintptr_t base;
  uintptr_t end;
} SjSlabChunk;

typedef struct SjSlabPool {
  size_t elem_size;
  size_t chunk_elems;
  void *freelist;
  uint8_t *bump;
  uint8_t *bump_end;
  uintptr_t min_addr;
  uintptr_t max_addr;
  uint32_t nchunks;
  SjSlabChunk chunks[SJ_SLAB_MAX_CHUNKS];
} SjSlabPool;
#endif

SJ_OPT_API void sj_slab_init(SjSlabPool *p, size_t elem_size, size_t chunk_elems)
{
  if (!p) return;
  memset(p, 0, sizeof(*p));
  if (elem_size < sizeof(void *))
    elem_size = sizeof(void *);
  elem_size = (elem_size + 7u) & ~(size_t)7u;
  if (chunk_elems == 0)
    chunk_elems = 1024u;
  p->elem_size = elem_size;
  p->chunk_elems = chunk_elems;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API void sj_slab_free_all(SjSlabPool *p)
{
  uint32_t i;
  if (!p) return;
  for (i = 0; i < p->nchunks; i++) {
    free((void *)p->chunks[i].base);
  }
  p->freelist = NULL;
  p->bump = NULL;
  p->bump_end = NULL;
  p->min_addr = 0;
  p->max_addr = 0;
  p->nchunks = 0;
}
#endif

SJ_OPT_API void *sj_slab_alloc(SjSlabPool *p)
{
  void *slot;
  if (!p || p->elem_size == 0)
    return NULL;
  slot = p->freelist;
  if (slot) {
    p->freelist = *(void **)slot;
    return slot;
  }
  if (p->bump < p->bump_end) {
    uint8_t *r = p->bump;
    p->bump += p->elem_size;
    return (void *)r;
  }
  if (p->nchunks >= SJ_SLAB_MAX_CHUNKS)
    return NULL;
  {
    size_t bytes = p->elem_size * p->chunk_elems;
    uint8_t *mem = (uint8_t *)malloc(bytes);
    uintptr_t b, e;
    if (!mem)
      return NULL;
    b = (uintptr_t)mem;
    e = b + bytes;
    p->chunks[p->nchunks].base = b;
    p->chunks[p->nchunks].end = e;
    p->nchunks++;
    if (p->min_addr == 0 || b < p->min_addr) p->min_addr = b;
    if (e > p->max_addr) p->max_addr = e;
    p->bump = mem + p->elem_size;
    p->bump_end = mem + bytes;
    return (void *)mem;
  }
}

SJ_OPT_API int sj_slab_owns(const SjSlabPool *p, const void *ptr)
{
  uintptr_t a;
  uint32_t i;
  if (!p || !ptr || p->nchunks == 0)
    return 0;
  a = (uintptr_t)ptr;
  if (a < p->min_addr || a >= p->max_addr)
    return 0;
  for (i = 0; i < p->nchunks; i++) {
    if (a >= p->chunks[i].base && a < p->chunks[i].end)
      return 1;
  }
  return 0;
}

SJ_OPT_API int sj_slab_free(SjSlabPool *p, void *ptr)
{
  if (!sj_slab_owns(p, ptr))
    return 0;
  *(void **)ptr = p->freelist;
  p->freelist = ptr;
  return 1;
}

/* Opt 70B-2: SpatialHash 48B RB-node slab (em+0x1b0) with safe mixed-owner free. */
static SjSlabPool g_slab_sh_rbnode;

static void *sj_sh_rbnode_alloc(void)
{
  return sj_slab_alloc(&g_slab_sh_rbnode);
}

static void sj_sh_rbnode_free(void *p)
{
  typedef void (*op_del_fn)(void *ptr);
  if (!p)
    return;
  if (g_slab_sh_rbnode_active && sj_slab_free(&g_slab_sh_rbnode, p))
    return;
  ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(p);
}

/* Opt 71D: 64B slab libstdc++ __cxx11::basic_string long-mode writer & safe freer.
   Writes {_M_p = buf, _M_string_length = evlen, _M_allocated_capacity = 63} directly
   for 15 < evlen <= 63, avoiding operator new + _M_replace on Spawn! */
SJ_OPT_API int sj_nv_evstr_write_long_r28(uint8_t *nv, SjSlabPool *slab,
                                          const char *ev, size_t evlen)
{
  char *buf;
  if (!nv || !slab || !ev || evlen <= 15u || evlen > 63u)
    return 0;
  buf = (char *)sj_slab_alloc(slab);
  if (!buf)
    return 0;
  memcpy(buf, ev, evlen + 1u);
  *(char **)(nv + 0x10)    = buf;
  *(uint64_t *)(nv + 0x18) = (uint64_t)evlen;
  *(uint64_t *)(nv + 0x20) = 63ULL;
  return 1;
}

SJ_OPT_API int sj_nv_evstr_free_if_slab_r28(uint8_t *nv, SjSlabPool *slab)
{
  uint8_t *evp;
  if (!nv || !slab)
    return 0;
  evp = *(uint8_t **)(nv + 0x10);
  if (!evp || evp == nv + 0x20)
    return 0;
  if (sj_slab_free(slab, evp)) {
    /* Restore valid empty SSO state so any subsequent stock dtor skips _ZdlPv! */
    *(uint8_t **)(nv + 0x10) = nv + 0x20;
    *(uint64_t *)(nv + 0x18) = 0ULL;
    nv[0x20] = 0u;
    return 1;
  }
  return 0;
}

static int g_opt_netvar_slab_db = 0;
static int g_opt_ent_dtor_hooked = 0;
static void *g_guid_mru_mgr = NULL;
static uint32_t g_guid_mru_guid = 0;
static void *g_guid_mru_ent = NULL;

static void sj_guid_mru_clear(void)
{
  g_guid_mru_mgr = NULL;
  g_guid_mru_guid = 0;
  g_guid_mru_ent = NULL;
}

static void sj_guid_mru_invalidate(const void *ent)
{
  if (ent && g_guid_mru_ent == ent) {
    g_guid_mru_ent = NULL;
    g_guid_mru_mgr = NULL;
    g_guid_mru_guid = 0;
  }
}

static void *sj_get_entity_by_guid(void *mgr, uint32_t guid)
{
  const uint8_t *m = (const uint8_t *)mgr;
  uint8_t *const *b1, *const *e1, *const *b2, *const *e2;
  void *res;

  if (g_opt_netvar_slab_db && g_opt_ent_dtor_hooked &&
      mgr == g_guid_mru_mgr && guid == g_guid_mru_guid && g_guid_mru_ent) {
    if (*(const uint32_t *)((const uint8_t *)g_guid_mru_ent + 0x8) == guid)
      return g_guid_mru_ent;
    g_guid_mru_ent = NULL;
  }

  b1 = *(uint8_t *const *const *)(m + 0xa8);
  e1 = *(uint8_t *const *const *)(m + 0xb0);
  res = sj_search_entity_vec(b1, e1, guid);
  if (!res) {
    b2 = *(uint8_t *const *const *)(m + 0xd8);
    e2 = *(uint8_t *const *const *)(m + 0xe0);
    res = sj_search_entity_vec(b2, e2, guid);
  }
  if (res && g_opt_netvar_slab_db && g_opt_ent_dtor_hooked) {
    g_guid_mru_mgr = mgr;
    g_guid_mru_guid = guid;
    g_guid_mru_ent = res;
  }
  return res;
}

static int install_opt_guid(void)
{
  static const uint8_t p_guid[12] = { 0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0xb9,0xc4, 0x00,0x00,0x00,0x48 };
  return opt_install_dropin(DST_OFF_GET_ENT_BY_GUID, p_guid, sizeof(p_guid),
                            (void *)sj_get_entity_by_guid, "get_entity_by_guid");
}

/* =========================================================================
** Opt 8: Server 64-Slot UpdateReplicaVisibilityMask Lazy Connected Slots
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjOrderedPair {
  void *key;
  void *val;
} SjOrderedPair;
#endif

typedef struct SjRmSet {
  uintptr_t *slots; /* 0 = empty, 1 = tombstone, else Replica3* */
  size_t cap;
  size_t size;
  size_t used;
} SjRmSet;

typedef struct SjRmStagingSlot {
  void **items;
  uint32_t cnt;
  uint32_t cap;
} SjRmStagingSlot;

typedef void (*ol_insert_fn)(void *list, void **key_ptr, void **val_ptr);
typedef uint8_t (*ol_remove_key_fn)(void *list, void **key_ptr);
typedef void (*ol_clear_fn)(void *list, uint8_t do_not_dealloc, const char *file, uint32_t line);
typedef void *(*op_new_arr_fn)(size_t bytes);
typedef void (*op_del_arr_fn)(void *ptr);
typedef void *(*nm_find_client_fn)(void *nm, void *sys_addr);
typedef void (*rm_dtor_fn)(void *rm);
typedef void (*query_rep_list_fn)(void *conn, void *out_construct, void *out_destroy);

static int g_opt_vismask_on = 0;
static int g_opt_fast_addnet = 0;

typedef void (*autoconstruct_by_query_fn)(void *conn, void *rm3,
                                          int send_ts, uint64_t cur_time);
static autoconstruct_by_query_fn g_orig_autoconstruct_by_query = NULL;

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjMockLsr {
  void *replica;
  uint64_t f8;
  uint64_t f10;
} SjMockLsr;
#endif

typedef struct SjLsrSortItem {
  uint32_t key;
  uint32_t ord;
  SjMockLsr *lsr;
} SjLsrSortItem;

static int sj_lsr_sort_cmp(const void *pa, const void *pb)
{
  const SjLsrSortItem *a = (const SjLsrSortItem *)pa;
  const SjLsrSortItem *b = (const SjLsrSortItem *)pb;
  if (a->key < b->key) return -1;
  if (a->key > b->key) return 1;
  if (a->ord < b->ord) return -1;
  if (a->ord > b->ord) return 1;
  return 0;
}

/* Opt 45B: O(N log N + M) bulk sorted merge into Connection_RM3::constructedReplicas
   ([conn+0x30]), exact match to calling 0x30ed70 N times (first-seen wins on dup key,
   existing elements in old_arr always win over new_arr). */
SJ_OPT_API uint32_t sj_conn_ol_bulk_merge(SjMockLsr *const *old_arr,
                                          uint32_t n_old,
                                          SjMockLsr **new_arr,
                                          uint32_t n_new,
                                          SjMockLsr **out_arr,
                                          uint32_t (*get_key)(const void *replica))
{
  SjLsrSortItem stk[512];
  SjLsrSortItem *items = stk;
  uint32_t i, ia = 0, ib = 0, o = 0, uniq_new = 0;

  if (n_new == 0) {
    if (n_old > 0 && out_arr != old_arr)
      memcpy(out_arr, old_arr, (size_t)n_old * sizeof(SjMockLsr *));
    return n_old;
  }

  if (n_new > 512u) {
    items = (SjLsrSortItem *)malloc((size_t)n_new * sizeof(SjLsrSortItem));
    if (!items) {
      /* OOM fallback: copy old_arr only; caller will fall back to stock path. */
      return UINT32_MAX;
    }
  }

  for (i = 0; i < n_new; i++) {
    items[i].key = get_key(new_arr[i]->replica);
    items[i].ord = i;
    items[i].lsr = new_arr[i];
  }
  if (n_new > 1u)
    qsort(items, n_new, sizeof(SjLsrSortItem), sj_lsr_sort_cmp);

  /* Deduplicate new items in-place (first-seen ord wins on equal key). */
  for (i = 0; i < n_new; i++) {
    if (uniq_new == 0 || items[i].key != items[uniq_new - 1u].key)
      items[uniq_new++] = items[i];
  }

  while (ia < n_old && ib < uniq_new) {
    uint32_t ka = get_key(old_arr[ia]->replica);
    uint32_t kb = items[ib].key;
    if (ka < kb) {
      out_arr[o++] = old_arr[ia++];
    } else if (kb < ka) {
      out_arr[o++] = items[ib++].lsr;
    } else {
      /* Duplicate of existing entry in old_arr: existing wins (matches 0x30ed70). */
      out_arr[o++] = old_arr[ia++];
      ib++;
    }
  }
  while (ia < n_old)
    out_arr[o++] = old_arr[ia++];
  while (ib < uniq_new)
    out_arr[o++] = items[ib++].lsr;

  if (items != stk)
    free(items);
  return o;
}

static void *g_rm_ptr = NULL;
static uint64_t g_rm_active_slots = 0;
static SjRmSet g_rm_set = { NULL, 0, 0, 0 };
static SjRmStagingSlot g_rm_staging[64];

static rm_dtor_fn        g_orig_rm_dtor         = NULL;
static rm_dtor_fn        g_orig_rm_del_dtor     = NULL;
static query_rep_list_fn g_orig_query_rep_list  = NULL;

/* Opt 34A: Pure OrderedList bulk kernels (unit-tested in r8). */
SJ_OPT_API void sj_ol_remove_at_index_raw(SjOrderedPair *arr,
                                          uint32_t *size_ptr,
                                          uint32_t idx)
{
  uint32_t n = *size_ptr;
  if (n == 0)
    return;
  if (idx < n - 1u) {
    memmove(&arr[idx], &arr[idx + 1u],
            (size_t)(n - 1u - idx) * sizeof(SjOrderedPair));
  }
  *size_ptr = n - 1u;
}

SJ_OPT_API uint32_t sj_ol_compact_keep_mask(SjOrderedPair *arr, uint32_t size,
                                            const uint8_t *remove_flags)
{
  uint32_t i, dst = 0;
  for (i = 0; i < size; i++) {
    if (!remove_flags[i]) {
      if (dst != i)
        arr[dst] = arr[i];
      dst++;
    }
  }
  return dst;
}

SJ_OPT_API uint32_t sj_ol_merge_sorted_dedup(const SjOrderedPair *a, uint32_t na,
                                             void *const *b_sorted, uint32_t nb,
                                             SjOrderedPair *out)
{
  uint32_t ia = 0, ib = 0, o = 0;
  uintptr_t last_k = 0;
  int has_last = 0;

  while (ia < na && ib < nb) {
    uintptr_t ka = (uintptr_t)a[ia].key;
    uintptr_t kb = (uintptr_t)b_sorted[ib];
    SjOrderedPair pick;
    uintptr_t k;
    if (ka < kb) {
      pick = a[ia++];
      k = ka;
    } else if (kb < ka) {
      pick.key = b_sorted[ib];
      pick.val = b_sorted[ib];
      ib++;
      k = kb;
    } else {
      pick = a[ia++];
      ib++;
      k = ka;
    }
    if (!has_last || k != last_k) {
      out[o++] = pick;
      last_k = k;
      has_last = 1;
    }
  }
  while (ia < na) {
    uintptr_t k = (uintptr_t)a[ia].key;
    SjOrderedPair pick = a[ia++];
    if (!has_last || k != last_k) {
      out[o++] = pick;
      last_k = k;
      has_last = 1;
    }
  }
  while (ib < nb) {
    uintptr_t k = (uintptr_t)b_sorted[ib];
    void *p = b_sorted[ib++];
    if (!has_last || k != last_k) {
      out[o].key = p;
      out[o].val = p;
      o++;
      last_k = k;
      has_last = 1;
    }
  }
  return o;
}

SJ_OPT_API int sj_ol_find_ptr(const SjOrderedPair *arr, uint32_t n,
                              const void *key)
{
  uintptr_t target = (uintptr_t)key;
  uint32_t lo = 0, hi = n;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    uintptr_t cur = (uintptr_t)arr[mid].key;
    if (cur == target)
      return 1;
    if (cur < target)
      lo = mid + 1u;
    else
      hi = mid;
  }
  return 0;
}

static int sj_rm_set_contains(const SjRmSet *s, const void *replica)
{
  uintptr_t k = (uintptr_t)replica;
  size_t mask, idx;
  if (!s->slots || s->size == 0 || k <= 1u) return 0;
  mask = s->cap - 1;
  idx = sj_ptr_hash_idx(k, mask);
  for (;;) {
    uintptr_t cur = s->slots[idx];
    if (cur == k) return 1;
    if (cur == 0) return 0;
    idx = (idx + 1) & mask;
  }
}

static void sj_rm_staging_reset_all(void)
{
  int s;
  for (s = 0; s < 64; s++)
    g_rm_staging[s].cnt = 0;
}

static void sj_rm_staging_push(int slot, void *replica)
{
  SjRmStagingSlot *st = &g_rm_staging[slot];
  if (st->cnt >= st->cap) {
    uint32_t ncap = (st->cap == 0) ? 256u : st->cap * 2u;
    void **nbuf = (void **)realloc(st->items, (size_t)ncap * sizeof(void *));
    if (!nbuf) {
      /* OOM fallback: insert directly via Klei's OrderedList::Insert. */
      ol_insert_fn ol_ins = (ol_insert_fn)(g_opt_pie + DST_OFF_OL_INSERT);
      void *pending_list = (uint8_t *)g_rm_ptr + 0x8a8 + (size_t)slot * 0x28;
      ol_ins(pending_list, &replica, &replica);
      return;
    }
    st->items = nbuf;
    st->cap = ncap;
  }
  st->items[st->cnt++] = replica;
}

static void sj_ol_merge_into_list(uint8_t *list, void *const *b_sorted,
                                  uint32_t nb)
{
  SjOrderedPair *old_arr;
  uint32_t na, old_cap;

  if (nb == 0)
    return;

  old_arr = *(SjOrderedPair **)list;
  na = *(const uint32_t *)(list + 0x08);
  old_cap = *(const uint32_t *)(list + 0x0c);

  if (na == 0 && old_arr != NULL && old_cap >= nb) {
    uint32_t out_n = sj_ol_merge_sorted_dedup(NULL, 0, b_sorted, nb, old_arr);
    *(uint32_t *)(list + 0x08) = out_n;
    list[0x20] = 0;
    return;
  }

  {
    uint32_t need = na + nb;
    uint32_t new_cap = (need < 16u) ? 16u : need;
    op_new_arr_fn op_new_arr = (op_new_arr_fn)(g_opt_pie + DST_OFF_OP_NEW_ARR);
    op_del_arr_fn op_del_arr = (op_del_arr_fn)(g_opt_pie + DST_OFF_OP_DEL_ARR);
    SjOrderedPair *new_arr = (SjOrderedPair *)op_new_arr(
        (size_t)new_cap * sizeof(SjOrderedPair));
    uint32_t out_n;
    if (!new_arr) {
      /* OOM fallback: insert individually. */
      ol_insert_fn ol_ins = (ol_insert_fn)(g_opt_pie + DST_OFF_OL_INSERT);
      uint32_t i;
      for (i = 0; i < nb; i++) {
        void *p = b_sorted[i];
        ol_ins(list, &p, &p);
      }
      return;
    }
    out_n = sj_ol_merge_sorted_dedup(old_arr, na, b_sorted, nb, new_arr);
    if (old_arr)
      op_del_arr(old_arr);
    *(SjOrderedPair **)list = new_arr;
    *(uint32_t *)(list + 0x08) = out_n;
    *(uint32_t *)(list + 0x0c) = new_cap;
    list[0x20] = 0;
  }
}

static void sj_ol_remove_at_index_hook(void *list_ptr, uint32_t idx)
{
  uint8_t *l = (uint8_t *)list_ptr;
  SjOrderedPair *arr = *(SjOrderedPair **)l;
  uint32_t *size_ptr = (uint32_t *)(l + 0x08);
  sj_ol_remove_at_index_raw(arr, size_ptr, idx);
}

static void sj_rm_set_rehash(SjRmSet *s, size_t min_cap)
{
  size_t cap = 256;
  while (cap < min_cap) cap <<= 1;
  uintptr_t *ns = (uintptr_t *)calloc(cap, sizeof(uintptr_t));
  if (!ns) return;

  size_t mask = cap - 1;
  if (s->slots) {
    size_t i;
    for (i = 0; i < s->cap; i++) {
      uintptr_t k = s->slots[i];
      if (k > 1u) {
        size_t idx = sj_ptr_hash_idx(k, mask);
        while (ns[idx] != 0) idx = (idx + 1) & mask;
        ns[idx] = k;
      }
    }
    free(s->slots);
  }
  s->slots = ns;
  s->cap = cap;
  s->used = s->size;
}

static uint32_t g_rm_set_gen_r34 = 1u;
static void sj_rm3_preser_on_rm_reset_r34(void);

static void sj_rm_set_clear(SjRmSet *s)
{
  if (s->slots)
    memset(s->slots, 0, s->cap * sizeof(uintptr_t));
  s->size = 0;
  s->used = 0;
  if (s == &g_rm_set) {
    sj_rm3_preser_on_rm_reset_r34();
    g_rm_set_gen_r34++;
    if (__builtin_expect(g_rm_set_gen_r34 == 0u, 0)) {
      /* Wrap-around after 2^32 clears: fall back to hash probe permanently. */
      g_rm_set_gen_r34 = 1u;
      g_rm3_pad_gen_ok_r34 = 0;
    }
  }
}

static void sj_rm_set_add(SjRmSet *s, void *replica)
{
  uintptr_t k = (uintptr_t)replica;
  size_t mask, idx;
  uintptr_t *first_tomb = NULL;

  if (k <= 1u) return;
  if (g_opt_opt75a_r34 && g_rm3_pad_gen_ok_r34 && s == &g_rm_set &&
      *(const uint32_t *)((const uint8_t *)replica + 0x18c) == g_rm_set_gen_r34)
    return;
  if (!s->slots || (s->used + 1u) * 10u >= s->cap * 7u) {
    sj_rm_set_rehash(s, s->size * 2u + 256u);
    if (!s->slots) return;
  }

  mask = s->cap - 1;
  idx = sj_ptr_hash_idx(k, mask);
  for (;;) {
    uintptr_t cur = s->slots[idx];
    if (cur == k) {
      if (g_opt_opt75a_r34 && g_rm3_pad_gen_ok_r34 && s == &g_rm_set)
        *(uint32_t *)((uint8_t *)replica + 0x18c) = g_rm_set_gen_r34;
      return;
    }
    if (cur == 1u) {
      if (!first_tomb) first_tomb = &s->slots[idx];
    } else if (cur == 0) {
      if (first_tomb) {
        *first_tomb = k;
        s->size++;
      } else {
        s->slots[idx] = k;
        s->size++;
        s->used++;
      }
      if (g_opt_opt75a_r34 && g_rm3_pad_gen_ok_r34 && s == &g_rm_set)
        *(uint32_t *)((uint8_t *)replica + 0x18c) = g_rm_set_gen_r34;
      return;
    }
    idx = (idx + 1) & mask;
  }
}

static void sj_rm_set_remove(SjRmSet *s, void *replica)
{
  uintptr_t k = (uintptr_t)replica;
  size_t mask, idx;
  if (g_opt_opt75a_r34 && g_rm3_pad_gen_ok_r34 && s == &g_rm_set && k > 1u)
    *(uint32_t *)((uint8_t *)replica + 0x18c) = 0u;
  if (!s->slots || s->size == 0 || k <= 1u) return;
  mask = s->cap - 1;
  idx = sj_ptr_hash_idx(k, mask);
  for (;;) {
    uintptr_t cur = s->slots[idx];
    if (cur == k) {
      s->slots[idx] = 1u;
      s->size--;
      return;
    }
    if (cur == 0) return;
    idx = (idx + 1) & mask;
  }
}

static int sj_ptr_cmp(const void *a, const void *b)
{
  uintptr_t pa = *(const uintptr_t *)a;
  uintptr_t pb = *(const uintptr_t *)b;
  if (pa < pb) return -1;
  if (pa > pb) return 1;
  return 0;
}

static void sj_rm_materialize_slot(void *rm, int slot)
{
  uint8_t *list = (uint8_t *)rm + 0x8a8 + (size_t)slot * 0x28;
  ol_clear_fn ol_clear = (ol_clear_fn)(g_opt_pie + DST_OFF_OL_CLEAR);
  uint64_t bit = 1ULL << slot;

  /* Reset slot's pending list and staging buffer cleanly before bulk population. */
  g_rm_staging[slot].cnt = 0;
  list[0x20] = 0;
  ol_clear(list, 0, NULL, 0);

  if (g_rm_set.size == 0 || !g_rm_set.slots) {
    g_rm_active_slots |= bit;
    return;
  }

  void **tmp = (void **)malloc(g_rm_set.size * sizeof(void *));
  if (!tmp) {
    /* OOM fallback: populate directly via Klei's OrderedList::Insert. */
    ol_insert_fn ol_ins = (ol_insert_fn)(g_opt_pie + DST_OFF_OL_INSERT);
    size_t i;
    for (i = 0; i < g_rm_set.cap; i++) {
      uintptr_t k = g_rm_set.slots[i];
      if (k > 1u) {
        void *r = (void *)k;
        if ((*(const uint64_t *)((const uint8_t *)r + 0x190) & bit) == 0)
          ol_ins(list, &r, &r);
      }
    }
    g_rm_active_slots |= bit;
    return;
  }

  size_t count = 0;
  size_t i;
  for (i = 0; i < g_rm_set.cap; i++) {
    uintptr_t k = g_rm_set.slots[i];
    if (k > 1u) {
      const uint8_t *r = (const uint8_t *)k;
      /* Bit == 0 in replica+0x190 means visible to this client slot. */
      if ((*(const uint64_t *)(r + 0x190) & bit) == 0)
        tmp[count++] = (void *)k;
    }
  }

  if (count > 1)
    qsort(tmp, count, sizeof(void *), sj_ptr_cmp);

  if (count > 0) {
    uint32_t cap = (count < 16) ? 16u : (uint32_t)count;
    op_new_arr_fn op_new_arr = (op_new_arr_fn)(g_opt_pie + DST_OFF_OP_NEW_ARR);
    SjOrderedPair *arr = (SjOrderedPair *)op_new_arr((size_t)cap * sizeof(SjOrderedPair));
    for (i = 0; i < count; i++) {
      arr[i].key = tmp[i];
      arr[i].val = tmp[i];
    }
    *(SjOrderedPair **)list = arr;
    *(uint32_t *)(list + 0x08) = (uint32_t)count;
    *(uint32_t *)(list + 0x0c) = cap;
  }

  free(tmp);
  g_rm_active_slots |= bit;
}

/* Opt 34A: Flush O(1)-staged visible replicas for a client slot into pending_list
   in one O(K log K + N) pass instead of K individual O(N) OrderedList::Insert shifts. */
static void sj_rm_flush_staging_slot(void *rm, int slot)
{
  SjRmStagingSlot *st = &g_rm_staging[slot];
  uint32_t i, live = 0;
  uint64_t bit = 1ULL << slot;
  uint8_t *pending_list;

  if (st->cnt == 0)
    return;

  for (i = 0; i < st->cnt; i++) {
    void *r = st->items[i];
    if (sj_rm_set_contains(&g_rm_set, r) &&
        (*(const uint64_t *)((const uint8_t *)r + 0x190) & bit) == 0) {
      st->items[live++] = r;
    }
  }
  st->cnt = 0;

  if (live == 0)
    return;
  if (live > 1)
    qsort(st->items, live, sizeof(void *), sj_ptr_cmp);

  pending_list = (uint8_t *)rm + 0x8a8 + (size_t)slot * 0x28;
  sj_ol_merge_into_list(pending_list, st->items, live);
}

static void sj_rm_update_vis_mask(void *rm, void *replica,
                                  uint64_t hidden_mask, uint64_t changed_mask)
{
  ol_insert_fn ol_ins = (ol_insert_fn)(g_opt_pie + DST_OFF_OL_INSERT);
  ol_remove_key_fn ol_rem = (ol_remove_key_fn)(g_opt_pie + DST_OFF_OL_REMOVE_KEY);

  if (rm != g_rm_ptr) {
    g_rm_ptr = rm;
    g_rm_active_slots = 0;
    sj_rm_set_clear(&g_rm_set);
    sj_rm_staging_reset_all();
  }

  /* Always update the replica's authoritative hidden-from-clients bitmask. */
  *(uint64_t *)((uint8_t *)replica + 0x190) = hidden_mask;

  /* Track replica in O(1) flat set so future joining clients materialize it.
     Opt 75A-2: 1-compare inline generation stamp at Replica3+0x18c skips hash probe. */
  if (!(g_opt_opt75a_r34 && g_rm3_pad_gen_ok_r34 &&
        sj_rm_gen_stamp_is_present_r34((const uint8_t *)replica, g_rm_set_gen_r34)))
    sj_rm_set_add(&g_rm_set, replica);

  /* Only update OrderedLists for currently connected/materialized slots. */
  uint64_t mask = changed_mask & g_rm_active_slots;
  while (mask != 0) {
    int slot = __builtin_ctzll(mask);
    mask &= mask - 1;
    uint8_t *pending_list = (uint8_t *)rm + 0x8a8 + (size_t)slot * 0x28;
    if ((hidden_mask >> slot) & 1ULL) {
      if (*(const uint32_t *)(pending_list + 0x08) > 0)
        ol_rem(pending_list, &replica);
    } else if (g_opt_fast_addnet) {
      sj_rm_staging_push(slot, replica);
    } else {
      ol_ins(pending_list, &replica, &replica);
    }
  }
}

/* Opt 74C: O(N+K) two-pointer in-place compaction of an ascending SjOrderedPair
   array removing all entries whose key is in sorted_reps[0..n_reps). */
SJ_OPT_API size_t sj_rm3_ol_compact_sorted_r31(SjOrderedPair *arr, size_t n,
                                               void *const *sorted_reps,
                                               size_t n_reps)
{
  size_t i = 0u, j = 0u, w = 0u;
  if (!arr || n == 0u || !sorted_reps || n_reps == 0u)
    return n;
  while (i < n && j < n_reps) {
    uintptr_t a = (uintptr_t)arr[i].key;
    uintptr_t r = (uintptr_t)sorted_reps[j];
    if (a < r) {
      if (w != i) arr[w] = arr[i];
      w++;
      i++;
    } else if (a == r) {
      i++;
    } else {
      j++;
    }
  }
  while (i < n) {
    if (w != i) arr[w] = arr[i];
    w++;
    i++;
  }
  return w;
}

static void  *g_pd_rm3_maps_rm = NULL;
static void **g_pd_rm3_maps_reps = NULL;
static size_t g_pd_rm3_maps_cnt = 0u;
static int    g_pd_rm_maps_compacted = 0;

static inline int sj_rm3_bsearch_ptr_inline(void *const *sorted, size_t n, const void *key)
{
  uintptr_t kv = (uintptr_t)key;
  size_t lo = 0u, hi = n;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    uintptr_t mv = (uintptr_t)sorted[mid];
    if (mv < kv) lo = mid + 1u;
    else if (mv > kv) hi = mid;
    else return 1;
  }
  return 0;
}

static void sj_rm_remove_from_all_maps(void *rm, void *replica)
{
  ol_remove_key_fn ol_rem = (ol_remove_key_fn)(g_opt_pie + DST_OFF_OL_REMOVE_KEY);

  /* Opt 74C-2: O(log K) skip when Phase D already compacted all active client
     OrderedLists and removed this replica from g_rm_set in one O(N) pass! */
  if (g_opt_empu_pd_rm3_r31 && g_pd_rm_maps_compacted &&
      rm == g_pd_rm3_maps_rm && g_pd_rm3_maps_reps && g_pd_rm3_maps_cnt > 0u &&
      sj_rm3_bsearch_ptr_inline(g_pd_rm3_maps_reps, g_pd_rm3_maps_cnt, replica))
    return;

  if (rm == g_rm_ptr) {
    sj_rm_set_remove(&g_rm_set, replica);
    uint64_t mask = g_rm_active_slots;
    while (mask != 0) {
      int slot = __builtin_ctzll(mask);
      mask &= mask - 1;
      size_t off = (size_t)slot * 0x28;
      uint8_t *l_cons = (uint8_t *)rm + 0x12a8 + off;
      uint8_t *l_pend = (uint8_t *)rm + 0x08a8 + off;
      uint8_t *l_alr  = (uint8_t *)rm + 0x1ca8 + off;
      if (*(const uint32_t *)(l_cons + 0x08) > 0) ol_rem(l_cons, &replica);
      if (*(const uint32_t *)(l_pend + 0x08) > 0) ol_rem(l_pend, &replica);
      if (*(const uint32_t *)(l_alr  + 0x08) > 0) ol_rem(l_alr,  &replica);
    }
    return;
  }

  /* Fallback for unexpected ReplicaManager instance: scan all 64 slots. */
  size_t slot;
  for (slot = 0; slot < 64; slot++) {
    size_t off = slot * 0x28;
    ol_rem((uint8_t *)rm + 0x12a8 + off, &replica);
    ol_rem((uint8_t *)rm + 0x08a8 + off, &replica);
    ol_rem((uint8_t *)rm + 0x1ca8 + off, &replica);
  }
}

static void sj_rm_reset_client_slots(void *rm, uint64_t slot_mask)
{
  ol_clear_fn ol_clear = (ol_clear_fn)(g_opt_pie + DST_OFF_OL_CLEAR);
  uint64_t mask = slot_mask;

  sj_cli_cmask_cache_reset_global();

  /* When a client disconnects from slot k, clear all 3 maps for slot k and
     mark slot k inactive (lazy). The next client to occupy slot k will
     bulk-materialize pending replicas in O(N log N) on its first query. */
  while (mask != 0) {
    int slot = __builtin_ctzll(mask);
    mask &= mask - 1;
    size_t off = (size_t)slot * 0x28;
    uint8_t *l_pend = (uint8_t *)rm + 0x08a8 + off;
    uint8_t *l_cons = (uint8_t *)rm + 0x12a8 + off;
    uint8_t *l_alr  = (uint8_t *)rm + 0x1ca8 + off;

    l_pend[0x20] = 0;
    ol_clear(l_pend, 0, NULL, 0);
    l_cons[0x20] = 0;
    ol_clear(l_cons, 0, NULL, 0);
    l_alr[0x20] = 0;
    ol_clear(l_alr, 0, NULL, 0);

    if (rm == g_rm_ptr) {
      g_rm_active_slots &= ~(1ULL << slot);
      g_rm_staging[slot].cnt = 0;
    }
  }
}

static void sj_rm_dtor_hook(void *rm)
{
  if (rm == g_rm_ptr) {
    g_rm_ptr = NULL;
    g_rm_active_slots = 0;
    sj_rm_set_clear(&g_rm_set);
    sj_rm_staging_reset_all();
  }
  g_orig_rm_dtor(rm);
}

static void sj_rm_del_dtor_hook(void *rm)
{
  if (rm == g_rm_ptr) {
    g_rm_ptr = NULL;
    g_rm_active_slots = 0;
    sj_rm_set_clear(&g_rm_set);
    sj_rm_staging_reset_all();
  }
  g_orig_rm_del_dtor(rm);
}

/* Opt 39D: Active QueryReplicaList client-slot cache for cNetworkComponent::IsVisibleToClient (0xe51f0). */
static int g_qrl_cache_active = 0;
static uint64_t g_qrl_cached_sa_q0 = 0;
static uint16_t g_qrl_cached_sa_w4 = 0;
static uint64_t g_qrl_cached_cmask = 0;

/* Pure kernel (unit-tested in r9): fast client-independent reject matching 0xe5010. */
SJ_OPT_API int sj_netcomp_vis_fast_reject(const uint8_t *net,
                                          uint64_t unassigned_sa)
{
  const uint8_t *ent;
  if (!net) return 1;
  ent = *(const uint8_t *const *)(net + 0x18);
  if (!ent) return 1;
  if (ent[0x1ac] != 0 || ent[0x1f4] != 0)
    return 1; /* asleep or pending removal */
  if (*(const uint64_t *)(net + 0x1d8) == unassigned_sa && ent[0x1b0] != 0)
    return 1; /* unclassified entity in limbo */
  return 0;
}

/* Opt 50D: 8-slot (sa_q0, sa_w4) -> cmask cache for sj_netcomp_is_vis_cli_hook
   eliminating repeated FindClient (0x202ea0) RB-tree lookups during RM3::Reference. */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_CLI_CMASK_CACHE_SLOTS 8u

typedef struct SjCliCmaskEntry {
  uint64_t sa_q0;
  uint16_t sa_w4;
  uint8_t  valid;
  uint8_t  found;
  uint32_t pad;
  uint64_t cmask;
} SjCliCmaskEntry;

typedef struct SjCliCmaskCache {
  const void *nm;
  const void *session;
  const void *rb_root;
  uint64_t    rb_count;
  uint32_t    next_evict;
  uint32_t    pad;
  SjCliCmaskEntry slots[SJ_CLI_CMASK_CACHE_SLOTS];
} SjCliCmaskCache;
#endif

static SjCliCmaskCache g_cli_cmask_cache;

SJ_OPT_API void sj_cli_cmask_cache_reset(SjCliCmaskCache *cc)
{
  if (!cc) return;
  memset(cc, 0, sizeof(*cc));
}

static void sj_cli_cmask_cache_reset_global(void)
{
  sj_cli_cmask_cache_reset(&g_cli_cmask_cache);
}

SJ_OPT_API int sj_cli_cmask_cache_sync(SjCliCmaskCache *cc, const void *nm,
                                       const void *session, const void *rb_root,
                                       uint64_t rb_count)
{
  if (!cc) return 0;
  if (cc->nm == nm && cc->session == session &&
      cc->rb_root == rb_root && cc->rb_count == rb_count)
    return 0;
  memset(cc->slots, 0, sizeof(cc->slots));
  cc->nm = nm;
  cc->session = session;
  cc->rb_root = rb_root;
  cc->rb_count = rb_count;
  cc->next_evict = 0;
  return 1;
}

SJ_OPT_API int sj_cli_cmask_cache_lookup(const SjCliCmaskCache *cc,
                                         uint64_t sa_q0, uint16_t sa_w4,
                                         uint64_t *out_cmask)
{
  uint32_t i;
  if (!cc) return -1;
  for (i = 0; i < SJ_CLI_CMASK_CACHE_SLOTS; i++) {
    const SjCliCmaskEntry *e = &cc->slots[i];
    if (e->valid && e->sa_q0 == sa_q0 && e->sa_w4 == sa_w4) {
      if (out_cmask) *out_cmask = e->cmask;
      return e->found ? 1 : 0;
    }
  }
  return -1;
}

SJ_OPT_API void sj_cli_cmask_cache_store(SjCliCmaskCache *cc,
                                         uint64_t sa_q0, uint16_t sa_w4,
                                         int found, uint64_t cmask)
{
  uint32_t i, idx;
  if (!cc) return;
  for (i = 0; i < SJ_CLI_CMASK_CACHE_SLOTS; i++) {
    if (!cc->slots[i].valid ||
        (cc->slots[i].sa_q0 == sa_q0 && cc->slots[i].sa_w4 == sa_w4)) {
      idx = i;
      goto fill;
    }
  }
  idx = cc->next_evict & (SJ_CLI_CMASK_CACHE_SLOTS - 1u);
  cc->next_evict = (idx + 1u) & (SJ_CLI_CMASK_CACHE_SLOTS - 1u);
fill:
  cc->slots[idx].sa_q0 = sa_q0;
  cc->slots[idx].sa_w4 = sa_w4;
  cc->slots[idx].valid = 1u;
  cc->slots[idx].found = found ? 1u : 0u;
  cc->slots[idx].cmask = found ? cmask : 0ULL;
}

static uint8_t sj_netcomp_is_vis_cli_hook(void *net_ptr, void *sys_addr)
{
  typedef uint8_t (*is_vis_inner_fn)(void *net, void *sa, uint64_t cmask);
  const uint8_t *net = (const uint8_t *)net_ptr;
  uint64_t unassigned_sa = *(const uint64_t *)(g_opt_pie + DST_OFF_NETCOMP_ADDR_DEFAULT);
  uint64_t cmask = 0;

  /* 1. Client-independent fast reject BEFORE FindClient (0x202ea0). */
  if (sj_netcomp_vis_fast_reject(net, unassigned_sa))
    return 0;

  /* 2. Reuse active QueryReplicaList client cmask (0 FindClient calls!). */
  if (g_qrl_cache_active &&
      *(const uint64_t *)sys_addr == g_qrl_cached_sa_q0 &&
      *(const uint16_t *)((const uint8_t *)sys_addr + 8) == g_qrl_cached_sa_w4) {
    cmask = g_qrl_cached_cmask;
  } else if (g_opt_spawn_c_direct) {
    /* Opt 50D: 8-slot (sa_q0, sa_w4) -> cmask cache synced against the live
       mClients RB-tree root+count at [nm+0x2f0]+0x360 (verified via 0x202e60). */
    uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
    uint8_t *session = nm ? *(uint8_t **)(nm + 0x2f0) : NULL;
    const void *rb_root = session ? *(void *const *)(session + 0x370) : NULL;
    uint64_t rb_count = session ? *(const uint64_t *)(session + 0x388) : 0ULL;
    uint64_t sa_q0 = *(const uint64_t *)sys_addr;
    uint16_t sa_w4 = *(const uint16_t *)((const uint8_t *)sys_addr + 8);
    int hit;

    if (!nm || !session)
      return 0;
    sj_cli_cmask_cache_sync(&g_cli_cmask_cache, nm, session, rb_root, rb_count);
    hit = sj_cli_cmask_cache_lookup(&g_cli_cmask_cache, sa_q0, sa_w4, &cmask);
    if (hit == 0)
      return 0;
    if (hit < 0) {
      void *client = ((nm_find_client_fn)(g_opt_pie + DST_OFF_NM_FIND_CLIENT))(nm, sys_addr);
      if (!client) {
        sj_cli_cmask_cache_store(&g_cli_cmask_cache, sa_q0, sa_w4, 0, 0ULL);
        return 0;
      }
      cmask = *(const uint64_t *)((const uint8_t *)client + 0x1b0);
      sj_cli_cmask_cache_store(&g_cli_cmask_cache, sa_q0, sa_w4, 1, cmask);
    }
  } else {
    uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
    void *client = ((nm_find_client_fn)(g_opt_pie + DST_OFF_NM_FIND_CLIENT))(nm, sys_addr);
    if (!client)
      return 0;
    cmask = *(const uint64_t *)((const uint8_t *)client + 0x1b0);
  }

  /* 3. Fast check of mClientHiddenMask (+0x1c0). */
  if ((*(const uint64_t *)(net + 0x1c0) & cmask) != 0)
    return 0;

  return ((is_vis_inner_fn)(g_opt_pie + DST_OFF_NETCOMP_IS_VIS_INNER))(
      net_ptr, sys_addr, cmask);
}

/* Opt 34A: O(N) bulk QueryReplicaList replacing O(N^2) per-item OrderedList
   Insert/RemoveAtIndex (0x26ee00) during spawn bursts. Exact match to 0x26f4c0. */
static void sj_query_replica_list_fast(void *conn, void *out_construct,
                                       void *out_destroy)
{
  typedef void (*qrl_push_out_fn)(void *list, void **elem_ptr,
                                  const char *file, uint32_t line);
  typedef uint8_t (*rep_skip_vfn)(void *rep);
  typedef int (*rep_qcon_vfn)(void *rep, void *conn, void *rm3);
  typedef int (*rep_qdes_vfn)(void *rep, void *conn, void *rm3);

  uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  void *rm, *client;
  uint64_t cmask, slot_bit;
  int slot;
  uint8_t *l_pend, *l_cons, *l_alr;
  qrl_push_out_fn push_out;
  const char *file_str;
  void *skip_default_vfn;
  void *qdes_default_vfn;

  if (!nm)
    return;
  rm = *(void **)(nm + 0x250);
  if (!rm)
    return;
  client = ((nm_find_client_fn)(g_opt_pie + DST_OFF_NM_FIND_CLIENT))(
      nm, (uint8_t *)conn + 0x20);
  if (!client)
    return;
  cmask = *(const uint64_t *)((const uint8_t *)client + 0x1b0);
  if (cmask == 0)
    return;
  slot = __builtin_ctzll(cmask);
  slot_bit = 1ULL << slot;

  if (rm != g_rm_ptr) {
    g_rm_ptr = rm;
    g_rm_active_slots = 0;
    sj_rm_set_clear(&g_rm_set);
    sj_rm_staging_reset_all();
  }
  if (!(g_rm_active_slots & slot_bit)) {
    sj_rm_materialize_slot(rm, slot);
  } else {
    sj_rm_flush_staging_slot(rm, slot);
  }

  int outer_qrl_cache = g_qrl_cache_active;
  if (!outer_qrl_cache) {
    g_qrl_cached_sa_q0 = *(const uint64_t *)((const uint8_t *)conn + 0x20);
    g_qrl_cached_sa_w4 = *(const uint16_t *)((const uint8_t *)conn + 0x28);
    g_qrl_cached_cmask = cmask;
    g_qrl_cache_active = 1;
  }

  l_pend = (uint8_t *)rm + 0x08a8 + (size_t)slot * 0x28;
  l_cons = (uint8_t *)rm + 0x12a8 + (size_t)slot * 0x28;
  l_alr  = (uint8_t *)rm + 0x1ca8 + (size_t)slot * 0x28;
  push_out = (qrl_push_out_fn)(g_opt_pie + DST_OFF_QRL_PUSH_OUT);
  file_str = (const char *)(g_opt_pie + DST_OFF_QRL_FILE_STR);
  skip_default_vfn = (void *)(g_opt_pie + DST_OFF_QRL_SKIP_DEFAULT_VFN);
  qdes_default_vfn = (void *)(g_opt_pie + DST_OFF_QRL_QDEST_DEFAULT_VFN);

  /* Phase 1: Pending -> Construct. Scan the complete list as DST does.
     Pending entries are ordered by pointer, not by parent dependency. A
     player_classified may precede its player by thousands of entries. A
     count or time cutoff can publish the child in an earlier snapshot,
     before the client can resolve its parent during deserialization. */
  {
    uint32_t n_pend = *(const uint32_t *)(l_pend + 0x08);
    if (n_pend > 0) {
      SjOrderedPair *parr = *(SjOrderedPair **)l_pend;
      uint8_t  stk_rem[512];
      void    *stk_cons[512];
      void    *stk_alr[64];
      uint8_t *rem_flags = stk_rem;
      void   **add_cons  = stk_cons;
      void   **add_alr   = stk_alr;
      int heap_rem = 0, heap_cons = 0, heap_alr = 0;
      uint32_t i, n_rem = 0, n_cons = 0, n_alr = 0;

      if (n_pend > 512u) {
        rem_flags = (uint8_t *)malloc(n_pend);
        add_cons  = (void **)malloc((size_t)n_pend * sizeof(void *));
        if (!rem_flags || !add_cons) {
          free(rem_flags);
          free(add_cons);
          g_orig_query_rep_list(conn, out_construct, out_destroy);
          if (!outer_qrl_cache) g_qrl_cache_active = 0;
          return;
        }
        heap_rem = 1;
        heap_cons = 1;
      }
      if (n_pend > 64u) {
        add_alr = (void **)malloc((size_t)n_pend * sizeof(void *));
        if (!add_alr) {
          if (heap_rem) free(rem_flags);
          if (heap_cons) free(add_cons);
          g_orig_query_rep_list(conn, out_construct, out_destroy);
          if (!outer_qrl_cache) g_qrl_cache_active = 0;
          return;
        }
        heap_alr = 1;
      }
      memset(rem_flags, 0, n_pend);

      for (i = 0; i < n_pend; i++) {
        void *r;
        void *const *vt;
        void *skip_vfn;
        int rc;

        r = parr[i].val;
        vt = *(void *const *const *)r;
        skip_vfn = vt[0x140 / sizeof(void *)];

        if (skip_vfn != skip_default_vfn) {
          if (((rep_skip_vfn)skip_vfn)(r) != 0) {
            rem_flags[i] = 1;
            n_rem++;
            continue;
          }
          vt = *(void *const *const *)r;
        }

        rc = ((rep_qcon_vfn)vt[0x48 / sizeof(void *)])(r, conn, NULL);
        if (rc == 0) {
          SjOrderedPair *carr = *(SjOrderedPair **)l_cons;
          uint32_t n_c = *(const uint32_t *)(l_cons + 0x08);
          if (!sj_ol_find_ptr(carr, n_c, r)) {
            push_out(out_construct, &r, file_str, 0xe7u);
            add_cons[n_cons++] = r;
          }
          rem_flags[i] = 1;
          n_rem++;
        } else if (rc == 1) {
          SjOrderedPair *aarr = *(SjOrderedPair **)l_alr;
          uint32_t n_a = *(const uint32_t *)(l_alr + 0x08);
          if (!sj_ol_find_ptr(aarr, n_a, r))
            push_out(out_construct, &r, file_str, 0xf2u);
          add_alr[n_alr++] = r;
          rem_flags[i] = 1;
          n_rem++;
        } else if (rc == 2) {
          add_alr[n_alr++] = r;
          rem_flags[i] = 1;
          n_rem++;
        } else if (rc == 3) {
          rem_flags[i] = 1;
          n_rem++;
        }
      }

      if (n_rem > 0) {
        if (*(SjOrderedPair **)l_pend == parr &&
            *(const uint32_t *)(l_pend + 0x08) == n_pend) {
          *(uint32_t *)(l_pend + 0x08) =
              sj_ol_compact_keep_mask(parr, n_pend, rem_flags);
          l_pend[0x20] = 0;
        } else {
          ol_remove_key_fn ol_rem = (ol_remove_key_fn)(g_opt_pie + DST_OFF_OL_REMOVE_KEY);
          for (i = 0; i < n_pend; i++) {
            if (rem_flags[i]) {
              void *r = parr[i].val;
              ol_rem(l_pend, &r);
            }
          }
        }
      }
      if (n_cons > 0)
        sj_ol_merge_into_list(l_cons, add_cons, n_cons);
      if (n_alr > 0)
        sj_ol_merge_into_list(l_alr, add_alr, n_alr);

      if (heap_rem) free(rem_flags);
      if (heap_cons) free(add_cons);
      if (heap_alr) free(add_alr);
    }
  }

  /* Phase 2: Constructed -> Destroy (exact match to 0x26f745..0x26f978). */
  {
    uint32_t n_cons = *(const uint32_t *)(l_cons + 0x08);
    if (n_cons > 0) {
      SjOrderedPair *carr = *(SjOrderedPair **)l_cons;
      uint8_t  stk_rem[512];
      void    *stk_readd[256];
      uint8_t *rem_flags  = stk_rem;
      void   **readd_pend = stk_readd;
      int heap_rem = 0, heap_readd = 0;
      uint32_t i, n_rem = 0, n_readd = 0;

      if (n_cons > 512u) {
        rem_flags = (uint8_t *)malloc(n_cons);
        if (rem_flags) heap_rem = 1;
      }
      if (n_cons > 256u) {
        readd_pend = (void **)malloc((size_t)n_cons * sizeof(void *));
        if (readd_pend) heap_readd = 1;
      }
      if (rem_flags && readd_pend) {
        memset(rem_flags, 0, n_cons);
        for (i = 0; i < n_cons; i++) {
          void *r = carr[i].key;
          void *const *vt;
          void *qdes_vfn;
          if (!r) continue;
          vt = *(void *const *const *)r;
          qdes_vfn = vt[0x50 / sizeof(void *)];
          if (qdes_vfn == qdes_default_vfn)
            continue;
          if (((rep_qdes_vfn)qdes_vfn)(r, conn, NULL) == 0) {
            push_out(out_destroy, &r, file_str, 0x10eu);
            rem_flags[i] = 1;
            n_rem++;
            if ((*(const uint64_t *)((const uint8_t *)r + 0x190) & slot_bit) == 0)
              readd_pend[n_readd++] = r;
          }
        }
        if (n_rem > 0) {
          if (*(SjOrderedPair **)l_cons == carr &&
              *(const uint32_t *)(l_cons + 0x08) == n_cons) {
            *(uint32_t *)(l_cons + 0x08) =
                sj_ol_compact_keep_mask(carr, n_cons, rem_flags);
            l_cons[0x20] = 0;
          } else {
            ol_remove_key_fn ol_rem = (ol_remove_key_fn)(g_opt_pie + DST_OFF_OL_REMOVE_KEY);
            for (i = 0; i < n_cons; i++) {
              if (rem_flags[i]) {
                void *r = carr[i].key;
                ol_rem(l_cons, &r);
              }
            }
          }
          if (n_readd > 0)
            sj_ol_merge_into_list(l_pend, readd_pend, n_readd);
        }
      }
      if (heap_rem) free(rem_flags);
      if (heap_readd) free(readd_pend);
    }
  }

  if (!outer_qrl_cache)
    g_qrl_cache_active = 0;
}

static uint32_t sj_replica_get_ref_idx(const void *replica)
{
  return *(const uint32_t *)((const uint8_t *)replica + 0x188);
}

/* Opt 45B: Bulk OnLocalReference replacing O(N^2) loop at 0x3104f0.
   Allocates N LastSerializationResult (0x18B) structs via operator new (0x324080),
   bulk-merges into [conn+0x30] sorted by *(uint32_t*)(rep+0x188), and bulk-appends
   into [conn+0x50] in original order. */
static void sj_conn_bulk_on_local_ref(uint8_t *conn, void *const *new_reps,
                                      uint32_t n_new, void *rm3)
{
  typedef void *(*op_new_fn)(size_t bytes);
  typedef void (*on_local_ref_fn)(void *conn, void *rep, void *rm3);
  op_new_fn op_new = (op_new_fn)(g_opt_pie + DST_OFF_OP_NEW);
  op_new_arr_fn op_new_arr = (op_new_arr_fn)(g_opt_pie + DST_OFF_OP_NEW_ARR);
  op_del_arr_fn op_del_arr = (op_del_arr_fn)(g_opt_pie + DST_OFF_OP_DEL_ARR);
  SjMockLsr *stk_lsr[512];
  SjMockLsr **new_lsr = stk_lsr;
  uint32_t i;

  if (n_new == 0) return;
  if (n_new <= 2u) {
    on_local_ref_fn on_lr = (on_local_ref_fn)(g_opt_pie + DST_OFF_RM3_ON_LOCAL_REF);
    for (i = 0; i < n_new; i++)
      on_lr(conn, new_reps[i], rm3);
    return;
  }

  if (n_new > 512u) {
    new_lsr = (SjMockLsr **)malloc((size_t)n_new * sizeof(SjMockLsr *));
    if (!new_lsr) {
      on_local_ref_fn on_lr = (on_local_ref_fn)(g_opt_pie + DST_OFF_RM3_ON_LOCAL_REF);
      for (i = 0; i < n_new; i++)
        on_lr(conn, new_reps[i], rm3);
      return;
    }
  }

  for (i = 0; i < n_new; i++) {
    SjMockLsr *lsr = (SjMockLsr *)op_new(0x18u);
    lsr->replica = new_reps[i];
    lsr->f8 = 0;
    lsr->f10 = 0;
    new_lsr[i] = lsr;
  }

  /* 1. Bulk merge into [conn+0x30] (OrderedList<LastSerializationResult*>). */
  {
    SjMockLsr **old_arr = *(SjMockLsr ***)(conn + 0x30);
    uint32_t n_old = *(const uint32_t *)(conn + 0x38);
    uint32_t cap = *(const uint32_t *)(conn + 0x3c);
    uint32_t need = n_old + n_new;
    uint32_t new_cap = (cap > 0u) ? cap : 16u;
    SjMockLsr **merged;
    uint32_t out_n;

    while (new_cap < need)
      new_cap *= 2u;
    merged = (SjMockLsr **)op_new_arr((size_t)new_cap * sizeof(SjMockLsr *));
    out_n = sj_conn_ol_bulk_merge(old_arr, n_old, new_lsr, n_new,
                                  merged, sj_replica_get_ref_idx);
    if (out_n == UINT32_MAX) {
      /* OOM inside qsort scratch: fall back to exact per-item OrderedList::Insert. */
      typedef uint32_t (*ol_ins_conn_fn)(void *list, void **key, SjMockLsr **val,
                                         uint8_t allow_dup, const char *file,
                                         uint32_t line, void *cmp_fn);
      ol_ins_conn_fn ol_ins = (ol_ins_conn_fn)(g_opt_pie + 0x30ed70UL);
      void *cmp_fn = (void *)(g_opt_pie + DST_OFF_RM3_CMP_REF_IDX);
      op_del_arr(merged);
      for (i = 0; i < n_new; i++) {
        void *k = new_lsr[i]->replica;
        ol_ins(conn + 0x30, &k, &new_lsr[i], 1, "RM3", 0xb4du, cmp_fn);
      }
    } else {
      if (old_arr) op_del_arr(old_arr);
      *(SjMockLsr ***)(conn + 0x30) = merged;
      *(uint32_t *)(conn + 0x38) = out_n;
      *(uint32_t *)(conn + 0x3c) = new_cap;
    }
  }

  /* 2. Bulk append into [conn+0x50] (List<LastSerializationResult*>) in exact order. */
  {
    SjMockLsr **arr50 = *(SjMockLsr ***)(conn + 0x50);
    uint32_t n50 = *(const uint32_t *)(conn + 0x58);
    uint32_t cap50 = *(const uint32_t *)(conn + 0x5c);
    uint32_t need50 = n50 + n_new;
    if (need50 > cap50) {
      uint32_t new_cap50 = (cap50 > 0u) ? cap50 : 16u;
      SjMockLsr **narr;
      while (new_cap50 < need50)
        new_cap50 *= 2u;
      narr = (SjMockLsr **)op_new_arr((size_t)new_cap50 * sizeof(SjMockLsr *));
      if (n50 > 0 && arr50)
        memcpy(narr, arr50, (size_t)n50 * sizeof(SjMockLsr *));
      if (arr50) op_del_arr(arr50);
      arr50 = narr;
      *(SjMockLsr ***)(conn + 0x50) = arr50;
      *(uint32_t *)(conn + 0x5c) = new_cap50;
    }
    memcpy(arr50 + n50, new_lsr, (size_t)n_new * sizeof(SjMockLsr *));
    *(uint32_t *)(conn + 0x58) = need50;
  }

  if (new_lsr != stk_lsr)
    free(new_lsr);
}

/* Opt 45A+45B: Fast Connection_RM3::AutoConstructByQuery (0x3103b0). */
static void sj_autoconstruct_by_query_hook(void *conn_ptr, void *rm3_ptr,
                                           int send_ts, uint64_t cur_time)
{
  typedef int  (*qcm_vfn)(void *conn);
  typedef void (*qrl_vfn)(void *conn, void *out_new, void *out_des);
  typedef uint32_t (*ol_get_idx_fn)(void *list, void **key, uint8_t *exists, void *cmp);
  typedef void (*ol_rem_at_fn)(void *list, uint32_t idx);
  typedef void (*send_constr_vfn)(void *conn, void *new_list, void *des_list,
                                  uint64_t p3, uint64_t p4, uint64_t p5,
                                  uint8_t send_ts_b, void *rm3, uint64_t cur_t);

  uint8_t *conn = (uint8_t *)conn_ptr;
  uint8_t *rm3 = (uint8_t *)rm3_ptr;
  void *const *vtbl = *(void *const *const *)conn;
  void *qcm_fn = vtbl[0x50 / sizeof(void *)];
  int mode = 1;

  if (qcm_fn != (void *)(g_opt_pie + DST_OFF_RM3_QCM_DEFAULT))
    mode = ((qcm_vfn)qcm_fn)(conn);

  /* Only accelerate mode == 2 (QUERY_REPLICA_FOR_CONSTRUCTION_AND_DESTRUCTION). */
  if (mode != 2) {
    g_orig_autoconstruct_by_query(conn_ptr, rm3_ptr, send_ts, cur_time);
    return;
  }

  {
    op_del_arr_fn op_del_arr = (op_del_arr_fn)(g_opt_pie + DST_OFF_OP_DEL_ARR);
    void *qrl_fn = vtbl[0x58 / sizeof(void *)];
    uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
    int set_cache = 0;

    /* 45A: Hoist FindClient cmask cache across BOTH QueryReplicaList & SendConstruction. */
    if (nm) {
      void *client = ((nm_find_client_fn)(g_opt_pie + DST_OFF_NM_FIND_CLIENT))(
          nm, conn + 0x20);
      if (client) {
        g_qrl_cached_sa_q0 = *(const uint64_t *)(conn + 0x20);
        g_qrl_cached_sa_w4 = *(const uint16_t *)(conn + 0x28);
        g_qrl_cached_cmask = *(const uint64_t *)((const uint8_t *)client + 0x1b0);
        g_qrl_cache_active = 1;
        set_cache = 1;
      }
    }

    /* Clear newReplicas ([conn+0x70]) and destroyReplicas ([conn+0x80]), exact match 0x3103ff..0x310464. */
    if (*(uint32_t *)(conn + 0x7c) != 0) {
      void *p = *(void **)(conn + 0x70);
      if (p) op_del_arr(p);
      *(void **)(conn + 0x70) = NULL;
      *(uint64_t *)(conn + 0x78) = 0;
    }
    if (*(uint32_t *)(conn + 0x8c) != 0) {
      void *p = *(void **)(conn + 0x80);
      if (p) op_del_arr(p);
      *(void **)(conn + 0x80) = NULL;
      *(uint64_t *)(conn + 0x88) = 0;
    }

    if (qrl_fn != (void *)(g_opt_pie + DST_OFF_RM3_QRL_DEFAULT))
      ((qrl_vfn)qrl_fn)(conn, conn + 0x70, conn + 0x80);

    /* 45B: Bulk OnLocalReference into [conn+0x30] and [conn+0x50]. */
    {
      uint32_t n_new = *(const uint32_t *)(conn + 0x78);
      if (n_new > 0)
        sj_conn_bulk_on_local_ref(conn, *(void *const **)(conn + 0x70), n_new, rm3);
    }

    /* Process destroyReplicas removals from [conn+0x30] and [conn+0x50] (exact match 0x31050e..0x3105c9). */
    {
      uint32_t n_des = *(const uint32_t *)(conn + 0x88);
      if (n_des > 0) {
        ol_get_idx_fn get_idx = (ol_get_idx_fn)(g_opt_pie + DST_OFF_RM3_OL_GET_IDX);
        ol_rem_at_fn rem_at = (ol_rem_at_fn)(g_opt_pie + DST_OFF_RM3_OL_REMOVE_AT);
        void *cmp_fn = (void *)(g_opt_pie + DST_OFF_RM3_CMP_REF_IDX);
        uint32_t i;
        for (i = 0; i < *(const uint32_t *)(conn + 0x88); i++) {
          void **des_arr = *(void ***)(conn + 0x80);
          uint8_t exists = 0;
          uint32_t idx = get_idx(conn + 0x30, &des_arr[i], &exists, cmp_fn);
          if (exists) {
            if (idx < *(const uint32_t *)(conn + 0x38))
              rem_at(conn + 0x30, idx);
            {
              uint32_t n50 = *(const uint32_t *)(conn + 0x58);
              if (n50 > 0) {
                void *target = (*(void ***)(conn + 0x80))[i];
                SjMockLsr **arr50 = *(SjMockLsr ***)(conn + 0x50);
                uint32_t j;
                for (j = 0; j < n50; j++) {
                  if (arr50[j]->replica == target) {
                    rem_at(conn + 0x50, j);
                    break;
                  }
                }
              }
            }
          }
        }
      }
    }

    /* Call SendConstruction (vtbl+0x78) while g_qrl_cache_active == 1! */
    vtbl = *(void *const *const *)conn;
    ((send_constr_vfn)vtbl[0x78 / sizeof(void *)])(
        conn, conn + 0x70, conn + 0x80,
        *(const uint64_t *)(rm3 + 0x18),
        *(const uint64_t *)(rm3 + 0x20),
        *(const uint64_t *)(rm3 + 0x08),
        (uint8_t)send_ts, rm3, cur_time);

    if (set_cache)
      g_qrl_cache_active = 0;
  }
}

static int install_opt_autoconstruct(void)
{
  /* 0x3103b0: endbr64; push r15 (6B stolen) */
  static const uint8_t p_ac[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x49,0x89,0xfd,0x41,0x54,0x55
  };
  static const uint8_t p_olr[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0x53,0x48,0x89
  };
  static const uint8_t p_rem[8] = {
    0x8b,0x47,0x08,0x83,0xe8,0x01,0x39,0xc6
  };
  static const uint8_t p_gidx[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56
  };
  static const uint8_t p_new[8] = {
    0xf3,0x0f,0x1e,0xfa, 0x48,0x83,0xec,0x10
  };
  static const uint8_t p_del[8] = {
    0xf3,0x0f,0x1e,0xfa, 0xe9,0xc7,0xff,0xff
  };
  void *orig_ac = NULL;

  if (!opt_verify_bytes(DST_OFF_RM3_ON_LOCAL_REF, p_olr, sizeof(p_olr), "rm3_on_local_ref") ||
      !opt_verify_bytes(DST_OFF_RM3_OL_REMOVE_AT, p_rem, sizeof(p_rem), "rm3_ol_remove_at") ||
      !opt_verify_bytes(DST_OFF_RM3_OL_GET_IDX, p_gidx, sizeof(p_gidx), "rm3_ol_get_idx") ||
      !opt_verify_bytes(DST_OFF_OP_NEW, p_new, sizeof(p_new), "op_new_r10") ||
      !opt_verify_bytes(DST_OFF_OP_DEL_ARR, p_del, sizeof(p_del), "op_del_arr_r10"))
    return 0;

  if (opt_install_callorig(DST_OFF_RM3_AUTOCONSTRUCT_QUERY, p_ac, 6,
                           (void *)sj_autoconstruct_by_query_hook, &orig_ac,
                           "rm3_autoconstruct_by_query")) {
    g_orig_autoconstruct_by_query = (autoconstruct_by_query_fn)orig_ac;
    return 1;
  }
  return 0;
}

static void sj_query_replica_list_hook(void *conn, void *out_construct,
                                       void *out_destroy)
{
  if (g_opt_vismask_on && g_opt_fast_addnet) {
    sj_query_replica_list_fast(conn, out_construct, out_destroy);
    return;
  }

  if (g_opt_vismask_on) {
    uint8_t *nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
    if (nm) {
      void *rm = *(void **)(nm + 0x250);
      nm_find_client_fn find_cli = (nm_find_client_fn)(g_opt_pie + DST_OFF_NM_FIND_CLIENT);
      void *client = find_cli(nm, (uint8_t *)conn + 0x20);
      if (client && rm) {
        uint64_t cmask = *(const uint64_t *)((const uint8_t *)client + 0x1b0);
        if (cmask != 0) {
          int slot = __builtin_ctzll(cmask);
          if (rm != g_rm_ptr) {
            g_rm_ptr = rm;
            g_rm_active_slots = 0;
            sj_rm_set_clear(&g_rm_set);
            sj_rm_staging_reset_all();
          }
          if (!(g_rm_active_slots & (1ULL << slot))) {
            sj_rm_materialize_slot(rm, slot);
          } else {
            sj_rm_flush_staging_slot(rm, slot);
          }
        }
      }
    }
  }

  g_orig_query_rep_list(conn, out_construct, out_destroy);
}

static int install_opt_vismask(void)
{
  /* 0x26f4c0: endbr64; push r15; mov ecx, 0xb4 (7B stolen) */
  static const uint8_t p_qrl[11] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0xb9,0xb4,0x00,0x00,0x00
  };
  static const uint8_t p_remall[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x4c,0x8d, 0xa7,0xa8,0x1c,0x00
  };
  static const uint8_t p_vis[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0xbf, 0x01,0x00,0x00,0x00
  };
  static const uint8_t p_reset[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x31,0xc9, 0xba,0x01,0x00,0x00
  };

  if (!opt_verify_bytes(DST_OFF_QUERY_REP_LIST, p_qrl, sizeof(p_qrl), "query_replica_list"))
    return 0;

  if (!opt_verify_bytes(DST_OFF_RM_REM_ALL, p_remall, sizeof(p_remall), "rm_remove_all") ||
      !opt_verify_bytes(DST_OFF_RM_UPDATE_VIS, p_vis, sizeof(p_vis), "rm_update_vis") ||
      !opt_verify_bytes(DST_OFF_RM_RESET_SLOTS, p_reset, sizeof(p_reset), "rm_reset_slots") ||
      !opt_verify_vtable_slot(DST_OFF_RM_VTBL + 0x00, DST_OFF_RM_DTOR, "rm_dtor") ||
      !opt_verify_vtable_slot(DST_OFF_RM_VTBL + 0x08, DST_OFF_RM_DEL_DTOR, "rm_del_dtor"))
    return 0;

  void *orig_qrl = NULL;
  if (!opt_install_callorig(DST_OFF_QUERY_REP_LIST, p_qrl, 7,
                            (void *)sj_query_replica_list_hook, &orig_qrl,
                            "query_replica_list"))
    return 0;
  g_orig_query_rep_list = (query_rep_list_fn)orig_qrl;

  {
    void *old_d0 = NULL, *old_d1 = NULL;
    if (opt_install_dropin(DST_OFF_RM_REM_ALL, p_remall, sizeof(p_remall),
                           (void *)sj_rm_remove_from_all_maps, "rm_remove_all") &&
        opt_install_dropin(DST_OFF_RM_UPDATE_VIS, p_vis, sizeof(p_vis),
                           (void *)sj_rm_update_vis_mask, "rm_update_vis") &&
        opt_install_dropin(DST_OFF_RM_RESET_SLOTS, p_reset, sizeof(p_reset),
                           (void *)sj_rm_reset_client_slots, "rm_reset_slots") &&
        opt_patch_vtable_slot(DST_OFF_RM_VTBL + 0x00, DST_OFF_RM_DTOR,
                              (void *)sj_rm_dtor_hook, &old_d0, "rm_dtor") &&
        opt_patch_vtable_slot(DST_OFF_RM_VTBL + 0x08, DST_OFF_RM_DEL_DTOR,
                              (void *)sj_rm_del_dtor_hook, &old_d1, "rm_del_dtor")) {
      g_orig_rm_dtor = (rm_dtor_fn)old_d0;
      g_orig_rm_del_dtor = (rm_dtor_fn)old_d1;
      g_opt_vismask_on = 1;
      return 1;
    }
  }
  return 0;
}

