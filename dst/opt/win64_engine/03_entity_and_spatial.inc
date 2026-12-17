/* =========================================================================
** Opt 5: cEntityManager::PostUpdateComponents O(1) Filter + Noop Skip
** ========================================================================= */

static inline size_t sj_srv_pu_hash_idx(uintptr_t ptr, size_t mask)
{
  uint64_t h = (uint64_t)ptr * 11400714819323198485ULL;
  h ^= h >> 32;
  return (size_t)h & mask;
}

static void sj_srv_pu_build_filter(const SjMsvcPtrVec *filter,
                                   uintptr_t *stack_buf, size_t stack_cap,
                                   uintptr_t **out_ht, size_t *out_mask,
                                   int *out_heap, int *out_has_null,
                                   void ***out_fbegin, void ***out_fend,
                                   size_t *out_cnt)
{
  void **fb = filter->begin;
  void **fe = filter->end;
  size_t n = (fe > fb) ? (size_t)(fe - fb) : 0;
  size_t cap, mask, i;
  uintptr_t *ht;

  *out_fbegin = fb;
  *out_fend = fe;
  *out_cnt = n;
  *out_has_null = 0;

  if (n <= 4) {
    if (*out_heap) {
      free(*out_ht);
      *out_heap = 0;
    }
    *out_ht = NULL;
    *out_mask = 0;
    return;
  }

  cap = 16;
  while (cap < n * 2)
    cap <<= 1;

  if (cap <= stack_cap) {
    if (*out_heap) {
      free(*out_ht);
      *out_heap = 0;
    }
    ht = stack_buf;
    memset(ht, 0, cap * sizeof(uintptr_t));
  } else {
    if (*out_heap)
      free(*out_ht);
    ht = (uintptr_t *)calloc(cap, sizeof(uintptr_t));
    if (!ht) {
      *out_ht = NULL;
      *out_mask = 0;
      *out_heap = 0;
      return;
    }
    *out_heap = 1;
  }

  mask = cap - 1;
  for (i = 0; i < n; i++) {
    uintptr_t k = (uintptr_t)fb[i];
    size_t idx;
    if (k == 0) {
      *out_has_null = 1;
      continue;
    }
    idx = sj_srv_pu_hash_idx(k, mask);
    while (ht[idx] != 0 && ht[idx] != k)
      idx = (idx + 1) & mask;
    ht[idx] = k;
  }

  *out_ht = ht;
  *out_mask = mask;
}

/* Opt 30 (Opt 75B-2): O(K) Entity-Driven Filtered PostUpdateComponents Gate.
** When filter != NULL, fcnt is small relative to non-noop world pool size, and
** every non-noop pool is an unsplit SoundEmitter or Follower pool (pool[0x50]==0),
** iterate ONLY the fcnt entities in filter instead of walking 30,000 world comps! */
static int g_srv_pu_ent_driven_ok = 0;

SJ_SRV_API int sj_srv_pu_can_use_entity_driven(const uint8_t *const *pools_beg,
                                               const uint8_t *const *pools_end,
                                               size_t fcnt,
                                               const void *noop_fn,
                                               const void *se_vtbl,
                                               const void *fol_vtbl,
                                               const void *out_target_vtbls[2],
                                               int *out_n_targets)
{
  size_t total_non_noop = 0u;
  int n_targets = 0;
  const uint8_t *const *pit;

  if (out_n_targets) *out_n_targets = 0;
  if (!pools_beg || pools_beg >= pools_end || fcnt == 0u || !out_target_vtbls || !out_n_targets)
    return 0;

  for (pit = pools_beg; pit < pools_end; pit++) {
    const uint8_t *pool = *pit;
    void *const *it;
    void *const *end;
    const void *c0;
    const void *vt0;
    const void *fn0;
    int already = 0, ti;

    if (!pool) continue;
    if (pool[0x50] != 0u) {
      it  = *(void *const *const *)(pool + 0x30);
      end = *(void *const *const *)(pool + 0x38);
    } else {
      it  = *(void *const *const *)(pool + 0x10);
      end = *(void *const *const *)(pool + 0x18);
    }
    if (!it || it >= end)
      continue;
    c0 = *it;
    if (!c0) return 0;
    vt0 = *(const void *const *)c0;
    if (!vt0) return 0;
    fn0 = ((void *const *)vt0)[4]; /* +0x20: Component::PostUpdate */
    if (fn0 == noop_fn)
      continue;
    /* Only fast-path unsplit SoundEmitter / Follower pools (pool[0x50] == 0). */
    if (pool[0x50] != 0u)
      return 0;
    if (vt0 != se_vtbl && vt0 != fol_vtbl)
      return 0;
    total_non_noop += (size_t)(end - it);
    for (ti = 0; ti < n_targets; ti++) {
      if (out_target_vtbls[ti] == vt0) { already = 1; break; }
    }
    if (!already) {
      if (n_targets >= 2) return 0;
      out_target_vtbls[n_targets++] = vt0;
    }
  }
  if (n_targets == 0 || fcnt * 8u >= total_non_noop)
    return 0;
  *out_n_targets = n_targets;
  return 1;
}

static void sj_srv_post_update_components(void *mgr, const SjMsvcPtrVec *filter)
{
  typedef void (*post_update_fn)(void *comp);
  uint8_t *m = (uint8_t *)mgr;
  void *noop_fn = (void *)(g_srv_base + g_srv_rvas->core.comp_postupdate_noop);
  void **pool_it;
  uintptr_t stack_ht[256];
  uintptr_t *ht = NULL;
  size_t ht_mask = 0;
  int ht_heap = 0;
  int has_null = 0;
  void **fbegin = NULL;
  void **fend = NULL;
  size_t fcnt = 0;

  m[0x268] = 0;
  pool_it = *(void ***)(m + 0xa0);
  if (pool_it == *(void ***)(m + 0xa8)) {
    m[0x268] = 1;
    return;
  }

  if (filter) {
    /* Opt 30 (Opt 75B-2): O(K) entity-driven fast path when filter is small. */
    void **fb0 = filter->begin;
    void **fe0 = filter->end;
    size_t fn0 = (fe0 > fb0) ? (size_t)(fe0 - fb0) : 0u;
    if (fn0 == 0u) {
      m[0x268] = 1;
      return;
    }
    if (g_srv_pu_ent_driven_ok && fn0 <= 64u) {
      const void *se_vtbl  = (const void *)(g_srv_base + g_srv_rvas->core.vtbl_soundemitter);
      const void *fol_vtbl = (const void *)(g_srv_base + g_srv_rvas->core.vtbl_follower);
      const void *targets[2] = { NULL, NULL };
      int n_targets = 0;
      if (sj_srv_pu_can_use_entity_driven(
              *(const uint8_t *const *const *)(m + 0xa0),
              *(const uint8_t *const *const *)(m + 0xa8),
              fn0, noop_fn, se_vtbl, fol_vtbl, targets, &n_targets)) {
        int ti;
        fbegin = fb0;
        fend   = fe0;
        fcnt   = fn0;
        for (ti = 0; ti < n_targets && fcnt > 0u; ti++) {
          const void *tvtbl = targets[ti];
          post_update_fn pfn = (post_update_fn)((void *const *)tvtbl)[4];
          int is_fol = (tvtbl == fol_vtbl) ? 1 : 0;
          size_t fi;
          for (fi = 0u; fi < fcnt; fi++) {
            uint8_t *ent = (uint8_t *)fbegin[fi];
            size_t dj;
            int dup = 0;
            uint8_t *const *cb;
            uint8_t *const *ce;
            if (!ent || *(const uint32_t *)(ent + 0x08) == 0xffffffffu) continue;
            for (dj = 0u; dj < fi; dj++) {
              if (fbegin[dj] == (void *)ent) { dup = 1; break; }
            }
            if (dup) continue;
            cb = *(uint8_t *const *const *)(ent + 0x100);
            ce = *(uint8_t *const *const *)(ent + 0x108);
            for (; cb < ce; cb++) {
              uint8_t *comp = *cb;
              if (comp && *(const void *const *)comp == tvtbl) {
                /* Follower::PostUpdate (0x0aaaa0) early-outs if [comp+0x60]==NULL. */
                if (is_fol && *(const void *const *)(comp + 0x60) == NULL)
                  continue;
                pfn(comp);
                if (filter->begin != fbegin || filter->end != fend) {
                  fbegin = filter->begin;
                  fend   = filter->end;
                  fcnt   = (fend > fbegin) ? (size_t)(fend - fbegin) : 0u;
                  if (fcnt == 0u) break;
                }
              }
            }
            if (fcnt == 0u) break;
          }
        }
        m[0x268] = 1;
        return;
      }
    }

    sj_srv_pu_build_filter(filter, stack_ht, 256,
                           &ht, &ht_mask, &ht_heap, &has_null,
                           &fbegin, &fend, &fcnt);
    if (fcnt == 0) {
      m[0x268] = 1;
      return;
    }
  }

  for (; pool_it != *(void ***)(m + 0xa8); pool_it++) {
    uint8_t *pool = (uint8_t *)(*pool_it);
    void **it, **end;

    if (pool[0x50] != 0) {
      it  = *(void ***)(pool + 0x30);
      end = *(void ***)(pool + 0x38);
    } else {
      it  = *(void ***)(pool + 0x10);
      end = *(void ***)(pool + 0x18);
    }

    for (; it != end; it++) {
      uint8_t *comp = (uint8_t *)(*it);
      void *const *vtbl = *(void *const *const *)comp;
      void *fn = vtbl[4]; /* +0x20: Component::PostUpdate */

      if (fn == noop_fn)
        continue;

      if (filter) {
        uintptr_t ent = *(const uintptr_t *)(comp + 0x18);
        int found = 0;
        if (fcnt <= 4) {
          size_t k;
          for (k = 0; k < fcnt; k++) {
            if ((uintptr_t)fbegin[k] == ent) {
              found = 1;
              break;
            }
          }
        } else if (ht) {
          if (ent == 0) {
            found = has_null;
          } else {
            size_t idx = sj_srv_pu_hash_idx(ent, ht_mask);
            while (ht[idx] != 0) {
              if (ht[idx] == ent) {
                found = 1;
                break;
              }
              idx = (idx + 1) & ht_mask;
            }
          }
        } else {
          void **p;
          for (p = fbegin; p != fend; p++) {
            if ((uintptr_t)(*p) == ent) {
              found = 1;
              break;
            }
          }
        }
        if (!found)
          continue;
      }

      ((post_update_fn)fn)(comp);

      if (filter && (filter->begin != fbegin || filter->end != fend)) {
        sj_srv_pu_build_filter(filter, stack_ht, 256,
                               &ht, &ht_mask, &ht_heap, &has_null,
                               &fbegin, &fend, &fcnt);
        if (fcnt == 0)
          break;
      }
    }
    if (filter && fcnt == 0)
      break;
  }

  if (ht_heap)
    free(ht);
  m[0x268] = 1;
}

static int sj_srv_install_opt5_postupdate(void)
{
  static const uint8_t sig_pu[16] = {
    0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x74,
    0x24, 0x20, 0x41, 0x54, 0x48, 0x83, 0xec, 0x20
  };
  static const uint8_t sig_noop[8] = {
    0xc2, 0x00, 0x00, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc
  };
  static const uint8_t sig_se_pu[16] = {
    0x41, 0x56, 0x48, 0x81, 0xec, 0xb0, 0x00, 0x00,
    0x00, 0x4c, 0x8b, 0xf1, 0x48, 0x83, 0xc1, 0x40
  };
  static const uint8_t sig_fol_pu[16] = {
    0x40, 0x53, 0x48, 0x81, 0xec, 0xb0, 0x00, 0x00,
    0x00, 0x48, 0x83, 0x79, 0x60, 0x00, 0x48, 0x8b
  };
  uintptr_t orig = 0;

  if (!sj_srv_verify_bytes(g_srv_rvas->core.comp_postupdate_noop, sig_noop, sizeof(sig_noop),
                           "Component::PostUpdate_noop"))
    return 0;
  if (!sj_srv_env_is_disabled("STARVEJIT_DST_POSTUPD_ENT_OPT") &&
      sj_srv_verify_vtable_slot(g_srv_rvas->core.vtbl_soundemitter, 4, g_srv_rvas->core.fn_soundemitter_pu, "SoundEmitter::PostUpdate") &&
      sj_srv_verify_vtable_slot(g_srv_rvas->core.vtbl_follower, 4, g_srv_rvas->core.fn_follower_pu, "Follower::PostUpdate") &&
      sj_srv_verify_bytes(g_srv_rvas->core.fn_soundemitter_pu, sig_se_pu, sizeof(sig_se_pu), "SoundEmitter::PostUpdate_sig") &&
      sj_srv_verify_bytes(g_srv_rvas->core.fn_follower_pu, sig_fol_pu, sizeof(sig_fol_pu), "Follower::PostUpdate_sig")) {
    g_srv_pu_ent_driven_ok = 1;
  }
  return sj_srv_install_detour(g_srv_rvas->core.entmgr_postupdate, sig_pu, sizeof(sig_pu), 10,
                               (uintptr_t)sj_srv_post_update_components, &orig,
                               "cEntityManager::PostUpdateComponents");
}

/* =========================================================================
** Opt 6: cEntityManager::GetEntityByGUID Fast Binary Search (0x10f250)
** ========================================================================= */

SJ_SRV_API void *sj_srv_search_entity_vec(uint8_t *const *begin,
                                          uint8_t *const *end,
                                          uint32_t guid)
{
  size_t lo = 0;
  size_t hi = (end > begin) ? (size_t)(end - begin) : 0;

  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    uint32_t g = *(const uint32_t *)(begin[mid] + 0x08);
    if (g < guid)
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo < (size_t)(end - begin)) {
    uint8_t *ent = begin[lo];
    if (*(const uint32_t *)(ent + 0x08) == guid)
      return ent;
  }
  return NULL;
}

static void *sj_srv_get_entity_by_guid(const void *mgr, uint32_t guid)
{
  const uint8_t *m = (const uint8_t *)mgr;
  uint8_t *const *b1 = *(uint8_t *const *const *)(m + 0xe0);
  uint8_t *const *e1 = *(uint8_t *const *const *)(m + 0xe8);
  void *ent = sj_srv_search_entity_vec(b1, e1, guid);
  if (ent)
    return ent;
  {
    uint8_t *const *b2 = *(uint8_t *const *const *)(m + 0x120);
    uint8_t *const *e2 = *(uint8_t *const *const *)(m + 0x128);
    return sj_srv_search_entity_vec(b2, e2, guid);
  }
}

static int sj_srv_install_opt6_get_entity(void)
{
  static const uint8_t sig_getent[16] = {
    0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83,
    0xec, 0x20, 0x8b, 0xfa, 0x48, 0x8b, 0xf1, 0x4c
  };
  uintptr_t orig = 0;
  int ok = sj_srv_install_detour(g_srv_rvas->core.entmgr_get_by_guid, sig_getent, sizeof(sig_getent), 10,
                                 (uintptr_t)sj_srv_get_entity_by_guid, &orig,
                                 "cEntityManager::GetEntityByGUID");
  if (ok)
    g_srv_opt6_getent_hooked = 1;
  return ok;
}

/* =========================================================================
** Opt 7 & 8: Zero-Copy SpatialHash Circle Queries + SimProxy::FindEntities
** ========================================================================= */

SJ_SRV_API const SjMsvcSpatialCell *sj_srv_spatial_find_cell(
    const SjMsvcSpatialCell *begin,
    const SjMsvcSpatialCell *end,
    int32_t cx, int32_t cz)
{
  size_t lo = 0;
  size_t hi = (end > begin) ? (size_t)(end - begin) : 0;

  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    const SjMsvcSpatialCell *c = &begin[mid];
    if (c->cx < cx || (c->cx == cx && c->cz < cz))
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo < (size_t)(end - begin)) {
    const SjMsvcSpatialCell *c = &begin[lo];
    if (c->cx == cx && c->cz == cz)
      return c;
  }
  return NULL;
}

SJ_SRV_API int sj_srv_tagset_has_tag(const uint32_t *tags, uint32_t count,
                                     uint32_t hash)
{
  uint32_t lo = 0, hi = count;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    if (tags[mid] < hash)
      lo = mid + 1;
    else
      hi = mid;
  }
  return (lo < count && tags[lo] == hash) ? 1 : 0;
}

/* Opt 8 v4: Single-pass SSE2 register-resident tag matcher for FindEntities.
   Loads each 4-tag chunk of etags ONCE and compares against all pre-splatted
   must/cant/oneof tags in XMM registers. */
SJ_SRV_API int sj_srv_find_ent_match_tags_sse2(const uint32_t *etags, uint32_t ecnt,
                                               const uint32_t *must, uint32_t n_must,
                                               const uint32_t *cant, uint32_t n_cant,
                                               const uint32_t *oneof, uint32_t n_oneof)
{
  uint32_t i, j;
  uint32_t must_mask, oneof_hit;

  if (n_oneof > 0u && ecnt == 0u)
    return 0;
  if (n_must > ecnt)
    return 0;
  if (n_must == 0u && n_cant == 0u && n_oneof == 0u)
    return 1;
  if (ecnt == 0u)
    return 1;

  if (n_must <= 4u && n_cant <= 8u && n_oneof <= 4u) {
    __m128i vm[4], vc[8], vo[4];
    uint32_t want_must = (n_must > 0u) ? ((1u << n_must) - 1u) : 0u;
    must_mask = 0u;
    oneof_hit = (n_oneof == 0u) ? 1u : 0u;

    for (j = 0; j < n_must; j++)  vm[j] = _mm_set1_epi32((int)must[j]);
    for (j = 0; j < n_cant; j++)  vc[j] = _mm_set1_epi32((int)cant[j]);
    for (j = 0; j < n_oneof; j++) vo[j] = _mm_set1_epi32((int)oneof[j]);

    i = 0u;
    for (; i + 4u <= ecnt; i += 4u) {
      __m128i v = _mm_loadu_si128((const __m128i *)(const void *)(etags + i));
      if (n_cant > 0u) {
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

  for (j = 0; j < n_cant; j++) {
    if (sj_srv_tagset_has_tag(etags, ecnt, cant[j]))
      return 0;
  }
  for (j = 0; j < n_must; j++) {
    if (!sj_srv_tagset_has_tag(etags, ecnt, must[j]))
      return 0;
  }
  if (n_oneof > 0u) {
    for (j = 0; j < n_oneof; j++) {
      if (sj_srv_tagset_has_tag(etags, ecnt, oneof[j]))
        return 1;
    }
    return 0;
  }
  return 1;
}

typedef uint8_t (*srv_cell_circle_fn)(void *sh, const float *center2,
                                      float radius, float min_x,
                                      float min_z, float max_x, float max_z);
typedef uint8_t (*srv_spatial_vis_fn)(void *ctx, void *ent);
typedef void    (*srv_vec_insert_n_fn)(SjMsvcPtrVec *vec, void **pos,
                                       size_t count, void *const *val);

static srv_cell_circle_fn  g_srv_cell_circle_fn = NULL;
static srv_spatial_vis_fn  g_srv_spatial_vis_cached = NULL;
static srv_spatial_vis_fn  g_srv_spatial_vis_raw = NULL;
static srv_vec_insert_n_fn g_srv_vec_insert_n = NULL;

/* Opt 7 v2 (R29B Opt 72B-1): 64-slot direct-mapped (cx, cz) cell hash cache over
   sorted 40-byte SjMsvcSpatialCell array. Self-verifies (sh, beg, end, cell->cx/cz). */
static SjSrvShCellHt64 g_srv_sh_cell_ht64;

SJ_SRV_API const SjMsvcSpatialCell *sj_srv_sh_cell_ht64_find(SjSrvShCellHt64 *ht,
                                                             const void *sh,
                                                             const SjMsvcSpatialCell *beg,
                                                             const SjMsvcSpatialCell *end,
                                                             int32_t cx, int32_t cz)
{
  size_t n = (end > beg) ? (size_t)(end - beg) : 0u;
  const SjMsvcSpatialCell *c;
  uint32_t h;
  if (n == 0u)
    return NULL;
  h = (((uint32_t)cx * 2654435761u) ^ ((uint32_t)cz * 2246822519u));
  h = (h ^ (h >> 16)) & (SJ_SRV_SH_CELL_HT64_SIZE - 1u);
  if (ht) {
    const SjSrvShCellHt64Slot *sl = &ht->slots[h];
    if (sl->sh == sh && sl->beg == beg && sl->end == end &&
        sl->cx == cx && sl->cz == cz && sl->cell != NULL) {
      if (sl->cell >= beg && sl->cell < end &&
          sl->cell->cx == cx && sl->cell->cz == cz)
        return sl->cell;
    }
  }
  c = sj_srv_spatial_find_cell(beg, end, cx, cz);
  if (c && ht) {
    SjSrvShCellHt64Slot *sl = &ht->slots[h];
    sl->sh   = sh;
    sl->beg  = beg;
    sl->end  = end;
    sl->cell = c;
    sl->cx   = cx;
    sl->cz   = cz;
  }
  return c;
}

/* Opt 8 v5 (R30B Opt 73B): 4-pass 8-bit LSD radix sort with automatic
   trivial-byte pass-skip & -0.0f normalization (stable & IEEE-754 bit-exact
   for all non-negative dist2 >= 0.0f). */
static void sj_srv_find_ent_insertion_sort(SjSrvFindEntItem *a, size_t n)
{
  size_t i;
  for (i = 1u; i < n; i++) {
    SjSrvFindEntItem v = a[i];
    size_t j = i;
    while (j > 0u && a[j - 1u].dist2 > v.dist2) {
      a[j] = a[j - 1u];
      j--;
    }
    a[j] = v;
  }
}

SJ_SRV_API void sj_srv_find_ent_radix_sort(SjSrvFindEntItem *items, size_t n)
{
  uint32_t cnt[4][256];
  /* Sorting is a leaf operation: no Lua or host callbacks while borrowed.
     Keep this separate from query results, which survive Lua allocation. */
  static _Thread_local SjSrvFindEntItem radix_tmp[2048];
  SjSrvFindEntItem *tmp = radix_tmp;
  SjSrvFindEntItem *src = items;
  SjSrvFindEntItem *dst;
  int heap_tmp = 0;
  size_t i;
  int p;

  if (!items || n <= 1u)
    return;
  if (n <= 24u) {
    sj_srv_find_ent_insertion_sort(items, n);
    return;
  }
  if (n > sizeof(radix_tmp) / sizeof(radix_tmp[0])) {
    tmp = (SjSrvFindEntItem *)malloc(n * sizeof(SjSrvFindEntItem));
    if (!tmp) {
      sj_srv_find_ent_insertion_sort(items, n);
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
    if (skip)
      continue;
    {
      unsigned shift = (unsigned)(p * 8);
      for (i = 0u; i < n; i++) {
        uint32_t k;
        memcpy(&k, &src[i].dist2, sizeof(k));
        if (k == 0x80000000u) k = 0u;
        dst[c[(k >> shift) & 0xffu]++] = src[i];
      }
      {
        SjSrvFindEntItem *sw = src;
        src = dst;
        dst = sw;
      }
    }
  }

  if (src != items)
    memcpy(items, src, n * sizeof(SjSrvFindEntItem));
  if (heap_tmp)
    free(tmp);
}

/* =========================================================================
** Opt 26 (Opt 74D-2): 64-Bit Tag Bloom Filter + 64-Slot 32B Packed Per-Cell
**                     SoA Snapshot Cache for FindEntities v5
** ========================================================================= */
#define SJ_SRV_FE_CELL_SNAP_SLOTS   64u
#define SJ_SRV_FE_CELL_SNAP_MASK    (SJ_SRV_FE_CELL_SNAP_SLOTS - 1u)
#define SJ_SRV_FE_CELL_SNAP_MAX_ENT 2048u

typedef struct SjSrvFePackedEnt {
  float          x, y, z;
  uint32_t       guid;
  uint64_t       bloom64;
  const uint8_t *ent;
} SjSrvFePackedEnt;

typedef struct SjSrvFeCellSnapSlot {
  const SjMsvcSpatialCell *cell;
  void *const             *cell_begin;
  void *const             *cell_end;
  uint64_t                 epoch;
  uint32_t                 pos_epoch;
  uint32_t                 count;
  uint32_t                 cap;
  SjSrvFePackedEnt        *items;
} SjSrvFeCellSnapSlot;

static SjSrvFeCellSnapSlot g_srv_fe_cell_snaps[SJ_SRV_FE_CELL_SNAP_SLOTS];

/* Opt 29 (Opt 75B-1): Monotonic tag-bloom & 256-bucket per-cell position epochs */
SJ_SRV_API uint32_t sj_srv_fe_pos_bucket(int32_t cx, int32_t cz)
{
  return (((uint32_t)cx * 73856093u) ^ ((uint32_t)cz * 19349663u)) & 255u;
}

SJ_SRV_API uint64_t sj_srv_fe_get_added_bloom(void)
{
  return g_srv_fe_added_bloom;
}

SJ_SRV_API uint64_t sj_srv_fe_get_cell_epoch(void)
{
  return g_srv_fe_cell_epoch;
}

SJ_SRV_API uint32_t sj_srv_fe_get_pos_epoch(int32_t cx, int32_t cz)
{
  return g_srv_fe_pos_epoch[sj_srv_fe_pos_bucket(cx, cz)];
}

SJ_SRV_API void sj_srv_fe_cell_snap_invalidate(void)
{
  uint32_t i;
  g_srv_fe_cell_epoch++;
  g_srv_fe_added_bloom = 0ULL;
  for (i = 0u; i < SJ_SRV_FE_CELL_SNAP_SLOTS; i++) {
    g_srv_fe_cell_snaps[i].cell       = NULL;
    g_srv_fe_cell_snaps[i].cell_begin = NULL;
    g_srv_fe_cell_snaps[i].cell_end   = NULL;
    g_srv_fe_cell_snaps[i].epoch      = 0ULL;
    g_srv_fe_cell_snaps[i].pos_epoch  = 0u;
    g_srv_fe_cell_snaps[i].count      = 0u;
  }
}

SJ_SRV_API uint64_t sj_srv_fe_tag_bloom_hash(uint32_t tag)
{
  uint32_t h1 = tag * 0x9e3779b1u;
  uint32_t h2 = (tag ^ (tag >> 16)) * 0x85ebca6bu;
  return (1ULL << (h1 >> 26)) | (1ULL << (h2 >> 26));
}

SJ_SRV_API void sj_srv_fe_on_add_tag(uint32_t tag_hash)
{
  g_srv_fe_added_bloom |= sj_srv_fe_tag_bloom_hash(tag_hash);
  if (__builtin_popcountll(g_srv_fe_added_bloom) >= 8) {
    g_srv_fe_cell_epoch++;
    g_srv_fe_added_bloom = 0ULL;
  }
}

SJ_SRV_API void sj_srv_fe_on_remove_tag(void)
{
  /* Monotonic bloom invariant (Opt 75B-1): bloom64 remains a conservative
     superset of live tags; exact etags check guarantees 0 FP and 0 FN. */
}

SJ_SRV_API void sj_srv_fe_on_pos_change(float old_x, float old_z,
                                        float new_x, float new_z, float cell_sz)
{
  float fx0, fz0, fx1, fz1;
  int32_t cx0, cz0, cx1, cz1;
  if (!(cell_sz > 0.0f)) {
    g_srv_fe_cell_epoch++;
    g_srv_fe_added_bloom = 0ULL;
    return;
  }
  fx0 = old_x / cell_sz; fz0 = old_z / cell_sz;
  fx1 = new_x / cell_sz; fz1 = new_z / cell_sz;
  cx0 = (int32_t)fx0; if ((float)cx0 > fx0) cx0--;
  cz0 = (int32_t)fz0; if ((float)cz0 > fz0) cz0--;
  cx1 = (int32_t)fx1; if ((float)cx1 > fx1) cx1--;
  cz1 = (int32_t)fz1; if ((float)cz1 > fz1) cz1--;
  g_srv_fe_pos_epoch[sj_srv_fe_pos_bucket(cx0, cz0)]++;
  if (cx1 != cx0 || cz1 != cz0)
    g_srv_fe_pos_epoch[sj_srv_fe_pos_bucket(cx1, cz1)]++;
}

SJ_SRV_API uint64_t sj_srv_fe_tags_bloom_mask(const uint32_t *tags, uint32_t n)
{
  uint64_t m = 0ULL;
  uint32_t i;
  if (!tags)
    return 0ULL;
  for (i = 0u; i < n; i++)
    m |= sj_srv_fe_tag_bloom_hash(tags[i]);
  return m;
}

SJ_SRV_API int sj_srv_fe_bloom_may_match(uint64_t ent_bloom,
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

static const SjMsvcSpatialCell *sj_srv_spatial_lower_bound(const SjMsvcSpatialCell *beg,
                                                           const SjMsvcSpatialCell *end,
                                                           int32_t cx, int32_t cz)
{
  size_t lo = 0u, hi = (end > beg) ? (size_t)(end - beg) : 0u;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    const SjMsvcSpatialCell *c = &beg[mid];
    if (c->cx < cx || (c->cx == cx && c->cz < cz))
      lo = mid + 1u;
    else
      hi = mid;
  }
  return beg + lo;
}

SJ_SRV_API size_t sj_srv_fe_scan_cells_raw(const SjMsvcSpatialCell *cells_beg,
                                           const SjMsvcSpatialCell *cells_end,
                                           float cell_sz,
                                           float qx, float qy, float qz, float r,
                                           const uint32_t *must, uint32_t n_must,
                                           const uint32_t *cant, uint32_t n_cant,
                                           const uint32_t *oneof, uint32_t n_oneof,
                                           SjSrvFindEntItem *out_items,
                                           size_t max_items)
{
  float f_x0, f_z0, f_x1, f_z1, r2;
  int32_t min_cx, min_cz, max_cx, max_cz, cx;
  int check_circle;
  const SjMsvcSpatialCell *cur_beg = cells_beg;
  size_t total = 0u;
  int use_snap =
#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
      1;
#else
      g_srv_fe_inval_hooks_ok ? 1 : 0;
#endif
  uint64_t must_mask = 0ULL, oneof_mask = 0ULL, cant_mask = 0ULL;
  int has_must_or_oneof = (n_must != 0u || n_oneof != 0u) ? 1 : 0;

  if (!cells_beg || cells_beg >= cells_end || !(cell_sz > 0.0f) || !(r >= 0.0f) ||
      !isfinite(cell_sz) || !isfinite(r) ||
      !isfinite(qx) || !isfinite(qy) || !isfinite(qz))
    return 0u;

  f_x0 = (qx - r) / cell_sz;
  f_z0 = (qz - r) / cell_sz;
  f_x1 = (qx + r) / cell_sz;
  f_z1 = (qz + r) / cell_sz;
  /* 2A-09: Reject non-finite or out-of-int32-range cell bounds before (int32_t) cast. */
  if (!isfinite(f_x0) || !isfinite(f_z0) || !isfinite(f_x1) || !isfinite(f_z1) ||
      f_x0 < -2147483520.0f || f_x1 > 2147483520.0f ||
      f_z0 < -2147483520.0f || f_z1 > 2147483520.0f)
    return 0u;
  min_cx = (int32_t)f_x0; if ((float)min_cx > f_x0) min_cx--;
  min_cz = (int32_t)f_z0; if ((float)min_cz > f_z0) min_cz--;
  max_cx = (int32_t)f_x1; if ((float)max_cx > f_x1) max_cx--;
  max_cz = (int32_t)f_z1; if ((float)max_cz > f_z1) max_cz--;

  if (min_cx > max_cx || min_cz > max_cz)
    return 0u;

  r2 = r * r;
  check_circle = (cell_sz <= 2.0f * r) ? 1 : 0;
  if (use_snap) {
    if (g_srv_fe_last_cell_sz != cell_sz) {
      g_srv_fe_last_cell_sz = cell_sz;
      g_srv_fe_cell_epoch++;
      g_srv_fe_added_bloom = 0ULL;
    }
    if (n_must > 0u)  must_mask  = sj_srv_fe_tags_bloom_mask(must, n_must);
    if (n_oneof > 0u) oneof_mask = sj_srv_fe_tags_bloom_mask(oneof, n_oneof);
    if (n_cant > 0u)  cant_mask  = sj_srv_fe_tags_bloom_mask(cant, n_cant);
  }

  for (cx = min_cx; cx <= max_cx; cx++) {
    const SjMsvcSpatialCell *cell = sj_srv_spatial_lower_bound(cur_beg, cells_end, cx, min_cz);
    if (cell >= cells_end)
      break;
    cur_beg = cell;
    if (cell->cx > max_cx)
      break;
    if (cell->cx > cx) {
      cx = cell->cx - 1;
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
          if (!(dx * dx + dz * dz <= r2))
            continue;
        }
      }
      ebeg = cell->ents.begin;
      eend = cell->ents.end;
      if (use_snap && eend > ebeg) {
        size_t cnt_sz = (size_t)(eend - ebeg);
        if (cnt_sz >= 8u && cnt_sz <= SJ_SRV_FE_CELL_SNAP_MAX_ENT) {
          uint32_t cnt = (uint32_t)cnt_sz;
          uint32_t pbucket = sj_srv_fe_pos_bucket(cell->cx, cell->cz);
          uint32_t cur_pepoch = g_srv_fe_pos_epoch[pbucket];
          uintptr_t cu = (uintptr_t)cell;
          SjSrvFeCellSnapSlot *sl =
              &g_srv_fe_cell_snaps[((cu >> 5) ^ (cu >> 11)) & SJ_SRV_FE_CELL_SNAP_MASK];
          if (sl->cell == cell && sl->cell_begin == ebeg && sl->cell_end == eend &&
              sl->epoch == g_srv_fe_cell_epoch && sl->pos_epoch == cur_pepoch &&
              sl->count == cnt && sl->items) {
            const SjSrvFePackedEnt *pitems = sl->items;
            uint64_t added_b = g_srv_fe_added_bloom;
            uint32_t pi;
            for (pi = 0u; pi < cnt; pi++) {
              const SjSrvFePackedEnt *pe = &pitems[pi];
              float dx = qx - pe->x;
              float dy = qy - pe->y;
              float dz = qz - pe->z;
              float d2 = dx * dx + dy * dy + dz * dz;
              uint64_t eff_bloom;
              if (!(d2 <= r2))
                continue;
              eff_bloom = pe->bloom64 | added_b;
              if (has_must_or_oneof &&
                  !sj_srv_fe_bloom_may_match(eff_bloom, must_mask, oneof_mask, n_oneof))
                continue;
              {
                const uint8_t *ent = pe->ent;
                if (ent[0x20c] != 0u)
                  continue;
                if (has_must_or_oneof || (n_cant != 0u && (eff_bloom & cant_mask) != 0ULL)) {
                  const SjMsvcTagSet *ets = (const SjMsvcTagSet *)(ent + 0x150);
                  uint32_t n_cant_eff = ((eff_bloom & cant_mask) == 0ULL) ? 0u : n_cant;
                  if (!sj_srv_find_ent_match_tags_sse2(ets->data, ets->count,
                                                       must, n_must, cant, n_cant_eff,
                                                       oneof, n_oneof))
                    continue;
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
            SjSrvFePackedEnt *ni = (SjSrvFePackedEnt *)realloc(
                sl->items, (size_t)ncap * sizeof(SjSrvFePackedEnt));
            if (ni) {
              sl->items = ni;
              sl->cap = ncap;
            }
          }
          if (sl->items && cnt <= sl->cap) {
            SjSrvFePackedEnt *pitems = sl->items;
            uint32_t pi;
            for (pi = 0u; pi < cnt; pi++) {
              const uint8_t *ent = (const uint8_t *)ebeg[pi];
              const SjMsvcTagSet *ets = (const SjMsvcTagSet *)(ent + 0x150);
              float ex = *(const float *)(ent + 0x200);
              float ey = *(const float *)(ent + 0x204);
              float ez = *(const float *)(ent + 0x208);
              uint32_t eguid = *(const uint32_t *)(ent + 0x08);
              uint64_t bloom = sj_srv_fe_tags_bloom_mask(ets->data, ets->count);
              if (pi + 4u < cnt) {
                const uint8_t *e4 = (const uint8_t *)ebeg[pi + 4u];
                __builtin_prefetch(e4 + 0x200, 0, 1);
                __builtin_prefetch(e4 + 0x150, 0, 1);
              }
              pitems[pi].x = ex;
              pitems[pi].y = ey;
              pitems[pi].z = ez;
              pitems[pi].guid = eguid;
              pitems[pi].bloom64 = bloom;
              pitems[pi].ent = ent;
              if (ent[0x20c] == 0u) {
                float dx = qx - ex;
                float dy = qy - ey;
                float dz = qz - ez;
                float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 <= r2) {
                  if (!has_must_or_oneof ||
                      sj_srv_fe_bloom_may_match(bloom, must_mask, oneof_mask, n_oneof)) {
                    int matched = 1;
                    if (has_must_or_oneof || (n_cant != 0u && (bloom & cant_mask) != 0ULL)) {
                      uint32_t n_cant_eff = ((bloom & cant_mask) == 0ULL) ? 0u : n_cant;
                      matched = sj_srv_find_ent_match_tags_sse2(
                          ets->data, ets->count, must, n_must, cant, n_cant_eff, oneof, n_oneof);
                    }
                    if (matched) {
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
            sl->cell = cell;
            sl->cell_begin = ebeg;
            sl->cell_end = eend;
            sl->epoch = g_srv_fe_cell_epoch;
            sl->pos_epoch = cur_pepoch;
            sl->count = cnt;
            continue;
          }
        }
      }
      {
        void *const *it;
        for (it = ebeg; it < eend; it++) {
          const uint8_t *ent = (const uint8_t *)(*it);
          float dx, dy, dz, d2;
          const SjMsvcTagSet *ets;
          if (ent[0x20c] != 0u)
            continue;
          dx = qx - *(const float *)(ent + 0x200);
          dy = qy - *(const float *)(ent + 0x204);
          dz = qz - *(const float *)(ent + 0x208);
          d2 = dx * dx + dy * dy + dz * dz;
          if (!(d2 <= r2))
            continue;
          ets = (const SjMsvcTagSet *)(ent + 0x150);
          if (!sj_srv_find_ent_match_tags_sse2(ets->data, ets->count,
                                               must, n_must, cant, n_cant,
                                               oneof, n_oneof))
            continue;
          if (total < max_items) {
            out_items[total].dist2 = d2;
            out_items[total].guid = *(const uint32_t *)(ent + 0x08);
          }
          total++;
        }
      }
    }
  }
  return total;
}

static inline int sj_srv_spatial_visit_cell(const SjMsvcSpatialCell *cell,
                                            int use_sse2_vis,
                                            SjMsvcPtrVec *results,
                                            float px, float py, float pz, float r2,
                                            const uint32_t *must_d, uint32_t must_n,
                                            const uint32_t *cant_d, uint32_t cant_n,
                                            const uint32_t *oneof_d, uint32_t oneof_n,
                                            void *ctx, srv_spatial_vis_fn visitor)
{
  /* Zero-copy direct iteration over cell->ents + Opt 8 v4 inline SSE2 tag matcher
     (eliminates per-cell std::vector copy AND per-entity visitor/HasTag calls). */
  if (use_sse2_vis) {
    void **it  = cell->ents.begin;
    void **end = cell->ents.end;
    for (; it != end; it++) {
      void *ent_p = *it;
      const uint8_t *ent = (const uint8_t *)ent_p;
      float dx, dy, dz, d2;
      const SjMsvcTagSet *ets;
      if (ent[0x20c] != 0u)
        continue;
      dx = px - *(const float *)(ent + 0x200);
      dy = py - *(const float *)(ent + 0x204);
      dz = pz - *(const float *)(ent + 0x208);
      d2 = dx * dx + dy * dy + dz * dz;
      if (!(d2 <= r2))
        continue;
      ets = (const SjMsvcTagSet *)(ent + 0x150);
      if (!sj_srv_find_ent_match_tags_sse2(ets->data, ets->count,
                                           must_d, must_n,
                                           cant_d, cant_n,
                                           oneof_d, oneof_n))
        continue;
      if (results->end < results->cap) {
        *results->end++ = ent_p;
      } else {
        g_srv_vec_insert_n(results, results->end, 1u, &ent_p);
      }
    }
    return 1;
  }
  {
    void **it  = cell->ents.begin;
    void **end = cell->ents.end;
    for (; it != end; it++) {
      if (!visitor(ctx, *it))
        return 0;
    }
  }
  return 1;
}

static void sj_srv_spatial_query_impl(void *sh, const float *center2,
                                      float radius, void *ctx,
                                      srv_spatial_vis_fn visitor)
{
  const uint8_t *s = (const uint8_t *)sh;
  const SjMsvcSpatialCell *cbegin, *cend;
  float cell_sz, cx0, cz0, f_x0, f_z0, f_x1, f_z1;
  int32_t min_cx, min_cz, max_cx, max_cz;
  uint64_t nx, nz, ncells;
  int skip_circle_test;
  int use_sse2_vis;
  SjMsvcPtrVec *results = NULL;
  const uint32_t *must_d = NULL, *cant_d = NULL, *oneof_d = NULL;
  uint32_t must_n = 0u, cant_n = 0u, oneof_n = 0u;
  float px = 0.0f, py = 0.0f, pz = 0.0f, r2 = 0.0f;
  int32_t ix, iz;

  if (!s || !center2)
    return;
  cell_sz = *(const float *)(s + 0x38);
  cx0 = center2[0];
  cz0 = center2[1];
  /* 2A-09: Finite/NaN entry guard and representable int32 bounds check before cast. */
  if (!(cell_sz > 0.0f) || !(radius >= 0.0f) ||
      !isfinite(cell_sz) || !isfinite(radius) ||
      !(cx0 == cx0 && cz0 == cz0) || !isfinite(cx0) || !isfinite(cz0))
    return;
  f_x0 = floorf((cx0 - radius) / cell_sz);
  f_z0 = floorf((cz0 - radius) / cell_sz);
  f_x1 = floorf((cx0 + radius) / cell_sz);
  f_z1 = floorf((cz0 + radius) / cell_sz);
  if (!isfinite(f_x0) || !isfinite(f_z0) || !isfinite(f_x1) || !isfinite(f_z1) ||
      f_x0 < -2147483520.0f || f_x1 > 2147483520.0f ||
      f_z0 < -2147483520.0f || f_z1 > 2147483520.0f)
    return;
  min_cx = (int32_t)f_x0;
  min_cz = (int32_t)f_z0;
  max_cx = (int32_t)f_x1;
  max_cz = (int32_t)f_z1;
  if (min_cx > max_cx || min_cz > max_cz)
    return;
  cbegin = *(const SjMsvcSpatialCell *const *)(s + 0x08);
  cend   = *(const SjMsvcSpatialCell *const *)(s + 0x10);
  if (!cbegin || cbegin >= cend)
    return;
  skip_circle_test = (cell_sz > radius * 2.0f);
  use_sse2_vis = (g_srv_vec_insert_n != NULL && ctx != NULL);

  if (use_sse2_vis) {
    const uint8_t *c = (const uint8_t *)ctx;
    const SjMsvcTagSet *ts_must  = *(const SjMsvcTagSet *const *)(c + 0x08);
    const SjMsvcTagSet *ts_oneof = *(const SjMsvcTagSet *const *)(c + 0x10);
    const SjMsvcTagSet *ts_cant  = *(const SjMsvcTagSet *const *)(c + 0x18);
    const float *pos = *(const float *const *)(c + 0x28);
    results = *(SjMsvcPtrVec *const *)(c + 0x00);
    r2 = *(const float *)(c + 0x20);
    if (results && pos) {
      px = pos[0]; py = pos[1]; pz = pos[2];
      if (ts_must  && ts_must->count  > 0u) { must_d  = ts_must->data;  must_n  = ts_must->count; }
      if (ts_cant  && ts_cant->count  > 0u) { cant_d  = ts_cant->data;  cant_n  = ts_cant->count; }
      if (ts_oneof && ts_oneof->count > 0u) { oneof_d = ts_oneof->data; oneof_n = ts_oneof->count; }
    } else {
      use_sse2_vis = 0;
    }
  }

  /* R3 P1-9: Widen spans without signed overflow; when grid box exceeds occupied
     cells (e.g. radius = 1e6 -> 250B grid slots vs ~200 cells), scan the sorted
     occupied-cell vector directly in (cx, cz) order. Both nx and nz are <= 2^32-1
     from the [-2147483520, +2147483520] clamp above, so nx * nz cannot overflow. */
  nx = (uint64_t)((int64_t)max_cx - (int64_t)min_cx + 1);
  nz = (uint64_t)((int64_t)max_cz - (int64_t)min_cz + 1);
  ncells = (uint64_t)(cend - cbegin);
  if (nx > ncells || nz > ncells || nx * nz > ncells) {
    const SjMsvcSpatialCell *cell = sj_srv_spatial_lower_bound(cbegin, cend, min_cx, min_cz);
    for (; cell < cend; cell++) {
      if (cell->cx > max_cx)
        break;
      if (cell->cz < min_cz || cell->cz > max_cz)
        continue;
      if (!skip_circle_test) {
        float x0 = (float)cell->cx * cell_sz;
        float z0 = (float)cell->cz * cell_sz;
        if (!g_srv_cell_circle_fn(sh, center2, radius, x0, z0, x0 + cell_sz, z0 + cell_sz))
          continue;
      }
      if (!sj_srv_spatial_visit_cell(cell, use_sse2_vis, results, px, py, pz, r2,
                                     must_d, must_n, cant_d, cant_n, oneof_d, oneof_n,
                                     ctx, visitor))
        return;
    }
    return;
  }

  for (ix = min_cx; ix <= max_cx; ix++) {
    for (iz = min_cz; iz <= max_cz; iz++) {
      const SjMsvcSpatialCell *cell;

      if (!skip_circle_test) {
        float x0 = (float)ix * cell_sz;
        float z0 = (float)iz * cell_sz;
        if (!g_srv_cell_circle_fn(sh, center2, radius, x0, z0, x0 + cell_sz, z0 + cell_sz))
          continue;
      }

      cbegin = *(const SjMsvcSpatialCell *const *)(s + 0x08);
      cend   = *(const SjMsvcSpatialCell *const *)(s + 0x10);
      cell = sj_srv_sh_cell_ht64_find(&g_srv_sh_cell_ht64, sh, cbegin, cend, ix, iz);
      if (!cell)
        continue;

      if (!sj_srv_spatial_visit_cell(cell, use_sse2_vis, results, px, py, pz, r2,
                                     must_d, must_n, cant_d, cant_n, oneof_d, oneof_n,
                                     ctx, visitor))
        return;
    }
  }
}

static void sj_srv_spatial_query_cached(void *sh, const float *center2,
                                        float radius, void *ctx)
{
  sj_srv_spatial_query_impl(sh, center2, radius, ctx, g_srv_spatial_vis_cached);
}

static void sj_srv_spatial_query_raw(void *sh, const float *center2,
                                     float radius, void *ctx)
{
  sj_srv_spatial_query_impl(sh, center2, radius, ctx, g_srv_spatial_vis_raw);
}

/* Opt 8: SimProxy::FindEntities fast path (eliminates Klei's dead 2nd query
   0x1159c0 + uses starvejit_table_gather_ints for O(N) C-side table build). */
typedef struct SjHashedStr {
  uint32_t hash;
  uint32_t pad;
  void    *str_ptr;
} SjHashedStr;

typedef void    (*srv_tagset_ctor_fn)(SjMsvcTagSet *ts);
typedef void    (*srv_tagset_dtor_fn)(SjMsvcTagSet *ts);
typedef uint8_t (*srv_tagset_has_fn)(const SjMsvcTagSet *ts, const SjHashedStr *hs);
typedef void    (*srv_tagset_add_fn)(SjMsvcTagSet *ts, const SjHashedStr *hs);
typedef void    (*srv_parse_tags_fn)(lua_State *L, SjMsvcTagSet *ts);
typedef void    (*srv_vec_reserve_fn)(SjMsvcPtrVec *vec, size_t cap);
typedef void    (*srv_klei_free_fn)(void *ptr);
typedef void    (*srv_entmgr_find_fn)(void *em, const float *pos, float radius,
                                      const SjMsvcTagSet *must,
                                      const SjMsvcTagSet *cant,
                                      const SjMsvcTagSet *oneof,
                                      SjMsvcPtrVec *out_vec);

static srv_tagset_ctor_fn g_srv_tagset_ctor = NULL;
static srv_tagset_dtor_fn g_srv_tagset_dtor = NULL;
static srv_tagset_has_fn  g_srv_tagset_has  = NULL;
static srv_tagset_add_fn  g_srv_tagset_add  = NULL;
static srv_parse_tags_fn  g_srv_parse_tags  = NULL;
static srv_vec_reserve_fn g_srv_vec_reserve = NULL;
static srv_klei_free_fn   g_srv_klei_free   = NULL;
static srv_entmgr_find_fn g_srv_entmgr_find = NULL;

/* Keep only registry indices. Resolve against the calling thread's globals
   on every access, including after a mod replaces Ents or its metatable. */
static global_State *g_srv_lua_cache_g = NULL;
static int g_srv_ents_key_ref = LUA_NOREF;
static int g_srv_entity_lo_ref = LUA_NOREF; /* net_entity:set(inst) */
static int g_srv_entity_hi_ref = LUA_NOREF; /* Sim:CreateEntity */
static int g_srv_ent_mt_ref = LUA_NOREF;
static int g_srv_spawn_prefab_ok = 0;

/* Opt 8 v5 + Opt 26 + Opt 27 + A-08/A-09: Fast Lua tag-table extractor
   (zero Lua C-API). Visits array[0..asize-1], continues past nil holes
   (matching lua_next/ParseTagTable), and deduplicates tag hashes once per
   query so duplicate musttags never falsely reject entities with fewer tags.
   Returns >= 0 tag count if parsed directly (metatable-free pure-string array
   or nil), or -1 to fall back cleanly to stock ParseTagTable. */
static int sj_srv_fe_parse_tag_tv(const TValue *tv, uint32_t *out, int max_n)
{
  const GCtab *t;
  uint32_t asz, i;
  int cnt = 0;

  if (tvisnil(tv))
    return 0;
  if (!tvistab(tv))
    return -1;
  t = tabV(tv);
#if defined(STARVEJIT) && LJ_GC64
  if (tabref(t->metatable) != NULL || t->hmask > 0u || sj_tab_is_shaped(t) ||
      !tvisnil(&noderef(t->node)[0].val))
    return -1;
#else
  if (tabref(t->metatable) != NULL || t->hmask > 0u ||
      !tvisnil(&noderef(t->node)[0].val))
    return -1;
#endif
  asz = t->asize;
  for (i = 0u; i < asz; i++) {
    cTValue *v = arrayslot(t, i);
    if (tvisnil(v))
      continue;
    if (!tvisstr(v))
      return -1;
    {
      const GCstr *s = strV(v);
      uint32_t h = sj_srv_gcstr_klei_hash(s);
      int j, dup = 0;
      for (j = 0; j < cnt; j++) {
        if (out[j] == h) {
          dup = 1;
          break;
        }
      }
      if (!dup) {
        if (cnt >= max_n)
          return -1;
        out[cnt++] = h;
      }
    }
  }
  return cnt;
}

typedef struct SjSrvFeItemsBuildCtx {
  const SjSrvFindEntItem *items;
  size_t                  n;
  int                     res_ref;
} SjSrvFeItemsBuildCtx;

typedef struct SjSrvFeGuidsBuildCtx {
  const uint32_t *guids;
  size_t          n;
  int             res_ref;
} SjSrvFeGuidsBuildCtx;

/* R3 P1-8 + P2-15: Protected cold heap-backed result builder for FindEntities. */
static int sj_srv_fe_build_items_cpcall(lua_State *L)
{
  SjSrvFeItemsBuildCtx *ctx = (SjSrvFeItemsBuildCtx *)lua_touserdata(L, 1);
  const SjSrvFindEntItem *items = ctx->items;
  size_t n = ctx->n;
  global_State *g = G(L);
  const GCtab *et;
  int built = 0;

  if (g_srv_lua_cache_g == g && n <= 65536u &&
      (et = sj_current_plain_ents(L, g_srv_ents_key_ref)) != NULL) {
    sj_guid_new_result(L, et, (int)n);
    {
      GCtab *out_t = tabV(L->top - 1);
      if (out_t && out_t->asize > (uint32_t)n && !isblack(obj2gco(out_t))) {
        TValue *arr = tvref(out_t->array);
        size_t i;
        for (i = 0u; i < n; i++) {
          uint32_t guid = items[i].guid;
          cTValue *value = sj_lj_tab_getu32_fast(et, guid);
          if (value)
            arr[i + 1u].u64 = value->u64;
          else
            setnilV(&arr[i + 1u]);
        }
        built = 1;
      } else {
        lua_pop(L, 1);
      }
    }
  }
  if (!built) {
    int ents_idx;
    size_t i;
    lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
    ents_idx = lua_gettop(L);
    if (!lua_istable(L, ents_idx))
      return luaL_error(L, "global 'Ents' must be a table");
    lua_createtable(L, (n > (size_t)INT32_MAX) ? INT32_MAX : (int)n, 0);
    for (i = 0u; i < n; i++) {
      uint32_t guid = items[i].guid;
      if (guid <= (uint32_t)INT32_MAX) {
        lua_rawgeti(L, ents_idx, (int)guid);
      } else {
        lua_pushnumber(L, (lua_Number)guid);
        lua_rawget(L, ents_idx);
      }
      lua_rawseti(L, -2, (int)(i + 1u));
    }
    lua_remove(L, ents_idx);
  }
  ctx->res_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  return 0;
}

/* R3 P1-8 + P2-16: Cold engine_scan GUID table builder with _G.Ents table guard. */
static int sj_srv_fe_build_guids_table(lua_State *L, const uint32_t *guids, size_t n)
{
  global_State *g = G(L);
  const GCtab *et;
  int ents_idx;
  size_t i;

  if (g_srv_lua_cache_g == g && n <= 65536u &&
      (et = sj_current_plain_ents(L, g_srv_ents_key_ref)) != NULL) {
    sj_guid_new_result(L, et, (int)n);
    {
      GCtab *out_t = tabV(L->top - 1);
      if (out_t && out_t->asize > (uint32_t)n && !isblack(obj2gco(out_t))) {
        TValue *arr = tvref(out_t->array);
        for (i = 0u; i < n; i++) {
          cTValue *value = sj_lj_tab_getu32_fast(et, guids[i]);
          if (value)
            arr[i + 1u].u64 = value->u64;
          else
            setnilV(&arr[i + 1u]);
        }
        return 1;
      }
      lua_pop(L, 1);
    }
  }

  lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
  ents_idx = lua_gettop(L);
  if (!lua_istable(L, ents_idx)) {
    lua_pop(L, 1);
    return luaL_error(L, "global 'Ents' must be a table");
  }
#ifdef STARVEJIT_HAS_TABLE_HELPERS
  if (n > 0u && n <= 65536u) {
    starvejit_table_gather_ints(L, ents_idx, guids, (int)n);
    lua_remove(L, ents_idx);
    return 1;
  }
#endif
  lua_createtable(L, (n > (size_t)INT32_MAX) ? INT32_MAX : (int)n, 0);
  for (i = 0u; i < n; i++) {
    uint32_t guid = guids[i];
    if (guid <= (uint32_t)INT32_MAX) {
      lua_rawgeti(L, ents_idx, (int)guid);
    } else {
      lua_pushnumber(L, (lua_Number)guid);
      lua_rawget(L, ents_idx);
    }
    lua_rawseti(L, -2, (int)(i + 1u));
  }
  lua_remove(L, ents_idx);
  return 1;
}

static int sj_srv_fe_build_guids_cpcall(lua_State *L)
{
  SjSrvFeGuidsBuildCtx *ctx = (SjSrvFeGuidsBuildCtx *)lua_touserdata(L, 1);
  (void)sj_srv_fe_build_guids_table(L, ctx->guids, ctx->n);
  ctx->res_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  return 0;
}

static int sj_srv_sim_find_entities_impl(void *sim_proxy, lua_State *L, int arg_base)
{
  TValue *base = L->base;
  int nargs = (int)(L->top - base) - arg_base;
  void *sim = sim_proxy ? *(void **)sim_proxy : NULL;
  void *em  = sim ? *(void **)((uint8_t *)sim + 0x78) : NULL;

  /* Fast zero-alloc FindEntities v5 path: direct TValue coords + tag tables +
     column-wise SpatialHash scan (64-bit Bloom + 64-slot packed snapshot cache) +
     LSD radix sort + 8-ahead prefetched direct Ents gather! */
  if (em && nargs >= 4 && nargs <= 7 &&
      tvisnumber(&base[arg_base + 0]) &&
      tvisnumber(&base[arg_base + 1]) &&
      tvisnumber(&base[arg_base + 2]) &&
      tvisnumber(&base[arg_base + 3])) {
    uint32_t must_b[32], cant_b[33], oneof_b[32];
    int n_must = 0, n_cant = 0, n_oneof = 0;
    int parse_ok = 1;
    if (nargs >= 5) {
      n_must = sj_srv_fe_parse_tag_tv(&base[arg_base + 4], must_b, 32);
      if (n_must < 0) parse_ok = 0;
    }
    if (parse_ok && nargs >= 6) {
      n_cant = sj_srv_fe_parse_tag_tv(&base[arg_base + 5], cant_b, 32);
      if (n_cant < 0) parse_ok = 0;
    }
    if (parse_ok && nargs >= 7) {
      n_oneof = sj_srv_fe_parse_tag_tv(&base[arg_base + 6], oneof_b, 32);
      if (n_oneof < 0) parse_ok = 0;
    }
    if (parse_ok) {
      const uint8_t *sh = *(const uint8_t *const *)((const uint8_t *)em + 0x208);
      if (sh) {
        float qx = (float)numberVnum(&base[arg_base + 0]);
        float qy = (float)numberVnum(&base[arg_base + 1]);
        float qz = (float)numberVnum(&base[arg_base + 2]);
        float rad = (float)numberVnum(&base[arg_base + 3]);
        const SjMsvcSpatialCell *cbeg = *(const SjMsvcSpatialCell *const *)(sh + 0x08);
        const SjMsvcSpatialCell *cend = *(const SjMsvcSpatialCell *const *)(sh + 0x10);
        float cell_sz = *(const float *)(sh + 0x38);
        int has_cls = 0, k;
        for (k = 0; k < n_must; k++)  if (must_b[k]  == 0x321a0c13u) { has_cls = 1; break; }
        for (k = 0; !has_cls && k < n_oneof; k++) if (oneof_b[k] == 0x321a0c13u) { has_cls = 1; break; }
        if (!has_cls)
          cant_b[n_cant++] = 0x321a0c13u;

        {
          SjSrvFindEntItem stack_items[SJ_SRV_FE_CELL_SNAP_MAX_ENT];
          SjSrvFindEntItem *items = stack_items;
          size_t cap = sizeof(stack_items) / sizeof(stack_items[0]);
          size_t n = sj_srv_fe_scan_cells_raw(cbeg, cend, cell_sz, qx, qy, qz, rad,
                                              n_must  ? must_b  : NULL, (uint32_t)n_must,
                                              n_cant  ? cant_b  : NULL, (uint32_t)n_cant,
                                              n_oneof ? oneof_b : NULL, (uint32_t)n_oneof,
                                              items, cap);
          if (n > cap) {
            items = (SjSrvFindEntItem *)malloc(n * sizeof(SjSrvFindEntItem));
            if (items) {
              cap = n;
              n = sj_srv_fe_scan_cells_raw(cbeg, cend, cell_sz, qx, qy, qz, rad,
                                           n_must  ? must_b  : NULL, (uint32_t)n_must,
                                           n_cant  ? cant_b  : NULL, (uint32_t)n_cant,
                                           n_oneof ? oneof_b : NULL, (uint32_t)n_oneof,
                                           items, cap);
              if (n > cap) {
                free(items);
                goto engine_scan;
              }
            } else {
              goto engine_scan;
            }
          }

          if (n > 1u)
            sj_srv_find_ent_radix_sort(items, n);

          if (n == 0u) {
            if (items != stack_items)
              free(items);
            lua_createtable(L, 0, 0);
          } else if (items != stack_items) {
            /* R3 P2-15: Cold (>SJ_SRV_FE_CELL_SNAP_MAX_ENT) heap-backed path runs under
               lua_cpcall so `items` is guaranteed freed on OOM, _G.__index error, or non-table Ents. */
            SjSrvFeItemsBuildCtx ctx;
            int rc;
            ctx.items = items;
            ctx.n = n;
            ctx.res_ref = LUA_NOREF;
            rc = lua_cpcall(L, sj_srv_fe_build_items_cpcall, &ctx);
            free(items);
            if (rc != 0) {
              if (ctx.res_ref != LUA_NOREF)
                luaL_unref(L, LUA_REGISTRYINDEX, ctx.res_ref);
              return lua_error(L);
            }
            lua_rawgeti(L, LUA_REGISTRYINDEX, ctx.res_ref);
            luaL_unref(L, LUA_REGISTRYINDEX, ctx.res_ref);
          } else {
            global_State *g = G(L);
            const GCtab *et;
            int built = 0;
            if (g_srv_lua_cache_g == g && n <= 65536u &&
                (et = sj_current_plain_ents(L, g_srv_ents_key_ref)) != NULL) {
              sj_guid_new_result(L, et, (int)n);
              {
                GCtab *out_t = tabV(L->top - 1);
                if (out_t && out_t->asize > (uint32_t)n && !isblack(obj2gco(out_t))) {
                  TValue *arr = tvref(out_t->array);
                  size_t i;
                  for (i = 0u; i < n; i++) {
                    uint32_t guid = items[i].guid;
                    cTValue *value = sj_lj_tab_getu32_fast(et, guid);
                    if (value)
                      arr[i + 1u].u64 = value->u64;
                    else
                      setnilV(&arr[i + 1u]);
                  }
                  built = 1;
                } else {
                  lua_pop(L, 1);
                }
              }
            }
            if (!built) {
              int ents_idx;
              size_t i;
              lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
              ents_idx = lua_gettop(L);
              if (!lua_istable(L, ents_idx)) {
                lua_pop(L, 1);
                return luaL_error(L, "global 'Ents' must be a table");
              }
              lua_createtable(L, (n > (size_t)INT32_MAX) ? INT32_MAX : (int)n, 0);
              for (i = 0u; i < n; i++) {
                uint32_t guid = items[i].guid;
                if (guid <= (uint32_t)INT32_MAX) {
                  lua_rawgeti(L, ents_idx, (int)guid);
                } else {
                  lua_pushnumber(L, (lua_Number)guid);
                  lua_rawget(L, ents_idx);
                }
                lua_rawseti(L, -2, (int)(i + 1u));
              }
              lua_remove(L, ents_idx);
            }
          }
          if (arg_base != 0) {
            /* Zero-stack-shift return for Luna<SimProxy>::thunk! */
            TValue *res_tv = L->top - 1;
            L->base[0].u64 = res_tv->u64;
            L->top = L->base + 1;
          }
          return 1;
        }
      }
    }
  }

engine_scan:
  /* If invoked from Luna thunk with non-fast args, fall back cleanly to stock shift path. */
  if (arg_base != 0)
    return -1;

  {
    SjMsvcTagSet must_ts, cant_ts, oneof_ts;
    SjMsvcPtrVec results;
    float pos[3];
    float radius;
    SjHashedStr inlimbo_hs;

    /* R3 P2-16: Validate numeric args before constructing native TagSets. */
    pos[2] = (float)luaL_checknumber(L, 3);
    pos[1] = (float)luaL_checknumber(L, 2);
    pos[0] = (float)luaL_checknumber(L, 1);
    radius = (float)luaL_checknumber(L, 4);

    g_srv_tagset_ctor(&must_ts);
    g_srv_tagset_ctor(&cant_ts);
    g_srv_tagset_ctor(&oneof_ts);

    if (nargs >= 5) {
      lua_pushvalue(L, 5);
      g_srv_parse_tags(L, &must_ts);
    }
    if (nargs >= 6) {
      lua_pushvalue(L, 6);
      g_srv_parse_tags(L, &cant_ts);
    }
    if (nargs >= 7) {
      lua_pushvalue(L, 7);
      g_srv_parse_tags(L, &oneof_ts);
    }

    inlimbo_hs.hash = 0x321a0c13U;
    inlimbo_hs.pad = 0;
    inlimbo_hs.str_ptr = NULL;
    if (!g_srv_tagset_has(&must_ts, &inlimbo_hs) &&
        !g_srv_tagset_has(&oneof_ts, &inlimbo_hs)) {
      g_srv_tagset_add(&cant_ts, &inlimbo_hs);
    }

    memset(&results, 0, sizeof(results));
    g_srv_vec_reserve(&results, 20);

    g_srv_entmgr_find(em, pos, radius,
                      must_ts.count  > 0 ? &must_ts  : NULL,
                      cant_ts.count  > 0 ? &cant_ts  : NULL,
                      oneof_ts.count > 0 ? &oneof_ts : NULL,
                      &results);

    /* R3 P2-16: Destroy all native TagSets & free results.begin BEFORE any Lua
       C-API call so OOM / _G.__index error / non-table Ents can never leak. */
    g_srv_tagset_dtor(&oneof_ts);
    g_srv_tagset_dtor(&cant_ts);
    g_srv_tagset_dtor(&must_ts);

    {
      size_t n = (results.end > results.begin) ? (size_t)(results.end - results.begin) : 0u;
      uint32_t stack_guids[256];
      uint32_t *guids = stack_guids;
      size_t i;

      if (n == 0u) {
        if (results.begin)
          g_srv_klei_free(results.begin);
        lua_createtable(L, 0, 0);
        return 1;
      }

      if (n > 256u) {
        guids = (uint32_t *)malloc(n * sizeof(uint32_t));
        if (!guids) {
          if (results.begin)
            g_srv_klei_free(results.begin);
          return luaL_error(L, "not enough memory");
        }
      }
      for (i = 0u; i < n; i++) {
        const uint8_t *ent = (const uint8_t *)results.begin[i];
        if (i + 8u < n)
          __builtin_prefetch(results.begin[i + 8u], 0, 1);
        guids[i] = *(const uint32_t *)(ent + 0x08);
      }
      if (results.begin)
        g_srv_klei_free(results.begin);

      if (guids != stack_guids) {
        SjSrvFeGuidsBuildCtx ctx;
        int rc;
        ctx.guids = guids;
        ctx.n = n;
        ctx.res_ref = LUA_NOREF;
        rc = lua_cpcall(L, sj_srv_fe_build_guids_cpcall, &ctx);
        free(guids);
        if (rc != 0) {
          if (ctx.res_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, ctx.res_ref);
          return lua_error(L);
        }
        lua_rawgeti(L, LUA_REGISTRYINDEX, ctx.res_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, ctx.res_ref);
        return 1;
      }
      return sj_srv_fe_build_guids_table(L, guids, n);
    }
  }
}

static int sj_srv_sim_find_entities_fast(void *sim_proxy, lua_State *L)
{
  return sj_srv_sim_find_entities_impl(sim_proxy, L, 0);
}

#ifdef STARVEJIT_HAS_DIRECT_TAB_RET
/* Item #9b: Direct-Bridge SJ_DRET_TAB leaf for Win64 Sim:FindEntities. */
static void *sj_srv_dir_sim_find_entities(void *sim_proxy, lua_State *L,
                                          double x, double y, double z, double rad_d,
                                          void *must_tab, void *cant_tab, void *oneof_tab)
{
  void *sim, *em;
  const uint8_t *sh;
  const GCtab *et;
  float qx, qy, qz, rad, cell_sz;
  uint32_t must_b[32], cant_b[33], oneof_b[32];
  int n_must = 0, n_cant = 0, n_oneof = 0;
  int has_cls = 0, k;
  SjSrvFindEntItem stack_items[SJ_SRV_FE_CELL_SNAP_MAX_ENT];
  SjSrvFindEntItem *items = stack_items;
  size_t cap = sizeof(stack_items) / sizeof(stack_items[0]);
  size_t n;
  GCtab *out_t;

  if (!sim_proxy || !L)
    return NULL;
  sim = *(void **)sim_proxy;
  em  = sim ? *(void **)((uint8_t *)sim + 0x78) : NULL;
  sh  = em  ? *(const uint8_t *const *)((const uint8_t *)em + 0x208) : NULL;
  if (!sh)
    return NULL;

  qx  = (float)x;
  qy  = (float)y;
  qz  = (float)z;
  rad = (float)rad_d;
  cell_sz = *(const float *)(sh + 0x38);
  if (!(cell_sz > 0.0f) || !(rad >= 0.0f) ||
      !(fabsf(qx) < 1e20f && fabsf(qy) < 1e20f && fabsf(qz) < 1e20f && rad < 1e20f))
    return NULL;

  if (must_tab) {
    TValue tv;
    settabV(L, &tv, (GCtab *)must_tab);
    n_must = sj_srv_fe_parse_tag_tv(&tv, must_b, 32);
    if (n_must < 0)
      return NULL;
  }
  if (cant_tab) {
    TValue tv;
    settabV(L, &tv, (GCtab *)cant_tab);
    n_cant = sj_srv_fe_parse_tag_tv(&tv, cant_b, 32);
    if (n_cant < 0)
      return NULL;
  }
  if (oneof_tab) {
    TValue tv;
    settabV(L, &tv, (GCtab *)oneof_tab);
    n_oneof = sj_srv_fe_parse_tag_tv(&tv, oneof_b, 32);
    if (n_oneof < 0)
      return NULL;
  }

  if (g_srv_lua_cache_g != G(L))
    return NULL;
  et = sj_current_plain_ents(L, g_srv_ents_key_ref);
  if (!et)
    return NULL;

  for (k = 0; k < n_must; k++)
    if (must_b[k] == 0x321a0c13u) { has_cls = 1; break; }
  for (k = 0; !has_cls && k < n_oneof; k++)
    if (oneof_b[k] == 0x321a0c13u) { has_cls = 1; break; }
  if (!has_cls)
    cant_b[n_cant++] = 0x321a0c13u;

  {
    const SjMsvcSpatialCell *cbeg = *(const SjMsvcSpatialCell *const *)(sh + 0x08);
    const SjMsvcSpatialCell *cend = *(const SjMsvcSpatialCell *const *)(sh + 0x10);
    n = sj_srv_fe_scan_cells_raw(cbeg, cend, cell_sz, qx, qy, qz, rad,
                                 n_must  ? must_b  : NULL, (uint32_t)n_must,
                                 n_cant  ? cant_b  : NULL, (uint32_t)n_cant,
                                 n_oneof ? oneof_b : NULL, (uint32_t)n_oneof,
                                 items, cap);
    if (n > cap) {
      items = (SjSrvFindEntItem *)malloc(n * sizeof(SjSrvFindEntItem));
      if (!items)
        return NULL;
      cap = n;
      n = sj_srv_fe_scan_cells_raw(cbeg, cend, cell_sz, qx, qy, qz, rad,
                                   n_must  ? must_b  : NULL, (uint32_t)n_must,
                                   n_cant  ? cant_b  : NULL, (uint32_t)n_cant,
                                   n_oneof ? oneof_b : NULL, (uint32_t)n_oneof,
                                   items, cap);
      if (n > cap) {
        free(items);
        return NULL;
      }
    }
  }

  if (n == 0u) {
    if (items != stack_items) free(items);
    return starvejit_tab_new_array_nothrow(L, 0u);
  }

  if (n > 65536u) {
    if (items != stack_items) free(items);
    return NULL;
  }

  if (n > 1u)
    sj_srv_find_ent_radix_sort(items, n);

  out_t = (GCtab *)starvejit_tab_new_array_nothrow(L, (uint32_t)n);
  if (!out_t || out_t->asize <= (uint32_t)n) {
    if (items != stack_items) free(items);
    return NULL;
  }

  {
    TValue *arr = tvref(out_t->array);
    size_t i;
    for (i = 0u; i < n; i++) {
      cTValue *value = sj_lj_tab_getu32_fast(et, items[i].guid);
      if (value)
        arr[i + 1u].u64 = value->u64;
      else
        setnilV(&arr[i + 1u]);
    }
  }

  if (items != stack_items)
    free(items);
  return (void *)out_t;
}

static int g_srv_direct_findent_ok = 0;
static int g_srv_direct_findent_reg_ok = 0;
static void *sj_srv_dir_sim_find_entities_reg(void *sim_proxy, lua_State *L,
                                              double x, double y, double z,
                                              double rad_d, double reg_d);
#endif

/* Build 765779 has several QueryCircle template instantiations with the
 * same prologue. Only the FindEntities visitors use our tag/position context.
 * The client screen-picking version at 0x122040 calls a different visitor. */
static int sj_srv_query_visitor_matches(uintptr_t query, uintptr_t visitor)
{
  const uintptr_t call = query + 0x239;
  const uint8_t *p = (const uint8_t *)(g_srv_base + call);
  int32_t offset;
  memcpy(&offset, p + 1, sizeof(offset));
  if (p[0] == 0xe8 && call + 5 + offset == visitor) return 1;
  if (g_srv_log) g_srv_log("SrvOpt skip spatial query 0x%llx: unexpected visitor",
                           (unsigned long long)query);
  return 0;
}

static int sj_srv_install_opt7_8_spatial(int *out_sh, int *out_fe)
{
  static const uint8_t sig_sh[16] = {
    0x48, 0x8b, 0xc4, 0x48, 0x89, 0x50, 0x10, 0x53,
    0x55, 0x56, 0x57, 0x41, 0x55, 0x41, 0x56, 0x41
  };
  static const uint8_t sig_cc[8]    = {0x48, 0x83, 0xec, 0x38, 0xf3, 0x0f, 0x10, 0x22};
  static const uint8_t sig_vis[8]   = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74};
  static const uint8_t sig_fe[16]   = {
    0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x48,
    0x89, 0x68, 0x10, 0x48, 0x89, 0x70, 0x18, 0x48
  };
  static const uint8_t sig_tctor[8] = {0x33, 0xc0, 0x48, 0x89, 0x49, 0x30, 0x89, 0x41};
  static const uint8_t sig_tdtor[5] = {0x48, 0x8b, 0x49, 0x38, 0xe9};
  static const uint8_t sig_thas[8]  = {0x8b, 0x41, 0x40, 0x85, 0xc0, 0x74, 0x5a, 0x4c};
  static const uint8_t sig_tadd_srv[8] = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c};
  static const uint8_t sig_tadd_cli[8] = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c};
  const uint8_t *sig_tadd = g_srv_rvas->is_client ? sig_tadd_cli : sig_tadd_srv;
  static const uint8_t sig_parse[8] = {0x48, 0x89, 0x5c, 0x24, 0x18, 0x56, 0x48, 0x83};
  static const uint8_t sig_emfe[8]  = {0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x48};
  static const uint8_t sig_resv[8]  = {0x41, 0x54, 0x48, 0x83, 0xec, 0x40, 0x48, 0xc7};
  static const uint8_t sig_vinsn[8] = {0x48, 0x89, 0x54, 0x24, 0x10, 0x56, 0x57, 0x41};
  static const uint8_t sig_free[6]  = {0x48, 0x8b, 0xd1, 0x33, 0xc9, 0xe9};
  int sh_ok = 0, fe_ok = 0;
  int tdtor_ok = 0;

  /* Opt 7: SpatialHash::QueryCircle (both cached & raw visitors) */
  if (sj_srv_query_visitor_matches(g_srv_rvas->spatial.query_cached, g_srv_rvas->spatial.vis_cached) &&
      sj_srv_query_visitor_matches(g_srv_rvas->spatial.query_raw, g_srv_rvas->spatial.vis_raw) &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.cell_circle, sig_cc, sizeof(sig_cc), "Spatial::CellCircle") &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.vis_cached, sig_vis, sizeof(sig_vis), "Spatial::VisCached") &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.vis_raw, sig_vis, sizeof(sig_vis), "Spatial::VisRaw")) {
    uintptr_t o1 = 0, o2 = 0;
    g_srv_cell_circle_fn     = (srv_cell_circle_fn)(g_srv_base + g_srv_rvas->spatial.cell_circle);
    g_srv_spatial_vis_cached = (srv_spatial_vis_fn)(g_srv_base + g_srv_rvas->spatial.vis_cached);
    g_srv_spatial_vis_raw    = (srv_spatial_vis_fn)(g_srv_base + g_srv_rvas->spatial.vis_raw);
    if (sj_srv_verify_bytes(g_srv_rvas->spatial.vec_insert_n, sig_vinsn, sizeof(sig_vinsn), "Spatial::VecInsertN"))
      g_srv_vec_insert_n = (srv_vec_insert_n_fn)(g_srv_base + g_srv_rvas->spatial.vec_insert_n);
    int q1 = sj_srv_install_detour(g_srv_rvas->spatial.query_cached, sig_sh, sizeof(sig_sh), 11,
                                   (uintptr_t)sj_srv_spatial_query_cached, &o1,
                                   "SpatialHash::QueryCached");
    int q2 = sj_srv_install_detour(g_srv_rvas->spatial.query_raw, sig_sh, sizeof(sig_sh), 11,
                                   (uintptr_t)sj_srv_spatial_query_raw, &o2,
                                   "SpatialHash::QueryRaw");
    sh_ok = (q1 && q2);
  }

  /* Opt 8: SimProxy::FindEntities fast path */
  if (sj_srv_verify_bytes(g_srv_rvas->spatial.tagset_dtor, sig_tdtor, sizeof(sig_tdtor), "cTagSet::dtor")) {
    int32_t jmp_rel = 0;
    uintptr_t jmp_tgt;
    memcpy(&jmp_rel, (const uint8_t *)(g_srv_base + g_srv_rvas->spatial.tagset_dtor) + 5, 4);
    jmp_tgt = (uintptr_t)((intptr_t)(g_srv_rvas->spatial.tagset_dtor + 9) + (intptr_t)jmp_rel);
    if (jmp_tgt == g_srv_rvas->spatial.klei_free) {
      tdtor_ok = 1;
    } else if (g_srv_log) {
      g_srv_log("SrvOpt skip cTagSet::dtor: jmp target mismatch (got 0x%llx exp 0x%llx)",
                (unsigned long long)jmp_tgt, (unsigned long long)g_srv_rvas->spatial.klei_free);
    }
  }
  if (sj_srv_verify_bytes(g_srv_rvas->spatial.tagset_ctor, sig_tctor, sizeof(sig_tctor), "cTagSet::ctor") &&
      tdtor_ok &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.tagset_has_tag, sig_thas, sizeof(sig_thas), "cTagSet::HasTag") &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.tagset_add_tag, sig_tadd, 8, "cTagSet::AddTag") &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.parse_tag_table, sig_parse, sizeof(sig_parse), "ParseTagTable") &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.em_find_entities, sig_emfe, sizeof(sig_emfe), "EntMgr::FindEnts") &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.vec_reserve, sig_resv, sizeof(sig_resv), "VecReserve") &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.klei_free, sig_free, sizeof(sig_free), "KleiFree")) {
    uintptr_t o_fe = 0;
    g_srv_tagset_ctor = (srv_tagset_ctor_fn)(g_srv_base + g_srv_rvas->spatial.tagset_ctor);
    g_srv_tagset_dtor = (srv_tagset_dtor_fn)(g_srv_base + g_srv_rvas->spatial.tagset_dtor);
    g_srv_tagset_has  = (srv_tagset_has_fn)(g_srv_base + g_srv_rvas->spatial.tagset_has_tag);
    g_srv_tagset_add  = (srv_tagset_add_fn)(g_srv_base + g_srv_rvas->spatial.tagset_add_tag);
    g_srv_parse_tags  = (srv_parse_tags_fn)(g_srv_base + g_srv_rvas->spatial.parse_tag_table);
    g_srv_entmgr_find = (srv_entmgr_find_fn)(g_srv_base + g_srv_rvas->spatial.em_find_entities);
    g_srv_vec_reserve = (srv_vec_reserve_fn)(g_srv_base + g_srv_rvas->spatial.vec_reserve);
    g_srv_klei_free   = (srv_klei_free_fn)(g_srv_base + g_srv_rvas->spatial.klei_free);
    fe_ok = sj_srv_install_detour(g_srv_rvas->spatial.sim_find_entities, sig_fe, sizeof(sig_fe), 11,
                                  (uintptr_t)sj_srv_sim_find_entities_fast, &o_fe,
                                  "SimProxy::FindEntities");
  }

  *out_sh = sh_ok;
  *out_fe = fe_ok;
  return (sh_ok || fe_ok);
}

