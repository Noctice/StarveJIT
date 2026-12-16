/* =========================================================================
** Opt 17: Zero-Copy SpatialHash Cell Iteration + Sim::FindEntities rawgeti
** ========================================================================= */

/* Exact lower_bound on (cx, cz) matching 0x1b5f80 (used by Opt 17, 44, 60A, 60C). */
SJ_OPT_API const SjSpatialCell *sj_spatial_lower_bound(const SjSpatialCell *begin,
                                                       const SjSpatialCell *end,
                                                       int32_t cx, int32_t cz)
{
  size_t lo = 0, hi = (end > begin) ? (size_t)(end - begin) : 0;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    const SjSpatialCell *c = &begin[mid];
    if (c->cx < cx || (c->cx == cx && c->cz < cz))
      lo = mid + 1;
    else
      hi = mid;
  }
  return begin + lo;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API const SjSpatialCell *sj_spatial_find_cell(const SjSpatialCell *begin,
                                                     const SjSpatialCell *end,
                                                     int32_t cx, int32_t cz)
{
  const SjSpatialCell *c = sj_spatial_lower_bound(begin, end, cx, cz);
  if (c < end && c->cx == cx && c->cz == cz)
    return c;
  return NULL;
}
#endif

#ifndef STARVEJIT_OPT_UNIT_TEST
static void sj_sim_find_entities_fill(lua_State *L, int ents_idx,
                                      uint8_t *const *begin,
                                      uint8_t *const *end)
{
  ptrdiff_t cnt = end - begin;
  int has_mt;

  if (cnt <= 0) {
    lua_createtable(L, 0, 0);
    return;
  }

  has_mt = lua_getmetatable(L, ents_idx);
  if (has_mt) lua_pop(L, 1);

#ifdef STARVEJIT_HAS_TABLE_HELPERS
  if (!has_mt && cnt <= (ptrdiff_t)INT32_MAX) {
    uint32_t stack_buf[1024];
    uint32_t *guids = stack_buf;
    ptrdiff_t i;
    if (cnt > 1024)
      guids = (uint32_t *)malloc((size_t)cnt * sizeof(uint32_t));
    if (guids) {
      for (i = 0; i < cnt; i++)
        guids[i] = *(const uint32_t *)(begin[i] + 0x08);
      starvejit_table_gather_ints(L, ents_idx, guids, (int)cnt);
      if (guids != stack_buf)
        free(guids);
      return;
    }
  }
#endif

  lua_createtable(L, (cnt > (ptrdiff_t)INT32_MAX) ? INT32_MAX : (int)cnt, 0);
  {
    int out_i = 1;
    uint8_t *const *it;
    if (!has_mt) {
      for (it = begin; it < end; it++, out_i++) {
        uint32_t guid = *(const uint32_t *)((*it) + 0x08);
        if (guid <= (uint32_t)INT32_MAX) {
          lua_rawgeti(L, ents_idx, (int)guid);
        } else {
          lua_pushnumber(L, (lua_Number)guid);
          lua_rawget(L, ents_idx);
        }
        lua_rawseti(L, -2, out_i);
      }
    } else {
      for (it = begin; it < end; it++, out_i++) {
        uint32_t guid = *(const uint32_t *)((*it) + 0x08);
        lua_pushnumber(L, (lua_Number)guid);
        lua_gettable(L, ents_idx);
        lua_rawseti(L, -2, out_i);
      }
    }
  }
}
#endif

static int install_opt_find_entities(void)
{
  /* 0x1be95c in cEntityManager::FindEntities (zero-copy SpatialHash cell) */
  static const uint8_t p_fe_copy[16] = {
    0x48,0x8b,0x43,0x10,0x48,0x8b,0x73,0x08,0x48,0x89,0xc7,0x48,0x29,0xf7,0x48,0x89
  };
  static const uint8_t p_fe_post[12] = {
    0x48,0x85,0xed,0x0f,0x84,0x47,0xfd,0xff,0xff,0x48,0x89,0xef
  };
  /* 0x1be95c inline zero-copy replacement (38 bytes):
       mov rbp, [rbx+0x08]           ; cell->begin
       mov rcx, [rbx+0x10]           ; cell->end
       cmp rbp, rcx
       je  0x1be8f7                  ; empty cell -> next cell (rel32 = -0x76)
       mov [rsp+0x50], rcx           ; loop end
       mov [rsp+0x70], r13           ; save SpatialHash*
       mov qword ptr [rsp+0x78], 0   ; NULL -> skip operator delete at 0x1beba7
       jmp 0x1be9d8                  ; enter stock entity loop (rel8 = +0x56) */
  static const uint8_t patch_fe_copy[38] = {
    0x48,0x8b,0x6b,0x08,
    0x48,0x8b,0x4b,0x10,
    0x48,0x39,0xcd,
    0x0f,0x84,0x8a,0xff,0xff,0xff,
    0x48,0x89,0x4c,0x24,0x50,
    0x4c,0x89,0x6c,0x24,0x70,
    0x48,0xc7,0x44,0x24,0x78,0x00,0x00,0x00,0x00,
    0xeb,0x56
  };

  /* 0x1b6f52 in UpdateEntitySleepState / CheckSleepers (zero-copy cell) */
  static const uint8_t p_cs_copy[16] = {
    0x48,0x8b,0x45,0x10,0x48,0x8b,0x75,0x08,0x48,0x89,0xc7,0x48,0x29,0xf7,0x48,0x89
  };
  /* 0x1b6f52 inline zero-copy replacement (27 bytes):
       mov r15, [rbp+0x08]           ; cur = cell->begin
       mov rax, [rbp+0x10]           ; end = cell->end
       cmp r15, rax
       je  0x1b6efb                  ; empty cell -> next cell (rel32 = -0x68)
       mov r12d, ebx                 ; save cell_x
       mov rbx, rax                  ; end ptr
       xor ebp, ebp                  ; NULL -> skip operator delete on both exits
       jmp 0x1b6fd5                  ; enter stock functor loop (rel8 = +0x68) */
  static const uint8_t patch_cs_copy[27] = {
    0x4c,0x8b,0x7d,0x08,
    0x48,0x8b,0x45,0x10,
    0x49,0x39,0xc7,
    0x0f,0x84,0x98,0xff,0xff,0xff,
    0x41,0x89,0xdc,
    0x48,0x89,0xc3,
    0x31,0xed,
    0xeb,0x68
  };

  int ok = 0;

  if (opt_verify_bytes(DST_OFF_EM_FIND_ENT_COPY, p_fe_copy, sizeof(p_fe_copy), "find_ent_copy") &&
      opt_verify_bytes(DST_OFF_EM_FIND_ENT_POST_DEL, p_fe_post, sizeof(p_fe_post), "find_ent_post")) {
    /* Verify full 38B room by checking copy head (0x1be95c..0x1be9cf is 115B). */
    long pagesz = sysconf(_SC_PAGESIZE);
    uint8_t *site = (uint8_t *)(g_opt_pie + DST_OFF_EM_FIND_ENT_COPY);
    uintptr_t pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
    uintptr_t pend = (((uintptr_t)site + sizeof(patch_fe_copy)) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
    if (mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_WRITE | PROT_EXEC) == 0) {
      memcpy(site, patch_fe_copy, sizeof(patch_fe_copy));
      __builtin___clear_cache((char *)site, (char *)(site + sizeof(patch_fe_copy)));
      mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
      ok = 1;
    }
  }

  if (opt_verify_bytes(DST_OFF_EM_SLEEP_CHECK_COPY, p_cs_copy, sizeof(p_cs_copy), "check_sleep_copy")) {
    long pagesz = sysconf(_SC_PAGESIZE);
    uint8_t *site = (uint8_t *)(g_opt_pie + DST_OFF_EM_SLEEP_CHECK_COPY);
    uintptr_t pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
    uintptr_t pend = (((uintptr_t)site + sizeof(patch_cs_copy)) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
    if (mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_WRITE | PROT_EXEC) == 0) {
      memcpy(site, patch_cs_copy, sizeof(patch_cs_copy));
      __builtin___clear_cache((char *)site, (char *)(site + sizeof(patch_cs_copy)));
      mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
      ok = 1;
    }
  }

#ifndef STARVEJIT_OPT_UNIT_TEST
  {
    /* Opt 20B: patch at 0x1ce89e (before stock lua_createtable at 0x1ce8b4)
       so starvejit_table_gather_ints creates the result table once. */
    static const uint8_t p_sfe_create[16] = {
      0x48,0x8b,0x74,0x24,0x38,0x31,0xd2,0x48,0x89,0xef,0x48,0x2b,0x74,0x24,0x30,0x41
    };
    static const uint8_t p_sfe_after[12] = {
      0x48,0x89,0xef,0x44,0x89,0xe6,0xe8,0x83,0x18,0x25,0x00,0x48
    };
    if (opt_verify_bytes(DST_OFF_SIM_FIND_ENT_CREATE, p_sfe_create, sizeof(p_sfe_create), "sim_find_ent_create") &&
        opt_verify_bytes(DST_OFF_SIM_FIND_ENT_AFTER, p_sfe_after, sizeof(p_sfe_after), "sim_find_ent_after")) {
      uint8_t *stub = opt_tramp_alloc(48);
      if (stub) {
        uintptr_t fn_fill = (uintptr_t)sj_sim_find_entities_fill;
        intptr_t rel = (intptr_t)((g_opt_pie + DST_OFF_SIM_FIND_ENT_AFTER) - (uintptr_t)(stub + 35));
        if (rel >= INT32_MIN && rel <= INT32_MAX) {
          int32_t r32 = (int32_t)rel;
          /* Stub (35 bytes):
               mov r12d, eax; mov rdi, rbp; mov esi, eax;
               mov rdx, [rsp+0x30]; mov rcx, [rsp+0x38];
               movabs rax, sj_sim_find_entities_fill; call rax; jmp 0x1ce932 */
          memset(stub, 0x90, 48);
          stub[0]  = 0x41; stub[1]  = 0x89; stub[2]  = 0xc4;
          stub[3]  = 0x48; stub[4]  = 0x89; stub[5]  = 0xef;
          stub[6]  = 0x89; stub[7]  = 0xc6;
          stub[8]  = 0x48; stub[9]  = 0x8b; stub[10] = 0x54; stub[11] = 0x24; stub[12] = 0x30;
          stub[13] = 0x48; stub[14] = 0x8b; stub[15] = 0x4c; stub[16] = 0x24; stub[17] = 0x38;
          stub[18] = 0x48; stub[19] = 0xb8;
          memcpy(stub + 20, &fn_fill, sizeof(fn_fill));
          stub[28] = 0xff; stub[29] = 0xd0;
          stub[30] = 0xe9;
          memcpy(stub + 31, &r32, sizeof(r32));
          if (opt_patch_mid_jmp(DST_OFF_SIM_FIND_ENT_CREATE, p_sfe_create,
                                sizeof(p_sfe_create), stub, 7, "sim_find_ent_create"))
            ok = 1;
        }
      }
    }
  }
#endif

  return ok;
}

/* =========================================================================
** Opt 60A: Fast SimProxy::FindEntities (0x1ce700) — Direct GCtab Tag Parse,
**          512-slot SDBM Tag Hash Cache, Column-Wise SpatialHash Scan,
**          Inline SSE2 Tag Match, L1 Scalar dist2 Sort, Cached Ents Gather
** ========================================================================= */

#define SJ_FIND_ENT_MAX_TAGS         16u
#define SJ_FIND_ENT_CLASSIFIED_HASH  0x321a0c13U

SJ_OPT_API uint8_t sj_tagset_has_tag_u32(const uint32_t *arr, uint32_t n,
                                         uint32_t target);

SJ_OPT_API int sj_find_ent_add_tag_unique(uint32_t *tags, uint32_t *io_cnt,
                                          uint32_t cap, uint32_t tag)
{
  uint32_t n = *io_cnt;
  uint32_t i;
  for (i = 0; i < n; i++) {
    if (tags[i] == tag)
      return 1;
  }
  if (n >= cap)
    return 0;
  tags[n] = tag;
  *io_cnt = n + 1u;
  return 1;
}

/* Exact match to SimProxy::FindEntities 0x1ce7eb..0x1cea40:
   If neither musttags nor mustoneoftags contains CLASSIFIED (0x321a0c13),
   automatically exclude CLASSIFIED by adding it to canttags. */
SJ_OPT_API void sj_find_ent_apply_classified_rule(const uint32_t *must, uint32_t n_must,
                                                  uint32_t *cant, uint32_t *io_n_cant,
                                                  uint32_t cant_cap,
                                                  const uint32_t *oneof, uint32_t n_oneof)
{
  uint32_t i;
  for (i = 0; i < n_must; i++) {
    if (must[i] == SJ_FIND_ENT_CLASSIFIED_HASH)
      return;
  }
  for (i = 0; i < n_oneof; i++) {
    if (oneof[i] == SJ_FIND_ENT_CLASSIFIED_HASH)
      return;
  }
  (void)sj_find_ent_add_tag_unique(cant, io_n_cant, cant_cap,
                                   SJ_FIND_ENT_CLASSIFIED_HASH);
}

/* Exact match to cEntityManager::FindEntities 0x1bea67..0x1beac6:
   1. oneof (if non-empty): entity must have at least one tag in oneof.
   2. must  (if non-empty): entity must have all tags in must.
   3. cant  (if non-empty): entity must have none of the tags in cant. */
SJ_OPT_API int sj_find_ent_match_tags_u32(const uint32_t *etags, uint32_t ecnt,
                                          const uint32_t *must, uint32_t n_must,
                                          const uint32_t *cant, uint32_t n_cant,
                                          const uint32_t *oneof, uint32_t n_oneof)
{
  uint32_t i;
  if (n_oneof > 0) {
    int hit = 0;
    if (ecnt == 0)
      return 0;
    for (i = 0; i < n_oneof; i++) {
      if (sj_tagset_has_tag_u32(etags, ecnt, oneof[i])) {
        hit = 1;
        break;
      }
    }
    if (!hit)
      return 0;
  }
  if (n_must > 0) {
    if (ecnt < n_must)
      return 0;
    for (i = 0; i < n_must; i++) {
      if (!sj_tagset_has_tag_u32(etags, ecnt, must[i]))
        return 0;
    }
  }
  if (n_cant > 0 && ecnt > 0) {
    for (i = 0; i < n_cant; i++) {
      if (sj_tagset_has_tag_u32(etags, ecnt, cant[i]))
        return 0;
    }
  }
  return 1;
}

static int sj_find_ent_item_qcmp(const void *pa, const void *pb)
{
  const SjFindEntItem *a = (const SjFindEntItem *)pa;
  const SjFindEntItem *b = (const SjFindEntItem *)pb;
  if (a->dist2 < b->dist2) return -1;
  if (a->dist2 > b->dist2) return 1;
  return 0;
}

static void sj_find_ent_insertion_sort(SjFindEntItem *a, size_t n)
{
  size_t i;
  for (i = 1u; i < n; i++) {
    SjFindEntItem key = a[i];
    size_t j = i;
    while (j > 0 && key.dist2 < a[j - 1u].dist2) {
      a[j] = a[j - 1u];
      j--;
    }
    a[j] = key;
  }
}

static void sj_find_ent_qsort_rec(SjFindEntItem *a, size_t n, int depth)
{
  while (n > 20u) {
    size_t mid, i, j;
    float pivot;
    SjFindEntItem tmp;
    if (depth <= 0) {
      qsort(a, n, sizeof(SjFindEntItem), sj_find_ent_item_qcmp);
      return;
    }
    depth--;
    mid = n >> 1;
    if (a[mid].dist2 < a[0].dist2) { tmp = a[0]; a[0] = a[mid]; a[mid] = tmp; }
    if (a[n - 1u].dist2 < a[0].dist2) { tmp = a[0]; a[0] = a[n - 1u]; a[n - 1u] = tmp; }
    if (a[n - 1u].dist2 < a[mid].dist2) { tmp = a[mid]; a[mid] = a[n - 1u]; a[n - 1u] = tmp; }
    pivot = a[mid].dist2;
    i = 0;
    j = n - 1u;
    for (;;) {
      while (a[i].dist2 < pivot) i++;
      while (pivot < a[j].dist2) j--;
      if (i >= j) break;
      tmp = a[i]; a[i] = a[j]; a[j] = tmp;
      i++;
      j--;
    }
    if (j + 1u < n - (j + 1u)) {
      sj_find_ent_qsort_rec(a, j + 1u, depth);
      a += j + 1u;
      n -= j + 1u;
    } else {
      sj_find_ent_qsort_rec(a + j + 1u, n - (j + 1u), depth);
      n = j + 1u;
    }
  }
  if (n > 1u)
    sj_find_ent_insertion_sort(a, n);
}

/* Opt 73B: 4-pass 8-bit LSD radix sort with automatic trivial-byte pass-skip
   (effectively 2-3 passes on typical FindEntities dist2 ranges). Stable and
   bit-exact to IEEE-754 float <= ordering for all non-negative dist2 >= 0.0f. */
SJ_OPT_API void sj_find_ent_radix_sort_r30(SjFindEntItem *items, size_t n)
{
  uint32_t cnt[4][256];
  /* Sorting is a leaf operation: no Lua or host callbacks while borrowed.
     Keep this separate from query results, which survive Lua allocation. */
  static _Thread_local SjFindEntItem radix_tmp[2048];
  SjFindEntItem *tmp = radix_tmp;
  SjFindEntItem *src = items;
  SjFindEntItem *dst;
  int heap_tmp = 0;
  size_t i;
  int p;

  if (!items || n <= 1u)
    return;
  if (n > sizeof(radix_tmp) / sizeof(radix_tmp[0])) {
    tmp = (SjFindEntItem *)malloc(n * sizeof(SjFindEntItem));
    if (!tmp) {
      sj_find_ent_qsort_rec(items, n, 32);
      return;
    }
    heap_tmp = 1;
  }

  memset(cnt, 0, sizeof(cnt));
  for (i = 0u; i < n; i++) {
    uint32_t k;
    memcpy(&k, &items[i].dist2, sizeof(k));
    if (k == 0x80000000u) k = 0u; /* normalize -0.0f -> +0.0f */
    cnt[0][k & 0xffu]++;
    cnt[1][(k >> 8) & 0xffu]++;
    cnt[2][(k >> 16) & 0xffu]++;
    cnt[3][(k >> 24) & 0xffu]++;
  }

  dst = tmp;
  for (p = 0; p < 4; p++) {
    uint32_t *c = cnt[p];
    uint32_t sum = 0u;
    int b, skip = 0;
    for (b = 0; b < 256; b++) {
      uint32_t v = c[b];
      if (v == (uint32_t)n) { skip = 1; break; }
      c[b] = sum;
      sum += v;
    }
    if (skip) continue;
    {
      unsigned shift = (unsigned)(p * 8);
      for (i = 0u; i < n; i++) {
        uint32_t k;
        memcpy(&k, &src[i].dist2, sizeof(k));
        if (k == 0x80000000u) k = 0u;
        dst[c[(k >> shift) & 0xffu]++] = src[i];
      }
      {
        SjFindEntItem *sw = src;
        src = dst;
        dst = sw;
      }
    }
  }

  if (src != items)
    memcpy(items, src, n * sizeof(SjFindEntItem));
  if (heap_tmp)
    free(tmp);
}

SJ_OPT_API void sj_find_ent_sort_items(SjFindEntItem *items, size_t n)
{
  if (!items || n <= 1u)
    return;
  if (n <= 24u) {
    sj_find_ent_insertion_sort(items, n);
    return;
  }
  if (g_opt_findents_v4_r30 && n >= 48u) {
    sj_find_ent_radix_sort_r30(items, n);
    return;
  }
  sj_find_ent_qsort_rec(items, n, 32);
}

/* Opt 61D-2: Inline SSE2 tag search shared by sj_find_ent_match_tags_u32 & scan loop. */
static inline int sj_find_ent_has_tag_inline(const uint32_t *arr, uint32_t n,
                                             uint32_t target)
{
  uint32_t i = 0;
  if (n >= 4u) {
    __m128i vt = _mm_set1_epi32((int)target);
    for (; i + 4u <= n; i += 4u) {
      __m128i v = _mm_loadu_si128((const __m128i *)(arr + i));
      if (_mm_movemask_epi8(_mm_cmpeq_epi32(v, vt)) != 0)
        return 1;
    }
  }
  for (; i < n; i++) {
    if (arr[i] == target)
      return 1;
  }
  return 0;
}

static inline int sj_find_ent_match_tags_inline(const uint32_t *etags, uint32_t ecnt,
                                                const uint32_t *must, uint32_t n_must,
                                                const uint32_t *cant, uint32_t n_cant,
                                                const uint32_t *oneof, uint32_t n_oneof)
{
  uint32_t i;
  if (n_oneof > 0) {
    int hit = 0;
    if (ecnt == 0)
      return 0;
    for (i = 0; i < n_oneof; i++) {
      if (sj_find_ent_has_tag_inline(etags, ecnt, oneof[i])) {
        hit = 1;
        break;
      }
    }
    if (!hit)
      return 0;
  }
  if (n_must > 0) {
    if (ecnt < n_must)
      return 0;
    for (i = 0; i < n_must; i++) {
      if (!sj_find_ent_has_tag_inline(etags, ecnt, must[i]))
        return 0;
    }
  }
  if (n_cant > 0 && ecnt > 0) {
    for (i = 0; i < n_cant; i++) {
      if (sj_find_ent_has_tag_inline(etags, ecnt, cant[i]))
        return 0;
    }
  }
  return 1;
}

/* Opt 61D-1: 8-slot GC-safe & mutation-safe FindEntities tag-table cache.
   Validates (tab, asize, n_elems) AND every element's (GCstr* ptr, hash, len)
   so in-place table mutations and GC pointer reuse are 100% impossible. */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_FE_TAG_TAB_CACHE_SIZE 8u
#define SJ_FE_TAG_TAB_MAX_ELEMS  8u

typedef struct SjFeTagTabSlot {
  const void *tab;
  uint32_t    asize;
  uint32_t    n_elems;
  uint32_t    n_tags;
  uint8_t     valid;
  const void *str_ptrs[SJ_FE_TAG_TAB_MAX_ELEMS];
  uint32_t    str_hashes[SJ_FE_TAG_TAB_MAX_ELEMS];
  uint32_t    str_lens[SJ_FE_TAG_TAB_MAX_ELEMS];
  uint32_t    tags[SJ_FE_TAG_TAB_MAX_ELEMS];
} SjFeTagTabSlot;

typedef struct SjFeTagTabCache {
  SjFeTagTabSlot slots[SJ_FE_TAG_TAB_CACHE_SIZE];
  uint32_t       next_evict;
} SjFeTagTabCache;
#endif

SJ_OPT_API int sj_fe_tag_tab_cache_lookup(const SjFeTagTabCache *cache,
                                          const void *tab,
                                          uint32_t asize, uint32_t n_elems,
                                          const void *const *str_ptrs,
                                          const uint32_t *str_hashes,
                                          const uint32_t *str_lens,
                                          uint32_t *out_tags, uint32_t *out_cnt,
                                          uint32_t max_tags)
{
  uint32_t i, j;
  if (!cache || !tab || n_elems == 0 || n_elems > SJ_FE_TAG_TAB_MAX_ELEMS)
    return 0;
  for (i = 0; i < SJ_FE_TAG_TAB_CACHE_SIZE; i++) {
    const SjFeTagTabSlot *sl = &cache->slots[i];
    if (!sl->valid || sl->tab != tab || sl->asize != asize || sl->n_elems != n_elems)
      continue;
    if (sl->n_tags > max_tags)
      return 0;
    for (j = 0; j < n_elems; j++) {
      if (sl->str_ptrs[j] != str_ptrs[j] ||
          sl->str_hashes[j] != str_hashes[j] ||
          sl->str_lens[j] != str_lens[j])
        break;
    }
    if (j == n_elems) {
      memcpy(out_tags, sl->tags, sl->n_tags * sizeof(uint32_t));
      *out_cnt = sl->n_tags;
      return 1;
    }
  }
  return 0;
}

SJ_OPT_API void sj_fe_tag_tab_cache_insert(SjFeTagTabCache *cache,
                                           const void *tab,
                                           uint32_t asize, uint32_t n_elems,
                                           const void *const *str_ptrs,
                                           const uint32_t *str_hashes,
                                           const uint32_t *str_lens,
                                           const uint32_t *tags, uint32_t n_tags)
{
  uint32_t i, slot_idx;
  SjFeTagTabSlot *sl;
  if (!cache || !tab || n_elems == 0 || n_elems > SJ_FE_TAG_TAB_MAX_ELEMS ||
      n_tags > SJ_FE_TAG_TAB_MAX_ELEMS)
    return;
  slot_idx = SJ_FE_TAG_TAB_CACHE_SIZE;
  for (i = 0; i < SJ_FE_TAG_TAB_CACHE_SIZE; i++) {
    if (cache->slots[i].valid && cache->slots[i].tab == tab) {
      slot_idx = i;
      break;
    }
  }
  if (slot_idx == SJ_FE_TAG_TAB_CACHE_SIZE) {
    slot_idx = cache->next_evict & (SJ_FE_TAG_TAB_CACHE_SIZE - 1u);
    cache->next_evict = slot_idx + 1u;
  }
  sl = &cache->slots[slot_idx];
  sl->tab = tab;
  sl->asize = asize;
  sl->n_elems = n_elems;
  sl->n_tags = n_tags;
  sl->valid = 1u;
  memcpy(sl->str_ptrs, str_ptrs, n_elems * sizeof(const void *));
  memcpy(sl->str_hashes, str_hashes, n_elems * sizeof(uint32_t));
  memcpy(sl->str_lens, str_lens, n_elems * sizeof(uint32_t));
  if (n_tags > 0)
    memcpy(sl->tags, tags, n_tags * sizeof(uint32_t));
}

/* Opt 73B-3: 64-slot direct-mapped tag-table cache replacing 8-entry linear scan. */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_FE_TAG_TAB_HT64_SIZE 64u
#define SJ_FE_TAG_TAB_HT64_MASK (SJ_FE_TAG_TAB_HT64_SIZE - 1u)

typedef struct SjFeTagTabHt64 {
  SjFeTagTabSlot slots[SJ_FE_TAG_TAB_HT64_SIZE];
} SjFeTagTabHt64;
#endif

static inline uint32_t sj_fe_tag_tab_ht64_idx(const void *tab)
{
  uintptr_t u = (uintptr_t)tab;
  return (uint32_t)(((u >> 4) ^ (u >> 10)) & SJ_FE_TAG_TAB_HT64_MASK);
}

SJ_OPT_API int sj_fe_tag_tab_ht64_lookup_r30(const SjFeTagTabHt64 *cache,
                                             const void *tab,
                                             uint32_t asize, uint32_t n_elems,
                                             const void *const *str_ptrs,
                                             const uint32_t *str_hashes,
                                             const uint32_t *str_lens,
                                             uint32_t *out_tags, uint32_t *out_cnt,
                                             uint32_t max_tags)
{
  const SjFeTagTabSlot *sl;
  uint32_t j;
  if (!cache || !tab || n_elems == 0 || n_elems > SJ_FE_TAG_TAB_MAX_ELEMS)
    return 0;
  sl = &cache->slots[sj_fe_tag_tab_ht64_idx(tab)];
  if (!sl->valid || sl->tab != tab || sl->asize != asize || sl->n_elems != n_elems)
    return 0;
  if (sl->n_tags > max_tags)
    return 0;
  for (j = 0u; j < n_elems; j++) {
    if (sl->str_ptrs[j] != str_ptrs[j] ||
        sl->str_hashes[j] != str_hashes[j] ||
        sl->str_lens[j] != str_lens[j])
      return 0;
  }
  memcpy(out_tags, sl->tags, sl->n_tags * sizeof(uint32_t));
  *out_cnt = sl->n_tags;
  return 1;
}

SJ_OPT_API void sj_fe_tag_tab_ht64_insert_r30(SjFeTagTabHt64 *cache,
                                              const void *tab,
                                              uint32_t asize, uint32_t n_elems,
                                              const void *const *str_ptrs,
                                              const uint32_t *str_hashes,
                                              const uint32_t *str_lens,
                                              const uint32_t *tags, uint32_t n_tags)
{
  SjFeTagTabSlot *sl;
  if (!cache || !tab || n_elems == 0 || n_elems > SJ_FE_TAG_TAB_MAX_ELEMS ||
      n_tags > SJ_FE_TAG_TAB_MAX_ELEMS)
    return;
  sl = &cache->slots[sj_fe_tag_tab_ht64_idx(tab)];
  sl->tab = tab;
  sl->asize = asize;
  sl->n_elems = n_elems;
  sl->n_tags = n_tags;
  sl->valid = 1u;
  memcpy(sl->str_ptrs, str_ptrs, n_elems * sizeof(const void *));
  memcpy(sl->str_hashes, str_hashes, n_elems * sizeof(uint32_t));
  memcpy(sl->str_lens, str_lens, n_elems * sizeof(uint32_t));
  if (n_tags > 0)
    memcpy(sl->tags, tags, n_tags * sizeof(uint32_t));
}

/* Packed snapshots hold a conservative tag mask and the cell traversal
   order. Position and membership changes invalidate the snapshot. Additions
   are represented by the accumulated mask or a new cell epoch. */
#define SJ_FE_CELL_SNAP_SLOTS   64u
#define SJ_FE_CELL_SNAP_MASK    (SJ_FE_CELL_SNAP_SLOTS - 1u)
#define SJ_FE_CELL_SNAP_MAX_ENT 2048u

typedef struct SjFePackedEntR31 {
  float x, y, z;
  uint32_t guid;
  uint64_t bloom64;
  const uint8_t *ent;
} SjFePackedEntR31;

/* Dense cells are searched many times between position updates. Keep
   candidate indices for sparse positive tag conditions, in traversal
   order. A removal can only leave extra candidates. The regular scan
   checks their live tag arrays, exclusions and retirement every time.
   When an addition could introduce a new candidate, bypass this index
   until the owning snapshot is rebuilt. */
#define SJ_FE_INDEX_SLOTS 8u
#define SJ_FE_INDEX_LIMIT 32u
typedef struct SjFeTagIndex {
  uint32_t first, second;
  uint16_t count;
  uint16_t positions[SJ_FE_INDEX_LIMIT];
} SjFeTagIndex;

typedef struct SjFeCellSnapSlotR31 {
  const SjSpatialCell *cell;
  void *const *cell_begin;
  void *const *cell_end;
  uint64_t epoch;
  uint64_t pos_epoch;
  uint32_t count;
  uint32_t cap;
  SjFePackedEntR31 *items;
  unsigned nindex;
  SjFeTagIndex index[SJ_FE_INDEX_SLOTS];
} SjFeCellSnapSlotR31;

static SjFeCellSnapSlotR31 g_fe_cell_snaps[SJ_FE_CELL_SNAP_SLOTS];

static void sj_fe_cell_snap_clear_r31(int free_mem)
{
  uint32_t i;
  sj_fe_global_inval_r34();
  for (i = 0u; i < SJ_FE_CELL_SNAP_SLOTS; i++) {
    g_fe_cell_snaps[i].cell = NULL;
    g_fe_cell_snaps[i].cell_begin = NULL;
    g_fe_cell_snaps[i].cell_end = NULL;
    g_fe_cell_snaps[i].epoch = 0ULL;
    g_fe_cell_snaps[i].pos_epoch = 0ULL;
    g_fe_cell_snaps[i].count = 0u;
    if (free_mem && g_fe_cell_snaps[i].items) {
      free(g_fe_cell_snaps[i].items);
      g_fe_cell_snaps[i].items = NULL;
      g_fe_cell_snaps[i].cap = 0u;
    }
  }
}

SJ_OPT_API uint64_t sj_fe_tag_bloom_hash_r31(uint32_t tag)
{
  uint32_t h1 = tag * 0x9e3779b1u;
  uint32_t h2 = (tag ^ (tag >> 16)) * 0x85ebca6bu;
  return (1ULL << (h1 >> 26)) | (1ULL << (h2 >> 26));
}

SJ_OPT_API uint64_t sj_fe_tags_bloom_mask_r31(const uint32_t *tags, uint32_t n)
{
  uint64_t m = 0ULL;
  uint32_t i;
  if (!tags)
    return 0ULL;
  for (i = 0u; i < n; i++)
    m |= sj_fe_tag_bloom_hash_r31(tags[i]);
  return m;
}

SJ_OPT_API int sj_fe_bloom_may_match_r31(uint64_t ent_bloom,
                                         uint64_t must_mask,
                                         uint64_t oneof_mask,
                                         uint32_t n_oneof)
{
  if ((ent_bloom & must_mask) != must_mask)
    return 0;
  if (n_oneof == 1u) {
    if ((ent_bloom & oneof_mask) != oneof_mask)
      return 0;
  } else if (n_oneof > 1u) {
    if ((ent_bloom & oneof_mask) == 0ULL)
      return 0;
  }
  return 1;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
static unsigned sj_fe_test_hits;
void sj_fe_test_snapshots(int enable)
{
  sj_fe_cell_snap_clear_r31(!enable);
  g_fe_inval_hooks_ok = enable;
  sj_fe_test_hits = 0;
}
void sj_fe_test_move_cell(int32_t x, int32_t z)
{
  sj_fe_inval_cell_coord_r34(x, z);
}
void sj_fe_test_add_tag(uint32_t tag)
{
  sj_fe_bloom_add_tag_r34(&g_fe_added_bloom_r34, &g_fe_cell_epoch, tag);
}
unsigned sj_fe_test_index_calls(void)
{
  return sj_fe_test_hits;
}
#endif

static const SjFeTagIndex *sj_fe_index_candidates(SjFeCellSnapSlotR31 *sl,
                                                   uint32_t first, uint32_t second,
                                                   uint64_t added_bl)
{
  uint64_t a = sj_fe_tag_bloom_hash_r31(first);
  uint64_t b = sj_fe_tag_bloom_hash_r31(second);
  SjFeTagIndex *entry;
  uint32_t i, n;
  if ((added_bl & a) == a || (added_bl & b) == b)
    return NULL;
  for (i = 0; i < sl->nindex; ++i) {
    entry = &sl->index[i];
    if (entry->first == first && entry->second == second)
      return entry->count <= SJ_FE_INDEX_LIMIT ? entry : NULL;
  }
  if (sl->nindex == SJ_FE_INDEX_SLOTS)
    return NULL;
  entry = &sl->index[sl->nindex++];
  entry->first = first;
  entry->second = second;
  entry->count = SJ_FE_INDEX_LIMIT + 1u;
  n = 0;
  for (i = 0; i < sl->count; ++i) {
    const SjFePackedEntR31 *p = sl->items + i;
    uint64_t mask = p->bloom64;
    if ((mask & a) != a && (mask & b) != b) continue;
    if (!p->ent[0x1f4]) {
      const uint32_t *tags = *(const uint32_t *const *)(p->ent + 0x150);
      uint32_t len = *(const uint32_t *)(p->ent + 0x160);
      uint32_t k;
      for (k = 0; k < len; ++k)
        if (tags[k] == first || tags[k] == second) break;
      if (k == len) continue;
    }
    if (n == SJ_FE_INDEX_LIMIT) return NULL;
    entry->positions[n++] = (uint16_t)i;
  }
  entry->count = (uint16_t)n;
  return entry;
}

/* The first overflow copies the stack prefix. Subsequent growth preserves
   it through realloc. No Lua calls occur while scanning cells. */
static __attribute__((noinline)) int sj_fe_extend(SjFindEntBuffer *spill,
                                                  SjFindEntItem *items,
                                                  size_t used)
{
  SjFindEntItem *next;
  size_t cap;
  if (used > SIZE_MAX / (2u * sizeof(*next))) return 0;
  cap = used < 128u ? 256u : used * 2u;
  if (spill->items) {
    next = (SjFindEntItem *)realloc(spill->items, cap * sizeof(*next));
    if (!next) return 0;
  } else {
    next = (SjFindEntItem *)malloc(cap * sizeof(*next));
    if (!next) return 0;
    if (used) memcpy(next, items, used * sizeof(*next));
  }
  spill->items = next;
  spill->capacity = cap;
  return 1;
}

/* Column-wise SpatialHash scan matching cEntityManager::FindEntities 0x1be67f..0x1bebdd:
   1 lower_bound per cx column (monotonically advancing cells_beg) + sequential cz
   scan + exact 0x1be858..0x1be8f5 circle-box skip + inline SSE2 tag filter.
   With no spill, keep counting past the output limit. Otherwise grow on
   demand and return SIZE_MAX on allocation failure, retaining ownership. */
SJ_OPT_API size_t sj_find_ent_scan_cells_grow(const SjSpatialCell *cells_beg,
                                              const SjSpatialCell *cells_end,
                                              float cell_sz,
                                              float qx, float qy, float qz, float r,
                                              const uint32_t *must, uint32_t n_must,
                                              const uint32_t *cant, uint32_t n_cant,
                                              const uint32_t *oneof, uint32_t n_oneof,
                                              SjFindEntItem *out_items, size_t max_items,
                                              SjFindEntBuffer *spill)
{
  float f_x0, f_z0, f_x1, f_z1, r2;
  int32_t min_cx, min_cz, max_cx, max_cz, cx;
  int check_circle;
  const SjSpatialCell *cur_beg = cells_beg;
  size_t total = 0;
  int use_snap = (g_opt_findents_v5_r31 && g_fe_inval_hooks_ok) ? 1 : 0;
  uint64_t must_mask = 0ULL, oneof_mask = 0ULL, cant_mask = 0ULL;
  int has_must_or_oneof = (n_must != 0u || n_oneof != 0u) ? 1 : 0;

  if (spill && spill->items) {
    out_items = spill->items;
    max_items = spill->capacity;
  }
  if (!cells_beg || cells_beg >= cells_end || !(cell_sz > 0.0f) || !(r >= 0.0f))
    return 0;

  f_x0 = (qx - r) / cell_sz;
  f_z0 = (qz - r) / cell_sz;
  f_x1 = (qx + r) / cell_sz;
  f_z1 = (qz + r) / cell_sz;
  min_cx = (int32_t)f_x0; if ((float)min_cx > f_x0) min_cx--;
  min_cz = (int32_t)f_z0; if ((float)min_cz > f_z0) min_cz--;
  max_cx = (int32_t)f_x1; if ((float)max_cx > f_x1) max_cx--;
  max_cz = (int32_t)f_z1; if ((float)max_cz > f_z1) max_cz--;

  if (min_cx > max_cx || min_cz > max_cz)
    return 0;

  r2 = r * r;
  check_circle = (cell_sz <= 2.0f * r) ? 1 : 0;
  if (use_snap) {
    if (n_must > 0u) must_mask = sj_fe_tags_bloom_mask_r31(must, n_must);
    if (n_oneof > 0u) oneof_mask = sj_fe_tags_bloom_mask_r31(oneof, n_oneof);
    if (n_cant > 0u) cant_mask = sj_fe_tags_bloom_mask_r31(cant, n_cant);
  }

  for (cx = min_cx; cx <= max_cx; cx++) {
    const SjSpatialCell *cell = sj_spatial_lower_bound(cur_beg, cells_end, cx, min_cz);
    if (cell >= cells_end)
      break;
    cur_beg = cell;
    if (cell->cx > max_cx)
      break;
    if (cell->cx > cx) {
      cx = cell->cx - 1; /* jump straight to next populated column! */
      continue;
    }
    for (; cell < cells_end && cell->cx == cx && cell->cz <= max_cz; cell++) {
      void *const *ebeg;
      void *const *eend;
      if (check_circle) {
        float x0 = (float)cx * cell_sz;
        float x1 = x0 + cell_sz;
        float z0 = (float)cell->cz * cell_sz;
        float z1 = z0 + cell_sz;
        if (!((qx >= x0 && qx < x1) || (qz >= z0 && qz < z1))) {
          float px = (qx < x0) ? x0 : ((qx > x1) ? x1 : qx);
          float pz = (qz < z0) ? z0 : ((qz > z1) ? z1 : qz);
          float dx = qx - px;
          float dz = qz - pz;
          if (dx * dx + dz * dz > r2)
            continue;
        }
      }
      ebeg = cell->begin;
      eend = cell->end;
      if (use_snap && eend > ebeg) {
        size_t cnt_sz = (size_t)(eend - ebeg);
        if (cnt_sz >= 8u && cnt_sz <= SJ_FE_CELL_SNAP_MAX_ENT) {
          uint32_t cnt = (uint32_t)cnt_sz;
          uintptr_t cu = (uintptr_t)cell;
          uint64_t cur_pos_ep = g_opt_opt75b_r34
              ? g_fe_pos_epochs_r34[sj_fe_pos_epoch_idx_r34(cell->cx, cell->cz)]
              : 0ULL;
          SjFeCellSnapSlotR31 *sl =
              &g_fe_cell_snaps[((cu >> 5) ^ (cu >> 11)) & SJ_FE_CELL_SNAP_MASK];
          if (sl->cell == cell && sl->cell_begin == ebeg && sl->cell_end == eend &&
              sl->epoch == g_fe_cell_epoch &&
              (!g_opt_opt75b_r34 || sl->pos_epoch == cur_pos_ep) &&
              sl->count == cnt && sl->items) {
            const SjFePackedEntR31 *pitems = sl->items;
            uint64_t added_bl = g_opt_opt75b_r34 ? g_fe_added_bloom_r34 : 0ULL;
            const SjFeTagIndex *index = NULL;
            SjFePackedEntR31 compact[SJ_FE_INDEX_LIMIT];
            uint32_t pi;
            if (cnt >= 64u) {
              if (n_must)
                index = sj_fe_index_candidates(sl, must[0], must[0], added_bl);
              else if (n_oneof == 1u || n_oneof == 2u)
                index = sj_fe_index_candidates(sl, oneof[0], oneof[n_oneof-1u], added_bl);
            }
            if (index) {
#ifdef STARVEJIT_OPT_UNIT_TEST
              ++sj_fe_test_hits;
#endif
              cnt = index->count;
              for (pi = 0; pi < cnt; ++pi)
                compact[pi] = pitems[index->positions[pi]];
              pitems = compact;
            }
            for (pi = 0u; pi < cnt; pi++) {
              const SjFePackedEntR31 *pe = &pitems[pi];
              float dx = qx - pe->x;
              float dy = qy - pe->y;
              float dz = qz - pe->z;
              float d2 = dx * dx + dy * dy + dz * dz;
              uint64_t eff_bloom;
              if (!(d2 <= r2))
                continue;
              eff_bloom = sj_fe_bloom_eff_r34(pe->bloom64, added_bl);
              if (has_must_or_oneof &&
                  !sj_fe_bloom_may_match_r31(eff_bloom, must_mask, oneof_mask, n_oneof))
                continue;
              {
                const uint8_t *ent = pe->ent;
                if (ent[0x1f4] != 0u)
                  continue;
                if (has_must_or_oneof || (n_cant != 0u && (eff_bloom & cant_mask) != 0ULL)) {
                  const uint32_t *etags = *(const uint32_t *const *)(ent + 0x150);
                  uint32_t ecnt = *(const uint32_t *)(ent + 0x160);
                  uint32_t n_cant_eff = ((eff_bloom & cant_mask) == 0ULL) ? 0u : n_cant;
                  int matched = g_opt_sleep_findents_r26
                      ? sj_find_ent_match_tags_sse2_r26(etags, ecnt,
                                                        must, n_must, cant, n_cant_eff,
                                                        oneof, n_oneof)
                      : (g_opt_find_ent_v3
                         ? sj_find_ent_match_tags_inline(etags, ecnt,
                                                         must, n_must, cant, n_cant_eff,
                                                         oneof, n_oneof)
                         : sj_find_ent_match_tags_u32(etags, ecnt,
                                                      must, n_must, cant, n_cant_eff,
                                                      oneof, n_oneof));
                  if (!matched)
                    continue;
                }
                if (total >= max_items && spill) {
                  if (!sj_fe_extend(spill, out_items, max_items)) return SIZE_MAX;
                  out_items = spill->items;
                  max_items = spill->capacity;
                }
                if (total < max_items) {
                  out_items[total].dist2 = d2;
                  out_items[total].guid = pe->guid;
                }
                total++;
              }
            }
            continue;
          }
          if (cnt > sl->cap) {
            uint32_t ncap = (cnt + 31u) & ~31u;
            SjFePackedEntR31 *ni = (SjFePackedEntR31 *)realloc(
                sl->items, (size_t)ncap * sizeof(SjFePackedEntR31));
            if (ni) {
              sl->items = ni;
              sl->cap = ncap;
            }
          }
          if (sl->items && cnt <= sl->cap) {
            SjFePackedEntR31 *pitems = sl->items;
            uint32_t pi;
            /* A spill can fail partway through this refill. Publish only a complete snapshot. */
            sl->cell = NULL;
            for (pi = 0u; pi < cnt; pi++) {
              const uint8_t *ent = (const uint8_t *)ebeg[pi];
              const uint32_t *etags = *(const uint32_t *const *)(ent + 0x150);
              uint32_t ecnt = *(const uint32_t *)(ent + 0x160);
              float ex = *(const float *)(ent + 0x1e8);
              float ey = *(const float *)(ent + 0x1ec);
              float ez = *(const float *)(ent + 0x1f0);
              uint32_t eguid = *(const uint32_t *)(ent + 0x08);
              uint64_t bloom = sj_fe_tags_bloom_mask_r31(etags, ecnt);
              if (pi + 4u < cnt) {
                const uint8_t *e4 = (const uint8_t *)ebeg[pi + 4u];
                __builtin_prefetch(e4 + 0x1e8, 0, 1);
                __builtin_prefetch(e4 + 0x150, 0, 1);
              }
              pitems[pi].x = ex;
              pitems[pi].y = ey;
              pitems[pi].z = ez;
              pitems[pi].guid = eguid;
              pitems[pi].bloom64 = bloom;
              pitems[pi].ent = ent;
              if (ent[0x1f4] == 0u) {
                float dx = qx - ex;
                float dy = qy - ey;
                float dz = qz - ez;
                float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 <= r2) {
                  if (!has_must_or_oneof ||
                      sj_fe_bloom_may_match_r31(bloom, must_mask, oneof_mask, n_oneof)) {
                    int matched = 1;
                    if (has_must_or_oneof || (n_cant != 0u && (bloom & cant_mask) != 0ULL)) {
                      uint32_t n_cant_eff = ((bloom & cant_mask) == 0ULL) ? 0u : n_cant;
                      matched = g_opt_sleep_findents_r26
                          ? sj_find_ent_match_tags_sse2_r26(etags, ecnt,
                                                            must, n_must, cant, n_cant_eff,
                                                            oneof, n_oneof)
                          : (g_opt_find_ent_v3
                             ? sj_find_ent_match_tags_inline(etags, ecnt,
                                                             must, n_must, cant, n_cant_eff,
                                                             oneof, n_oneof)
                             : sj_find_ent_match_tags_u32(etags, ecnt,
                                                          must, n_must, cant, n_cant_eff,
                                                          oneof, n_oneof));
                    }
                    if (matched) {
                      if (total >= max_items && spill) {
                        if (!sj_fe_extend(spill, out_items, max_items)) return SIZE_MAX;
                        out_items = spill->items;
                        max_items = spill->capacity;
                      }
                      if (total < max_items) {
                        out_items[total].dist2 = d2;
                        out_items[total].guid = eguid;
                      }
                      total++;
                    }
                  }
                }
              }
            }
            sl->nindex = 0;
            sl->cell = cell;
            sl->cell_begin = ebeg;
            sl->cell_end = eend;
            sl->epoch = g_fe_cell_epoch;
            sl->pos_epoch = cur_pos_ep;
            sl->count = cnt;
            continue;
          }
        }
      }
      {
        int has_tags = (n_must != 0u || n_cant != 0u || n_oneof != 0u) ? 1 : 0;
        for (; ebeg < eend; ebeg++) {
          const uint8_t *ent = (const uint8_t *)(*ebeg);
          float dx, dy, dz, d2;
          if (g_opt_findents_v4_r30) {
            if (ebeg + 4 < eend) {
              const uint8_t *e4 = (const uint8_t *)ebeg[4];
              __builtin_prefetch(e4 + 0x1e8, 0, 1);
              if (has_tags)
                __builtin_prefetch(e4 + 0x150, 0, 1);
            }
            if (has_tags && ebeg + 2 < eend) {
              const uint8_t *e2 = (const uint8_t *)ebeg[2];
              const void *tarr = *(const void *const *)(e2 + 0x150);
              if (tarr)
                __builtin_prefetch(tarr, 0, 1);
            }
          } else if (ebeg + 2 < eend) {
            __builtin_prefetch(ebeg[2], 0, 1);
          }
          if (ent[0x1f4] != 0)
            continue;
          dx = qx - *(const float *)(ent + 0x1e8);
          dy = qy - *(const float *)(ent + 0x1ec);
          dz = qz - *(const float *)(ent + 0x1f0);
          d2 = dx * dx + dy * dy + dz * dz;
          if (!(d2 <= r2))
            continue;
          {
            const uint32_t *etags = *(const uint32_t *const *)(ent + 0x150);
            uint32_t ecnt = *(const uint32_t *)(ent + 0x160);
            int matched = g_opt_sleep_findents_r26
                ? sj_find_ent_match_tags_sse2_r26(etags, ecnt,
                                                  must, n_must, cant, n_cant,
                                                  oneof, n_oneof)
                : (g_opt_find_ent_v3
                   ? sj_find_ent_match_tags_inline(etags, ecnt,
                                                   must, n_must, cant, n_cant,
                                                   oneof, n_oneof)
                   : sj_find_ent_match_tags_u32(etags, ecnt,
                                                must, n_must, cant, n_cant,
                                                oneof, n_oneof));
            if (!matched)
              continue;
          }
          if (total >= max_items && spill) {
            if (!sj_fe_extend(spill, out_items, max_items)) return SIZE_MAX;
            out_items = spill->items;
            max_items = spill->capacity;
          }
          if (total < max_items) {
            out_items[total].dist2 = d2;
            out_items[total].guid = *(const uint32_t *)(ent + 0x08);
          }
          total++;
        }
      }
    }
    cur_beg = cell;
  }
  return total;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API size_t sj_find_ent_scan_cells_raw(const SjSpatialCell *cells_beg,
                                             const SjSpatialCell *cells_end,
                                             float cell_sz,
                                             float qx, float qy, float qz, float r,
                                             const uint32_t *must, uint32_t n_must,
                                             const uint32_t *cant, uint32_t n_cant,
                                             const uint32_t *oneof, uint32_t n_oneof,
                                             SjFindEntItem *out_items, size_t max_items)
{
  return sj_find_ent_scan_cells_grow(cells_beg, cells_end, cell_sz, qx, qy, qz, r,
                                     must, n_must, cant, n_cant, oneof, n_oneof,
                                     out_items, max_items, NULL);
}
#endif

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef int (*sim_proxy_find_ent_fn)(void *sim_proxy, lua_State *L);
static sim_proxy_find_ent_fn g_orig_sim_proxy_find_ent = NULL;
static SjNvHashSlot g_fe_tag_hash_cache[SJ_NV_HASH_CACHE_SIZE];
static SjFeTagTabCache g_fe_tag_tab_cache;
static SjFeTagTabHt64 g_fe_tag_tab_ht64;
static SjFeStrHashSlot g_fe_str_hash_cache[SJ_FE_STR_HASH_CACHE_SIZE];
static global_State *g_fe_ents_g = NULL;
static int g_fe_ents_ref = LUA_NOREF;
static const GCtab *g_fe_ents_tab = NULL;
static uint32_t g_fe_ents_hmask = 0u;
static uint32_t g_fe_ents_hmod = 0u;
static uint64_t g_fe_ents_inv = 0ULL;

static inline uint32_t sj_fe_resolve_gcstr_tag(const GCstr *s)
{
  uint32_t h = 0;
  if (g_opt_direct_r19 &&
      sj_fe_str_hash_lookup(g_fe_str_hash_cache, s, s->hash, s->len, &h))
    return h;
  h = sj_nv_hash_cached(g_fe_tag_hash_cache, strdata(s), s->len);
  if (g_opt_direct_r19)
    sj_fe_str_hash_store(g_fe_str_hash_cache, s, s->hash, s->len, h);
  return h;
}

static int sj_fe_ensure_ents_ref(lua_State *L)
{
  global_State *g = G(L);
  if (g != g_fe_ents_g) {
    g_fe_ents_g = g;
    g_fe_ents_ref = LUA_NOREF;
    g_fe_ents_tab = NULL;
    g_fe_ents_hmask = 0u;
    g_fe_ents_hmod = 0u;
    g_fe_ents_inv = 0ULL;
  }
  /* A mod can replace Ents without freeing the old table. Resolve the
     current raw binding before using a cached pointer or registry slot. */
  lua_pushliteral(L, "Ents");
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (!tvistab(L->top - 1) || tabref(tabV(L->top - 1)->metatable)) {
    lua_pop(L, 1);
    g_fe_ents_tab = NULL;
    return 0;
  }
  if (g_fe_ents_ref != LUA_NOREF) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_fe_ents_ref);
    if (L->top[-1].u64 == L->top[-2].u64) {
      g_fe_ents_tab = tabV(L->top - 1);
      lua_pop(L, 2);
      return 1;
    }
    if (tvistab(L->top - 1) && tabV(L->top - 1) == g_fe_ents_tab)
      luaL_unref(L, LUA_REGISTRYINDEX, g_fe_ents_ref);
    lua_pop(L, 1);
  }
  g_fe_ents_tab = tabV(L->top - 1);
  g_fe_ents_hmask = g_fe_ents_tab->hmask;
  g_fe_ents_hmod = g_fe_ents_hmask | 1u;
  g_fe_ents_inv = sj_fastmod_u32_compute_inv(g_fe_ents_hmod);
  g_fe_ents_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  return 1;
}

/* Direct GCtab* tag table parser (zero lua_next / stack churn / HashedString lock).
   Returns 1 on success, 0 if caller should fall back to stock SimProxy::FindEntities. */
static int sj_fe_parse_tag_arg(const TValue *tv, uint32_t *out_tags,
                               uint32_t *out_cnt, uint32_t max_tags)
{
  const GCtab *t;
  const TValue *arr;
  uint32_t asize, i;

  *out_cnt = 0;
  if (!tvistab(tv))
    return 1; /* Stock 0x1cddd0 ignores non-table args (nil, false, etc.). */
  t = tabV(tv);
  if (tabref(t->metatable) != NULL)
    return 0; /* Custom metatable -> safe stock fallback. */

  asize = t->asize;
  arr = tvref(t->array);

  /* Opt 61D-1: Fast mutation-safe & GC-safe tag-table cache for pure array
     tables (e.g. self.ignoretags = {"FX", "DECOR", "INLIMBO", "burnt"}). */
  if (g_opt_find_ent_v3 && t->hmask == 0 && asize >= 2u && asize <= SJ_FE_TAG_TAB_MAX_ELEMS + 2u &&
      tvisnil(&arr[0])) {
    const void *ptrs[SJ_FE_TAG_TAB_MAX_ELEMS];
    uint32_t shashes[SJ_FE_TAG_TAB_MAX_ELEMS];
    uint32_t slens[SJ_FE_TAG_TAB_MAX_ELEMS];
    uint32_t n_str = 0;
    int all_str_or_nil = 1;
    for (i = 1u; i < asize; i++) {
      if (tvisstr(&arr[i])) {
        if (n_str >= SJ_FE_TAG_TAB_MAX_ELEMS) {
          all_str_or_nil = 0;
          break;
        }
        const GCstr *s = strV(&arr[i]);
        ptrs[n_str] = s;
        shashes[n_str] = s->hash;
        slens[n_str] = s->len;
        n_str++;
      } else if (!tvisnil(&arr[i])) {
        all_str_or_nil = 0;
        break;
      }
    }
    if (all_str_or_nil && n_str > 0 && n_str <= max_tags) {
      if (g_opt_findents_v4_r30) {
        if (sj_fe_tag_tab_ht64_lookup_r30(&g_fe_tag_tab_ht64, t, asize, n_str,
                                          ptrs, shashes, slens,
                                          out_tags, out_cnt, max_tags))
          return 1;
      } else {
        if (sj_fe_tag_tab_cache_lookup(&g_fe_tag_tab_cache, t, asize, n_str,
                                       ptrs, shashes, slens,
                                       out_tags, out_cnt, max_tags))
          return 1;
      }
      for (i = 0; i < n_str; i++) {
        const GCstr *s = (const GCstr *)ptrs[i];
        uint32_t h = sj_fe_resolve_gcstr_tag(s);
        if (!sj_find_ent_add_tag_unique(out_tags, out_cnt, max_tags, h))
          return 0;
      }
      if (g_opt_findents_v4_r30) {
        sj_fe_tag_tab_ht64_insert_r30(&g_fe_tag_tab_ht64, t, asize, n_str,
                                      ptrs, shashes, slens, out_tags, *out_cnt);
      } else {
        sj_fe_tag_tab_cache_insert(&g_fe_tag_tab_cache, t, asize, n_str,
                                   ptrs, shashes, slens, out_tags, *out_cnt);
      }
      return 1;
    }
  }

  for (i = 0; i < asize; i++) {
    if (tvisstr(&arr[i])) {
      const GCstr *s = strV(&arr[i]);
      uint32_t h = sj_fe_resolve_gcstr_tag(s);
      if (!sj_find_ent_add_tag_unique(out_tags, out_cnt, max_tags, h))
        return 0;
    }
  }
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(t)) {
    const SJShape *sh = sj_tab_shape(t);
    const TValue *slots = tvref(t->array);
    uint32_t nk = (uint32_t)sh->nkeys;
    for (i = 0; i < nk; i++) {
      if (!tvisnil(&slots[i]) && tvisstr(&slots[i])) {
        const GCstr *s = strV(&slots[i]);
        uint32_t h = sj_fe_resolve_gcstr_tag(s);
        if (!sj_find_ent_add_tag_unique(out_tags, out_cnt, max_tags, h))
          return 0;
      }
    }
  } else
#endif
  if (t->hmask > 0) {
    const Node *nodes = noderef(t->node);
    uint32_t hmask = t->hmask;
    for (i = 0; i <= hmask; i++) {
      if (!tvisnil(&nodes[i].val) && tvisstr(&nodes[i].val)) {
        const GCstr *s = strV(&nodes[i].val);
        uint32_t h = sj_fe_resolve_gcstr_tag(s);
        if (!sj_find_ent_add_tag_unique(out_tags, out_cnt, max_tags, h))
          return 0;
      }
    }
  }
  return 1;
}

/* Opt 71F-3: Reusable FindEntities >1024-entity scratch buffers (eliminates
   per-call malloc/free during dense 1,060-entity snowball/spawn queries). */
static SjFindEntBuffer g_fe_scratch;
static uint32_t *g_fe_scratch_guids = NULL;
static size_t g_fe_scratch_guids_cap = 0u;
static int g_fe_scratch_in_use = 0;

static int sj_sim_proxy_find_entities_impl(void *sim_proxy, lua_State *L, int arg_off)
{
  uint8_t *sim, *em, *sh;
  const TValue *args;
  int nargs;
  float qx, qy, qz, r, cell_sz;
  float f_x0, f_z0, f_x1, f_z1;
  uint32_t must[SJ_FIND_ENT_MAX_TAGS], cant[SJ_FIND_ENT_MAX_TAGS], oneof[SJ_FIND_ENT_MAX_TAGS];
  uint32_t n_must = 0, n_cant = 0, n_oneof = 0;
  SjFindEntItem stack_items[1024];
  SjFindEntItem *items = stack_items;
  int items_is_scratch = 0;
  size_t total;

  if (!g_opt_find_ent_v2 || !sim_proxy || !L)
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);

  sim = *(uint8_t **)sim_proxy;
  if (!sim)
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);
  em = *(uint8_t **)(sim + 0xa0);
  if (!em)
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);
  sh = *(uint8_t **)(em + 0x1b0);
  if (!sh)
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);

  nargs = (int)(L->top - L->base) - arg_off;
  if (nargs < 4)
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);

  args = L->base + arg_off;
  if (!tvisnumber(&args[0]) || !tvisnumber(&args[1]) ||
      !tvisnumber(&args[2]) || !tvisnumber(&args[3]))
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);

  qx = (float)numberVnum(&args[0]);
  qy = (float)numberVnum(&args[1]);
  qz = (float)numberVnum(&args[2]);
  r  = (float)numberVnum(&args[3]);
  cell_sz = *(const float *)(sh + 0x48);

  if (!(cell_sz > 0.0f) || !(r >= 0.0f) ||
      !(fabsf(qx) < 1e20f && fabsf(qy) < 1e20f && fabsf(qz) < 1e20f && r < 1e20f))
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);

  f_x0 = (qx - r) / cell_sz;
  f_z0 = (qz - r) / cell_sz;
  f_x1 = (qx + r) / cell_sz;
  f_z1 = (qz + r) / cell_sz;
  if (!(f_x0 >= -8388608.0f && f_x1 < 8388608.0f &&
        f_z0 >= -8388608.0f && f_z1 < 8388608.0f))
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);

  if (nargs >= 5 && !sj_fe_parse_tag_arg(&args[4], must, &n_must, SJ_FIND_ENT_MAX_TAGS))
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);
  if (nargs >= 6 && !sj_fe_parse_tag_arg(&args[5], cant, &n_cant, SJ_FIND_ENT_MAX_TAGS - 1u))
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);
  if (nargs >= 7 && !sj_fe_parse_tag_arg(&args[6], oneof, &n_oneof, SJ_FIND_ENT_MAX_TAGS))
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);

  sj_find_ent_apply_classified_rule(must, n_must, cant, &n_cant,
                                    SJ_FIND_ENT_MAX_TAGS, oneof, n_oneof);

  if (!sj_fe_ensure_ents_ref(L))
    return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);

  {
    const SjSpatialCell *cells_beg = *(const SjSpatialCell *const *)(sh + 0x00);
    const SjSpatialCell *cells_end = *(const SjSpatialCell *const *)(sh + 0x08);
    SjFindEntBuffer local = { NULL, 0 };
    SjFindEntBuffer *spill = g_opt_misc_r28 && !g_fe_scratch_in_use
                              ? &g_fe_scratch : &local;
    total = sj_find_ent_scan_cells_grow(cells_beg, cells_end, cell_sz,
                                        qx, qy, qz, r,
                                        must, n_must, cant, n_cant, oneof, n_oneof,
                                        stack_items, sizeof(stack_items) / sizeof(stack_items[0]),
                                        spill);
    if (total == SIZE_MAX) {
      free(local.items);
      return arg_off ? -1 : g_orig_sim_proxy_find_ent(sim_proxy, L);
    }
    if (spill->items) {
      items = spill->items;
      if (spill == &g_fe_scratch)
        g_fe_scratch_in_use = items_is_scratch = 1;
    }
  }

  if (total == 0) {
    if (items_is_scratch) g_fe_scratch_in_use = 0;
    else if (items != stack_items) free(items);
    lua_createtable(L, 0, 0);
    return 1;
  }

  if (total == 1u && g_opt_find_ent_v3 && !g_opt_sleep_findents_r26) {
    uint32_t guid = items[0].guid;
    if (items_is_scratch) g_fe_scratch_in_use = 0;
    else if (items != stack_items) free(items);
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_fe_ents_ref);
    lua_createtable(L, 1, 0);
    if (guid <= (uint32_t)INT32_MAX) {
      lua_rawgeti(L, -2, (int)guid);
    } else {
      lua_pushnumber(L, (lua_Number)guid);
      lua_rawget(L, -3);
    }
    lua_rawseti(L, -2, 1);
    lua_remove(L, -2);
    return 1;
  }

  if (total > 1u)
    sj_find_ent_sort_items(items, total);

  /* Opt 73B-2: Zero-idiv, zero-copy, 8-ahead prefetched direct Ents gather
     into newly allocated white GCtab array part! */
  if ((g_opt_findents_v4_r30 ||
       (total == 1u && g_opt_find_ent_v3 && g_opt_sleep_findents_r26)) &&
      g_fe_ents_tab && total <= (size_t)INT32_MAX &&
      tabref(g_fe_ents_tab->metatable) == NULL) {
    const GCtab *et = g_fe_ents_tab;
    sj_guid_new_result(L, et, (int)total);
    {
      GCtab *res = tabV(L->top - 1);
      if (res && res->asize > (uint32_t)total && !isblack(obj2gco(res))) {
        TValue *res_arr = tvref(res->array);
        uint32_t hm = et->hmask;
        uint32_t hmod;
        uint64_t inv;
        size_t i;
        if (hm != g_fe_ents_hmask || g_fe_ents_hmod == 0u) {
          g_fe_ents_hmask = hm;
          g_fe_ents_hmod  = hm | 1u;
          g_fe_ents_inv   = sj_fastmod_u32_compute_inv(g_fe_ents_hmod);
        }
        hmod = g_fe_ents_hmod;
        inv  = g_fe_ents_inv;
        for (i = 0u; i < total; i++) {
          if (i + 8u < total)
            sj_lj_tab_prefetch_u32_fastmod(et, items[i + 8u].guid, inv, hmod);
          {
            cTValue *tv = sj_lj_tab_getu32_fastmod(et, items[i].guid, inv, hmod);
            if (tv)
              res_arr[i + 1u].u64 = tv->u64;
            else
              setnilV(&res_arr[i + 1u]);
          }
        }
        if (items_is_scratch) g_fe_scratch_in_use = 0;
        else if (items != stack_items) free(items);
        return 1;
      }
      lua_pop(L, 1);
    }
  }

  lua_rawgeti(L, LUA_REGISTRYINDEX, g_fe_ents_ref);
  {
    int ents_idx = lua_gettop(L);
#ifdef STARVEJIT_HAS_TABLE_HELPERS
    if (total <= (size_t)INT32_MAX) {
      uint32_t stack_guids[1024];
      uint32_t *guids = stack_guids;
      int guids_is_scratch = 0;
      size_t i;
      if (total > 1024u) {
        if (g_opt_misc_r28 && items_is_scratch) {
          if (total > g_fe_scratch_guids_cap) {
            size_t ncap = (total + 255u) & ~255u;
            uint32_t *ng = (uint32_t *)realloc(g_fe_scratch_guids,
                                               ncap * sizeof(uint32_t));
            if (ng) {
              g_fe_scratch_guids = ng;
              g_fe_scratch_guids_cap = ncap;
            }
          }
          if (total <= g_fe_scratch_guids_cap && g_fe_scratch_guids) {
            guids = g_fe_scratch_guids;
            guids_is_scratch = 1;
          }
        }
        if (!guids_is_scratch)
          guids = (uint32_t *)malloc(total * sizeof(uint32_t));
      }
      if (guids) {
        for (i = 0; i < total; i++)
          guids[i] = items[i].guid;
        starvejit_table_gather_ints(L, ents_idx, guids, (int)total);
        if (!guids_is_scratch && guids != stack_guids) free(guids);
        if (items_is_scratch) g_fe_scratch_in_use = 0;
        else if (items != stack_items) free(items);
        lua_remove(L, ents_idx);
        return 1;
      }
    }
#endif
    {
      size_t i;
      lua_createtable(L, (total > (size_t)INT32_MAX) ? INT32_MAX : (int)total, 0);
      for (i = 0; i < total; i++) {
        uint32_t guid = items[i].guid;
        if (guid <= (uint32_t)INT32_MAX) {
          lua_rawgeti(L, ents_idx, (int)guid);
        } else {
          lua_pushnumber(L, (lua_Number)guid);
          lua_rawget(L, ents_idx);
        }
        lua_rawseti(L, -2, (int)(i + 1u));
      }
      if (items_is_scratch) g_fe_scratch_in_use = 0;
      else if (items != stack_items) free(items);
      lua_remove(L, ents_idx);
      return 1;
    }
  }
}

static int sj_sim_proxy_find_entities_hook(void *sim_proxy, lua_State *L)
{
  return sj_sim_proxy_find_entities_impl(sim_proxy, L, 0);
}

/* Opt 74D-2: C++ invalidation hooks for cTagSet::AddTag (0x3463f0),
   cTagSet::RemoveTag (0x346230), and cEntity::UpdateCachedPosition (0x1aa4d0)
   guaranteeing zero stale reads in the 64-slot packed cell snapshot cache. */
typedef uintptr_t (*tagset_mut_fn)(void *ts, const void *hs);
typedef void (*ent_upd_cached_pos_fn)(void *ent);
static tagset_mut_fn g_orig_tagset_add_r31 = NULL;
static tagset_mut_fn g_orig_tagset_rem_r31 = NULL;
static ent_upd_cached_pos_fn g_orig_ent_upd_cached_pos_r31 = NULL;

static uintptr_t sj_tagset_add_hook_r31(void *ts, const void *hs)
{
  uint32_t old_cnt = ts ? *(const uint32_t *)((const uint8_t *)ts + 0x40) : 0u;
  uintptr_t rv = g_orig_tagset_add_r31(ts, hs);
  if (ts && *(const uint32_t *)((const uint8_t *)ts + 0x40) != old_cnt) {
    if (g_opt_opt75b_r34 && hs)
      (void)sj_fe_bloom_add_tag_r34(&g_fe_added_bloom_r34, &g_fe_cell_epoch,
                                    *(const uint32_t *)hs);
    else
      sj_fe_global_inval_r34();
  }
  return rv;
}

static uintptr_t sj_tagset_rem_hook_r31(void *ts, const void *hs)
{
  uint32_t old_cnt = ts ? *(const uint32_t *)((const uint8_t *)ts + 0x40) : 0u;
  uintptr_t rv = g_orig_tagset_rem_r31(ts, hs);
  if (!g_opt_opt75b_r34 && ts &&
      *(const uint32_t *)((const uint8_t *)ts + 0x40) != old_cnt)
    sj_fe_global_inval_r34();
  return rv;
}

static void sj_ent_upd_cached_pos_hook_r31(void *ent_ptr)
{
  const uint8_t *e = (const uint8_t *)ent_ptr;
  uint64_t old_xy = e ? *(const uint64_t *)(e + 0x1e8) : 0ULL;
  uint32_t old_z  = e ? *(const uint32_t *)(e + 0x1f0) : 0u;
  float old_x = e ? *(const float *)(e + 0x1e8) : 0.0f;
  float old_zf = e ? *(const float *)(e + 0x1f0) : 0.0f;
  g_orig_ent_upd_cached_pos_r31(ent_ptr);
  if (e && (*(const uint64_t *)(e + 0x1e8) != old_xy ||
            *(const uint32_t *)(e + 0x1f0) != old_z)) {
    const uint8_t *sim = *(const uint8_t *const *)(e + 0xc8);
    const uint8_t *em  = sim ? *(const uint8_t *const *)(sim + 0xa0) : NULL;
    const uint8_t *sh  = em  ? *(const uint8_t *const *)(em  + 0x1b0) : NULL;
    sj_fe_inval_pos_cells_r34(e, sh, old_x, old_zf,
                              *(const float *)(e + 0x1e8),
                              *(const float *)(e + 0x1f0));
  }
}

static int install_opt_findents_v5_r31(void)
{
  /* 0x3463f0: endbr64; push r14 (2B); push r13 (2B); push r12 (2B) -> 6B stolen */
  static const uint8_t p_ts_add[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x41,0x54, 0x49,0x89,0xfc, 0x41,0x8b,0x44
  };
  /* 0x346230: endbr64; mov edx,[rdi+0x40] (3B); mov r9,rsi (3B) -> 6B stolen */
  static const uint8_t p_ts_rem[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x8b,0x57,0x40, 0x49,0x89,0xf1, 0x48,0x8b,0x47,0x30, 0x41,0x8b
  };
  /* 0x1aa4d0: endbr64; push rbx (1B); mov rbx,rdi (3B); mov rdi,[rdi+0x1d8] (7B) -> 11B stolen */
  static const uint8_t p_ucp[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x53, 0x48,0x89,0xfb, 0x48,0x8b,0xbf,0xd8,0x01,0x00,0x00, 0x48
  };
  void *o_add = NULL, *o_rem = NULL, *o_ucp = NULL;
  int ok_cnt = 0;

  if (!g_opt_findents_v5_r31)
    return 0;
  if (opt_install_callorig(DST_OFF_DB_TAGSET_ADD, p_ts_add, 6,
                           (void *)sj_tagset_add_hook_r31, &o_add, "tagset_add_74d")) {
    g_orig_tagset_add_r31 = (tagset_mut_fn)o_add;
    ok_cnt++;
  }
  if (opt_install_callorig(DST_OFF_TAGSET_REM_FN, p_ts_rem, 6,
                           (void *)sj_tagset_rem_hook_r31, &o_rem, "tagset_rem_74d")) {
    g_orig_tagset_rem_r31 = (tagset_mut_fn)o_rem;
    ok_cnt++;
  }
  if (opt_install_callorig(DST_OFF_ENT_UPD_CACHED_POS_FN, p_ucp, 11,
                           (void *)sj_ent_upd_cached_pos_hook_r31, &o_ucp, "ent_ucp_74d")) {
    g_orig_ent_upd_cached_pos_r31 = (ent_upd_cached_pos_fn)o_ucp;
    ok_cnt++;
  }
  if (ok_cnt == 3 && g_em_flush_hooked && g_orig_sh_update_pos && g_em_update_ent_pos_hooked_r31) {
    g_fe_inval_hooks_ok = 1;
    return 1;
  }
  /* Even if packed cell cache hooks couldn't all arm, 74D-1 Luna zero-shift still works. */
  return 1;
}

static int install_opt_find_entities_v2(void)
{
  /* 0x1ce700: endbr64; push r15 (2B); push r14 (2B); push r13 (2B) -> 6B stolen */
  static const uint8_t p_sfe[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x49,0x89,0xfc,0x48
  };
  void *o_sfe = NULL;
  if (opt_install_callorig(DST_OFF_SIM_PROXY_FIND_ENTITIES, p_sfe, 6,
                           (void *)sj_sim_proxy_find_entities_hook, &o_sfe,
                           "sim_proxy_find_entities")) {
    g_orig_sim_proxy_find_ent = (sim_proxy_find_ent_fn)o_sfe;
    return 1;
  }
  return 0;
}
#else
static int install_opt_find_entities_v2(void) { return 0; }
static int install_opt_findents_v5_r31(void) { return 0; }
#endif

/* =========================================================================
** Opt 44: Zero-Copy SpatialHash::QueryTwoCircles & Fast CheckSleepers
**         (0x203a60 + 0x211923 + inlined ServerSleepCallback 0x274ba0)
** ========================================================================= */

static inline int sj_box_intersects_circle_f32(float x0, float x1,
                                               float z0, float z1,
                                               float cx, float cz, float r)
{
  float px = cx < x0 ? x0 : (cx > x1 ? x1 : cx);
  float pz = cz < z0 ? z0 : (cz > z1 ? z1 : cz);
  float dx = cx - px;
  float dz = cz - pz;
  return (dx * dx + dz * dz) <= (r * r);
}

static inline int sj_box_inside_circle_f32(float x0, float x1,
                                           float z0, float z1,
                                           float cx, float cz, float r)
{
  float dx0 = fabsf(cx - x0), dx1 = fabsf(cx - x1);
  float dz0 = fabsf(cz - z0), dz1 = fabsf(cz - z1);
  float dx = dx0 > dx1 ? dx0 : dx1;
  float dz = dz0 > dz1 ? dz0 : dz1;
  return (dx * dx + dz * dz) < (r * r);
}

/* Exact cell inclusion predicate matching stock QueryTwoCircles (0x203a60):
   cell is visited IFF it intersects (c1, r1+pad) OR (c2, r2+pad), AND is NOT
   strictly inside BOTH (c2, r1-pad) AND (c1, r2-pad). */
SJ_OPT_API int sj_spatial_cell_in_two_circles(int32_t cx, int32_t cz,
                                              float cell_size,
                                              float c1x, float c1z,
                                              float c2x, float c2z,
                                              float r1, float r2, float pad)
{
  float x0 = (float)cx * cell_size;
  float x1 = x0 + cell_size;
  float z0 = (float)cz * cell_size;
  float z1 = z0 + cell_size;
  float r1_out = r1 + pad;
  float r2_out = r2 + pad;
  float r1_in  = r1 - pad;
  float r2_in  = r2 - pad;

  if (!sj_box_intersects_circle_f32(x0, x1, z0, z1, c1x, c1z, r1_out) &&
      !sj_box_intersects_circle_f32(x0, x1, z0, z1, c2x, c2z, r2_out))
    return 0;

  if (sj_box_inside_circle_f32(x0, x1, z0, z1, c2x, c2z, r1_in) &&
      sj_box_inside_circle_f32(x0, x1, z0, z1, c1x, c1z, r2_in))
    return 0;

  return 1;
}

/* Opt 44B: Unchanged-state vector push skip decision for single-client ticks.
   Returns 1 IFF the entity's sleep state is unchanged and it cannot be visited
   again in the same CheckSleepers pass, so we can skip writing mSleepCheckState
   and pushing onto mProcessedEntities. */
SJ_OPT_API int sj_sleep_unchanged_skip_decide(int num_clients, int prev_state,
                                              int final_state,
                                              int cur_is_sleeping)
{
  int want_sleep;
  if (num_clients != 1 || prev_state != 0)
    return 0;
  want_sleep = (final_state == 1 || final_state == 4) ? 1 : 0;
  return (want_sleep == (cur_is_sleeping ? 1 : 0)) ? 1 : 0;
}

static inline uint8_t sj_should_ent_sleep_inline(uint8_t *ent,
                                                 const float *ref_pos,
                                                 uint8_t was_sleeping,
                                                 float sq_sleep,
                                                 float sq_awake)
{
  uint8_t *root = ent;
  for (;;) {
    uint8_t *next = *(uint8_t **)(root + 0xa8);
    if (next) { root = next; continue; }
    next = *(uint8_t **)(root + 0x88);
    if (next) { root = next; continue; }
    break;
  }
  {
    float thresh = was_sleeping ? sq_sleep : sq_awake;
    float dx = *(const float *)(root + 0x1e8) - ref_pos[0];
    float dz = *(const float *)(root + 0x1f0) - ref_pos[2];
    return ((dx * dx + dz * dz) > thresh) ? 1u : 0u;
  }
}

static inline void sj_sleep_cb_push_processed(uint8_t *cb, void *ent)
{
  typedef void (*vec_push_slow_fn)(void *vec, void **pos, void **elem_ptr);
  void **end = *(void ***)(cb + 0x20);
  void **cap = *(void ***)(cb + 0x28);
  if (end != cap) {
    *end = ent;
    *(void ***)(cb + 0x20) = end + 1;
  } else {
    void *tmp = ent;
    ((vec_push_slow_fn)(g_opt_pie + DST_OFF_VEC_ENT_PUSH_SLOW))(cb + 0x18, end, &tmp);
  }
}

/* Fully inlined ServerSleepCallback (0x274ba0) with 1-client unchanged-state skip. */
static inline uint8_t sj_server_sleep_cb_inline(uint8_t *cb, uint8_t *ent)
{
  typedef void (*net_set_bit_fn)(void *net, uint8_t val, uint64_t mask);
  int st = *(int *)(ent + 0x1f8);
  uint8_t *net;
  uint8_t **all_cli_vec = *(uint8_t ***)(cb + 0x30);
  ptrdiff_t num_clients = 0;
  float sq_sleep, sq_awake;

  if (st > 2)
    return 1;

  if (all_cli_vec) {
    void **cbeg = *(void ***)(all_cli_vec + 0);
    void **cend = *(void ***)(all_cli_vec + 1);
    num_clients = cend - cbeg;
  }

  sq_sleep = *(const float *)(g_opt_pie + DST_OFF_SLEEP_DIST_SQ_SLEEPING);
  sq_awake = *(const float *)(g_opt_pie + DST_OFF_SLEEP_DIST_SQ_AWAKE);
  net = *(uint8_t **)(ent + 0x1b8);

  /* Fast 1-client path when entity not yet visited: compute final state directly
     and skip pushing to mProcessedEntities if sleep state is unchanged! */
  if (num_clients == 1 && st == 0) {
    int final_st;
    if (ent[0x1ae] == 0 || ent[0x1b1] == 0) {
      final_st = 3;
      if (net && *(const uint64_t *)(net + 0x1c0) != 0) {
        ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_ALL_BITS))(
            net, 0, UINT64_MAX);
      }
    } else if (net) {
      uint8_t *cli = *(uint8_t **)(cb + 0x10);
      uint8_t *p_ent = *(uint8_t **)(*(uint8_t **)(cli + 0x1b8) + 0x18);
      uint64_t cmask = *(const uint64_t *)(cli + 0x1b0);
      uint8_t *anc = ent;
      int is_desc = 0;
      while (anc) {
        if (anc == p_ent) { is_desc = 1; break; }
        anc = *(uint8_t **)(anc + 0x88);
      }
      if (is_desc) {
        if ((*(const uint64_t *)(net + 0x1c0) & cmask) != 0) {
          ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_CLIENT_BIT))(
              net, 0, cmask);
        }
        final_st = 2;
      } else {
        uint8_t was_slp = ((*(const uint64_t *)(net + 0x1c0) & cmask) != 0) ? 1u : 0u;
        uint8_t now_slp = sj_should_ent_sleep_inline(
            ent, (const float *)(p_ent + 0x1e8), was_slp, sq_sleep, sq_awake);
        if (now_slp != was_slp) {
          ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_CLIENT_BIT))(
              net, now_slp, cmask);
        }
        if (now_slp) {
          final_st = (*(const uint64_t *)(net + 0x1c0) == UINT64_MAX) ? 1 : 2;
        } else {
          final_st = 2;
        }
      }
    } else {
      uint8_t *cli = **(uint8_t ***)(all_cli_vec + 0);
      uint8_t *p_ent = *(uint8_t **)(*(uint8_t **)(cli + 0x1b8) + 0x18);
      uint8_t now_slp = sj_should_ent_sleep_inline(
          ent, (const float *)(p_ent + 0x1e8), ent[0x1ac], sq_sleep, sq_awake);
      final_st = now_slp ? 4 : 3;
    }

    if (sj_sleep_unchanged_skip_decide(1, 0, final_st, ent[0x1ac]))
      return 1;

    *(int *)(ent + 0x1f8) = final_st;
    sj_sleep_cb_push_processed(cb, ent);
    return 1;
  }

  /* General multi-client (or already-visited) exact state machine (matches 0x274ba0). */
  if (st == 0) {
    *(int *)(ent + 0x1f8) = 1;
    sj_sleep_cb_push_processed(cb, ent);
  }

  if (ent[0x1ae] == 0 || ent[0x1b1] == 0) {
    *(int *)(ent + 0x1f8) = 3;
    if (net && *(const uint64_t *)(net + 0x1c0) != 0) {
      ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_ALL_BITS))(
          net, 0, UINT64_MAX);
    }
    return 1;
  }

  if (net) {
    uint8_t *cli = *(uint8_t **)(cb + 0x10);
    uint8_t *p_ent = *(uint8_t **)(*(uint8_t **)(cli + 0x1b8) + 0x18);
    uint64_t cmask = *(const uint64_t *)(cli + 0x1b0);
    uint8_t *anc = ent;
    while (anc) {
      if (anc == p_ent) {
        if ((*(const uint64_t *)(net + 0x1c0) & cmask) != 0) {
          ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_CLIENT_BIT))(
              net, 0, cmask);
        }
        *(int *)(ent + 0x1f8) = 2;
        return 1;
      }
      anc = *(uint8_t **)(anc + 0x88);
    }
    {
      uint8_t was_slp = ((*(const uint64_t *)(net + 0x1c0) & cmask) != 0) ? 1u : 0u;
      uint8_t now_slp = sj_should_ent_sleep_inline(
          ent, (const float *)(p_ent + 0x1e8), was_slp, sq_sleep, sq_awake);
      if (now_slp != was_slp) {
        ((net_set_bit_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_CLIENT_BIT))(
            net, now_slp, cmask);
      }
      if (!now_slp || *(const uint64_t *)(net + 0x1c0) != UINT64_MAX)
        *(int *)(ent + 0x1f8) = 2;
    }
    return 1;
  }

  /* net == NULL: check all clients. */
  if (all_cli_vec) {
    uint8_t **it = *(uint8_t ***)(all_cli_vec + 0);
    uint8_t **end = *(uint8_t ***)(all_cli_vec + 1);
    for (; it < end; it++) {
      uint8_t *cli = *it;
      uint8_t *p_ent = *(uint8_t **)(*(uint8_t **)(cli + 0x1b8) + 0x18);
      if (!sj_should_ent_sleep_inline(ent, (const float *)(p_ent + 0x1e8),
                                      ent[0x1ac], sq_sleep, sq_awake)) {
        *(int *)(ent + 0x1f8) = 3;
        return 1;
      }
    }
  }
  *(int *)(ent + 0x1f8) = 4;
  return 1;
}

static uint8_t sj_server_sleep_cb_hook(void *cb, void *ent)
{
  return sj_server_sleep_cb_inline((uint8_t *)cb, (uint8_t *)ent);
}

/* Drop-in zero-copy replacement for SpatialHash::QueryTwoCircles (0x203a60).
   Uses column-wise lower_bound + linear walk over existing cells only, zero
   heap allocations, and inlined ServerSleepCallback. */
static void sj_spatial_query_two_circles_fast(void *sh_ptr,
                                              const float c1[2],
                                              const float c2[2],
                                              void *cb_ptr,
                                              float r1, float r2, float pad)
{
  const uint8_t *sh = (const uint8_t *)sh_ptr;
  uint8_t *cb = (uint8_t *)cb_ptr;
  const SjSpatialCell *cells_begin = *(const SjSpatialCell *const *)(sh + 0x00);
  const SjSpatialCell *cells_end   = *(const SjSpatialCell *const *)(sh + 0x08);
  float cs = *(const float *)(sh + 0x48);
  float inv_cs;
  float r1_out = r1 + pad;
  float r2_out = r2 + pad;
  int32_t x1_lo, x1_hi, z1_lo, z1_hi;
  int32_t x2_lo, x2_hi, z2_lo, z2_hi;
  int32_t min_x, max_x, min_z, max_z, cx;

  if (!cells_begin || cells_begin >= cells_end || cs <= 0.0f)
    return;

  inv_cs = 1.0f / cs;
  x1_lo = (int32_t)floorf((c1[0] - r1_out) * inv_cs);
  x1_hi = (int32_t)floorf((c1[0] + r1_out) * inv_cs);
  z1_lo = (int32_t)floorf((c1[1] - r1_out) * inv_cs);
  z1_hi = (int32_t)floorf((c1[1] + r1_out) * inv_cs);

  x2_lo = (int32_t)floorf((c2[0] - r2_out) * inv_cs);
  x2_hi = (int32_t)floorf((c2[0] + r2_out) * inv_cs);
  z2_lo = (int32_t)floorf((c2[1] - r2_out) * inv_cs);
  z2_hi = (int32_t)floorf((c2[1] + r2_out) * inv_cs);

  min_x = (x1_lo < x2_lo) ? x1_lo : x2_lo;
  max_x = (x1_hi > x2_hi) ? x1_hi : x2_hi;
  min_z = (z1_lo < z2_lo) ? z1_lo : z2_lo;
  max_z = (z1_hi > z2_hi) ? z1_hi : z2_hi;

  for (cx = min_x; cx <= max_x; cx++) {
    int in_x1 = (cx >= x1_lo && cx <= x1_hi);
    int in_x2 = (cx >= x2_lo && cx <= x2_hi);
    int32_t col_z_lo, col_z_hi;
    const SjSpatialCell *cell;

    if (!in_x1 && !in_x2)
      continue;
    if (in_x1 && in_x2) {
      col_z_lo = min_z;
      col_z_hi = max_z;
    } else if (in_x1) {
      col_z_lo = z1_lo;
      col_z_hi = z1_hi;
    } else {
      col_z_lo = z2_lo;
      col_z_hi = z2_hi;
    }

    cell = sj_spatial_lower_bound(cells_begin, cells_end, cx, col_z_lo);
    for (; cell < cells_end && cell->cx == cx && cell->cz <= col_z_hi; cell++) {
      void **it, **end;
      if (cell->begin >= cell->end)
        continue;
      if (!sj_spatial_cell_in_two_circles(cell->cx, cell->cz, cs,
                                          c1[0], c1[1], c2[0], c2[1],
                                          r1, r2, pad))
        continue;
      it = cell->begin;
      end = cell->end;
      for (; it < end; it++) {
        if (!sj_server_sleep_cb_inline(cb, (uint8_t *)(*it)))
          return;
      }
    }
  }
}

static int install_opt_checksleepers(void)
{
  static const uint8_t p_q2c[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x0f,0x28,0xe0,0x0f,0x28,0xe8,0x49,0x89,0xff,0x41
  };
  static const uint8_t p_scb[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x48,0x89,0xf5,0x53,0x48
  };
  static const uint8_t p_cs1_copy[16] = {
    0x49,0x8b,0x44,0x24,0x10,0x49,0x8b,0x74,0x24,0x08,0x48,0x89,0xc7,0x48,0x29,0xf7
  };
  /* 0x211923 inline zero-copy replacement (37 bytes; room is 122B to 0x21199d):
       mov rax, [r12+0x08]           ; cell->begin
       mov r12, [r12+0x10]           ; cell->end
       cmp rax, r12
       je  0x2118be                  ; empty cell -> next cell (rel32 = -0x78)
       mov [rsp+0x5c], ebx           ; save cz
       mov rbx, rax                  ; cur ptr
       mov qword ptr [rsp+0x28], 0   ; NULL -> skip operator delete on both exits
       jmp 0x2119bd                  ; enter stock callback loop (rel8 = +0x75) */
  static const uint8_t patch_cs1_copy[37] = {
    0x49,0x8b,0x44,0x24,0x08,
    0x4d,0x8b,0x64,0x24,0x10,
    0x4c,0x39,0xe0,
    0x0f,0x84,0x88,0xff,0xff,0xff,
    0x89,0x5c,0x24,0x5c,
    0x48,0x89,0xc3,
    0x48,0xc7,0x44,0x24,0x28,0x00,0x00,0x00,0x00,
    0xeb,0x75
  };
  static const uint8_t endbr64[4] = { 0xf3,0x0f,0x1e,0xfa };
  int ok = 0;

  if (!opt_verify_bytes(DST_OFF_NETCOMP_SET_CLIENT_BIT, endbr64, 4, "net_set_cbit") ||
      !opt_verify_bytes(DST_OFF_NETCOMP_SET_ALL_BITS, endbr64, 4, "net_set_abits") ||
      !opt_verify_bytes(DST_OFF_VEC_ENT_PUSH_SLOW, endbr64, 4, "vec_ent_push"))
    return 0;

  if (opt_install_dropin(DST_OFF_SH_QUERY_TWO_CIRCLES, p_q2c, sizeof(p_q2c),
                         (void *)sj_spatial_query_two_circles_fast,
                         "sh_query_two_circles"))
    ok = 1;

  if (opt_install_dropin(DST_OFF_SERVER_SLEEP_CB, p_scb, sizeof(p_scb),
                         (void *)sj_server_sleep_cb_hook,
                         "server_sleep_cb"))
    ok = 1;

  if (opt_verify_bytes(DST_OFF_CHECKSLEEPERS_COPY_SITE, p_cs1_copy,
                       sizeof(p_cs1_copy), "checksleepers_copy")) {
    long pagesz = sysconf(_SC_PAGESIZE);
    uint8_t *site = (uint8_t *)(g_opt_pie + DST_OFF_CHECKSLEEPERS_COPY_SITE);
    uintptr_t pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
    uintptr_t pend = (((uintptr_t)site + sizeof(patch_cs1_copy)) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
    if (mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_WRITE | PROT_EXEC) == 0) {
      memcpy(site, patch_cs1_copy, sizeof(patch_cs1_copy));
      __builtin___clear_cache((char *)site, (char *)(site + sizeof(patch_cs1_copy)));
      mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
      ok = 1;
    }
  }

  return ok;
}

/* =========================================================================
** Opt 18: cPhysicsComponent Deferred Broadphase Registration & Coalesced
**         SetCollisionMask / SetMass / SetCollisionGroup Re-Insert
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjPhysDeferSlot {
  void *ptr;
  uint32_t idx;
  uint32_t pad;
} SjPhysDeferSlot;

typedef struct SjPhysDeferQueue {
  void **items;
  uint32_t cnt;
  uint32_t cap;
  SjPhysDeferSlot *map;
  uint32_t map_cap;
  uint32_t map_mask;
} SjPhysDeferQueue;
#endif

typedef void (*phys_void_hook_fn)(void *comp);
typedef void (*phys_update_active_fn)(void *comp, uint8_t notify_lua);
typedef void (*phys_world_update_fn)(void *world, float dt);

static SjPhysDeferQueue      g_phys_defer = { NULL, 0, 0, NULL, 0, 0 };
static int                   g_phys_flushing = 0;
static phys_void_hook_fn     g_orig_phys_add_to_world = NULL;
static phys_void_hook_fn     g_orig_phys_rem_from_world = NULL;
static phys_update_active_fn g_orig_phys_update_active = NULL;
static phys_void_hook_fn     g_orig_phys_dtor = NULL;
static phys_void_hook_fn     g_orig_phys_del_dtor = NULL;
static phys_world_update_fn  g_orig_phys_world_update = NULL;

static inline uint32_t sj_phys_ptr_hash(const void *p)
{
  uint64_t x = (uint64_t)(uintptr_t)p;
  x >>= 4;
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  x *= 0xc4ceb9fe1a85ec53ULL;
  x ^= x >> 33;
  return (uint32_t)x;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API void sj_phys_defer_init(SjPhysDeferQueue *q)
{
  memset(q, 0, sizeof(*q));
}

SJ_OPT_API void sj_phys_defer_free(SjPhysDeferQueue *q)
{
  free(q->items);
  free(q->map);
  memset(q, 0, sizeof(*q));
}
#endif

static int sj_phys_defer_grow_map(SjPhysDeferQueue *q, uint32_t min_cap)
{
  uint32_t new_cap = q->map_cap ? (q->map_cap * 2u) : 256u;
  uint32_t new_mask, i;
  SjPhysDeferSlot *new_map;

  while (new_cap < min_cap) {
    if (new_cap > 0x40000000u) return 0;
    new_cap *= 2u;
  }
  new_map = (SjPhysDeferSlot *)calloc(new_cap, sizeof(SjPhysDeferSlot));
  if (!new_map) return 0;
  new_mask = new_cap - 1u;
  if (q->map) {
    for (i = 0; i < q->map_cap; i++) {
      if (q->map[i].ptr != NULL) {
        uint32_t pos = sj_phys_ptr_hash(q->map[i].ptr) & new_mask;
        while (new_map[pos].ptr != NULL) pos = (pos + 1u) & new_mask;
        new_map[pos] = q->map[i];
      }
    }
    free(q->map);
  }
  q->map = new_map;
  q->map_cap = new_cap;
  q->map_mask = new_mask;
  return 1;
}

SJ_OPT_API int sj_phys_defer_contains(const SjPhysDeferQueue *q,
                                      const void *phys)
{
  uint32_t mask, pos;
  if (!phys || !q->map || q->cnt == 0) return 0;
  mask = q->map_mask;
  pos = sj_phys_ptr_hash(phys) & mask;
  while (q->map[pos].ptr != NULL) {
    if (q->map[pos].ptr == phys) return 1;
    pos = (pos + 1u) & mask;
  }
  return 0;
}

SJ_OPT_API int sj_phys_defer_add(SjPhysDeferQueue *q, void *phys)
{
  uint32_t mask, pos, idx;
  if (!phys) return 0;

  if (q->map && q->cnt > 0) {
    mask = q->map_mask;
    pos = sj_phys_ptr_hash(phys) & mask;
    while (q->map[pos].ptr != NULL) {
      if (q->map[pos].ptr == phys) return 1;
      pos = (pos + 1u) & mask;
    }
  }
  if (q->cnt >= q->cap) {
    uint32_t new_cap = q->cap ? (q->cap * 2u) : 128u;
    void **ni;
    if (new_cap < q->cap) return 0;
    ni = (void **)realloc(q->items, (size_t)new_cap * sizeof(void *));
    if (!ni) return 0;
    q->items = ni;
    q->cap = new_cap;
  }
  if (!q->map ||
      (uint64_t)(q->cnt + 1u) * 4ULL >= (uint64_t)q->map_cap * 3ULL) {
    if (!sj_phys_defer_grow_map(q, q->map_cap ? (q->map_cap * 2u) : 256u))
      return 0;
  }
  mask = q->map_mask;
  pos = sj_phys_ptr_hash(phys) & mask;
  while (q->map[pos].ptr != NULL) pos = (pos + 1u) & mask;
  idx = q->cnt++;
  q->items[idx] = phys;
  q->map[pos].ptr = phys;
  q->map[pos].idx = idx;
  return 1;
}

static void sj_phys_defer_erase_pos(SjPhysDeferQueue *q, uint32_t pos)
{
  uint32_t mask = q->map_mask;
  uint32_t hole = pos;
  uint32_t cur = (hole + 1u) & mask;
  while (q->map[cur].ptr != NULL) {
    uint32_t home = sj_phys_ptr_hash(q->map[cur].ptr) & mask;
    if (((cur - home) & mask) >= ((cur - hole) & mask)) {
      q->map[hole] = q->map[cur];
      hole = cur;
    }
    cur = (cur + 1u) & mask;
  }
  q->map[hole].ptr = NULL;
  q->map[hole].idx = 0;
}

SJ_OPT_API int sj_phys_defer_remove(SjPhysDeferQueue *q, const void *phys)
{
  uint32_t mask, pos, idx, last_idx;
  if (!phys || !q->map || q->cnt == 0) return 0;
  mask = q->map_mask;
  pos = sj_phys_ptr_hash(phys) & mask;
  while (q->map[pos].ptr != NULL) {
    if (q->map[pos].ptr == phys) {
      idx = q->map[pos].idx;
      last_idx = --q->cnt;
      sj_phys_defer_erase_pos(q, pos);
      if (idx != last_idx) {
        void *moved = q->items[last_idx];
        uint32_t mpos = sj_phys_ptr_hash(moved) & mask;
        q->items[idx] = moved;
        while (q->map[mpos].ptr != NULL) {
          if (q->map[mpos].ptr == moved) {
            q->map[mpos].idx = idx;
            break;
          }
          mpos = (mpos + 1u) & mask;
        }
      }
      return 1;
    }
    pos = (pos + 1u) & mask;
  }
  return 0;
}

SJ_OPT_API void *sj_phys_defer_pop(SjPhysDeferQueue *q)
{
  void *phys;
  uint32_t mask, pos;
  if (q->cnt == 0) return NULL;
  phys = q->items[--q->cnt];
  if (q->map) {
    mask = q->map_mask;
    pos = sj_phys_ptr_hash(phys) & mask;
    while (q->map[pos].ptr != NULL) {
      if (q->map[pos].ptr == phys) {
        sj_phys_defer_erase_pos(q, pos);
        break;
      }
      pos = (pos + 1u) & mask;
    }
  }
  return phys;
}

/* Opt 60B-2: O(N) bulk drain of SjPhysDeferQueue (1 memset instead of N hash
   probes + N backward-shift erases during F#35 1,061-body spawn flush). */
SJ_OPT_API size_t sj_phys_defer_drain_all(SjPhysDeferQueue *q, void **out_items,
                                          size_t max_items)
{
  size_t n;
  if (!q || q->cnt == 0)
    return 0;
  n = q->cnt;
  if (n > max_items)
    n = max_items;
  if (out_items && n > 0)
    memcpy(out_items, q->items, n * sizeof(void *));
  if (n == q->cnt) {
    q->cnt = 0;
    if (q->map && q->map_cap > 0)
      memset(q->map, 0, (size_t)q->map_cap * sizeof(SjPhysDeferSlot));
  } else {
    size_t i;
    for (i = 0; i < n; i++)
      (void)sj_phys_defer_remove(q, out_items[i]);
  }
  return n;
}

/* Opt 60B-1: Inflate dynamic proxy AABB by exact Bullet DBVT_BP_MARGIN (0.05f)
   at createProxy time so newly spawned bodies don't escape 0-margin AABBs on tick 1. */
SJ_OPT_API void sj_bt_inflate_aabb_margin(const float in_min[4],
                                          const float in_max[4],
                                          float margin,
                                          float out_min[4],
                                          float out_max[4])
{
  out_min[0] = in_min[0] - margin;
  out_min[1] = in_min[1] - margin;
  out_min[2] = in_min[2] - margin;
  out_min[3] = in_min[3];
  out_max[0] = in_max[0] + margin;
  out_max[1] = in_max[1] + margin;
  out_max[2] = in_max[2] + margin;
  out_max[3] = in_max[3];
}

/* Opt 61C-1: Exact Bullet createProxy fat-AABB margin:
   - Dynamic bodies (cflags & 1 == 0): contact_thresh (0.02f) + DBVT_BP_MARGIN (0.05f) = 0.07f
   - Static bodies  (cflags & 1 != 0): contact_thresh (0.02f) + 0.001f = 0.021f
   Eliminates tick-1 DBVT remove+reinsert storms for BOTH dynamic & static bodies! */
SJ_OPT_API float sj_bt_create_proxy_margin(uint32_t cflags, float contact_thresh)
{
  if (!(contact_thresh >= 0.0f && contact_thresh < 1.0f))
    contact_thresh = 0.02f;
  return ((cflags & 0x1u) == 0u) ? (contact_thresh + 0.05f)
                                 : (contact_thresh + 0.001f);
}

/* Opt 61B: Exact zero-Lua-reentry decision kernel for Direct-Bridge Physics
   methods that call UpdateActiveState (SetShape / SetActive / SetDontRemoveOnSleep). */
SJ_OPT_API int sj_phys_direct_action_decide(int has_body, int in_world,
                                            int want_after, int notify_lua,
                                            int wake_skip_proven)
{
  if (!has_body)
    return 0; /* UpdateActiveState returns immediately at 0x1294f4. */
  if (want_after) {
    if (in_world)
      return 0; /* Already active -> UpdateActiveState returns at 0x1295ab. */
    if (!notify_lua)
      return 0; /* notify_lua == 0 -> no Lua call. */
    if (wake_skip_proven)
      return 1; /* OnPhysicsWake proven no-op -> suppress notify_lua! */
    return -1;  /* Must fall back to Lua C-call so OnPhysicsWake runs synchronously. */
  } else {
    if (!in_world)
      return 0; /* Already inactive -> UpdateActiveState returns at 0x129530. */
    if (!notify_lua)
      return 0; /* notify_lua == 0 -> no Lua call. */
    return -1;  /* Sleep transition -> fall back to Lua C-call for OnPhysicsSleep. */
  }
}

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef void *(*bt_dbvt_create_proxy_fn)(void *bp, const float *aabbMin,
                                         const float *aabbMax, int shapeType,
                                         void *userPtr, int16_t group,
                                         int16_t mask, void *dispatcher,
                                         void *multiSapProxy);
static bt_dbvt_create_proxy_fn g_orig_bt_dbvt_create_proxy = NULL;

/* Opt 60B-1 + Opt 61C-1: btDbvtBroadphase::createProxy (0x393380, vtable 0x51c6b0+0x10).
   Stock creates proxies with 0 fat-AABB margin, so newly spawned bodies immediately
   escape their leaf AABB on tick 1 when updateSingleAabb adds gContactBreakingThreshold
   (0.02f). Pre-inflate the DBVT leaf by exact margin, then restore exact aabbMin/aabbMax
   on proxy+0x1c/+0x2c so narrowphase & queries see exact un-inflated bounds. */
static void *sj_bt_dbvt_create_proxy_hook(void *bp, const float *aabbMin,
                                          const float *aabbMax, int shapeType,
                                          void *userPtr, int16_t group,
                                          int16_t mask, void *dispatcher,
                                          void *multiSapProxy)
{
  if (g_opt_bullet_v5 && userPtr && aabbMin && aabbMax) {
    uint32_t cflags = *(const uint32_t *)((const uint8_t *)userPtr + 0xe0);
    if (g_opt_phys_empu_r18 || (cflags & 0x1u) == 0u) {
      float fat_min[4], fat_max[4];
      float margin;
      uint8_t *proxy;
      if (g_opt_phys_empu_r18) {
        float thresh = *(const float *)(g_opt_pie + DST_OFF_BT_CONTACT_THRESH_F32);
        margin = sj_bt_create_proxy_margin(cflags, thresh);
      } else {
        margin = 0.05f;
      }
      sj_bt_inflate_aabb_margin(aabbMin, aabbMax, margin, fat_min, fat_max);
      proxy = (uint8_t *)g_orig_bt_dbvt_create_proxy(
          bp, fat_min, fat_max, shapeType, userPtr, group, mask, dispatcher,
          multiSapProxy);
      if (proxy) {
        memcpy(proxy + 0x1c, aabbMin, 16);
        memcpy(proxy + 0x2c, aabbMax, 16);
      }
      return proxy;
    }
  }
  return g_orig_bt_dbvt_create_proxy(bp, aabbMin, aabbMax, shapeType, userPtr,
                                     group, mask, dispatcher, multiSapProxy);
}

static int install_opt_bullet_v5(void)
{
  void *orig_cp = NULL;
  if (!g_opt_bullet_v5)
    return 0;
  if (opt_patch_vtable_slot(DST_OFF_BT_DBVT_VTBL + 0x10,
                            DST_OFF_BT_DBVT_CREATE_PROXY,
                            (void *)sj_bt_dbvt_create_proxy_hook,
                            &orig_cp, "bt_dbvt_create_proxy_v5")) {
    g_orig_bt_dbvt_create_proxy = (bt_dbvt_create_proxy_fn)orig_cp;
    return 1;
  }
  return 0;
}
#else
static int install_opt_bullet_v5(void) { return 0; }
#endif

/* Exact Linux Build 765779 active-state check (0x1294f6..0x12952b). */
SJ_OPT_API int sj_phys_should_be_active(const uint8_t *phys)
{
  const uint8_t *ent;
  if (phys[0xa4] == 0)
    return 0;
  ent = *(const uint8_t *const *)(phys + 0x18);
  if (!ent)
    return 0;
  if (*(const uint16_t *)(phys + 0xa6) == 0 &&
      ent[0x1ac] != 0 &&
      phys[0xa5] == 0)
    return 0;
  if (*(void *const *)(ent + 0x88) != NULL)
    return 0;
  return 1;
}

SJ_OPT_API int sj_phys_should_be_in_world(const uint8_t *phys)
{
  const uint8_t *body = *(const uint8_t *const *)(phys + 0x78);
  if (!body)
    return 0;
  if (*(void *const *)(body + 0xc0) != NULL)
    return 0; /* already has m_broadphaseHandle */
  return sj_phys_should_be_active(phys);
}

static void sj_phys_add_to_world_hook(void *comp)
{
  const uint8_t *p = (const uint8_t *)comp;
  const uint8_t *body = *(const uint8_t *const *)(p + 0x78);
  if (!body || *(void *const *)(body + 0xc0) != NULL)
    return;
  if (g_phys_flushing) {
    g_orig_phys_add_to_world(comp);
    return;
  }
  if (!sj_phys_defer_add(&g_phys_defer, comp))
    g_orig_phys_add_to_world(comp);
}

static void sj_phys_rem_from_world_hook(void *comp)
{
  sj_phys_defer_remove(&g_phys_defer, comp);
  g_orig_phys_rem_from_world(comp);
}

#ifndef STARVEJIT_OPT_UNIT_TEST
static int sj_phys_is_in_world_now(const uint8_t *comp)
{
  const uint8_t *body = *(const uint8_t *const *)(comp + 0x78);
  if (!body)
    return 0;
  if (*(void *const *)(body + 0xc0) != NULL)
    return 1;
  return sj_phys_defer_contains(&g_phys_defer, comp) ? 1 : 0;
}
#endif

static void sj_phys_update_active_hook(void *comp, uint8_t notify_lua)
{
  const uint8_t *p = (const uint8_t *)comp;
  const uint8_t *body = *(const uint8_t *const *)(p + 0x78);
  int in_bullet, in_defer, want;

  if (!body) return;
  in_bullet = (*(void *const *)(body + 0xc0) != NULL);
  in_defer  = sj_phys_defer_contains(&g_phys_defer, comp);
  want      = sj_phys_should_be_active(p);

  if (want) {
    uint8_t wake_notify;
    uint32_t pw_lua_seq0;
    SjFlushWakeBatch *saved_b;
    if (in_bullet || in_defer)
      return; /* already active (in Bullet or queued) -> avoid duplicate OnPhysicsWake */
    wake_notify = g_phys_suppress_wake_lua ? 0u : notify_lua;
    pw_lua_seq0 = g_pw_lua_ran_seq;
    saved_b = g_flush_wake_batch;
    if (__builtin_expect(wake_notify && !g_phys_wake_skip_installed, 0)) {
      sj_flush_batch_invalidate_lua();
      g_flush_wake_batch = NULL;
    }
    g_orig_phys_update_active(comp, wake_notify);
    /* 2A-02 + R3 P1-5: Restore suspended batch pointer and invalidate AFTER
       g_orig_phys_update_active returns whenever OnPhysicsWake actually ran Lua
       (zero invalidations or batch writes on skipped wakes!). */
    if (__builtin_expect(wake_notify && (!g_phys_wake_skip_installed || g_pw_lua_ran_seq != pw_lua_seq0), 0)) {
      g_flush_wake_batch = saved_b;
      sj_flush_batch_invalidate_lua();
    }
  } else {
    uint8_t sleep_notify = notify_lua;
    if (sj_phys_sleep_skip_mode_decide(in_bullet, in_defer, 0, 0) == 0)
      return; /* Opt 64A-Fix: already inactive -> 0 work (eliminates redundant scans!). */
#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)
    if (sleep_notify && g_opt_phys_sleep_skip &&
        sj_phys_can_skip_sleep_readonly(p))
      sleep_notify = 0u;
#endif
    if (in_bullet) {
      if (__builtin_expect(sleep_notify != 0u, 0)) {
        SjFlushWakeBatch *saved_b = g_flush_wake_batch;
        sj_flush_batch_invalidate_lua();
        g_flush_wake_batch = NULL;
        g_orig_phys_update_active(comp, sleep_notify);
        g_flush_wake_batch = saved_b;
        sj_flush_batch_invalidate_lua();
      } else {
        g_orig_phys_update_active(comp, 0u);
      }
    } else if (in_defer) {
      sj_phys_defer_remove(&g_phys_defer, comp);
#ifndef STARVEJIT_OPT_UNIT_TEST
      if (sleep_notify) {
        typedef void (*sim_call_lua_fn)(void *sim, int nargs, int nres);
        const uint8_t *ent = *(const uint8_t *const *)(p + 0x18);
        if (ent) {
          uint8_t *sim = *(uint8_t **)(ent + 0xc8);
          if (sim) {
            lua_State *L = *(lua_State **)(sim + 0xd8);
            if (L) {
              SjFlushWakeBatch *saved_b = g_flush_wake_batch;
              sj_flush_batch_invalidate_lua();
              g_flush_wake_batch = NULL;
              lua_getfield(L, LUA_GLOBALSINDEX, "OnPhysicsSleep");
              lua_pushnumber(L, (lua_Number)(*(const uint32_t *)(ent + 0x08)));
              ((sim_call_lua_fn)(g_opt_pie + DST_OFF_SIM_CALL_LUA))(sim, 1, 0);
              g_flush_wake_batch = saved_b;
              sj_flush_batch_invalidate_lua();
            }
          }
        }
      }
#else
      if (sleep_notify) {
        SjFlushWakeBatch *saved_b = g_flush_wake_batch;
        sj_flush_batch_invalidate_lua();
        g_flush_wake_batch = NULL;
        g_flush_wake_batch = saved_b;
        sj_flush_batch_invalidate_lua();
      }
#endif
    }
  }
}

static void sj_phys_dtor_hook(void *comp)
{
  sj_phys_defer_remove(&g_phys_defer, comp);
  g_orig_phys_dtor(comp);
}

static void sj_phys_del_dtor_hook(void *comp)
{
  sj_phys_defer_remove(&g_phys_defer, comp);
  g_orig_phys_del_dtor(comp);
}

static int g_opt_bt_iters = 0;
static int g_opt_bt_max_substeps = 0;
static int g_phys_world_upd_hooked = 0;

SJ_OPT_API void sj_bt_compute_substep_params(float dt, int is_30hz,
                                             int cap_substeps,
                                             float dt_30hz, float dt_60hz,
                                             int *out_max_substeps,
                                             float *out_fixed_dt)
{
  int stock_max = is_30hz ? 2 : 4;
  float fixed_dt = is_30hz ? dt_30hz : dt_60hz;
  int max_sub = stock_max;
  (void)dt;

  if (cap_substeps > 0) {
    int eff_cap = cap_substeps;
    /* In 60 Hz physics mode (fixedTimeStep = 1/60 s), always floor eff_cap >= 2
       so 30 Hz server ticks, SetTimeScale(2), 41..59 FPS frames, and 60 Hz
       m_localTime rollovers never drop substeps (0% extra work at steady 60 Hz
       1x), while still eliminating 3-4x catch-up spikes! */
    if (!is_30hz && eff_cap < 2)
      eff_cap = 2;
    if (eff_cap < max_sub)
      max_sub = eff_cap;
  }
  if (out_max_substeps) *out_max_substeps = max_sub;
  if (out_fixed_dt) *out_fixed_dt = fixed_dt;
}

static int sj_bt_bulk_flush_defer_r28(uint8_t *dw, void **batch, size_t n,
                                      uint32_t *io_dadd);

static void sj_phys_world_update_hook(void *world, float dt)
{
  typedef int (*step_sim_vfn)(void *dw, float timeStep, int maxSubSteps,
                              float fixedTimeStep);
  uint64_t phys_t0 = 0;

  if (__builtin_expect(g_opt_profile_cpp, 0)) {
    memset(&g_prof_phys, 0, sizeof(g_prof_phys));
    g_prof_phys.active = 1;
    phys_t0 = sj_prof_now_ns();
  }

  if (g_opt_bt_iters > 0 && world != NULL) {
    uint8_t *dw = *(uint8_t **)((uint8_t *)world + 0x30);
    if (dw != NULL && *(int32_t *)(dw + 0xa4) != g_opt_bt_iters)
      *(int32_t *)(dw + 0xa4) = g_opt_bt_iters;
  }
  if (g_phys_defer.cnt > 0) {
    uint64_t dt0 = __builtin_expect(phys_t0 != 0, 0) ? sj_prof_now_ns() : 0;
    uint32_t dcnt = g_phys_defer.cnt;
    uint32_t dadd = 0;
    g_phys_flushing = 1;
    if (g_opt_bullet_v5 && world != NULL) {
      /* Opt 60B-2: Pre-reserve Bullet m_collisionObjects & m_nonStaticRigidBodies
         and bulk-drain g_phys_defer with 1 memset instead of N hash erases. */
      typedef void *(*bt_alloc_fn)(size_t sz, int align);
      typedef void (*bt_free_fn)(void *p);
      uint8_t *dw = *(uint8_t **)((uint8_t *)world + 0x30);
      if (dw && g_opt_pie) {
        bt_alloc_fn bt_alloc = (bt_alloc_fn)(g_opt_pie + DST_OFF_BT_ALIGNED_ALLOC);
        bt_free_fn  bt_free  = (bt_free_fn)(g_opt_pie + DST_OFF_BT_ALIGNED_FREE);
        int32_t co_sz  = *(const int32_t *)(dw + 0x0c);
        int32_t co_cap = *(const int32_t *)(dw + 0x10);
        int32_t need_co = co_sz + (int32_t)dcnt;
        if (co_sz >= 0 && need_co > co_cap && need_co < (1 << 20)) {
          int32_t ncap = (co_cap > 0) ? co_cap : 64;
          while (ncap < need_co) ncap <<= 1;
          void **na = (void **)bt_alloc((size_t)ncap * sizeof(void *), 16);
          if (na) {
            void **old = *(void ***)(dw + 0x18);
            if (old && co_sz > 0)
              memcpy(na, old, (size_t)co_sz * sizeof(void *));
            if (old && dw[0x20] != 0)
              bt_free(old);
            *(void ***)(dw + 0x18) = na;
            *(int32_t *)(dw + 0x10) = ncap;
            dw[0x20] = 1;
          }
        }
        {
          int32_t ns_sz  = *(const int32_t *)(dw + 0x144);
          int32_t ns_cap = *(const int32_t *)(dw + 0x148);
          int32_t need_ns = ns_sz + (int32_t)dcnt;
          if (ns_sz >= 0 && need_ns > ns_cap && need_ns < (1 << 20)) {
            int32_t ncap = (ns_cap > 0) ? ns_cap : 64;
            while (ncap < need_ns) ncap <<= 1;
            void **na = (void **)bt_alloc((size_t)ncap * sizeof(void *), 16);
            if (na) {
              void **old = *(void ***)(dw + 0x150);
              if (old && ns_sz > 0)
                memcpy(na, old, (size_t)ns_sz * sizeof(void *));
              if (old && dw[0x158] != 0)
                bt_free(old);
              *(void ***)(dw + 0x150) = na;
              *(int32_t *)(dw + 0x148) = ncap;
              dw[0x158] = 1;
            }
          }
        }
      }
      {
        void *stack_batch[2048];
        void **batch = stack_batch;
        size_t bcap = 2048u;
        int bheap = 0;
        if (dcnt > bcap) {
          void **nb = (void **)malloc((size_t)dcnt * sizeof(void *));
          if (nb) { batch = nb; bcap = dcnt; bheap = 1; }
        }
        while (g_phys_defer.cnt > 0) {
          size_t n = sj_phys_defer_drain_all(&g_phys_defer, batch, bcap);
          if (g_opt_bt_bulk_r28 && n >= 16u && dw != NULL &&
              sj_bt_bulk_flush_defer_r28(dw, batch, n, &dadd)) {
            continue;
          }
          {
            size_t bi;
            for (bi = n; bi > 0; bi--) {
              void *comp = batch[bi - 1u];
              if (bi >= 3u)
                __builtin_prefetch(batch[bi - 3u], 0, 1);
              if (sj_phys_should_be_in_world((const uint8_t *)comp)) {
                g_orig_phys_add_to_world(comp);
                dadd++;
              }
            }
          }
        }
        if (bheap) free(batch);
      }
    } else {
      void *comp;
      while ((comp = sj_phys_defer_pop(&g_phys_defer)) != NULL) {
        const uint8_t *p = (const uint8_t *)comp;
        if (sj_phys_should_be_in_world(p)) {
          g_orig_phys_add_to_world(comp);
          dadd++;
        }
      }
    }
    g_phys_flushing = 0;
    if (__builtin_expect(dt0 != 0, 0)) {
      g_prof_phys.defer_cnt = dcnt;
      g_prof_phys.defer_added = dadd;
      g_prof_phys.ns_defer = sj_prof_now_ns() - dt0;
    }
  }

  /* Opt 48B: Cap Bullet catch-up substeps in cPhysicsWorld::Update (0x1bfa00). */
  {
    uint64_t st0 = __builtin_expect(phys_t0 != 0, 0) ? sj_prof_now_ns() : 0;
    int did_step = 0;
    if (g_opt_bt_max_substeps > 0 && world != NULL) {
      float zero_f = *(const float *)(g_opt_pie + DST_OFF_FLOAT_ZERO);
      uint8_t *sim, *sim_state, *dw;
      if (!(dt > zero_f)) {
        g_prof_phys.active = 0;
        return;
      }
      sim = *(uint8_t **)((uint8_t *)world + 0x68);
      sim_state = sim ? *(uint8_t **)(sim + 0xe0) : NULL;
      dw = *(uint8_t **)((uint8_t *)world + 0x30);
      if (sim_state && dw) {
        int is_30hz = (sim_state[0x1cc] != 0) ? 1 : 0;
        float dt_30hz = *(const float *)(g_opt_pie + DST_OFF_FLOAT_DT_30HZ);
        float dt_60hz = *(const float *)(g_opt_pie + DST_OFF_FLOAT_DT_60HZ);
        int max_sub = 2;
        float fixed_dt = dt_30hz;
        void *const *dw_vtbl = *(void *const *const *)dw;
        sj_bt_compute_substep_params(dt, is_30hz, g_opt_bt_max_substeps,
                                     dt_30hz, dt_60hz, &max_sub, &fixed_dt);
        ((step_sim_vfn)dw_vtbl[0x68 / sizeof(void *)])(dw, dt, max_sub, fixed_dt);
        did_step = 1;
      }
    }
    if (!did_step)
      g_orig_phys_world_update(world, dt);
    if (__builtin_expect(phys_t0 != 0, 0)) {
      uint64_t end = sj_prof_now_ns();
      uint64_t tot = end - phys_t0;
      g_prof_phys.ns_step = end - st0;
      g_prof_phys.active = 0;
      if (tot >= 400000ULL) {
        uint64_t bp_clean = (g_prof_phys.ns_bp_calc > g_prof_phys.ns_bp_collide)
            ? (g_prof_phys.ns_bp_calc - g_prof_phys.ns_bp_collide) : 0;
        uint64_t accounted = g_prof_phys.ns_aabb + g_prof_phys.ns_bp_calc +
                             g_prof_phys.ns_disp_total + g_prof_phys.ns_bpi_total +
                             g_prof_phys.ns_pred_c + g_prof_phys.ns_calc_isl +
                             g_prof_phys.ns_integ + g_prof_phys.ns_sync_m;
        uint64_t unacc = (g_prof_phys.ns_step > accounted) ? (g_prof_phys.ns_step - accounted) : 0;
        fprintf(stderr,
                "[SJ_PROF_PHYS] tot=%luus defer=%luus(%u/%u) step=%luus | "
                "aabb=%luus(c=%u act=%u esc=%u[n=%u s2=%u dg=%u ob=%u] mt=%u) | "
                "bp=%luus(col=%luus clean=%luus mt=%u wk=%u new=%u) | "
                "disp=%luus(p1=%lu p2=%lu p3=%lu tot=%u par=%u ser=%u[cf=%u nsh=%u av=%u(%lx) cc=%u cmp=%u s=%u/%u] nullP=%u nullStg=%u bvhP=%u) | "
                "bpi=%luus(bld=%lu srt=%lu isl=%u maxM=%u totM=%u giant=%u fb=%u nc=%u "
                "gSet=%lu gCol=%lu gIt=%lu gFin=%lu smMT=%u sm=%lu kin=%u/%lu) | "
                "sub(pred=%lu calcI=%lu integ=%lu syncM=%lu(%u/%u) oth=%luus)\n",
                (unsigned long)(tot / 1000ULL),
                (unsigned long)(g_prof_phys.ns_defer / 1000ULL),
                g_prof_phys.defer_added, g_prof_phys.defer_cnt,
                (unsigned long)(g_prof_phys.ns_step / 1000ULL),
                (unsigned long)(g_prof_phys.ns_aabb / 1000ULL),
                g_prof_phys.aabb_calls, g_prof_phys.aabb_active,
                g_prof_phys.aabb_escaped, g_prof_phys.aabb_esc_null,
                g_prof_phys.aabb_esc_st2, g_prof_phys.aabb_esc_diag,
                g_prof_phys.aabb_esc_oob, g_prof_phys.aabb_mt_fired,
                (unsigned long)(g_prof_phys.ns_bp_calc / 1000ULL),
                (unsigned long)(g_prof_phys.ns_bp_collide / 1000ULL),
                (unsigned long)(bp_clean / 1000ULL),
                g_prof_phys.bp_mt_fired, g_prof_phys.bp_work, g_prof_phys.bp_new_pairs,
                (unsigned long)(g_prof_phys.ns_disp_total / 1000ULL),
                (unsigned long)(g_prof_phys.ns_disp_p1 / 1000ULL),
                (unsigned long)(g_prof_phys.ns_disp_p2 / 1000ULL),
                (unsigned long)(g_prof_phys.ns_disp_p3 / 1000ULL),
                g_prof_phys.disp_total, g_prof_phys.disp_par, g_prof_phys.disp_ser,
                g_prof_phys.disp_ser_cf, g_prof_phys.disp_ser_nsh,
                g_prof_phys.disp_ser_av, (unsigned long)g_prof_phys.disp_ser_vt,
                g_prof_phys.disp_ser_cc, g_prof_phys.disp_ser_cmp,
                g_prof_phys.disp_ser_s0t, g_prof_phys.disp_ser_s1t,
                g_prof_phys.disp_null_par, g_prof_phys.disp_null_staged,
                g_prof_phys.disp_bvh_par,
                (unsigned long)(g_prof_phys.ns_bpi_total / 1000ULL),
                (unsigned long)(g_prof_phys.ns_bpi_build / 1000ULL),
                (unsigned long)(g_prof_phys.ns_bpi_sort / 1000ULL),
                g_prof_phys.bpi_n_isl, g_prof_phys.bpi_max_mans, g_prof_phys.bpi_total_mans,
                g_prof_phys.bpi_giant_fired, g_prof_phys.bpi_giant_fallback, g_prof_phys.bpi_giant_nc,
                (unsigned long)(g_prof_phys.ns_giant_setup / 1000ULL),
                (unsigned long)(g_prof_phys.ns_giant_color / 1000ULL),
                (unsigned long)(g_prof_phys.ns_giant_iters / 1000ULL),
                (unsigned long)(g_prof_phys.ns_giant_finish / 1000ULL),
                g_prof_phys.bpi_small_mt,
                (unsigned long)(g_prof_phys.ns_small_isl / 1000ULL),
                g_prof_phys.bpi_kin_isl,
                (unsigned long)(g_prof_phys.ns_kin_isl / 1000ULL),
                (unsigned long)(g_prof_phys.ns_pred_c / 1000ULL),
                (unsigned long)(g_prof_phys.ns_calc_isl / 1000ULL),
                (unsigned long)(g_prof_phys.ns_integ / 1000ULL),
                (unsigned long)(g_prof_phys.ns_sync_m / 1000ULL),
                g_prof_phys.sync_skipped, g_prof_phys.sync_total,
                (unsigned long)(unacc / 1000ULL));
      }
    }
  }
}

static int ensure_phys_world_update_hooked(void)
{
  static const uint8_t p_wupd[16] = {
    0xf3,0x0f,0x1e,0xfa,0x53,0x48,0x83,0xec,0x10,0x0f,0x2f,0x05,0x44,0x26,0x28,0x00
  };
  void *o_wupd = NULL;
  if (g_phys_world_upd_hooked)
    return 1;
  if (!opt_verify_bytes(DST_OFF_PHYS_WORLD_UPDATE, p_wupd, sizeof(p_wupd), "phys_world_upd"))
    return 0;
  if (!opt_install_callorig(DST_OFF_PHYS_WORLD_UPDATE, p_wupd, 5,
                            (void *)sj_phys_world_update_hook, &o_wupd,
                            "phys_world_upd"))
    return 0;
  g_orig_phys_world_update = (phys_world_update_fn)o_wupd;
  g_phys_world_upd_hooked = 1;
  return 1;
}

static int install_opt_phys_defer(void)
{
  static const uint8_t p_add[16] = {
    0xf3,0x0f,0x1e,0xfa,0x48,0x8b,0x77,0x78,0x48,0x85,0xf6,0x74,0x0a,0x48,0x83,0xbe
  };
  static const uint8_t p_rem[16] = {
    0xf3,0x0f,0x1e,0xfa,0x48,0x8b,0x77,0x78,0x48,0x85,0xf6,0x74,0x4b,0x48,0x83,0xbe
  };
  static const uint8_t p_upd[16] = {
    0xf3,0x0f,0x1e,0xfa,0x55,0x53,0x48,0x89,0xfb,0x48,0x83,0xec,0x08,0x48,0x8b,0x7f
  };
  void *o_add = NULL, *o_rem = NULL, *o_upd = NULL;
  void *o_d0 = NULL, *o_d1 = NULL;

  if (!opt_verify_bytes(DST_OFF_PHYS_ADD_TO_WORLD, p_add, sizeof(p_add), "phys_add_world") ||
      !opt_verify_bytes(DST_OFF_PHYS_REM_FROM_WORLD, p_rem, sizeof(p_rem), "phys_rem_world") ||
      !opt_verify_bytes(DST_OFF_PHYS_UPDATE_ACTIVE, p_upd, sizeof(p_upd), "phys_upd_active") ||
      !opt_verify_vtable_slot(DST_OFF_PHYS_VTBL + 0x00, DST_OFF_PHYS_DTOR, "phys_dtor") ||
      !opt_verify_vtable_slot(DST_OFF_PHYS_VTBL + 0x08, DST_OFF_PHYS_DEL_DTOR, "phys_del_dtor"))
    return 0;

  if (!ensure_phys_world_update_hooked())
    return 0;

  if (!opt_install_callorig(DST_OFF_PHYS_ADD_TO_WORLD, p_add, 7, (void *)sj_phys_add_to_world_hook, &o_add, "phys_add_world") ||
      !opt_install_callorig(DST_OFF_PHYS_REM_FROM_WORLD, p_rem, 7, (void *)sj_phys_rem_from_world_hook, &o_rem, "phys_rem_world") ||
      !opt_install_callorig(DST_OFF_PHYS_UPDATE_ACTIVE, p_upd, 5, (void *)sj_phys_update_active_hook, &o_upd, "phys_upd_active") ||
      !opt_patch_vtable_slot(DST_OFF_PHYS_VTBL + 0x00, DST_OFF_PHYS_DTOR, (void *)sj_phys_dtor_hook, &o_d0, "phys_dtor") ||
      !opt_patch_vtable_slot(DST_OFF_PHYS_VTBL + 0x08, DST_OFF_PHYS_DEL_DTOR, (void *)sj_phys_del_dtor_hook, &o_d1, "phys_del_dtor"))
    return 0;

  g_orig_phys_add_to_world   = (phys_void_hook_fn)o_add;
  g_orig_phys_rem_from_world = (phys_void_hook_fn)o_rem;
  g_orig_phys_update_active  = (phys_update_active_fn)o_upd;
  g_phys_update_active_hooked = 1;
  g_orig_phys_dtor           = (phys_void_hook_fn)o_d0;
  g_orig_phys_del_dtor       = (phys_void_hook_fn)o_d1;
  return 1;
}

