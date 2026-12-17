/* =========================================================================
** Opt 23 (Core Helpers Declared Early for Opt 20C & Opt 23)
** SSE2 cTagSet::HasTag + 64-bit RakNet::BitStream::WriteBits
** ========================================================================= */

SJ_OPT_API uint8_t sj_tagset_has_tag_u32(const uint32_t *arr, uint32_t n,
                                         uint32_t target)
{
  if (n == 0 || !arr) return 0;

  if (n <= 24u) {
    __m128i vkey = _mm_set1_epi32((int)target);
    uint32_t i = 0;
    for (; i + 4u <= n; i += 4u) {
      __m128i v = _mm_loadu_si128((const __m128i *)(arr + i));
      if (_mm_movemask_epi8(_mm_cmpeq_epi32(v, vkey)) != 0)
        return 1;
    }
    for (; i < n; i++) {
      if (arr[i] == target) return 1;
    }
    return 0;
  }

  /* Branchless CMOV binary search over sorted ascending uint32_t array. */
  const uint32_t *base = arr;
  uint32_t len = n;
  while (len > 1u) {
    uint32_t half = len >> 1;
    const uint32_t *mid = base + half;
    base = (*mid <= target) ? mid : base;
    len -= half;
  }
  return (*base == target) ? 1u : 0u;
}

static uint8_t sj_tagset_has_tag_hook(const void *tagset,
                                      const uint32_t *hash_ptr)
{
  const uint8_t *ts = (const uint8_t *)tagset;
  uint32_t n = *(const uint32_t *)(ts + 0x40);
  const uint32_t *arr;
  if (n == 0) return 0;
  arr = *(const uint32_t *const *)(ts + 0x30);
  return sj_tagset_has_tag_u32(arr, n, *hash_ptr);
}

SJ_OPT_API void sj_bs_write_bits_raw(uint32_t *bits_used, uint8_t *data,
                                     const uint8_t *in, uint32_t num_bits,
                                     uint8_t right_aligned)
{
  uint32_t used = *bits_used;
  uint32_t bit_off = used & 7u;
  uint32_t byte_idx = used >> 3;
  uint32_t full_bytes = num_bits >> 3;
  uint32_t rem_bits = num_bits & 7u;
  uint32_t i = 0;

  if (num_bits == 0) return;

  if (bit_off == 0u) {
    if (full_bytes > 0u) {
      memcpy(data + byte_idx, in, full_bytes);
      byte_idx += full_bytes;
    }
    if (rem_bits > 0u) {
      uint8_t b = in[full_bytes];
      if (right_aligned)
        b = (uint8_t)(b << (8u - rem_bits));
      data[byte_idx] = b;
    }
    *bits_used = used + num_bits;
    return;
  }

  /* Unaligned (bit_off in 1..7): 64-bit bulk shifted writes for >= 8 full bytes. */
  {
    uint32_t inv_off = 8u - bit_off;
    while (i + 8u <= full_bytes) {
      uint64_t raw;
      uint64_t w, out64, out_le;
      memcpy(&raw, in + i, sizeof(raw));
      w = __builtin_bswap64(raw);
      out64 = ((uint64_t)data[byte_idx] << 56) | (w >> bit_off);
      out_le = __builtin_bswap64(out64);
      memcpy(data + byte_idx, &out_le, sizeof(out_le));
      data[byte_idx + 8u] = (uint8_t)(w << inv_off);
      byte_idx += 8u;
      i += 8u;
    }
    for (; i < full_bytes; i++) {
      uint8_t b = in[i];
      data[byte_idx] |= (uint8_t)(b >> bit_off);
      data[byte_idx + 1u] = (uint8_t)(b << inv_off);
      byte_idx++;
    }
    if (rem_bits > 0u) {
      uint8_t b = in[full_bytes];
      if (right_aligned)
        b = (uint8_t)(b << (8u - rem_bits));
      data[byte_idx] |= (uint8_t)(b >> bit_off);
      if (inv_off < rem_bits)
        data[byte_idx + 1u] = (uint8_t)(b << inv_off);
    }
  }
  *bits_used = used + num_bits;
}

static void sj_bs_write_bits_hook(void *bs, const uint8_t *in,
                                  uint32_t num_bits, uint8_t right_aligned)
{
  typedef void (*bs_realloc_fn)(void *bs, uint32_t add_bits);
  uint8_t *b = (uint8_t *)bs;
  uint32_t used = *(uint32_t *)(b + 0x00);
  uint32_t alloc = *(uint32_t *)(b + 0x04);
  uint8_t *data;

  if (num_bits == 0u) return;
  if ((uint64_t)used + (uint64_t)num_bits > (uint64_t)alloc) {
    ((bs_realloc_fn)(g_opt_pie + DST_OFF_BS_ADD_BITS_REALLOC))(bs, num_bits);
    used = *(uint32_t *)(b + 0x00);
    alloc = *(uint32_t *)(b + 0x04);
    if ((uint64_t)used + (uint64_t)num_bits > (uint64_t)alloc)
      return;
  }
  data = *(uint8_t **)(b + 0x10);
  sj_bs_write_bits_raw((uint32_t *)(b + 0x00), data, in, num_bits, right_aligned);
}

static int install_opt_tag_bitstream(void)
{
  /* 0x345fb0: endbr64; mov eax, [rdi+0x40]; xor r8d, r8d; test eax, eax; jne */
  static const uint8_t p_hastag[14] = {
    0xf3,0x0f,0x1e,0xfa, 0x8b,0x47,0x40, 0x45,0x31,0xc0, 0x85,0xc0, 0x75,0x0a
  };
  /* 0x2ed420: endbr64; push r13; mov r13d, ecx; push r12; mov r12, rsi */
  static const uint8_t p_wbits[14] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55, 0x41,0x89,0xcd, 0x41,0x54, 0x49,0x89,0xf4
  };
  int ok = 0;

  if (opt_install_dropin(DST_OFF_TAGSET_HAS_TAG, p_hastag, sizeof(p_hastag),
                         (void *)sj_tagset_has_tag_hook, "tagset_has_tag"))
    ok = 1;
  if (opt_install_dropin(DST_OFF_BS_WRITE_BITS, p_wbits, sizeof(p_wbits),
                         (void *)sj_bs_write_bits_hook, "bs_write_bits"))
    ok = 1;
  return ok;
}

/* =========================================================================
** Opt 64B: EntityProxy::HasAnyTag (0x1af8c0) & HasAllTags (0x1afa60)
**          Zero-Lua-API TValue + GCstr* Tag-Hash Cache + SSE2 Scan
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef int (*ent_multitag_fn)(void *proxy, lua_State *L);
static ent_multitag_fn g_orig_ent_has_any_tag = NULL;
static ent_multitag_fn g_orig_ent_has_all_tags = NULL;

static inline int sj_ent_multitag_common(void *proxy, lua_State *L,
                                         int require_all,
                                         ent_multitag_fn orig_fn)
{
  uint8_t *p = (uint8_t *)proxy;
  uint8_t *ent;
  const uint8_t *sim;
  const TValue *base;
  int top, i;
  uint32_t n_tags;
  const uint32_t *arr;
  uint32_t qbuf[16];
  int res;

  if (!g_opt_multitag_fast || !p || !L)
    return orig_fn(proxy, L);

  /* Exact proxy generation resolution matching 0x1af8eb..0x1af906 & 0x1afa8b..0x1afaa6. */
  ent = *(uint8_t **)(p + 0x00);
  sim = *(const uint8_t *const *)(p + 0x08);
  if (sim && *(const uint32_t *)(sim + 0xa8) > *(const uint32_t *)(p + 0x14)) {
    uint32_t cur_gen = *(const uint32_t *)(sim + 0xa8);
    if (!ent || *(const uint32_t *)(ent + 0x08) != *(const uint32_t *)(p + 0x10)) {
      *(void **)(p + 0x00) = NULL;
      *(uint32_t *)(p + 0x14) = cur_gen;
      ent = NULL;
    } else {
      *(uint32_t *)(p + 0x14) = cur_gen;
    }
  }
  if (!ent) {
    res = 0;
    goto push_res;
  }

  base = L->base;
  top = (int)(L->top - base);
  if (top <= 0) {
    res = 0; /* Both HasAnyTag() and HasAllTags() return false on 0 args (0x1afbd2). */
    goto push_res;
  }
  if (top > 16)
    return orig_fn(proxy, L);

  n_tags = *(const uint32_t *)(ent + 0x160);
  if (n_tags == 0u) {
    /* Validate arg types first so non-string/non-number args still raise stock error. */
    for (i = 0; i < top; i++) {
      if (!tvisstr(&base[i]) && !tvisnumber(&base[i]))
        return orig_fn(proxy, L);
    }
    res = 0;
    goto push_res;
  }
  arr = *(const uint32_t *const *)(ent + 0x150);

  for (i = 0; i < top; i++) {
    uint32_t h;
    if (tvisstr(&base[i])) {
      const GCstr *gs = strV(&base[i]);
      if (!sj_fe_str_hash_lookup(g_fe_str_hash_cache, gs, gs->hash, gs->len, &h)) {
        h = sj_string_hash_fast_len(strdata(gs), (size_t)gs->len);
        sj_fe_str_hash_store(g_fe_str_hash_cache, gs, gs->hash, gs->len, h);
      }
    } else if (tvisnumber(&base[i])) {
      h = (uint32_t)(int64_t)numberVnum(&base[i]);
    } else {
      return orig_fn(proxy, L);
    }
    qbuf[i] = h;
  }

  res = sj_tagset_match_multi(arr, arr + n_tags, qbuf, (size_t)top, require_all);

push_res:
  if (L->top < tvref(L->maxstack)) {
    setboolV(L->top, res ? 1 : 0);
    L->top++;
  } else {
    lua_pushboolean(L, res ? 1 : 0);
  }
  return 1;
}

static int sj_ent_has_any_tag_hook(void *proxy, lua_State *L)
{
  return sj_ent_multitag_common(proxy, L, 0, g_orig_ent_has_any_tag);
}

static int sj_ent_has_all_tags_hook(void *proxy, lua_State *L)
{
  return sj_ent_multitag_common(proxy, L, 1, g_orig_ent_has_all_tags);
}

static int install_opt_multitag_fast(void)
{
  /* 0x1af8c0 & 0x1afa60: endbr64; push r15 (2B); push r14 (2B); push r13 (2B) -> 6B stolen */
  static const uint8_t p_mtag[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x49,0x89,0xfc,0x55
  };
  void *o_any = NULL, *o_all = NULL;
  int mask = 0;

  if (opt_install_callorig(DST_OFF_ENT_HAS_ANY_TAG, p_mtag, 6,
                           (void *)sj_ent_has_any_tag_hook, &o_any,
                           "ent_has_any_tag_64b")) {
    g_orig_ent_has_any_tag = (ent_multitag_fn)o_any;
    mask |= 1;
  }
  if (opt_install_callorig(DST_OFF_ENT_HAS_ALL_TAGS, p_mtag, 6,
                           (void *)sj_ent_has_all_tags_hook, &o_all,
                           "ent_has_all_tags_64b")) {
    g_orig_ent_has_all_tags = (ent_multitag_fn)o_all;
    mask |= 2;
  }
  return mask;
}
#else
static int install_opt_multitag_fast(void) { return 0; }
#endif

/* =========================================================================
** Opt 65A: Self-Verifying O(1) cAnimManager::FindBuild & FindAnim Cache
**          (0x1e8eb0 & 0x1e8c80) — Zero Stale-Pointer Risk
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef void *(*anim_find_build_fn)(void *mgr, const uint32_t *build_hs);
typedef void *(*anim_find_anim_fn)(void *mgr, const uint32_t *bank_hs,
                                   const uint32_t *anim_hs, uint32_t facing);

static anim_find_build_fn g_orig_anim_find_build = NULL;
static anim_find_anim_fn  g_orig_anim_find_anim  = NULL;
static SjBuildIdxCache    g_anim_build_idx_cache;
static SjAnimIdxCache     g_anim_anim_idx_cache;

static void *sj_anim_find_build_hook(void *mgr, const uint32_t *build_hs)
{
  if (g_opt_anim_lookup_cache && mgr && build_hs) {
    const uint8_t *m = (const uint8_t *)mgr;
    const uint8_t *beg = *(const uint8_t *const *)(m + 0xd8);
    const uint8_t *end = *(const uint8_t *const *)(m + 0xe0);
    int found = 0;
    void *res = sj_anim_find_build_lookup(beg, end, *build_hs,
                                          &g_anim_build_idx_cache, &found);
    if (found)
      return res;
  }
  return g_orig_anim_find_build(mgr, build_hs);
}

static void *sj_anim_find_anim_hook(void *mgr, const uint32_t *bank_hs,
                                    const uint32_t *anim_hs, uint32_t facing)
{
  if (g_opt_anim_lookup_cache && mgr && bank_hs && anim_hs && facing <= 8u) {
    const uint8_t *m = (const uint8_t *)mgr;
    const uint8_t *beg = *(const uint8_t *const *)(m + 0xc0);
    const uint8_t *end = *(const uint8_t *const *)(m + 0xc8);
    int found = 0;
    void *res = sj_anim_find_anim_lookup(beg, end, *bank_hs, *anim_hs, facing,
                                         &g_anim_anim_idx_cache, &found);
    if (found)
      return res;
  }
  return g_orig_anim_find_anim(mgr, bank_hs, anim_hs, facing);
}

static int install_opt_anim_lookup_cache(void)
{
  /* 0x1e8eb0: endbr64; mov r8, [rdi+0xe0] (7B) -> 7B stolen after endbr64 */
  static const uint8_t p_fb[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x4c,0x8b,0x87,0xe0,0x00,0x00,0x00, 0x48,0x8b,0x97,0xd8,0x00
  };
  /* 0x1e8c80: endbr64; push r12 (2B); push rbp (1B); mov rbp, rdx (3B) -> 6B stolen */
  static const uint8_t p_fa[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x48,0x89,0xd5, 0x48,0xba,0xcd,0xcc,0xcc,0xcc
  };
  void *o_fb = NULL, *o_fa = NULL;
  int mask = 0;

  if (opt_install_callorig(DST_OFF_ANIM_FIND_BUILD, p_fb, 7,
                           (void *)sj_anim_find_build_hook, &o_fb,
                           "anim_find_build_65a")) {
    g_orig_anim_find_build = (anim_find_build_fn)o_fb;
    mask |= 1;
  }
  if (opt_install_callorig(DST_OFF_ANIM_FIND_ANIM, p_fa, 6,
                           (void *)sj_anim_find_anim_hook, &o_fa,
                           "anim_find_anim_65a")) {
    g_orig_anim_find_anim = (anim_find_anim_fn)o_fa;
    mask |= 2;
  }
  return mask;
}
#else
static int install_opt_anim_lookup_cache(void) { return 0; }
#endif

/* =========================================================================
** Opt 65B: Zero-Lua-API PhysicsProxy::SetCollisionMask (0x12ef50)
**          Varargs TValue stack OR-loop -> direct 0x129340(comp, int16_t mask)
** ========================================================================= */

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)
typedef int (*phys_setmask_lua_fn)(void *proxy, lua_State *L);
static phys_setmask_lua_fn g_orig_phys_setmask = NULL;

static int sj_phys_setmask_hook(void *proxy, lua_State *L)
{
  typedef void (*phys_setmask_c_fn)(void *comp, int16_t mask);
  uint8_t *comp;
  const TValue *base;
  int top, i;
  uint32_t mask = 0u;

  if (!g_opt_phys_setmask_fast || !proxy || !L)
    return g_orig_phys_setmask(proxy, L);

  comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp)
    return g_orig_phys_setmask(proxy, L);

  base = L->base;
  top = (int)(L->top - base);
  for (i = 0; i < top; i++) {
    if (!tvisnumber(&base[i]))
      return g_orig_phys_setmask(proxy, L);
    mask |= (uint32_t)(int64_t)numberVnum(&base[i]);
  }
  ((phys_setmask_c_fn)(g_opt_pie + DST_OFF_PHYS_SETMASK_FN))(comp, (int16_t)mask);
  return 0;
}

static int install_opt_phys_setmask_fast(void)
{
  /* 0x12ef50: endbr64; push r14 (2B); push r13 (2B); mov r13, rdi (3B) -> 7B stolen */
  static const uint8_t p_sm[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x49,0x89,0xfd, 0x41,0x54,0x55,0x53,0x48
  };
  void *o_sm = NULL;
  if (opt_install_callorig(DST_OFF_PHYS_SETMASK_M, p_sm, 7,
                           (void *)sj_phys_setmask_hook, &o_sm,
                           "phys_setmask_65b")) {
    g_orig_phys_setmask = (phys_setmask_lua_fn)o_sm;
    return 1;
  }
  return 0;
}
#else
static int install_opt_phys_setmask_fast(void) { return 0; }
#endif

/* =========================================================================
** Opt 65C: Fast SimProxy::FindEntities_Registered (0x1ce4d0)
**          Persistent Klei-allocated std::vector<cEntity*> (0 malloc/free),
**          zero-Lua-API TValue args, stock 0x1bdd30 query, direct Ents gather.
** ========================================================================= */

/* The engine's registered-tag lookup probes eight uint16 IDs in slot
** order. On a hit it refreshes an 8-bit minute stamp, even for a negative
** answer. Only skip the stock search if every candidate already has that
** exact negative result AND the refresh would be a no-op. No pointers,
** positions, membership or tag state survive the call. */
SJ_OPT_API int sj_registered_query_empty(const SjSpatialCell *begin,
                                         const SjSpatialCell *end,
                                         float cs, const float pos[3], float r,
                                         uint16_t id, uint8_t stamp)
{
  float x0, x1, z0, z1, r2;
  int32_t minx, maxx, minz, maxz;
  const SjSpatialCell *cell;
  __m128i key;

  if (!begin || begin >= end || !(cs > 0 && isfinite(cs)) ||
      !(r >= 0 && r < 1e20f) || !isfinite(pos[1]) || id >= 0x7fffu)
    return 0;
  x0 = (pos[0] - r) / cs;
  x1 = (pos[0] + r) / cs;
  z0 = (pos[2] - r) / cs;
  z1 = (pos[2] + r) / cs;
  if (!(x0 >= -8388608.0f && x1 < 8388608.0f &&
        z0 >= -8388608.0f && z1 < 8388608.0f))
    return 0;
  minx = (int32_t)floorf(x0);
  maxx = (int32_t)floorf(x1);
  minz = (int32_t)floorf(z0);
  maxz = (int32_t)floorf(z1);
  r2 = r * r;
  key = _mm_set1_epi16((int16_t)(id | 0x8000u));

  /* A rectangle is a superset of the stock circle/box test. Extra cells
  ** can only cause a conservative fallback. Visit populated columns only. */
  cell = sj_spatial_lower_bound(begin, end, minx, minz);
  while (cell < end && cell->cx <= maxx) {
    void *const *it;
    if (cell->cz < minz) {
      cell = sj_spatial_lower_bound(cell + 1, end, cell->cx, minz);
      continue;
    }
    if (cell->cz > maxz) {
      cell = sj_spatial_lower_bound(cell + 1, end, cell->cx + 1, minz);
      continue;
    }
    for (it = cell->begin; it < cell->end; ++it) {
      const uint8_t *e = (const uint8_t *)*it;
      __m128i ids = _mm_loadu_si128((const __m128i *)(e + 0x100));
      unsigned hits = (unsigned)_mm_movemask_epi8(_mm_cmpeq_epi16(ids, key));
      if (hits) {
        /* Two bits per word give the byte offset of the first match. */
        unsigned off = (unsigned)__builtin_ctz(hits);
        if (!e[0x110 + off] && e[0x111 + off] == stamp)
          continue;
      }
      if (!e[0x1f4]) {
        float dx = pos[0] - *(const float *)(e + 0x1e8);
        float dy = pos[1] - *(const float *)(e + 0x1ec);
        float dz = pos[2] - *(const float *)(e + 0x1f0);
        /* Unordered comparisons must go to the host too. */
        if (!(dx * dx + dy * dy + dz * dz > r2)) return 0;
      }
    }
    ++cell;
  }
  return 1;
}

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)
typedef int (*sim_find_ents_reg_fn)(void *sim_proxy, lua_State *L);
static sim_find_ents_reg_fn g_orig_sim_find_ents_reg = NULL;

typedef struct SjStdEntVec {
  void **beg;
  void **end;
  void **cap;
} SjStdEntVec;

static SjStdEntVec g_fer_vec = { NULL, NULL, NULL };
static int         g_fer_in_use = 0;

static int sj_sim_find_ents_reg_hook(void *sim_proxy, lua_State *L)
{
  typedef void *(*op_new_fn)(size_t n);
  typedef void (*op_del_fn)(void *p);
  typedef void (*em_find_reg_fn)(void *em, const float *pos3, uint32_t reg_id,
                                 SjStdEntVec *out_vec, float radius);
  uint8_t *sim, *em;
  const TValue *base;
  int top;
  float pos[3], r;
  uint16_t reg_id;
  SjStdEntVec local_vec;
  SjStdEntVec *vec;
  int use_persist = 0;
  size_t total;

  if (!g_opt_findents_reg_fast || !sim_proxy || !L)
    return g_orig_sim_find_ents_reg(sim_proxy, L);

  sim = *(uint8_t **)sim_proxy;
  if (!sim)
    return g_orig_sim_find_ents_reg(sim_proxy, L);
  em = *(uint8_t **)(sim + 0xa0);
  if (!em)
    return g_orig_sim_find_ents_reg(sim_proxy, L);

  base = L->base;
  top = (int)(L->top - base);
  if (top < 5 ||
      !tvisnumber(&base[0]) || !tvisnumber(&base[1]) ||
      !tvisnumber(&base[2]) || !tvisnumber(&base[3]) ||
      !tvisnumber(&base[4]))
    return g_orig_sim_find_ents_reg(sim_proxy, L);

  if (!sj_fe_ensure_ents_ref(L))
    return g_orig_sim_find_ents_reg(sim_proxy, L);

  base = L->base;  /* Registry setup may have relocated the stack. */
  pos[0] = (float)numberVnum(&base[0]);
  pos[1] = (float)numberVnum(&base[1]);
  pos[2] = (float)numberVnum(&base[2]);
  r      = (float)numberVnum(&base[3]);
  reg_id = sj_find_ent_reg_id_from_double(numberVnum(&base[4]));

  if (reg_id < *(const uint16_t *)(g_opt_pie + DST_OFF_FIND_TAG_REG_COUNT)) {
    const uint8_t *sh = *(const uint8_t *const *)(em + 0x1b0);
    const uint8_t *clock = *(const uint8_t *const *)(em + 0x10);
    if (sh && clock) {
      /* Match the host's CVTTSS2SI and signed division before truncation. */
      float seconds = (float)*(const uint32_t *)(clock + 0xb8) * SJ_FU_TICK_DT
                      + *(const float *)(clock + 0xbc);
      int minute = _mm_cvttss_si32(_mm_set_ss(seconds)) / 60;
      if (sj_registered_query_empty(*(const SjSpatialCell *const *)(sh + 0x00),
                                    *(const SjSpatialCell *const *)(sh + 0x08),
                                    *(const float *)(sh + 0x48), pos, r,
                                    reg_id, (uint8_t)minute)) {
        lua_createtable(L, 0, 0);
        return 1;
      }
    }
  }

  if (!g_fer_in_use) {
    g_fer_in_use = 1;
    use_persist = 1;
    if (!g_fer_vec.beg) {
      void **mem = (void **)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(64u * sizeof(void *));
      if (mem) {
        g_fer_vec.beg = mem;
        g_fer_vec.end = mem;
        g_fer_vec.cap = mem + 64u;
      }
    } else {
      g_fer_vec.end = g_fer_vec.beg;
    }
    vec = &g_fer_vec;
  } else {
    local_vec.beg = local_vec.end = local_vec.cap = NULL;
    vec = &local_vec;
  }

  ((em_find_reg_fn)(g_opt_pie + DST_OFF_EM_FIND_ENTS_REG_FN))(
      em, pos, (uint32_t)reg_id, vec, r);

  total = (vec->beg && vec->end >= vec->beg) ? (size_t)(vec->end - vec->beg) : 0u;
  if (total == 0u) {
    if (use_persist) {
      g_fer_vec.end = g_fer_vec.beg;
      g_fer_in_use = 0;
    } else if (local_vec.beg) {
      ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(local_vec.beg);
    }
    lua_createtable(L, 0, 0);
    return 1;
  }

  if (total == 1u) {
    uint32_t guid = *(const uint32_t *)((const uint8_t *)vec->beg[0] + 0x08);
    if (use_persist) {
      g_fer_vec.end = g_fer_vec.beg;
      g_fer_in_use = 0;
    } else if (local_vec.beg) {
      ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(local_vec.beg);
    }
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

  {
    uint32_t stack_guids[256];
    uint32_t *guids = stack_guids;
    size_t i;
    int ents_idx;
    if (total > 256u)
      guids = (uint32_t *)malloc(total * sizeof(uint32_t));
    if (guids) {
      for (i = 0u; i < total; i++)
        guids[i] = *(const uint32_t *)((const uint8_t *)vec->beg[i] + 0x08);
    }
    if (use_persist) {
      g_fer_vec.end = g_fer_vec.beg;
      g_fer_in_use = 0;
    } else if (local_vec.beg) {
      ((op_del_fn)(g_opt_pie + DST_OFF_OP_DELETE))(local_vec.beg);
    }

    if (!guids)
      return g_orig_sim_find_ents_reg(sim_proxy, L);

    lua_rawgeti(L, LUA_REGISTRYINDEX, g_fe_ents_ref);
    ents_idx = lua_gettop(L);
#ifdef STARVEJIT_HAS_TABLE_HELPERS
    if (total <= (size_t)INT32_MAX) {
      starvejit_table_gather_ints(L, ents_idx, guids, (int)total);
      if (guids != stack_guids) free(guids);
      lua_remove(L, ents_idx);
      return 1;
    }
#endif
    lua_createtable(L, (total > (size_t)INT32_MAX) ? INT32_MAX : (int)total, 0);
    for (i = 0u; i < total; i++) {
      uint32_t guid = guids[i];
      if (guid <= (uint32_t)INT32_MAX) {
        lua_rawgeti(L, ents_idx, (int)guid);
      } else {
        lua_pushnumber(L, (lua_Number)guid);
        lua_rawget(L, ents_idx);
      }
      lua_rawseti(L, -2, (int)(i + 1u));
    }
    if (guids != stack_guids) free(guids);
    lua_remove(L, ents_idx);
    return 1;
  }
}

static int install_opt_findents_reg_fast(void)
{
  /* 0x1ce4d0: endbr64; push r13 (2B); push r12 (2B); push rbp (1B); mov rbp, rsi (3B) -> 8B stolen */
  static const uint8_t p_fer[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55,0x48,0x89,0xf5, 0x53,0x48,0x89,0xfb
  };
  void *o_fer = NULL;
  if (opt_install_callorig(DST_OFF_SIM_FIND_ENTS_REG_M, p_fer, 8,
                           (void *)sj_sim_find_ents_reg_hook, &o_fer,
                           "sim_find_ents_reg_65c")) {
    g_orig_sim_find_ents_reg = (sim_find_ents_reg_fn)o_fer;
    return 1;
  }
  return 0;
}
#else
static int install_opt_findents_reg_fast(void) { return 0; }
#endif

/* =========================================================================
** Opt 65D: Zero-Lua-API PathfinderProxy::IsClear (0x0aaca0)
**          Direct TValue coord & plain option-table parse -> 0x1398e0 + 0x13afd0
** ========================================================================= */

static inline int sj_pf_parse_flags_tab_linux(const GCtab *ot, uint8_t flags[6],
                                              uint32_t (*hash_fn)(const GCstr *))
{
  uint32_t i;
  if (!ot || tabref(ot->metatable) != NULL)
    return 0;
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(ot)) {
    const SJShape *sh = sj_tab_shape(ot);
    const TValue *slots = tvref(ot->array);
    uint32_t nk = (uint32_t)sh->nkeys;
    for (i = 0u; i < nk; i++) {
      uint32_t h;
      int slot;
      if (tvisnil(&slots[i]))
        continue;
      h = hash_fn(sh->keys[i]);
      slot = sj_pathfinder_opt_hash_to_slot(h);
      if (slot >= 0) {
        if (!tvisbool(&slots[i]))
          return 0;
        flags[slot] = boolV(&slots[i]) ? 1u : 0u;
      }
    }
    return 1;
  }
#endif
  if (ot->asize > 0u || ot->hmask > 31u)
    return 0;
  {
    const Node *nd = noderef(ot->node);
    uint32_t hm = ot->hmask;
    for (i = 0u; i <= hm; i++) {
      uint32_t h;
      int slot;
      if (tvisnil(&nd[i].val))
        continue;
      if (!tvisstr(&nd[i].key))
        return 0;
      h = hash_fn(strV(&nd[i].key));
      slot = sj_pathfinder_opt_hash_to_slot(h);
      if (slot >= 0) {
        if (!tvisbool(&nd[i].val))
          return 0;
        flags[slot] = boolV(&nd[i].val) ? 1u : 0u;
      }
    }
  }
  return 1;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
static uint32_t sj_ut_gcstr_hash_linux(const GCstr *s)
{
  return sj_string_hash_fast(strdata(s));
}

SJ_OPT_API int sj_opt_ut_pf_parse_flags_tab(const GCtab *ot, uint8_t flags[6])
{
  return sj_pf_parse_flags_tab_linux(ot, flags, sj_ut_gcstr_hash_linux);
}
#endif

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)
typedef int (*pf_isclear_lua_fn)(void *pf_proxy, lua_State *L);
static pf_isclear_lua_fn g_orig_pf_isclear = NULL;

typedef struct SjPfTile {
  uint32_t mode;
  int32_t  tx;
  int32_t  ty;
} SjPfTile;

static int sj_pf_isclear_hook(void *pf_proxy, lua_State *L)
{
  typedef void (*pf_pos_to_tile_fn)(void *pf, const float *pos3, int32_t *out_xy);
  typedef uint8_t (*pf_isclear_c_fn)(void *pf, const SjPfTile *t1,
                                     const SjPfTile *t2, const uint8_t *flags6);
  void *pf;
  const TValue *base;
  int top;
  uint8_t flags[6];
  float p1[3], p2[3];
  SjPfTile t1, t2;
  uint8_t res;

  if (!g_opt_pf_isclear_fast || !pf_proxy || !L)
    return g_orig_pf_isclear(pf_proxy, L);

  pf = *(void *const *)((const uint8_t *)pf_proxy + 0x08);
  if (!pf)
    return g_orig_pf_isclear(pf_proxy, L);

  base = L->base;
  top = (int)(L->top - base);
  if (top < 6 ||
      !tvisnumber(&base[0]) || !tvisnumber(&base[1]) || !tvisnumber(&base[2]) ||
      !tvisnumber(&base[3]) || !tvisnumber(&base[4]) || !tvisnumber(&base[5]))
    return g_orig_pf_isclear(pf_proxy, L);

  memset(flags, 0, sizeof(flags));
  if (top >= 7 && !tvisnil(&base[6])) {
    if (!tvistab(&base[6]) ||
        !sj_pf_parse_flags_tab_linux(tabV(&base[6]), flags, sj_fe_resolve_gcstr_tag))
      return g_orig_pf_isclear(pf_proxy, L);
  }

  p1[0] = (float)numberVnum(&base[0]);
  p1[1] = (float)numberVnum(&base[1]);
  p1[2] = (float)numberVnum(&base[2]);
  p2[0] = (float)numberVnum(&base[3]);
  p2[1] = (float)numberVnum(&base[4]);
  p2[2] = (float)numberVnum(&base[5]);

  t1.mode = 2u; t1.tx = 0; t1.ty = 0;
  t2.mode = 2u; t2.tx = 0; t2.ty = 0;
  ((pf_pos_to_tile_fn)(g_opt_pie + DST_OFF_PF_POS_TO_TILE_FN))(pf, p1, &t1.tx);
  ((pf_pos_to_tile_fn)(g_opt_pie + DST_OFF_PF_POS_TO_TILE_FN))(pf, p2, &t2.tx);
  res = ((pf_isclear_c_fn)(g_opt_pie + DST_OFF_PF_ISCLEAR_FN))(pf, &t1, &t2, flags);

  if (L->top < tvref(L->maxstack)) {
    setboolV(L->top, res ? 1 : 0);
    L->top++;
  } else {
    lua_pushboolean(L, res ? 1 : 0);
  }
  return 1;
}

static int install_opt_pf_isclear_fast(void)
{
  /* 0x0aaca0: endbr64; push r14 (2B); push r13 (2B); push r12 (2B) -> 6B stolen */
  static const uint8_t p_pf[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x41,0x55,0x41,0x54, 0x55,0x48,0x89,0xf5,0xbe,0x01
  };
  void *o_pf = NULL;
  if (opt_install_callorig(DST_OFF_PF_ISCLEAR_M, p_pf, 6,
                           (void *)sj_pf_isclear_hook, &o_pf,
                           "pf_isclear_65d")) {
    g_orig_pf_isclear = (pf_isclear_lua_fn)o_pf;
    return 1;
  }
  return 0;
}
#else
static int install_opt_pf_isclear_fast(void) { return 0; }
#endif

/* =========================================================================
** Opt 66A: Thread-Safe 16B-Aligned Bullet Size-Class Slab Allocator
**          Swaps sAlignedAllocFunc (0x531c68) & sAlignedFreeFunc (0x531c60)
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
typedef void *(*bt_aligned_alloc_fn)(size_t size, int alignment);
typedef void  (*bt_aligned_free_fn)(void *memblock);

static bt_aligned_alloc_fn g_orig_bt_aligned_alloc = NULL;
static bt_aligned_free_fn  g_orig_bt_aligned_free  = NULL;
static SjBtAlignedSlab     g_bt_aligned_slab;

static void *sj_bt_aligned_alloc_hook(size_t size, int alignment)
{
  if (g_opt_bt_aligned_slab) {
    void *p = sj_bt_slab_alloc(&g_bt_aligned_slab, size, alignment);
    if (p)
      return p;
  }
  return g_orig_bt_aligned_alloc(size, alignment);
}

static void sj_bt_aligned_free_hook(void *memblock)
{
  if (!memblock)
    return;
  if (sj_bt_slab_free(&g_bt_aligned_slab, memblock))
    return;
  g_orig_bt_aligned_free(memblock);
}

static int install_opt_bt_aligned_slab(void)
{
  void **alloc_slot = (void **)(g_opt_pie + DST_OFF_BT_ALIGNED_ALLOC_PTR);
  void **free_slot  = (void **)(g_opt_pie + DST_OFF_BT_ALIGNED_FREE_PTR);
  void *exp_alloc   = (void *)(g_opt_pie + DST_OFF_BT_ALIGNED_ALLOC_DEF);
  void *exp_free    = (void *)(g_opt_pie + DST_OFF_BT_ALIGNED_FREE_DEF);

  if (*alloc_slot != exp_alloc || *free_slot != exp_free)
    return 0;

  sj_bt_slab_init(&g_bt_aligned_slab);
  g_orig_bt_aligned_alloc = (bt_aligned_alloc_fn)exp_alloc;
  g_orig_bt_aligned_free  = (bt_aligned_free_fn)exp_free;
  __atomic_store_n(free_slot,  (void *)sj_bt_aligned_free_hook,  __ATOMIC_RELEASE);
  __atomic_store_n(alloc_slot, (void *)sj_bt_aligned_alloc_hook, __ATOMIC_RELEASE);
  return 1;
}
#else
static int install_opt_bt_aligned_slab(void) { return 0; }
#endif

/* =========================================================================
** Opt 66B + Opt 67C: Zero-Lua-API Hot Luna Thunks (7 -> 33 C++ proxy & net_* classes)
**          Replaces luaL_checkudata + lua_objlen + lua_remove + lua_touserdata
**          with live registry-verified GCudata check + register arg shift!
** ========================================================================= */

#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_DIRECT_CFUNC)
typedef int (*luna_thunk_fn)(lua_State *L);
typedef int (*luna_method_fn)(void *this_ptr, lua_State *L);

typedef struct SjLunaThunkSlot {
  const char   *label;
  uintptr_t     thunk_rva;
  uintptr_t     cn_rva;
  luna_thunk_fn orig_fn;
  global_State *g;
  const GCstr  *cn_str;
  int           cn_ref;
  const GCtab  *cached_reg_tab;
  const Node   *cached_reg_node;
  uint32_t      cached_reg_hmask;
  uint32_t      cached_node_idx;
  const GCtab  *cached_mt;
} SjLunaThunkSlot;

static inline int sj_luna_mt_matches(lua_State *L, SjLunaThunkSlot *sl,
                                     const GCtab *mt)
{
  const TValue *reg_tv;
  const GCtab *reg_tab;
  const Node *reg_node;
  cTValue *mt_tv;
  if (!mt || !sl->cn_str) return 0;
  reg_tv = registry(L);
  if (!tvistab(reg_tv)) return 0;
  reg_tab = tabV(reg_tv);
  reg_node = noderef(reg_tab->node);
  /* Opt 70D + Opt 75D-1 (P0-2 UAF-safe): Validate reg_tab, reg_node base,
     hmask, and cached_node_idx BEFORE ever indexing reg_node[idx] or reading
     cn->key / cn->val (prevents UAF on lj_tab_resize even with equal hmask). */
  if (g_opt_luna_thunk_v2 && sl->cached_reg_node != NULL) {
    uint32_t hmask = reg_tab->hmask;
    uint32_t idx = sl->cached_node_idx;
    if (__builtin_expect(sl->cached_reg_tab == reg_tab &&
                         sl->cached_reg_node == reg_node &&
                         sl->cached_reg_hmask == hmask &&
                         idx <= hmask, 1)) {
      const Node *cn = &reg_node[idx];
      if (g_opt_opt75d_r34) {
        uint64_t exp_key = ((uint64_t)LJ_TSTR << 47) | (uint64_t)(uintptr_t)sl->cn_str;
        uint64_t exp_val = ((uint64_t)LJ_TTAB << 47) | (uint64_t)(uintptr_t)mt;
        if (__builtin_expect(sl->cached_mt == mt &&
                             cn->key.u64 == exp_key &&
                             cn->val.u64 == exp_val, 1))
          return 1;
      } else if (__builtin_expect(
              sj_luna_cached_mt_valid_r27(
                  reg_tab, sl->cached_reg_tab,
                  hmask, sl->cached_reg_hmask,
                  cn,
                  tvisstr(&cn->key) ? (const void *)strV(&cn->key) : NULL,
                  sl->cn_str,
                  tvistab(&cn->val) ? 1 : 0,
                  tvistab(&cn->val) ? (const void *)tabV(&cn->val) : NULL,
                  mt), 1)) {
        return 1;
      }
    }
  }
  if (g_opt_luna_thunk_v2) {
    const Node *n = hashstr(reg_tab, sl->cn_str);
    uint64_t ktv = ((uint64_t)LJ_TSTR << 47) | (uint64_t)(uintptr_t)sl->cn_str;
    do {
      if (n->key.u64 == ktv) {
        if (tvistab(&n->val)) {
          const GCtab *found_mt = tabV(&n->val);
          uint32_t nidx = (uint32_t)(n - reg_node);
          if (n >= reg_node && nidx <= reg_tab->hmask) {
            sl->cached_reg_tab = reg_tab;
            sl->cached_reg_node = reg_node;
            sl->cached_reg_hmask = reg_tab->hmask;
            sl->cached_node_idx = nidx;
            sl->cached_mt = found_mt;
          } else {
            sl->cached_reg_node = NULL;
          }
          return (found_mt == mt) ? 1 : 0;
        }
        return 0;
      }
    } while ((n = nextnode(n)));
    return 0;
  }
  mt_tv = sj_lj_tab_getstr_fast(reg_tab, sl->cn_str);
  return (mt_tv && tvistab(mt_tv) && tabV(mt_tv) == mt) ? 1 : 0;
}
#endif /* STARVEJIT_OPT_UNIT_TEST || STARVEJIT_HAS_DIRECT_CFUNC */

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)

#define SJ_LUNA_THUNK_BASE_COUNT 7
#define SJ_LUNA_THUNK_COUNT      33
#define SJ_LUNA_TAG_CACHE_SIZE   256u
#define SJ_LUNA_TAG_CACHE_MASK   (SJ_LUNA_TAG_CACHE_SIZE - 1u)

typedef struct SjLunaTagStrEntry {
  const GCstr *gs;
  uint32_t     lj_hash;
  uint32_t     len;
  uint32_t     klei_hash;
} SjLunaTagStrEntry;

static SjLunaTagStrEntry g_luna_tag_str_cache[SJ_LUNA_TAG_CACHE_SIZE];

static inline uint32_t sj_luna_hash_gcstr_r27(const GCstr *gs)
{
  uint32_t slot = ((uint32_t)((uintptr_t)gs >> 4) ^ gs->hash) & SJ_LUNA_TAG_CACHE_MASK;
  SjLunaTagStrEntry *e = &g_luna_tag_str_cache[slot];
  if (__builtin_expect(e->gs == gs && e->lj_hash == gs->hash && e->len == gs->len, 1))
    return e->klei_hash;
  {
    uint32_t h = sj_string_hash_fast_len(strdata(gs), (size_t)gs->len);
    e->gs = gs;
    e->lj_hash = gs->hash;
    e->len = gs->len;
    e->klei_hash = h;
    return h;
  }
}

static SjLunaThunkSlot g_luna_slots[SJ_LUNA_THUNK_COUNT] = {
  /* Opt 66B (7 hottest core proxies) */
  { "luna_entity_66b",     DST_OFF_DB_ENTITY_THUNK,       DST_OFF_DB_ENTITY_CN,       NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_sim_66b",        DST_OFF_DB_SIM_THUNK,          DST_OFF_DB_SIM_CN,          NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_physics_66b",    DST_OFF_DB_PHYSICS_THUNK,      DST_OFF_DB_PHYSICS_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_anim_66b",       DST_OFF_DB_ANIM_THUNK,         DST_OFF_DB_ANIM_CN,         NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_transform_66b",  DST_OFF_DB_TRANSFORM_THUNK,    DST_OFF_DB_TRANSFORM_CN,    NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_map_66b",        DST_OFF_DB_MAP_THUNK,          DST_OFF_DB_MAP_CN,          NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_net_66b",        DST_OFF_DB_NET_THUNK,          DST_OFF_DB_NET_CN,          NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  /* Opt 67C (+11 hot game proxies) */
  { "luna_network_67c",    DST_OFF_DB_NETWORK_THUNK,      DST_OFF_DB_NETWORK_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_sound_67c",      DST_OFF_DB_SOUND_THUNK,        DST_OFF_DB_SOUND_CN,        NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_dynshad_67c",    DST_OFF_DB_DYNSHAD_THUNK,      DST_OFF_DB_DYNSHAD_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_light_67c",      DST_OFF_DB_LIGHT_THUNK,        DST_OFF_DB_LIGHT_CN,        NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_minimap_67c",    DST_OFF_DB_MINIMAP_THUNK,      DST_OFF_DB_MINIMAP_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_follower_67c",   DST_OFF_DB_FOLLOWER_THUNK,     DST_OFF_DB_FOLLOWER_CN,     NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_pathfinder_67c", DST_OFF_DB_PATHFINDER_THUNK,   DST_OFF_DB_PATHFINDER_CN,   NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_lw_67c",         DST_OFF_DB_LW_THUNK,           DST_OFF_DB_LW_CN,           NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_gcreep_67c",     DST_OFF_DB_GCREEP_THUNK,       DST_OFF_DB_GCREEP_CN,       NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_gcreepent_67c",  DST_OFF_DB_GCREEPENT_THUNK,    DST_OFF_DB_GCREEPENT_CN,    NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_roadmgr_67c",    DST_OFF_DB_ROADMGR_THUNK,      DST_OFF_DB_ROADMGR_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  /* Opt 67C (+15 ALL net_* NetVar classes) */
  { "luna_nv_float_67c",   DST_OFF_DB_NV_FLOAT_THUNK,     DST_OFF_DB_NV_FLOAT_CN,     NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_byte_67c",    DST_OFF_DB_NV_BYTE_THUNK,      DST_OFF_DB_NV_BYTE_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_short_67c",   DST_OFF_DB_NV_SHORT_THUNK,     DST_OFF_DB_NV_SHORT_CN,     NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_ushort_67c",  DST_OFF_DB_NV_USHORT_THUNK,    DST_OFF_DB_NV_USHORT_CN,    NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_int_67c",     DST_OFF_DB_NV_INT_THUNK,       DST_OFF_DB_NV_INT_CN,       NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_uint_67c",    DST_OFF_DB_NV_UINT_THUNK,      DST_OFF_DB_NV_UINT_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_bool_67c",    DST_OFF_DB_NV_BOOL_THUNK,      DST_OFF_DB_NV_BOOL_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_hash_67c",    DST_OFF_DB_NV_HASH_THUNK,      DST_OFF_DB_NV_HASH_CN,      NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_str_67c",     DST_OFF_DB_NV_STRING_THUNK,    DST_OFF_DB_NV_STRING_CN,    NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_ent_67c",     DST_OFF_DB_NV_ENTITY_THUNK,    DST_OFF_DB_NV_ENTITY_CN,    NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_barr_67c",    DST_OFF_DB_NV_BYTEARR_THUNK,   DST_OFF_DB_NV_BYTEARR_CN,   NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_tbyte_67c",   DST_OFF_DB_NV_TINYBYTE_THUNK,  DST_OFF_DB_NV_TINYBYTE_CN,  NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_sbyte_67c",   DST_OFF_DB_NV_SMBYTE_THUNK,    DST_OFF_DB_NV_SMBYTE_CN,    NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_sbarr_67c",   DST_OFF_DB_NV_SMBYTEARR_THUNK, DST_OFF_DB_NV_SMBYTEARR_CN, NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL },
  { "luna_nv_usarr_67c",   DST_OFF_DB_NV_USHORTARR_THUNK, DST_OFF_DB_NV_USHORTARR_CN, NULL, NULL, NULL, LUA_NOREF, NULL, NULL, 0u, 0u, NULL }
};

static inline int sj_luna_pin_cn_str(lua_State *L, SjLunaThunkSlot *sl)
{
  const char *cn = *(const char *const *)(g_opt_pie + sl->cn_rva);
  if (!cn) return 0;
  lua_pushstring(L, cn);
  sl->cn_str = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
  sl->cn_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  sl->g = G(L);
  sl->cached_reg_tab = NULL;
  sl->cached_reg_node = NULL;
  sl->cached_reg_hmask = 0u;
  sl->cached_node_idx = 0u;
  sl->cached_mt = NULL;
  return (sl->cn_str != NULL);
}

/* Opt 71A-Part2: Pinned "entity" GCstr for zero-stack-shift net_entity:set(inst). */
static global_State *g_nv_ent_key_g = NULL;
static GCstr        *g_nv_ent_key_str = NULL;
static int           g_nv_ent_key_ref = LUA_NOREF;

/* Opt 75D-1: Pinned "Network" GCstr for zero-stack-shift Network:SetClassifiedTarget. */
static global_State *g_net_key_g_r34 = NULL;
static GCstr        *g_net_key_str_r34 = NULL;
static int           g_net_key_ref_r34 = LUA_NOREF;

static inline GCstr *sj_net_get_network_key_str_r34(lua_State *L)
{
  if (__builtin_expect(g_net_key_g_r34 == G(L) && g_net_key_str_r34 != NULL, 1))
    return g_net_key_str_r34;
  g_net_key_g_r34 = G(L);
  g_net_key_str_r34 = NULL;
  g_net_key_ref_r34 = LUA_NOREF;
  lua_pushliteral(L, "Network");
  if (tvisstr(L->top - 1)) {
    g_net_key_str_r34 = strV(L->top - 1);
    g_net_key_ref_r34 = luaL_ref(L, LUA_REGISTRYINDEX);
  } else {
    lua_pop(L, 1);
  }
  return g_net_key_str_r34;
}

static inline GCstr *sj_nv_get_entity_key_str(lua_State *L)
{
  if (__builtin_expect(g_nv_ent_key_g == G(L) && g_nv_ent_key_str != NULL, 1))
    return g_nv_ent_key_str;
  g_nv_ent_key_g = G(L);
  g_nv_ent_key_str = NULL;
  g_nv_ent_key_ref = LUA_NOREF;
  lua_pushliteral(L, "entity");
  if (tvisstr(L->top - 1)) {
    g_nv_ent_key_str = strV(L->top - 1);
    g_nv_ent_key_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  } else {
    lua_pop(L, 1);
  }
  return g_nv_ent_key_str;
}

static int sj_sim_spawn_prefab_luna_r29(void *sim_proxy, lua_State *L);

static int sj_luna_thunk_dispatch(lua_State *L, int idx)
{
  SjLunaThunkSlot *sl = &g_luna_slots[idx];
  TValue *base, *top;
  GCudata *ud;
  const uint8_t *raw;
  void *proxy;
  GCfunc *cf;
  const TValue *uv0;
  const uint8_t *reg;
  uintptr_t fn_addr = 0;
  void *this_ptr = NULL;

  if (!g_opt_luna_thunk_fast || !L)
    return sl->orig_fn(L);
  if (idx >= SJ_LUNA_THUNK_BASE_COUNT && !g_opt_luna_thunk_r24)
    return sl->orig_fn(L);

  if (__builtin_expect(sl->g != G(L) || !sl->cn_str, 0)) {
    (void)sj_luna_pin_cn_str(L, sl);
    return sl->orig_fn(L);
  }

  base = L->base;
  top  = L->top;
  if (base >= top || !tvisudata(base))
    return sl->orig_fn(L);

  ud = udataV(base);
  if (ud->len < 24u)
    return sl->orig_fn(L);

  raw = (const uint8_t *)uddata(ud);
  if (*(const void *const *)(raw + 8) != (const void *)(g_opt_pie + sl->cn_rva))
    return sl->orig_fn(L);

  proxy = *(void *const *)raw;
  if (!proxy)
    return sl->orig_fn(L);

  if (!sj_luna_mt_matches(L, sl, tabref(ud->metatable)))
    return sl->orig_fn(L);

  cf = curr_func(L);
  if (!iscfunc(cf) || cf->c.nupvalues < 1u)
    return sl->orig_fn(L);
  uv0 = &cf->c.upvalue[0];
  if (!tvislightud(uv0))
    return sl->orig_fn(L);

  reg = (const uint8_t *)lightudV(G(L), uv0);
  if (!reg)
    return sl->orig_fn(L);

  /* Opt 70D: Zero-stack-shift inline fast paths for hottest Entity methods
     (IsValid, HasTag, HasAnyTag, HasAllTags, Retire) before shifting L->base..L->top. */
  if (idx == 0 && g_opt_luna_thunk_v2) {
    uintptr_t reg_off = (uintptr_t)reg - g_opt_pie;
    if (reg_off == DST_OFF_DB_ENTITY_ISVALID) {
      uint8_t *ent;
      SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
      /* Match cEntityProxy::IsValid (0x1af2d7): must also check mRetired (ent[0x1f4] == 0). */
      setboolV(base, (ent != NULL && ent[0x1f4] == 0u) ? 1 : 0);
      L->top = base + 1;
      return 1;
    } else if (reg_off == DST_OFF_DB_ENTITY_HASTAG &&
               top == base + 2 && tvisstr(&base[1])) {
      uint8_t *ent;
      int has = 0;
      SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
      if (ent) {
        uint32_t n = *(const uint32_t *)(ent + 0x160);
        if (n > 0u) {
          const uint32_t *tags = *(const uint32_t *const *)(ent + 0x150);
          uint32_t h = sj_luna_hash_gcstr_r27(strV(&base[1]));
          has = sj_tagset_contains_u32(tags, n, h);
        }
      }
      setboolV(base, has);
      L->top = base + 1;
      return 1;
    } else if (reg_off == DST_OFF_DB_ENT_HASANYTAG ||
               reg_off == DST_OFF_DB_ENT_HASALLTAGS) {
      int is_all = (reg_off == DST_OFF_DB_ENT_HASALLTAGS);
      int nargs = (int)(top - base) - 1;
      if (nargs >= 1) {
        uint8_t *ent;
        SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
        if (!ent) {
          setboolV(base, 0);
          L->top = base + 1;
          return 1;
        }
        {
          uint32_t n = *(const uint32_t *)(ent + 0x160);
          const uint32_t *tags = (n > 0u) ? *(const uint32_t *const *)(ent + 0x150) : NULL;
          if (nargs == 1 && tvistab(&base[1])) {
            const GCtab *t = tabV(&base[1]);
#if defined(STARVEJIT) && LJ_GC64
            if (tabref(t->metatable) == NULL && t->hmask == 0u && !sj_tab_is_shaped(t)) {
#else
            if (tabref(t->metatable) == NULL && t->hmask == 0u) {
#endif
              uint32_t asz = t->asize;
              uint32_t ti;
              int ok_tbl = 1;
              int res = is_all ? 1 : 0;
              for (ti = 1u; ti < asz; ti++) {
                cTValue *v = arrayslot(t, ti);
                if (tvisnil(v)) break;
                if (!tvisstr(v)) { ok_tbl = 0; break; }
                {
                  int hit = (n > 0u && sj_tagset_contains_u32(tags, n, sj_luna_hash_gcstr_r27(strV(v))));
                  if (!is_all && hit) { res = 1; break; }
                  if (is_all && !hit) { res = 0; break; }
                }
              }
              if (ok_tbl) {
                setboolV(base, res);
                L->top = base + 1;
                return 1;
              }
            }
          } else {
            int k, ok_args = 1;
            int res = is_all ? 1 : 0;
            for (k = 1; k <= nargs; k++) {
              if (tvisnil(&base[k]) || !tvisstr(&base[k])) {
                ok_args = 0;
                break;
              }
              {
                int hit = (n > 0u && sj_tagset_contains_u32(tags, n, sj_luna_hash_gcstr_r27(strV(&base[k]))));
                if (!is_all && hit) { res = 1; break; }
                if (is_all && !hit) { res = 0; break; }
              }
            }
            if (ok_args) {
              setboolV(base, res);
              L->top = base + 1;
              return 1;
            }
          }
        }
      }
    } else if (reg_off == DST_OFF_DB_ENTITY_RETIRE && top >= base + 1) {
      typedef void (*ent_retire_fn)(void *ent);
      return sj_luna_ent_retire_impl_linux(
          L, proxy, (ent_retire_fn)(g_opt_pie + DST_OFF_DB_ENTITY_RETIRE_FN));
    } else if (g_opt_opt75d_r34 && top == base + 1 &&
               (reg_off == DST_OFF_DB_ENTITY_GETPARENT ||
                reg_off == DST_OFF_DB_ENTITY_GETPLATFORM) &&
               sj_fe_ensure_ents_ref(L) &&
               tabref(g_fe_ents_tab->metatable) == NULL) {
      /* Opt 75D-1: Zero-stack-shift Entity:GetParent / GetPlatform via cached Ents. */
      uint8_t *ent;
      const uint8_t *rel;
      SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
      if (!ent) {
        L->top = base;
        return 0;
      }
      rel = *(const uint8_t *const *)(ent + ((reg_off == DST_OFF_DB_ENTITY_GETPARENT) ? 0x88u : 0xa8u));
      if (!rel) {
        setnilV(base);
      } else {
        uint32_t guid = *(const uint32_t *)(rel + 0x08);
        cTValue *tv = sj_lj_tab_getu32_fast(g_fe_ents_tab, guid);
        if (tv && !tvisnil(tv))
          base[0].u64 = tv->u64;
        else
          setnilV(base);
      }
      L->top = base + 1;
      return 1;
    }
  } else if (idx == 1) {
    uintptr_t reg_off = (uintptr_t)reg - g_opt_pie;
    if (g_opt_spawnprefab_r29 && reg_off == DST_OFF_DB_SIM_SPAWNPREFAB) {
      /* Opt 72C: Zero-stack-shift SimProxy:SpawnPrefab fast path directly in
         Luna thunk (eliminates lua_remove 5-slot shift + 12 C-API calls/spawn). */
      int rc_sp = sj_sim_spawn_prefab_luna_r29(proxy, L);
      if (rc_sp >= 0)
        return rc_sp;
    } else if (g_opt_findents_v5_r31 && g_opt_find_ent_v2 &&
               reg_off == DST_OFF_DB_SIM_FINDENT) {
      /* Opt 74D-1: Zero-stack-shift SimProxy:FindEntities directly in Luna thunk. */
      int rc_fe = sj_sim_proxy_find_entities_impl(proxy, L, 1);
      if (rc_fe >= 0)
        return rc_fe;
    }
  } else if (idx == 2) {
    uintptr_t reg_off = (uintptr_t)reg - g_opt_pie;
    if (g_opt_findents_v5_r31 && g_opt_phys_setmask_fast &&
        reg_off == DST_OFF_DB_PHYSICS_SETCMASK) {
      /* Opt 74D-1: Zero-stack-shift Physics:SetCollisionMask directly in Luna thunk. */
      uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
      if (comp) {
        typedef void (*phys_setmask_c_fn)(void *comp, int16_t mask);
        uint32_t mask = 0u;
        const TValue *p;
        int all_num = 1;
        for (p = base + 1; p < top; p++) {
          if (!tvisnumber(p)) {
            all_num = 0;
            break;
          }
          mask |= (uint32_t)(int64_t)numberVnum(p);
        }
        if (all_num) {
          ((phys_setmask_c_fn)(g_opt_pie + DST_OFF_PHYS_SETMASK_FN))(comp, (int16_t)mask);
          L->top = base;
          return 0;
        }
      }
    } else if (g_opt_opt75d_r34 && reg_off == DST_OFF_DB_PHYS_SETLOCALCMASK &&
               top >= base + 2 && tvisnumber(&base[1])) {
      uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
      if (comp) {
        typedef void (*phys_setlocal_fn)(void *comp, int16_t mask);
        int16_t mask = (int16_t)(int64_t)numberVnum(&base[1]);
        ((phys_setlocal_fn)(g_opt_pie + DST_OFF_DB_PHYS_SETLOCALCMASK_FN))(comp, mask);
        L->top = base;
        return 0;
      }
    } else if (g_opt_opt75d_r34 && reg_off == DST_OFF_DB_PHYS_CLRLOCALCMASK) {
      uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
      if (comp) {
        typedef void (*phys_setlocal_fn)(void *comp, int16_t mask);
        ((phys_setlocal_fn)(g_opt_pie + DST_OFF_DB_PHYS_SETLOCALCMASK_FN))(comp, -1);
        L->top = base;
        return 0;
      }
    }
  } else if (idx == 3 && g_opt_opt75d_r34) {
    /* Opt 75D-1: Zero-stack-shift AnimState:SetAddColour / SetMultColour /
       OverrideMultColour with Opt 58 bitwise-exact RGBA dedup! */
    uintptr_t reg_off = (uintptr_t)reg - g_opt_pie;
    if (reg_off == DST_OFF_DB_ANIM_SETADDCOLOUR ||
        reg_off == DST_OFF_DB_ANIM_SETMULTCOLOUR) {
      if (top >= base + 5 &&
          tvisnumber(&base[1]) && tvisnumber(&base[2]) &&
          tvisnumber(&base[3]) && tvisnumber(&base[4])) {
        uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
        if (comp) {
          typedef void (*anim_col_fn)(void *comp, const uint32_t *rgba);
          uint32_t rgba = sj_anim_pack_rgba(numberVnum(&base[1]), numberVnum(&base[2]),
                                            numberVnum(&base[3]), numberVnum(&base[4]));
          if (reg_off == DST_OFF_DB_ANIM_SETADDCOLOUR) {
            if (!g_opt_anim_rgba_dedup || *(const uint32_t *)(comp + 0xac) != rgba)
              ((anim_col_fn)(g_opt_pie + DST_OFF_ANIM_SETADDCOL_FN))(comp, &rgba);
          } else {
            if (!g_opt_anim_rgba_dedup || *(const uint32_t *)(comp + 0xb0) != rgba)
              ((anim_col_fn)(g_opt_pie + DST_OFF_ANIM_SETMULTCOL_FN))(comp, &rgba);
          }
          L->top = base;
          return 0;
        }
      }
    } else if (reg_off == DST_OFF_DB_ANIM_OVRMULTCOLOUR) {
      uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
      if (comp) {
        typedef void (*anim_col_fn)(void *comp, const uint32_t *rgba);
        if (top == base + 1 || tvisnil(&base[1])) {
          if ((comp[0xe0] & 2u) != 0u)
            ((anim_col_fn)(g_opt_pie + DST_OFF_DB_ANIM_OVRMULTCOLOUR_FN))(comp, NULL);
          L->top = base;
          return 0;
        } else if (top >= base + 5 &&
                   tvisnumber(&base[1]) && tvisnumber(&base[2]) &&
                   tvisnumber(&base[3]) && tvisnumber(&base[4])) {
          uint32_t rgba = sj_anim_pack_rgba(numberVnum(&base[1]), numberVnum(&base[2]),
                                            numberVnum(&base[3]), numberVnum(&base[4]));
          if (!g_opt_anim_rgba_dedup || (comp[0xe0] & 2u) == 0u ||
              *(const uint32_t *)(comp + 0xc0) != rgba)
            ((anim_col_fn)(g_opt_pie + DST_OFF_DB_ANIM_OVRMULTCOLOUR_FN))(comp, &rgba);
          L->top = base;
          return 0;
        }
      }
    }
  } else if (idx == 7 && g_opt_opt75d_r34 &&
             (uintptr_t)reg - g_opt_pie == DST_OFF_DB_NET_SETCLASSTARGET) {
    /* Opt 75D-1: Zero-stack-shift Network:SetClassifiedTarget(inst|nil). */
    const uint8_t *nm = *(const uint8_t *const *)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
    if (!nm || nm[0x2d1] == 0u) {
      L->top = base;
      return 0;
    }
    {
      uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
      if (comp) {
        typedef void (*net_setct_fn)(void *comp, const void *addr);
        typedef uint8_t (*sysaddr_ne_fn)(const void *a, const void *b);
        typedef const void *(*nm_local_addr_fn)(void *nm_ptr);
        const void *unassigned = (const void *)(g_opt_pie + DST_OFF_DB_NET_UNASSIGNED_ADDR);
        if (top == base + 1 || tvisnil(&base[1])) {
          ((net_setct_fn)(g_opt_pie + DST_OFF_DB_NET_SETCLASSTARGET_FN))(comp, unassigned);
          L->top = base;
          return 0;
        } else if (tvistab(&base[1])) {
          GCstr *nkey = sj_net_get_network_key_str_r34(L);
          if (nkey) {
            cTValue *ntv = sj_lj_tab_getstr_fast(tabV(&base[1]), nkey);
            if (ntv && tvisudata(ntv)) {
              GCudata *nud = udataV(ntv);
              if (nud->len >= 24u) {
                const uint8_t *nraw = (const uint8_t *)uddata(nud);
                if (*(const void *const *)(nraw + 8) ==
                        (const void *)(g_opt_pie + DST_OFF_DB_NETWORK_CN) &&
                    *(void *const *)nraw != NULL &&
                    sj_luna_mt_matches(L, &g_luna_slots[7], tabref(nud->metatable))) {
                  uint8_t *tcomp = sj_resolve_comp_proxy(*(uint8_t *const *)nraw);
                  if (tcomp) {
                    const void *addr;
                    if (((sysaddr_ne_fn)(g_opt_pie + DST_OFF_SYSADDR_NE))(tcomp + 0x1c8, unassigned))
                      addr = tcomp + 0x1c8;
                    else
                      addr = ((nm_local_addr_fn)(g_opt_pie + DST_OFF_DB_NET_GET_LOCAL_ADDR_FN))((void *)nm);
                    ((net_setct_fn)(g_opt_pie + DST_OFF_DB_NET_SETCLASSTARGET_FN))(comp, addr);
                    L->top = base;
                    return 0;
                  }
                }
              }
            }
          }
        }
      }
    }
  } else if (idx == 27 && g_opt_misc_r28 && g_direct_bridge_r28_ok) {
    /* Opt 71F-2 + Opt 71A-Part2: Zero-stack-shift net_entity:value() / set(inst|nil)
       / set_local(inst|nil) fast paths! */
    uintptr_t reg_off = (uintptr_t)reg - g_opt_pie;
    if (reg_off == DST_OFF_DB_NV_ENTITY_VALUE && top == base + 1 &&
        *(const uintptr_t *)proxy == g_opt_pie + DST_OFF_NV_VTBL_ENTITY) {
      uint64_t nid = *(const uint64_t *)((const uint8_t *)proxy + 0x38);
      if (nid == UINT64_MAX) {
        setnilV(base);
        L->top = base + 1;
        return 1;
      }
      if (sj_fe_ensure_ents_ref(L) &&
          tabref(g_fe_ents_tab->metatable) == NULL) {
        typedef void *(*nm_get_ent_fn)(void *nm, uint64_t netid);
        void *nm = *(void *const *)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
        uint8_t *ent = nm
            ? (uint8_t *)((nm_get_ent_fn)(g_opt_pie + DST_OFF_NM_GET_ENT_BY_NETID_FN))(nm, nid)
            : NULL;
        if (!ent) {
          setnilV(base);
        } else {
          uint32_t guid = *(const uint32_t *)(ent + 0x08);
          cTValue *tv = sj_lj_tab_getu32_fast(g_fe_ents_tab, guid);
          if (tv && !tvisnil(tv))
            base[0].u64 = tv->u64;
          else
            setnilV(base);
        }
        L->top = base + 1;
        return 1;
      }
    } else if (g_opt_r28_71a && g_opt_netvar_on &&
               (reg_off == DST_OFF_DB_NV_ENTITY_SET ||
                reg_off == DST_OFF_DB_NV_ENTITY_SETLOCAL) &&
               *(const uintptr_t *)proxy == g_opt_pie + DST_OFF_NV_VTBL_ENTITY) {
      uint8_t *n = (uint8_t *)proxy;
      uint64_t nid = UINT64_MAX;
      int resolved = 0;
      if (top == base + 1 || tvisnil(&base[1])) {
        nid = UINT64_MAX;
        resolved = 1;
      } else if (tvistab(&base[1])) {
        GCtab *inst_t = tabV(&base[1]);
        GCstr *ekey = sj_nv_get_entity_key_str(L);
        if (ekey) {
          cTValue *etv = sj_lj_tab_getstr_fast(inst_t, ekey);
          if (etv && tvisudata(etv)) {
            GCudata *eud = udataV(etv);
            if (eud->len >= 24u) {
              const uint8_t *eraw = (const uint8_t *)uddata(eud);
              if (*(const void *const *)(eraw + 8) == (const void *)(g_opt_pie + DST_OFF_DB_ENTITY_CN)) {
                void *eproxy = *(void *const *)eraw;
                if (eproxy) {
                  uint8_t *ent;
                  SJ_RESOLVE_ENTITY_PROXY(eproxy, ent);
                  nid = sj_nv_entity_extract_netid_r28(ent);
                  resolved = 1;
                }
              }
            }
          }
        }
      }
      if (resolved) {
        if (reg_off == DST_OFF_DB_NV_ENTITY_SET) {
          if (*(const uint64_t *)(n + 0x38) != nid) {
            *(uint64_t *)(n + 0x38) = nid;
            sj_nv_mark_dirty_and_queue(n);
          } else if (n[0x08] & 0x04u) {
            sj_nv_mark_dirty_and_queue(n);
          }
        } else {
          *(uint64_t *)(n + 0x38) = nid;
          sj_nv_mark_set_local(n);
        }
        L->top = base;
        return 0;
      }
    }
  }

  if (!sj_luna_resolve_mfunc(*(const uintptr_t *)(reg + 8),
                             *(const intptr_t *)(reg + 16),
                             proxy, &fn_addr, &this_ptr))
    return sl->orig_fn(L);

  /* Replace lua_remove(L, 1): shift stack slots down by 1 in-place. */
  {
    TValue *p = base;
    TValue *end = top - 1;
    while (p < end) {
      *p = *(p + 1);
      p++;
    }
    L->top = end;
  }
  return ((luna_method_fn)fn_addr)(this_ptr, L);
}

#define SJ_DEF_LUNA_THUNK(N) \
  static int sj_luna_thunk_##N(lua_State *L) { return sj_luna_thunk_dispatch(L, N); }
SJ_DEF_LUNA_THUNK(0)  SJ_DEF_LUNA_THUNK(1)  SJ_DEF_LUNA_THUNK(2)  SJ_DEF_LUNA_THUNK(3)
SJ_DEF_LUNA_THUNK(4)  SJ_DEF_LUNA_THUNK(5)  SJ_DEF_LUNA_THUNK(6)  SJ_DEF_LUNA_THUNK(7)
SJ_DEF_LUNA_THUNK(8)  SJ_DEF_LUNA_THUNK(9)  SJ_DEF_LUNA_THUNK(10) SJ_DEF_LUNA_THUNK(11)
SJ_DEF_LUNA_THUNK(12) SJ_DEF_LUNA_THUNK(13) SJ_DEF_LUNA_THUNK(14) SJ_DEF_LUNA_THUNK(15)
SJ_DEF_LUNA_THUNK(16) SJ_DEF_LUNA_THUNK(17) SJ_DEF_LUNA_THUNK(18) SJ_DEF_LUNA_THUNK(19)
SJ_DEF_LUNA_THUNK(20) SJ_DEF_LUNA_THUNK(21) SJ_DEF_LUNA_THUNK(22) SJ_DEF_LUNA_THUNK(23)
SJ_DEF_LUNA_THUNK(24) SJ_DEF_LUNA_THUNK(25) SJ_DEF_LUNA_THUNK(26) SJ_DEF_LUNA_THUNK(27)
SJ_DEF_LUNA_THUNK(28) SJ_DEF_LUNA_THUNK(29) SJ_DEF_LUNA_THUNK(30) SJ_DEF_LUNA_THUNK(31)
SJ_DEF_LUNA_THUNK(32)
#undef SJ_DEF_LUNA_THUNK

static int install_opt_luna_thunk_fast(void)
{
  /* All 33 Luna thunks share identical prologue:
     endbr64; push rbp (1B); mov $1, %esi (5B) -> 6B stolen after endbr64 */
  static const uint8_t p_luna[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x55,0xbe,0x01,0x00,0x00,0x00, 0x48,0x89,0xfd,0x53,0x48,0x83
  };
  static luna_thunk_fn const k_hooks[SJ_LUNA_THUNK_COUNT] = {
    sj_luna_thunk_0,  sj_luna_thunk_1,  sj_luna_thunk_2,  sj_luna_thunk_3,
    sj_luna_thunk_4,  sj_luna_thunk_5,  sj_luna_thunk_6,  sj_luna_thunk_7,
    sj_luna_thunk_8,  sj_luna_thunk_9,  sj_luna_thunk_10, sj_luna_thunk_11,
    sj_luna_thunk_12, sj_luna_thunk_13, sj_luna_thunk_14, sj_luna_thunk_15,
    sj_luna_thunk_16, sj_luna_thunk_17, sj_luna_thunk_18, sj_luna_thunk_19,
    sj_luna_thunk_20, sj_luna_thunk_21, sj_luna_thunk_22, sj_luna_thunk_23,
    sj_luna_thunk_24, sj_luna_thunk_25, sj_luna_thunk_26, sj_luna_thunk_27,
    sj_luna_thunk_28, sj_luna_thunk_29, sj_luna_thunk_30, sj_luna_thunk_31,
    sj_luna_thunk_32
  };
  int i, count = 0;
  int limit = g_opt_luna_thunk_r24 ? SJ_LUNA_THUNK_COUNT : SJ_LUNA_THUNK_BASE_COUNT;

  for (i = 0; i < limit; i++) {
    void *orig = NULL;
    if (opt_install_callorig(g_luna_slots[i].thunk_rva, p_luna, 6,
                             (void *)k_hooks[i], &orig, g_luna_slots[i].label)) {
      g_luna_slots[i].orig_fn = (luna_thunk_fn)orig;
      count++;
    }
  }
  return count;
}

/* =========================================================================
** Opt 66C-1: Zero-Lua-API EntityProxy::SetParent (0x1b0380)
** ========================================================================= */

typedef int (*ent_setparent_lua_fn)(void *proxy, lua_State *L);
static ent_setparent_lua_fn g_orig_ent_setparent = NULL;

static inline uint8_t *sj_resolve_entity_proxy_gen(uint8_t *p)
{
  uint8_t *ent = *(uint8_t **)(p + 0x00);
  const uint8_t *sim = *(const uint8_t *const *)(p + 0x08);
  if (sim && *(const uint32_t *)(sim + 0xa8) > *(const uint32_t *)(p + 0x14)) {
    uint32_t cur_gen = *(const uint32_t *)(sim + 0xa8);
    if (!ent || *(const uint32_t *)(ent + 0x08) != *(const uint32_t *)(p + 0x10)) {
      *(void **)(p + 0x00) = NULL;
      *(uint32_t *)(p + 0x14) = cur_gen;
      return NULL;
    }
    *(uint32_t *)(p + 0x14) = cur_gen;
  }
  return ent;
}

static int sj_ent_setparent_hook(void *proxy, lua_State *L)
{
  typedef void (*ent_setparent_c_fn)(void *child, void *parent, uint8_t arg2);
  uint8_t *child;
  const TValue *base;
  int top;
  SjLunaThunkSlot *ent_sl = &g_luna_slots[0];

  if (!g_opt_ent_spawn_r23 || !proxy || !L)
    return g_orig_ent_setparent(proxy, L);

  child = sj_resolve_entity_proxy_gen((uint8_t *)proxy);
  if (!child)
    return 0; /* Dead child entity -> stock returns 0 immediately (0x1b03d0). */

  base = L->base;
  top = (int)(L->top - base);
  if (top == 0 || tvisnil(&base[0])) {
    ((ent_setparent_c_fn)(g_opt_pie + DST_OFF_ENT_SETPARENT_FN))(child, NULL, 0u);
    return 0;
  }

  if (ent_sl->g != G(L) || !ent_sl->cn_str) {
    (void)sj_luna_pin_cn_str(L, ent_sl);
    return g_orig_ent_setparent(proxy, L);
  }

  if (tvisudata(&base[0])) {
    GCudata *ud = udataV(&base[0]);
    if (ud->len >= 24u) {
      const uint8_t *raw = (const uint8_t *)uddata(ud);
      uint8_t *pproxy = *(uint8_t *const *)raw;
      if (pproxy &&
          *(const void *const *)(raw + 8) == (const void *)(g_opt_pie + DST_OFF_DB_ENTITY_CN) &&
          sj_luna_mt_matches(L, ent_sl, tabref(ud->metatable))) {
        uint8_t *parent = sj_resolve_entity_proxy_gen(pproxy);
        if (!parent)
          return 0; /* Dead parent -> stock returns 0 (0x1b04d3). */
        uint8_t flag = (top >= 2 && !tvisfalse(&base[1])) ? 1u : 0u;
        ((ent_setparent_c_fn)(g_opt_pie + DST_OFF_ENT_SETPARENT_FN))(child, parent, flag);
        return 0;
      }
    }
  }
  return g_orig_ent_setparent(proxy, L);
}

static int install_opt_ent_setparent_fast(void)
{
  /* 0x1b0380: endbr64; push r13 (2B); push r12 (2B); push rbp (1B); mov rbp, rsi (3B) -> 8B stolen */
  static const uint8_t p_sp[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55,0x48,0x89,0xf5, 0x53,0x48,0x89,0xfb
  };
  void *o_sp = NULL;
  if (opt_install_callorig(DST_OFF_ENT_SETPARENT_M, p_sp, 8,
                           (void *)sj_ent_setparent_hook, &o_sp,
                           "ent_setparent_66c")) {
    g_orig_ent_setparent = (ent_setparent_lua_fn)o_sp;
    return 1;
  }
  return 0;
}
#else
static int install_opt_luna_thunk_fast(void) { return 0; }
static int install_opt_ent_setparent_fast(void) { return 0; }
#endif

/* =========================================================================
** Opt 20A + Opt 46A: C-Level OnPhysicsWake Fast-Skip (0x1295c8) &
**                    Per-Flush Batch Cache + Component-MT Cache
** ========================================================================= */

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_PW_MT_CACHE_SIZE 256u

typedef struct SjPwMtSlot {
  const void *mt;
  uint32_t epoch;
  uint8_t status; /* 0 = empty, 1 = SAFE, 2 = UNSAFE, 3 = PROP (Class(props)) */
  uint8_t pad[3];
} SjPwMtSlot;

typedef struct SjPwMtCache {
  uint32_t epoch;
  SjPwMtSlot slots[SJ_PW_MT_CACHE_SIZE];
} SjPwMtCache;
#endif

static SjPwMtCache g_pw_mt_cache = { 1u, { { NULL, 0u, 0u, { 0, 0, 0 } } } };

SJ_OPT_API void sj_pw_mt_cache_invalidate(SjPwMtCache *c)
{
  if (!c) return;
  c->epoch++;
  if (c->epoch == 0u) {
    memset(c->slots, 0, sizeof(c->slots));
    c->epoch = 1u;
  }
}

SJ_OPT_API uint8_t sj_pw_mt_cache_lookup(const SjPwMtCache *c, const void *mt)
{
  uintptr_t h;
  const SjPwMtSlot *sl;
  if (!c || !mt) return 0u;
  h = (uintptr_t)mt;
  h = (h >> 4) ^ (h >> 12);
  sl = &c->slots[h & (SJ_PW_MT_CACHE_SIZE - 1u)];
  if (sl->epoch == c->epoch && sl->mt == mt)
    return sl->status;
  return 0u;
}

SJ_OPT_API void sj_pw_mt_cache_store(SjPwMtCache *c, const void *mt, uint8_t status)
{
  uintptr_t h;
  SjPwMtSlot *sl;
  if (!c || !mt) return;
  if (c->epoch == 0u) c->epoch = 1u;
  h = (uintptr_t)mt;
  h = (h >> 4) ^ (h >> 12);
  sl = &c->slots[h & (SJ_PW_MT_CACHE_SIZE - 1u)];
  sl->mt = mt;
  sl->epoch = c->epoch;
  sl->status = status;
}

#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
/* Opt 51A + Opt 54A + A-01: 256-slot direct-mapped MT caches for zero-stack GCtab*
   component checks with O(1) epoch invalidation (zero memset on Lua callbacks!). */
static const void *g_pw_r12_mt_ptrs[SJ_PW_MT_CACHE_SIZE];
static uint8_t     g_pw_r12_mt_states[SJ_PW_MT_CACHE_SIZE];
static const void *g_ew_r12_mt_ptrs[SJ_PW_MT_CACHE_SIZE];
static uint8_t     g_ew_r12_mt_states[SJ_PW_MT_CACHE_SIZE];
static uint32_t    g_ew_r12_mt_gen[SJ_PW_MT_CACHE_SIZE];
static uint32_t    g_ew_r12_mt_epoch = 1u;
static const void *g_es_r12_mt_ptrs[SJ_PW_MT_CACHE_SIZE];
static uint8_t     g_es_r12_mt_states[SJ_PW_MT_CACHE_SIZE];
static uint32_t    g_es_r12_mt_gen[SJ_PW_MT_CACHE_SIZE];
static uint32_t    g_es_r12_mt_epoch = 1u;
/* Lazy epoch token for vm/src/lj_api.c starvejit_check_components_no_field
   fallback callers (which take raw mt_ptrs/mt_states without mt_gen). */
static uint32_t    g_r12_api_mt_epoch = 1u;
static uint32_t    g_pw_r12_api_last_epoch = 0u;
static uint32_t    g_ew_r12_api_last_epoch = 0u;
static uint32_t    g_es_r12_api_last_epoch = 0u;

/* 2A-10: Shared lazy epoch sync helper used by both production and unit tests. */
static inline void sj_r12_api_mt_sync_epoch(uint8_t *mt_states, size_t n_states,
                                            uint32_t *last_epoch)
{
  if (*last_epoch != g_r12_api_mt_epoch) {
    memset(mt_states, 0, n_states);
    *last_epoch = g_r12_api_mt_epoch;
  }
}
#endif

#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
static int g_es_verified_ok = 0; /* 0=unverified, 1=stock ok, -1=custom */
static int g_ew_verified_ok = 0; /* Opt 71B: separate wake verifier flag */
#endif

static void sj_pw_mt_cache_invalidate_global(void)
{
  sj_pw_mt_cache_invalidate(&g_pw_mt_cache);
#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
  sj_ro_mt_epoch_bump(&g_ew_r12_mt_epoch, g_ew_r12_mt_gen, SJ_PW_MT_CACHE_SIZE);
  sj_ro_mt_epoch_bump(&g_es_r12_mt_epoch, g_es_r12_mt_gen, SJ_PW_MT_CACHE_SIZE);
  if (++g_r12_api_mt_epoch == 0u) {
    g_r12_api_mt_epoch = 1u;
    g_pw_r12_api_last_epoch = 0u;
    g_ew_r12_api_last_epoch = 0u;
    g_es_r12_api_last_epoch = 0u;
  }
#endif
#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_DIRECT_CFUNC)
  sj_ro_mt_epoch_bump(&g_ps_ro_mt_epoch, g_ps_ro_mt_gen, SJ_PS_RO_MT_CACHE_SIZE);
  sj_ro_mt_epoch_bump(&g_pw_ro_batch_mt_epoch, g_pw_ro_batch_mt_gen, SJ_PS_RO_MT_CACHE_SIZE);
#endif
}

static void sj_flush_batch_invalidate_lua(void)
{
  /* Opt 71B: Lua execution inside flush may move/spawn/disconnect players! */
  g_flush_client_snap.valid = 0;
#if defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES) && defined(STARVEJIT_HAS_R12_TABLE_HELPERS)
  /* 2A-05: Clear EntityScript/global verification caches on cold Lua execution so
     mod monkey-patches to EntityScript.PushEvent / OnEntityWake / OnEntitySleep
     are observed immediately on the next check (zero cost on skipped entities). */
  g_es_verified_ok = 0;
  g_ew_verified_ok = 0;
#endif
  if (g_opt_empu_v2) {
    /* Opt 51A + A-01/A-02 + 2A-05: Clear ew_verified/es_verified (re-verifies full
       EntityScript method pointers on next check), mark pw_recheck, clear ents_verified,
       and invalidate all component MT caches in O(1) via epoch bumps (zero memset!). */
    if (g_flush_wake_batch) {
      g_flush_wake_batch->ew_verified = 0;
      g_flush_wake_batch->ew_recheck = 0;
      g_flush_wake_batch->es_verified = 0;
      g_flush_wake_batch->es_recheck = 0;
      g_flush_wake_batch->pw_recheck = 1;
      g_flush_wake_batch->ents_verified = 0;
    }
    sj_pw_mt_cache_invalidate_global();
    return;
  }
  if (g_flush_wake_batch) {
    g_flush_wake_batch->ew_verified = 0;
    g_flush_wake_batch->ew_recheck = 0;
    g_flush_wake_batch->pw_verified = 0;
    g_flush_wake_batch->pw_recheck = 0;
    g_flush_wake_batch->es_verified = 0;
    g_flush_wake_batch->es_recheck = 0;
    g_flush_wake_batch->ents_verified = 0;
  }
  sj_pw_mt_cache_invalidate_global();
}

/* =========================================================================
** Opt 71B: Hoisted ServerSleepPred::operator() (0x2747c0) + Fast
**          cEntity::SetSleeping Wake Loop (0x1aa760, skips 43/46 OnWake noop)
** ========================================================================= */
typedef int (*server_sleep_pred_fn)(void *pred, void *ent);
static server_sleep_pred_fn g_orig_server_sleep_pred = NULL;

static void sj_flush_snapshot_clients_r28(void)
{
  typedef void *(*get_clients_fn)(void *nm);
  uint8_t *nm;
  uint8_t *cmap;
  const SjRbNode *hdr, *it;
  uint32_t cnt = 0u;

  g_flush_client_snap.valid = 0;
  g_flush_client_snap.count = 0u;
  g_flush_client_snap_overflow = 0;
  if (!g_opt_pie || !g_orig_server_sleep_pred)
    return;
  nm = *(uint8_t **)(g_opt_pie + DST_OFF_NM_GLOBAL_PTR);
  if (!nm)
    return;
  cmap = (uint8_t *)((get_clients_fn)(g_opt_pie + DST_OFF_GET_CONN_CLIENTS_FN))(nm);
  if (!cmap)
    return;
  hdr = (const SjRbNode *)(cmap + 0x08);
  it  = *(const SjRbNode *const *)(cmap + 0x18); /* leftmost */
  while (it && it != hdr) {
    const uint8_t *r8 = *(const uint8_t *const *)((const uint8_t *)it + 0x30);
    if (r8) {
      const uint8_t *net_c = *(const uint8_t *const *)(r8 + 0x1b8);
      if (net_c) {
        const uint8_t *pent = *(const uint8_t *const *)(net_c + 0x18);
        if (pent) {
          if (cnt >= SJ_FLUSH_CLIENT_SNAP_MAX) {
            g_flush_client_snap.valid = 0;
            g_flush_client_snap_overflow = 1;
            return;
          }
          g_flush_client_snap.entries[cnt].player_ent = pent;
          g_flush_client_snap.entries[cnt].px = *(const float *)(pent + 0x1e8);
          g_flush_client_snap.entries[cnt].pz = *(const float *)(pent + 0x1f0);
          g_flush_client_snap.entries[cnt].client_bit = *(const uint64_t *)(r8 + 0x1b0);
          cnt++;
        }
      }
    }
    it = sj_rb_next(it);
  }
  g_flush_client_snap.count = cnt;
  g_flush_client_snap.valid = 1;
}

static int sj_ent_is_descendant_of_r28(const void *ent_p, const void *anc)
{
  const uint8_t *cur = (const uint8_t *)ent_p;
  while (cur) {
    if ((const void *)cur == anc)
      return 1;
    cur = *(const uint8_t *const *)(cur + 0x88);
  }
  return 0;
}

static inline void sj_call_em_set_sleeping_r3(void *em, void *ent, uint8_t sleeping)
{
  typedef void (*em_set_sleep_fn)(void *em, void *ent, uint8_t sleeping);
  SjFlushWakeBatch *saved_b = g_flush_wake_batch;
  uint32_t seq0 = g_ew_es_lua_ran_seq;
  int hooked = sleeping ? g_sleep_branch_hooked : g_wake_branch_hooked;
  if (__builtin_expect(!hooked, 0)) {
    sj_flush_batch_invalidate_lua();
    g_flush_wake_batch = NULL;
  }
  ((em_set_sleep_fn)(g_opt_pie + DST_OFF_EM_SET_SLEEPING))(em, ent, sleeping);
  if (__builtin_expect(!hooked || g_ew_es_lua_ran_seq != seq0, 0)) {
    g_flush_wake_batch = saved_b;
    sj_flush_batch_invalidate_lua();
  }
}

static inline int sj_call_orig_server_sleep_pred_r3(void *pred_ptr, void *ent_ptr)
{
  SjFlushWakeBatch *saved_b = g_flush_wake_batch;
  uint32_t seq0 = g_ew_es_lua_ran_seq;
  int hooked = (g_sleep_branch_hooked && g_wake_branch_hooked);
  int r;
  if (__builtin_expect(!hooked, 0)) {
    sj_flush_batch_invalidate_lua();
    g_flush_wake_batch = NULL;
  }
  r = g_orig_server_sleep_pred(pred_ptr, ent_ptr);
  if (__builtin_expect(!hooked || g_ew_es_lua_ran_seq != seq0, 0)) {
    g_flush_wake_batch = saved_b;
    sj_flush_batch_invalidate_lua();
  }
  return r;
}

static int sj_server_sleep_pred_hook(void *pred_ptr, void *ent_ptr)
{
  typedef void (*net_set_vismask_fn)(void *net, uint8_t flag, uint64_t mask);
  uint8_t *pred = (uint8_t *)pred_ptr;
  uint8_t *ent = (uint8_t *)ent_ptr;
  uint8_t *em, *net;
  const uint8_t *root;
  uint64_t awake_mask = 0ULL;
  uint8_t should_sleep = 1u;

  if (!g_opt_empu_phase_a_r28 || !pred || !ent)
    return sj_call_orig_server_sleep_pred_r3(pred_ptr, ent_ptr);
  if (!g_flush_client_snap.valid) {
    /* Opt 73C-1: Re-snapshot in ~15ns if a nested callback invalidated the
       snapshot during FlushPendingEntities, instead of bailing to stock 0x2747c0
       for all remaining ~1,400 spawned entities! */
    if (g_opt_empu_emwu_r30 && !g_flush_client_snap_overflow && g_flush_wake_batch != NULL)
      sj_flush_snapshot_clients_r28();
    if (!g_flush_client_snap.valid)
      return sj_call_orig_server_sleep_pred_r3(pred_ptr, ent_ptr);
  }

  em  = *(uint8_t **)(pred + 0x10);
  net = *(uint8_t **)(ent + 0x1b8);
  /* Exact match to 0x2747d8..0x274817: !can_sleep || !in_spatial_hash -> wake & full vis. */
  if (ent[0x1ae] == 0u || ent[0x1b1] == 0u) {
    sj_call_em_set_sleeping_r3(em, ent, 0u);
    if (net && *(const uint64_t *)(net + 0x1c0) != 0ULL)
      ((net_set_vismask_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_VISMASK_FN))(net, 0u, UINT64_MAX);
    return 1;
  }

  /* Walk platform (+0xa8) then parent (+0x88) to root, matching 0x1b2a48..0x1b2a61. */
  root = ent;
  for (;;) {
    const uint8_t *p = *(const uint8_t *const *)(root + 0xa8);
    if (p) { root = p; continue; }
    p = *(const uint8_t *const *)(root + 0x88);
    if (p) { root = p; continue; }
    break;
  }

  if (!sj_server_sleep_pred_eval_r28(
          &g_flush_client_snap, ent, root,
          *(const float *)(root + 0x1e8), *(const float *)(root + 0x1f0),
          net != NULL ? 1 : 0,
          net ? *(const uint64_t *)(net + 0x1c0) : 0ULL,
          ent[0x1ac],
          sj_ent_is_descendant_of_r28,
          &awake_mask, &should_sleep))
    return sj_call_orig_server_sleep_pred_r3(pred_ptr, ent_ptr);

  if (net && *(const uint64_t *)(net + 0x1c0) != ~awake_mask)
    ((net_set_vismask_fn)(g_opt_pie + DST_OFF_NETCOMP_SET_VISMASK_FN))(net, 0u, awake_mask);

  if (pred[0x18] != 0u || should_sleep != ent[0x1ac])
    sj_call_em_set_sleeping_r3(em, ent, should_sleep);
  return 1;
}

static void sj_ent_wake_comps_r28(void *ent_ptr)
{
  typedef void (*comp_onwake_vfn)(void *comp);
  uint8_t *e = (uint8_t *)ent_ptr;
  void **it = *(void ***)(e + 0xd0);
  void *noop = (void *)(g_opt_pie + DST_OFF_COMP_ONWAKE_NOOP);
  while (it < *(void ***)(e + 0xd8)) {
    void *c = *it++;
    void *fn70 = (*(void *const *const *)c)[0x70 / sizeof(void *)];
    if (fn70 != noop)
      ((comp_onwake_vfn)fn70)(c);
  }
}

static int install_opt_empu_phase_a_r28(void)
{
  /* 71B-3: 0x2747c0: endbr64; push r15(2); push r14(2); push r13(2); mov rdi, r13(3) -> 9B stolen */
  static const uint8_t p_ssp[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x49,0x89,0xfd, 0x41,0x54,0x55
  };
  /* 71B-4: 0x1aa760: cmp 0xd8(%rbx), %rbp (7B); je 0x1aa787 (2B); nopl 0(%rax) (7B) */
  static const uint8_t p_wloop[16] = {
    0x48,0x3b,0xab,0xd8,0x00,0x00,0x00, 0x74,0x1e, 0x0f,0x1f,0x80,0x00,0x00,0x00,0x00
  };
  static const uint8_t p_noop[5] = { 0xf3,0x0f,0x1e,0xfa, 0xc3 };
  static const uint8_t endbr64[4] = { 0xf3,0x0f,0x1e,0xfa };
  void *orig = NULL;
  int ok = 0;

  if (opt_verify_bytes(DST_OFF_GET_CONN_CLIENTS_FN, endbr64, 4, "get_conn_clients_71b") &&
      opt_verify_bytes(DST_OFF_NETCOMP_SET_VISMASK_FN, endbr64, 4, "net_set_vismask_71b") &&
      opt_verify_bytes(DST_OFF_EM_SET_SLEEPING, endbr64, 4, "em_set_sleep_71b") &&
      opt_install_callorig(DST_OFF_SERVER_SLEEP_PRED_FN, p_ssp, 9,
                           (void *)sj_server_sleep_pred_hook, &orig,
                           "server_sleep_pred_71b")) {
    g_orig_server_sleep_pred = (server_sleep_pred_fn)orig;
    ok |= 1;
  }

  if (opt_verify_bytes(DST_OFF_COMP_ONWAKE_NOOP, p_noop, sizeof(p_noop), "comp_onwake_noop_71b") &&
      opt_verify_bytes(DST_OFF_ENT_WAKE_COMPS_LOOP, p_wloop, sizeof(p_wloop), "ent_wake_loop_71b")) {
    uint8_t *stub = opt_tramp_alloc(32);
    if (stub) {
      uintptr_t fn_addr = (uintptr_t)sj_ent_wake_comps_r28;
      intptr_t rel_dst = (intptr_t)((g_opt_pie + DST_OFF_ENT_WAKE_BRANCH) -
                                    (uintptr_t)(stub + 20));
      if (rel_dst >= INT32_MIN && rel_dst <= INT32_MAX) {
        int32_t r_dst = (int32_t)rel_dst;
        memset(stub, 0x90, 32);
        /* 0..2: mov rdi, rbx */
        stub[0] = 0x48; stub[1] = 0x89; stub[2] = 0xdf;
        /* 3..12: movabs rax, sj_ent_wake_comps_r28 */
        stub[3] = 0x48; stub[4] = 0xb8;
        memcpy(stub + 5, &fn_addr, sizeof(fn_addr));
        /* 13..14: call rax */
        stub[13] = 0xff; stub[14] = 0xd0;
        /* 15..19: jmp 0x1aa787 (DST_OFF_ENT_WAKE_BRANCH) */
        stub[15] = 0xe9;
        memcpy(stub + 16, &r_dst, sizeof(r_dst));
        if (opt_patch_mid_jmp(DST_OFF_ENT_WAKE_COMPS_LOOP, p_wloop,
                              sizeof(p_wloop), stub, 7, "ent_wake_loop_71b"))
          ok |= 2;
      }
    }
  }
  return ok;
}

/* Opt 72B-2: Fast ReplicaManager3::SetVisibilityMask (0x27dc80) drop-in using
   ctzll bit iteration + empty OrderedList (slot+0x08 == 0) remove elision.
   Eliminates ~110,880 empty-list searches on 1,760-entity Spawn when 1 client
   is connected (changed_bits = ~1ULL -> 63 empty slots skipped in 0 calls!). */
static void sj_rm3_set_vismask_r29_hook(void *rm_ptr, void *replica,
                                        uint64_t new_mask, uint64_t changed_bits)
{
  typedef uint8_t (*vis_rem_fn)(void *list, void **rep_ptr);
  typedef void (*vis_ins_fn)(void *list, void **rep_ptr, void **rep_ptr2);
  uint8_t *rm = (uint8_t *)rm_ptr;
  uint8_t *rep = (uint8_t *)replica;
  vis_rem_fn rem_fn = (vis_rem_fn)(g_opt_pie + DST_OFF_RM3_VIS_REMOVE_FN);
  vis_ins_fn ins_fn = (vis_ins_fn)(g_opt_pie + DST_OFF_RM3_VIS_INSERT_FN);
  uint64_t rem = changed_bits;
  void *rep_local = replica;

  *(uint64_t *)(rep + 0x190) = new_mask;
  while (rem != 0ULL) {
    int b = __builtin_ctzll(rem);
    uint64_t bit = 1ULL << b;
    uint8_t *slot = rm + 0x8a8u + (size_t)b * 0x28u;
    rem &= rem - 1ULL;
    if ((new_mask & bit) != 0ULL) {
      if (*(const uint32_t *)(slot + 0x08) != 0u)
        (void)rem_fn(slot, &rep_local);
    } else {
      ins_fn(slot, &rep_local, &rep_local);
    }
  }
}

static int install_opt_empu_flush_r29(void)
{
  /* 0x27dc80: endbr64; push r15; mov r15d, 1; push r14; mov r14, rdx (16B) */
  static const uint8_t p_vm[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57, 0x41,0xbf,0x01,0x00,0x00,0x00, 0x41,0x56, 0x49,0x89
  };
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  int ok = 1; /* 72B-1 (SjShCellHt64), 72B-3 (PostFlush prefetch), 72B-4 (EMWU ptr-cache) */
  if (!g_opt_empu_flush_r29)
    return 0;
  /* 72B-2: Only install standalone 0x27dc80 drop-in when vismask-lazy (Opt 8)
     is disabled; vismask-lazy already replaces 0x27dc80 with ctzll+active_slots! */
  if (!g_opt_vismask_on &&
      opt_verify_bytes(DST_OFF_RM3_VIS_REMOVE_FN, endbr64, 4, "rm3_vis_rem_72b") &&
      opt_verify_bytes(DST_OFF_RM3_VIS_INSERT_FN, endbr64, 4, "rm3_vis_ins_72b") &&
      opt_install_dropin(DST_OFF_RM3_SET_VISMASK_FN, p_vm, sizeof(p_vm),
                         (void *)sj_rm3_set_vismask_r29_hook, "rm3_set_vismask_72b")) {
    g_rm3_vismask_r29_hooked = 1;
    ok |= 2;
  }
  return ok;
}

SJ_OPT_API int sj_wake_should_predefer_heavy(int fifo_active, int sim_playing,
                                             int is_exempt,
                                             uint64_t frame_elapsed_ns,
                                             uint64_t heavy_defer_ns)
{
  if (!fifo_active || !sim_playing || is_exempt)
    return 0;
  if (heavy_defer_ns == 0 || frame_elapsed_ns < heavy_defer_ns)
    return 0;
  return 1;
}

#if defined(STARVEJIT_HAS_TABLE_HELPERS)

static lua_State    *g_pw_L = NULL;
static global_State *g_pw_g = NULL;
static const void   *g_pw_stock_fn_ptr = NULL;
static int           g_pw_class_idx_found = 0;
static int           g_pw_class_idx_ref = LUA_NOREF;
static const void   *g_pw_class_idx_ptr = NULL;
static int           g_pw_str_onpw_ref = LUA_NOREF;
static int           g_pw_str_onps_ref = LUA_NOREF;
static int           g_pw_str_ents_ref = LUA_NOREF;
static int           g_pw_str_comps_ref = LUA_NOREF;
static int           g_pw_str_index_ref = LUA_NOREF;
static int           g_pw_str_under_ref = LUA_NOREF;
static int           g_pw_str_metatable_ref = LUA_NOREF;
static int           g_pw_str_refs_ready = 0;
static lua_State    *g_flush_ents_L = NULL;
static global_State *g_flush_ents_g = NULL;
static const void   *g_flush_ents_ptr = NULL;
static int           g_flush_ents_ref = LUA_NOREF;
static const GCstr  *g_flush_str_ents = NULL;
static int           g_flush_str_ents_ref = LUA_NOREF;

static void sj_pw_reset_state(void)
{
  g_pw_L = NULL; g_pw_g = NULL;
  g_pw_stock_fn_ptr = NULL; g_pw_class_idx_ptr = NULL;
  g_pw_class_idx_found = 0; g_pw_class_idx_ref = LUA_NOREF;
  g_pw_str_onpw_ref = LUA_NOREF; g_pw_str_onps_ref = LUA_NOREF;
  g_pw_str_ents_ref = LUA_NOREF; g_pw_str_comps_ref = LUA_NOREF;
  g_pw_str_index_ref = LUA_NOREF; g_pw_str_under_ref = LUA_NOREF;
  g_pw_str_metatable_ref = LUA_NOREF; g_pw_str_refs_ready = 0;
  sj_pw_mt_cache_invalidate_global();
#ifdef STARVEJIT_HAS_DIRECT_CFUNC
  g_pw_ro_L = NULL; g_pw_ro_ents = NULL;
  g_pw_ro_str_ents = NULL; g_pw_ro_str_onpw = NULL; g_ps_ro_str_onps = NULL;
  g_pw_ro_str_comps = NULL; g_pw_ro_str_index = NULL;
  g_pw_ro_str_under = NULL; g_pw_ro_str_metatable = NULL;
  g_pw_ro_stock_fn = NULL; g_ps_ro_stock_fn = NULL; g_pw_ro_class_idx = NULL;
  g_pw_ro_ents_ref = LUA_NOREF; g_pw_ro_s_ents_ref = LUA_NOREF;
  g_pw_ro_s_onpw_ref = LUA_NOREF; g_ps_ro_s_onps_ref = LUA_NOREF;
  g_pw_ro_s_comps_ref = LUA_NOREF; g_pw_ro_s_index_ref = LUA_NOREF;
  g_pw_ro_s_under_ref = LUA_NOREF; g_pw_ro_s_metatable_ref = LUA_NOREF;
  memset(g_ps_ro_mt_states, 0, sizeof(g_ps_ro_mt_states));
#endif
}

static void sj_pw_ensure_state(lua_State *L)
{
  global_State *g = L ? G(L) : NULL;
  if (L != g_pw_L || g != g_pw_g) {
    sj_pw_reset_state();
    g_pw_L = L;
    g_pw_g = g;
  }
}

static int sj_pw_ensure_str_refs(lua_State *L)
{
  static const char *const k_names[7] = {
    "OnPhysicsWake", "OnPhysicsSleep", "Ents",
    "components", "__index", "_", "__metatable"
  };
  int *const refs[7] = {
    &g_pw_str_onpw_ref, &g_pw_str_onps_ref, &g_pw_str_ents_ref,
    &g_pw_str_comps_ref, &g_pw_str_index_ref, &g_pw_str_under_ref,
    &g_pw_str_metatable_ref
  };
  SjFlushWakeBatch *saved_b;
  int i;
  sj_pw_ensure_state(L);
  if (g_pw_str_refs_ready)
    return 1;
  if (!lua_checkstack(L, 4))
    return 0;
  saved_b = g_flush_wake_batch;
  g_flush_wake_batch = NULL;
  for (i = 0; i < 7; i++) {
    if (*refs[i] == LUA_NOREF) {
      lua_pushstring(L, k_names[i]);
      *refs[i] = luaL_ref(L, LUA_REGISTRYINDEX);
    }
  }
  g_flush_wake_batch = saved_b;
  if (saved_b)
    sj_flush_batch_invalidate_lua();
  g_pw_str_refs_ready = 1;
  return 1;
}

#ifdef STARVEJIT_HAS_DIRECT_CFUNC
static const GCstr *sj_pw_reg_str(lua_State *L, int ref)
{
  const GCstr *s;
  if (ref == LUA_NOREF)
    return NULL;
  lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
  s = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
  lua_pop(L, 1);
  return s;
}
#endif

/* Opt 46A: Verify inst.components has no OnPhysicsWake using the per-component
   metatable cache (g_pw_mt_cache) so each component class metatable is checked
   ONCE per flush batch instead of 20,000+ times.
   Returns: 1 = proven absent (safe to skip), 0 = present/indeterminate (run Lua),
           -1 = fallback to starvejit_has_child_field_ex. */
static int sj_pw_check_components_cached(lua_State *L, int ents_idx,
                                         uint32_t guid, int class_idx)
{
  int top, comps_idx;

#ifdef STARVEJIT_HAS_R12_TABLE_HELPERS
  if (g_opt_empu_v2) {
    int in_batch = (g_flush_wake_batch != NULL) ? 1 : 0;
    if (in_batch)
      sj_r12_api_mt_sync_epoch(g_pw_r12_mt_states, sizeof(g_pw_r12_mt_states),
                               &g_pw_r12_api_last_epoch);
    return starvejit_check_components_no_field(
        L, ents_idx, guid, "OnPhysicsWake", 13u,
        g_pw_class_idx_ptr,
        in_batch ? g_pw_r12_mt_ptrs : NULL,
        in_batch ? g_pw_r12_mt_states : NULL,
        SJ_PW_MT_CACHE_SIZE - 1u);
  }
#endif

  top = lua_gettop(L);

  if (!sj_pw_ensure_str_refs(L)) {
    lua_settop(L, top);
    return -1;
  }

  if (guid <= (uint32_t)INT32_MAX) {
    lua_rawgeti(L, ents_idx, (int)guid);
  } else {
    lua_pushnumber(L, (lua_Number)guid);
    lua_rawget(L, ents_idx);
  }
  if (!lua_istable(L, -1)) {
    lua_settop(L, top);
    return -1;
  }

  lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_comps_ref);
  lua_rawget(L, -2);
  if (lua_isnil(L, -1)) {
    /* 2A-03: Cold missing raw inst.components — if inst has a metatable,
       inst.components could be inherited via __index; bail to fallback. */
    if (lua_getmetatable(L, -2)) {
      lua_settop(L, top);
      return -1;
    }
    lua_settop(L, top);
    return 1;
  }
  if (!lua_istable(L, -1) || lua_getmetatable(L, -1)) {
    lua_settop(L, top);
    return -1;
  }
  comps_idx = lua_gettop(L);

  lua_pushnil(L);
  while (lua_next(L, comps_idx) != 0) {
    int comp_idx = lua_gettop(L);
    if (!lua_istable(L, comp_idx)) {
      lua_settop(L, top);
      return 0;
    }
    /* Check per-instance comp.OnPhysicsWake directly. */
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_onpw_ref);
    lua_rawget(L, comp_idx);
    if (!lua_isnil(L, -1)) {
      lua_settop(L, top);
      return 0;
    }
    lua_pop(L, 1);

    if (lua_getmetatable(L, comp_idx)) {
      int mt_idx = lua_gettop(L);
      const void *mt_ptr = lua_topointer(L, mt_idx);
      /* 2A-01: Legacy g_opt_empu_v2==0 path must only use g_pw_mt_cache inside
         FlushPendingEntities; out-of-batch passes NULL (zero stale cross-tick cache). */
      SjPwMtCache *mc = g_flush_wake_batch ? &g_pw_mt_cache : NULL;
      uint8_t st = sj_pw_mt_cache_lookup(mc, mt_ptr);
      if (st == 0u) {
        /* Classify component metatable ONCE per flush epoch (canonical P0-3 encoding). */
        st = SJ_COMP_MT_UNSAFE;
        if (lua_istable(L, mt_idx)) {
          lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_index_ref);
          lua_rawget(L, mt_idx);
          if (lua_rawequal(L, -1, mt_idx)) {
            lua_pop(L, 1);
            lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_onpw_ref);
            lua_rawget(L, mt_idx);
            st = lua_isnil(L, -1) ? SJ_COMP_MT_SAFE : SJ_COMP_MT_UNSAFE;
            lua_pop(L, 1);
            /* 2A-04: Self-indexing mt (mt.__index == mt) can still inherit via
               getmetatable(mt).__index (cold cache-miss only). */
            if (st == SJ_COMP_MT_SAFE && lua_getmetatable(L, mt_idx)) {
              lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_index_ref);
              lua_rawget(L, -2);
              if (!lua_isnil(L, -1))
                st = SJ_COMP_MT_UNSAFE;
              lua_pop(L, 2);
            }
          } else if (class_idx != 0 && lua_rawequal(L, -1, class_idx)) {
            lua_pop(L, 1);
            lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_metatable_ref);
            lua_rawget(L, mt_idx);
            if (!lua_isnil(L, -1)) {
              lua_pop(L, 1);
              st = SJ_COMP_MT_UNSAFE;
            } else {
              lua_pop(L, 1);
              lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_onpw_ref);
              lua_rawget(L, mt_idx);
              st = lua_isnil(L, -1) ? SJ_COMP_MT_PROP : SJ_COMP_MT_UNSAFE;
              lua_pop(L, 1);
            }
            if (st == SJ_COMP_MT_PROP && lua_getmetatable(L, mt_idx)) {
              lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_index_ref);
              lua_rawget(L, -2);
              if (!lua_isnil(L, -1))
                st = SJ_COMP_MT_UNSAFE;
              lua_pop(L, 2);
            }
          } else if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            st = SJ_COMP_MT_SAFE;
          } else {
            lua_pop(L, 1);
          }
        }
        sj_pw_mt_cache_store(mc, mt_ptr, st);
      }
      lua_pop(L, 1); /* pop mt */

      if (st == SJ_COMP_MT_UNSAFE) {
        lua_settop(L, top);
        return 0;
      }
      if (st == SJ_COMP_MT_PROP) {
        /* class.lua property store: verify comp._ is a table and has no OnPhysicsWake (A-16). */
        lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_under_ref);
        lua_rawget(L, comp_idx);
        if (lua_istable(L, -1)) {
          if (lua_getmetatable(L, -1)) {
            lua_settop(L, top);
            return 0;
          }
          lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_onpw_ref);
          lua_rawget(L, -2);
          if (!lua_isnil(L, -1)) {
            lua_settop(L, top);
            return 0;
          }
          lua_pop(L, 1);
        } else {
          lua_settop(L, top);
          return 0;
        }
        lua_pop(L, 1); /* pop comp._ */
      }
    }
    lua_pop(L, 1); /* pop value; keep key for lua_next */
  }

  lua_settop(L, top);
  return 1;
}

/* R4 P0-1: 100% GC-free raw string-key lookup on GCtab* (handles both SJShape
   and hash tables with zero lj_gc_check, zero metamethods, zero stack touches).
   Only inspects non-nil slots so swept/dead hash keys are never read. */
static cTValue *sj_tab_rawget_cstr_gcfree(const GCtab *t, const char *lit,
                                          uint32_t len, const GCstr **out_str)
{
  uint32_t i;
  if (!t)
    return NULL;
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(t)) {
    const SJShape *sh = sj_tab_shape(t);
    const TValue *slots = tvref(t->array);
    uint32_t nk = (uint32_t)sh->nkeys;
    for (i = 0; i < nk; i++) {
      const GCstr *k = sh->keys[i];
      if (k && k->len == len && memcmp(strdata(k), lit, len) == 0) {
        if (out_str && !tvisnil(&slots[i]))
          *out_str = k;
        return &slots[i];
      }
    }
    return NULL;
  }
#endif
  {
    const Node *nd = noderef(t->node);
    uint32_t hm = t->hmask;
    for (i = 0; i <= hm; i++) {
      if (!tvisnil(&nd[i].val) && tvisstr(&nd[i].key)) {
        const GCstr *k = strV(&nd[i].key);
        if (k->len == len && memcmp(strdata(k), lit, len) == 0) {
          if (out_str)
            *out_str = k;
          return &nd[i].val;
        }
      }
    }
  }
  return NULL;
}

/* Push _G.Ents onto L's stack (using per-FlushPendingEntities cached ref when
   active, eliminating thousands of lua_getfield(G, "Ents") calls). Returns 1
   with Ents on top of stack, or 0 (stack unchanged) if Ents is not a table. */
static int sj_flush_push_ents(lua_State *L)
{
  SjFlushWakeBatch *b = g_flush_wake_batch;
  const GCtab *env;
  cTValue *etv;

  if (g_flush_ents_L == NULL || G(L) != g_flush_ents_g) {
    g_flush_ents_g = G(L);
    g_flush_str_ents = NULL;
    g_flush_str_ents_ref = LUA_NOREF;
  }
  if (L != g_flush_ents_L) {
    g_flush_ents_L = L;
    g_flush_ents_ptr = NULL;
    g_flush_ents_ref = LUA_NOREF;
  }
  if (b && b->L == (void *)L && b->ents_verified == 1 &&
      g_flush_ents_ref != LUA_NOREF) {
    if (!lua_checkstack(L, 2))
      return 0;
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_flush_ents_ref);
    if (lua_istable(L, -1))
      return 1;
    lua_pop(L, 1);
    b->ents_verified = 0;
  }
  /* R3 P1-6 + R4 P0-1: Raw GC-free lookup on L->env so neither _G.__index
     metamethods nor lua_pushliteral -> lj_gc_check (__gc finalizers) can run. */
  env = tabref(L->env);
  if (!env) {
    if (b && b->L == (void *)L) b->ents_verified = -1;
    return 0;
  }
  if (g_flush_str_ents) {
    etv = sj_lj_tab_getstr_fast(env, g_flush_str_ents);
  } else {
    const GCstr *found_k = NULL;
    etv = sj_tab_rawget_cstr_gcfree(env, "Ents", 4u, &found_k);
    if (found_k && lua_checkstack(L, 4)) {
      if (g_flush_str_ents_ref != LUA_NOREF)
        luaL_unref(L, LUA_REGISTRYINDEX, g_flush_str_ents_ref);
      setstrV(L, L->top, found_k);
      L->top++;
      g_flush_str_ents_ref = luaL_ref(L, LUA_REGISTRYINDEX);
      g_flush_str_ents = found_k;
    }
  }
  if (!etv || !tvistab(etv) || !lua_checkstack(L, 4)) {
    if (b && b->L == (void *)L) b->ents_verified = -1;
    return 0;
  }
  settabV(L, L->top, tabV(etv));
  L->top++;
  if (b) {
    const void *p = lua_topointer(L, -1);
    if (p != g_flush_ents_ptr || g_flush_ents_ref == LUA_NOREF) {
      if (g_flush_ents_ref != LUA_NOREF)
        luaL_unref(L, LUA_REGISTRYINDEX, g_flush_ents_ref);
      lua_pushvalue(L, -1);
      g_flush_ents_ref = luaL_ref(L, LUA_REGISTRYINDEX);
      g_flush_ents_ptr = p;
    }
    b->L = (void *)L;
    b->ents_verified = 1;
  }
  return 1;
}

static int sj_pw_try_pin_class_index_slot(lua_State *L, cTValue *val,
                                          const GCstr *s_idx)
{
  const GCtab *mt;
  cTValue *idx_tv;
  GCfunc *fn;
  const GCproto *pt;

  if (!tvistab(val))
    return 0;
  mt = tabref(tabV(val)->metatable);
  if (!mt)
    return 0;
  /* R3 P1-6 + R4 P0-1: Raw GCtab lookup + direct GCproto inspection (zero
     metamethods, zero lua_pushliteral / lua_getinfo / lj_gc_check). */
  idx_tv = sj_lj_tab_getstr_fast(mt, s_idx);
  if (!idx_tv || !tvisfunc(idx_tv))
    return 0;
  fn = funcV(idx_tv);
  if (!isluafunc(fn))
    return 0;
  pt = funcproto(fn);
  if (pt->firstline != 28 ||
      !sj_source_is_stock_script(strdata(proto_chunkname(pt)),
                                 "scripts/class.lua"))
    return 0;
  if (!lua_checkstack(L, 4))
    return 0;
  sj_pw_ensure_state(L);
  if (g_pw_class_idx_ref != LUA_NOREF)
    luaL_unref(L, LUA_REGISTRYINDEX, g_pw_class_idx_ref);
  setfuncV(L, L->top, fn);
  L->top++;
  g_pw_class_idx_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  g_pw_class_idx_ptr = (const void *)fn;
  g_pw_class_idx_found = 1;
  return 1;
}

static void sj_pw_discover_class_index_gctab(lua_State *L, const GCtab *comps)
{
  const GCstr *s_idx;
  uint32_t i, asz, hm;
  int comp_checked = 0;

  if (!L || !comps)
    return;
  sj_pw_ensure_state(L);
  s_idx = mmname_str(G(L), MM_index);
  if (!s_idx)
    return;
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(comps)) {
    const SJShape *sh = sj_tab_shape(comps);
    const TValue *slots = tvref(comps->array);
    uint32_t nk = (uint32_t)sh->nkeys;
    for (i = 0; i < nk; i++) {
      if (tvisnil(&slots[i])) continue;
      if (comp_checked++ >= 32) return;
      if (sj_pw_try_pin_class_index_slot(L, &slots[i], s_idx))
        return;
    }
    return;
  }
#endif
  asz = comps->asize;
  if (asz > 0) {
    const TValue *arr = tvref(comps->array);
    for (i = 0; i < asz; i++) {
      if (tvisnil(&arr[i])) continue;
      if (comp_checked++ >= 32) return;
      if (sj_pw_try_pin_class_index_slot(L, &arr[i], s_idx))
        return;
    }
  }
  hm = comps->hmask;
  {
    const Node *nd = noderef(comps->node);
    for (i = 0; i <= hm; i++) {
      if (tvisnil(&nd[i].val)) continue;
      if (comp_checked++ >= 32) return;
      if (sj_pw_try_pin_class_index_slot(L, &nd[i].val, s_idx))
        return;
    }
  }
}

static void sj_pw_discover_class_index(lua_State *L, int ents_idx, uint32_t guid)
{
  const GCtab *ents_tab, *inst;
  cTValue *inst_tv, *comps_tv;

  if (!L || !lua_istable(L, ents_idx))
    return;
  ents_tab = (const GCtab *)lua_topointer(L, ents_idx);
  inst_tv = sj_lj_tab_getu32_fast(ents_tab, guid);
  if (!inst_tv || !tvistab(inst_tv))
    return;
  inst = tabV(inst_tv);
  comps_tv =
#ifdef STARVEJIT_HAS_DIRECT_CFUNC
      (g_pw_ro_L == L && g_pw_ro_str_comps != NULL)
      ? sj_lj_tab_getstr_fast(inst, g_pw_ro_str_comps) :
#endif
      sj_tab_rawget_cstr_gcfree(inst, "components", 10u, NULL);
  if (!comps_tv || !tvistab(comps_tv))
    return;
  sj_pw_discover_class_index_gctab(L, tabV(comps_tv));
}

#ifdef STARVEJIT_HAS_DIRECT_CFUNC
/* g_pw_ro_batch_mt_ptrs / g_pw_ro_batch_mt_states declared above sj_pw_mt_cache_invalidate_global. */
#endif

static int sj_try_skip_on_physics_wake(void *phys_comp)
{
  const uint8_t *p = (const uint8_t *)phys_comp;
  const uint8_t *ent = *(const uint8_t *const *)(p + 0x18);
  const uint8_t *sim;
  lua_State *L;
  uint32_t guid;
  int top, ents_idx, rc;
  SjFlushWakeBatch *b = g_flush_wake_batch;
  uint64_t pw_t0 = __builtin_expect(g_opt_profile_cpp && g_prof_empu.active, 0) ? sj_prof_now_ns() : 0;

  if (__builtin_expect(pw_t0 != 0, 0)) g_prof_empu.pw_calls++;
  if (!ent) return 0;
  sim = *(const uint8_t *const *)(ent + 0xc8);
  if (!sim) return 0;
  L = *(lua_State *const *)(sim + 0xd8);
  if (!L) return 0;
  guid = *(const uint32_t *)(ent + 0x08);

#ifdef STARVEJIT_HAS_DIRECT_CFUNC
  /* Opt 71B + A-01: Zero-Lua-API OnPhysicsWake skip using already-pinned g_pw_ro_*
     pointers + batch-scoped O(1) epoch-tagged MT cache (outside FlushPendingEntities
     pass NULL to never use stale batch MT entries across ticks). */
  if (g_opt_empu_phase_a_r28 && g_pw_ro_L == L && g_pw_ro_ents != NULL &&
      g_pw_ro_stock_fn != NULL && g_pw_ro_class_idx != NULL &&
      (!b || (b->L == (void *)L && b->pw_verified > 0 && !b->pw_recheck))) {
    int in_batch = (b != NULL) ? 1 : 0;
    if (sj_phys_can_skip_cb_readonly(p, g_pw_ro_str_onpw, g_pw_ro_stock_fn,
                                     0,
                                     in_batch ? g_pw_ro_batch_mt_ptrs : NULL,
                                     in_batch ? g_pw_ro_batch_mt_states : NULL,
                                     in_batch ? g_pw_ro_batch_mt_gen : NULL,
                                     g_pw_ro_batch_mt_epoch)) {
      if (__builtin_expect(pw_t0 != 0, 0)) {
        g_prof_empu.ns_pw_skip += sj_prof_now_ns() - pw_t0;
        g_prof_empu.pw_skip++;
      }
      return 1;
    }
  }
#endif

  if (luaSJ_in_jit(L))
    goto run_lua; /* STARVEJIT-31: never touch Lua C API while jit_base != NULL */

  top = lua_gettop(L);

  sj_pw_ensure_state(L);
  if (!sj_pw_ensure_str_refs(L) || !lua_checkstack(L, 6)) {
    lua_settop(L, top);
    goto run_lua;
  }

  /* Opt 46A + Opt 51A: Verify _G.OnPhysicsWake ONCE per FlushPendingEntities
     batch; after Lua runs, re-verify via single raw pointer check without
     wiping the component MT cache unless _G.OnPhysicsWake actually changed. */
  if (b && b->L == (void *)L && b->pw_verified != 0) {
    if (b->pw_verified < 0)
      goto run_lua;
    if (b->pw_recheck) {
      lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_onpw_ref);
      lua_rawget(L, LUA_GLOBALSINDEX);
      {
        const void *fn_ptr = (lua_isfunction(L, -1) &&
                              tabref(funcV(L->top - 1)->c.env) == tabref(L->env))
                             ? lua_topointer(L, -1) : NULL;
        lua_pop(L, 1);
        if (!g_pw_stock_fn_ptr || fn_ptr != g_pw_stock_fn_ptr) {
          b->pw_verified = -1;
          goto run_lua;
        }
      }
      b->pw_recheck = 0;
    }
  } else {
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_onpw_ref);
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_isfunction(L, -1) ||
        tabref(funcV(L->top - 1)->c.env) != tabref(L->env)) {
      lua_settop(L, top);
      if (b) { b->L = (void *)L; b->pw_verified = -1; }
      goto run_lua;
    }
    {
      const void *fn_ptr = lua_topointer(L, -1);
      if (!g_pw_stock_fn_ptr) {
        lua_Debug ar;
        memset(&ar, 0, sizeof(ar));
        if (!lua_getinfo(L, ">S", &ar) ||
            !sj_source_is_stock_script(ar.source, "scripts/mainfunctions.lua")) {
          lua_settop(L, top);
          if (b) { b->L = (void *)L; b->pw_verified = -1; }
          goto run_lua;
        }
        g_pw_stock_fn_ptr = fn_ptr;
      } else {
        lua_pop(L, 1);
        if (fn_ptr != g_pw_stock_fn_ptr) {
          lua_settop(L, top);
          if (b) { b->L = (void *)L; b->pw_verified = -1; }
          goto run_lua;
        }
      }
    }
    if (b) { b->L = (void *)L; b->pw_verified = 1; b->pw_recheck = 0; }
  }

  if (!sj_flush_push_ents(L)) {
    lua_settop(L, top);
    goto run_lua;
  }
  ents_idx = lua_gettop(L);

#ifdef STARVEJIT_HAS_DIRECT_CFUNC
  /* Opt 61B: Pin read-only GC pointers once (outside Direct-Bridge) so
     Direct-Bridge Physics helpers can prove OnPhysicsWake is a no-op with
     ZERO Lua C-API calls! */
  if (g_pw_ro_L != L && g_pw_stock_fn_ptr != NULL &&
      tvistab(L->top - 1)) {
    const GCtab *ents_t = tabV(L->top - 1);
    if (tabref(ents_t->metatable) == NULL) {
      lua_pushvalue(L, ents_idx);
      g_pw_ro_ents_ref = luaL_ref(L, LUA_REGISTRYINDEX);
      g_pw_ro_str_ents = sj_pw_reg_str(L, g_pw_str_ents_ref);
      g_pw_ro_s_ents_ref = g_pw_str_ents_ref;
      g_pw_ro_str_onpw = sj_pw_reg_str(L, g_pw_str_onpw_ref);
      g_pw_ro_s_onpw_ref = g_pw_str_onpw_ref;
      g_ps_ro_str_onps = sj_pw_reg_str(L, g_pw_str_onps_ref);
      g_ps_ro_s_onps_ref = g_pw_str_onps_ref;
      g_ps_ro_stock_fn = NULL;
      lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_str_onps_ref);
      lua_rawget(L, LUA_GLOBALSINDEX);
      if (lua_isfunction(L, -1) &&
          tabref(funcV(L->top - 1)->c.env) == tabref(L->env)) {
        const void *ps_fn = lua_topointer(L, -1);
        lua_Debug ar_ps;
        memset(&ar_ps, 0, sizeof(ar_ps));
        if (lua_getinfo(L, ">S", &ar_ps) &&
            sj_source_is_stock_script(ar_ps.source, "scripts/mainfunctions.lua")) {
          g_ps_ro_stock_fn = ps_fn;
        }
      } else {
        lua_pop(L, 1);
      }
      g_pw_ro_str_comps = sj_pw_reg_str(L, g_pw_str_comps_ref);
      g_pw_ro_s_comps_ref = g_pw_str_comps_ref;
      g_pw_ro_str_index = sj_pw_reg_str(L, g_pw_str_index_ref);
      g_pw_ro_s_index_ref = g_pw_str_index_ref;
      g_pw_ro_str_under = sj_pw_reg_str(L, g_pw_str_under_ref);
      g_pw_ro_s_under_ref = g_pw_str_under_ref;
      g_pw_ro_str_metatable = sj_pw_reg_str(L, g_pw_str_metatable_ref);
      g_pw_ro_s_metatable_ref = g_pw_str_metatable_ref;
      g_pw_ro_ents = ents_t;
      g_pw_ro_stock_fn = g_pw_stock_fn_ptr;
      g_pw_ro_L = L;
    }
  }
  if (g_pw_ro_L == L && g_pw_class_idx_ptr && !g_pw_ro_class_idx)
    g_pw_ro_class_idx = g_pw_class_idx_ptr;
#endif

#ifdef STARVEJIT_HAS_CHILD_FIELD_EX
  if (!g_pw_class_idx_found)
    sj_pw_discover_class_index(L, ents_idx, guid);
  {
    int class_idx = 0;
    if (g_pw_class_idx_found && g_pw_class_idx_ref != LUA_NOREF) {
      lua_rawgeti(L, LUA_REGISTRYINDEX, g_pw_class_idx_ref);
      if (lua_isfunction(L, -1))
        class_idx = lua_gettop(L);
      else
        lua_pop(L, 1);
    }
    if (g_opt_flush_fast) {
      /* Opt 46A: Check inst.OnPhysicsWake directly first, then check
         inst.components using per-component-metatable cache (g_pw_mt_cache). */
      rc = starvejit_has_child_field_ex(L, ents_idx, guid, "OnPhysicsWake",
                                        NULL, class_idx, "_");
      if (rc == 0) {
        int crc = sj_pw_check_components_cached(L, ents_idx, guid, class_idx);
        if (crc == 1)
          rc = 0;
        else if (crc == 0)
          rc = 1;
        else
          rc = starvejit_has_child_field_ex(L, ents_idx, guid, "OnPhysicsWake",
                                            "components", class_idx, "_");
      }
    } else {
      rc = starvejit_has_child_field_ex(L, ents_idx, guid, "OnPhysicsWake",
                                        "components", class_idx, "_");
    }
  }
#else
  (void)sj_pw_discover_class_index;
  (void)sj_pw_discover_class_index_gctab;
  (void)sj_pw_check_components_cached;
  rc = starvejit_has_child_field(L, ents_idx, guid, "OnPhysicsWake", "components");
#endif

  lua_settop(L, top);
  if (__builtin_expect(pw_t0 != 0, 0)) {
    g_prof_empu.ns_pw_skip += sj_prof_now_ns() - pw_t0;
    if (rc <= 0) g_prof_empu.pw_skip++;
    else g_prof_empu.pw_lua++;
  }
  if (rc <= 0)
    return 1;
run_lua:
  /* R3 P1-5: Invalidate batch AND suspend g_flush_wake_batch BEFORE Lua runs so
     re-entrant transitions inside OnPhysicsWake never read/populate batch caches;
     sj_phys_update_active_hook restores saved_b and re-invalidates on return. */
  g_pw_lua_ran_seq++;
  sj_flush_batch_invalidate_lua();
  g_flush_wake_batch = NULL;
  return 0;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API int sj_opt_ut_try_skip_pw_capi_only(void *phys_comp, int in_batch,
                                               int pw_verified, int pw_recheck,
                                               int flush_fast, int empu_v2,
                                               int *pw_verified_out)
{
  const uint8_t *p = (const uint8_t *)phys_comp;
  const uint8_t *ent = p ? *(const uint8_t *const *)(p + 0x18) : NULL;
  const uint8_t *sim = ent ? *(const uint8_t *const *)(ent + 0xc8) : NULL;
  lua_State *L = sim ? *(lua_State *const *)(sim + 0xd8) : NULL;
  SjFlushWakeBatch batch;
  SjFlushWakeBatch *saved_b = g_flush_wake_batch;
  int saved_r28 = g_opt_empu_phase_a_r28;
  int saved_ff = g_opt_flush_fast;
  int saved_v2 = g_opt_empu_v2;
  int rc;
  memset(&batch, 0, sizeof(batch));
  batch.L = (void *)L;
  batch.pw_verified = pw_verified;
  batch.pw_recheck = pw_recheck;
  g_flush_wake_batch = in_batch ? &batch : NULL;
  g_opt_empu_phase_a_r28 = 0;
  g_opt_flush_fast = flush_fast;
  g_opt_empu_v2 = empu_v2;
  rc = sj_try_skip_on_physics_wake(phys_comp);
  g_flush_wake_batch = saved_b;
  g_opt_empu_phase_a_r28 = saved_r28;
  g_opt_flush_fast = saved_ff;
  g_opt_empu_v2 = saved_v2;
  if (pw_verified_out)
    *pw_verified_out = batch.pw_verified;
  return rc;
}
#endif

#ifndef STARVEJIT_OPT_UNIT_TEST
static int install_opt_phys_wake_skip(void)
{
  /* Exact 27 bytes at 0x1295c8..0x1295e2 in cPhysicsComponent::UpdateActiveState */
  static const uint8_t p_wake[27] = {
    0x48,0x8b,0x43,0x18,
    0x48,0x8d,0x15,0xe1,0xbe,0x31,0x00,
    0x48,0x8b,0xa8,0xc8,0x00,0x00,0x00,
    0x48,0x8b,0xbd,0xd8,0x00,0x00,0x00,
    0xeb,0x86
  };
  uint8_t *stub;
  uintptr_t fn_skip = (uintptr_t)sj_try_skip_on_physics_wake;
  uintptr_t str_addr = g_opt_pie + DST_OFF_STR_ON_PHYSICS_WAKE;
  intptr_t rel_skip, rel_cont;
  int32_t r32_skip, r32_cont;

  if (!opt_verify_bytes(DST_OFF_PHYS_WAKE_SITE, p_wake, sizeof(p_wake), "phys_wake_skip"))
    return 0;

  stub = opt_tramp_alloc(64);
  if (!stub) return 0;

  /* Stub (56 bytes):
       mov rdi, rbx
       movabs rax, sj_try_skip_on_physics_wake
       call rax
       test eax, eax
       jnz 0x12953f
       mov rax, [rbx+0x18]
       movabs rdx, g_opt_pie + 0x4454b4
       mov rbp, [rax+0xc8]
       mov rdi, [rbp+0xd8]
       jmp 0x129569 */
  rel_skip = (intptr_t)((g_opt_pie + DST_OFF_PHYS_WAKE_SKIP_RET) - (uintptr_t)(stub + 23));
  rel_cont = (intptr_t)((g_opt_pie + DST_OFF_PHYS_WAKE_CONT) - (uintptr_t)(stub + 56));
  if (rel_skip < INT32_MIN || rel_skip > INT32_MAX ||
      rel_cont < INT32_MIN || rel_cont > INT32_MAX)
    return 0;
  r32_skip = (int32_t)rel_skip;
  r32_cont = (int32_t)rel_cont;

  memset(stub, 0x90, 64);
  stub[0]  = 0x48; stub[1]  = 0x89; stub[2]  = 0xdf;
  stub[3]  = 0x48; stub[4]  = 0xb8;
  memcpy(stub + 5, &fn_skip, sizeof(fn_skip));
  stub[13] = 0xff; stub[14] = 0xd0;
  stub[15] = 0x85; stub[16] = 0xc0;
  stub[17] = 0x0f; stub[18] = 0x85;
  memcpy(stub + 19, &r32_skip, sizeof(r32_skip));
  stub[23] = 0x48; stub[24] = 0x8b; stub[25] = 0x43; stub[26] = 0x18;
  stub[27] = 0x48; stub[28] = 0xba;
  memcpy(stub + 29, &str_addr, sizeof(str_addr));
  stub[37] = 0x48; stub[38] = 0x8b; stub[39] = 0xa8;
  stub[40] = 0xc8; stub[41] = 0x00; stub[42] = 0x00; stub[43] = 0x00;
  stub[44] = 0x48; stub[45] = 0x8b; stub[46] = 0xbd;
  stub[47] = 0xd8; stub[48] = 0x00; stub[49] = 0x00; stub[50] = 0x00;
  stub[51] = 0xe9;
  memcpy(stub + 52, &r32_cont, sizeof(r32_cont));

  if (opt_patch_mid_jmp(DST_OFF_PHYS_WAKE_SITE, p_wake, sizeof(p_wake),
                        stub, 11, "phys_wake_skip")) {
    g_phys_wake_skip_installed = 1;
    return 1;
  }
  return 0;
}

#else

static int install_opt_phys_wake_skip(void)
{
  return 0;
}

#endif /* !STARVEJIT_OPT_UNIT_TEST */

#else

static int install_opt_phys_wake_skip(void)
{
  return 0;
}

#endif /* STARVEJIT_HAS_TABLE_HELPERS */

