/* =========================================================================
** Opt 13 + Opt 27 + Opt 35: Direct-to-Native C++ JIT Intrinsics (130 Methods)
** ========================================================================= */

static int g_opt_netvar_on = 0;
static int g_direct_bridge_ready = 0;
static int g_direct_bridge_count = 0;
static int g_direct_bridge_r8_on = 1;

/* Exact match to Klei StringHash (0x34bbf0): lowercase SDBM up to NUL. */
static uint32_t sj_dst_string_hash(const char *s, size_t len)
{
#ifndef STARVEJIT_OPT_UNIT_TEST
  if (g_opt_opt75a_r34)
    return sj_nv_hash_cached(g_nv_hash_cache, s, len);
#endif
  return sj_string_hash_fast_len(s, len);
}

/* Opt 27 pure conversion / clamping kernels (unit-tested in r6). */
SJ_OPT_API int32_t sj_dir_clamp_sort_order(int32_t v)
{
  if (v < -3) return -3;
  if (v > 3) return 3;
  return v;
}

SJ_OPT_API int32_t sj_dir_clamp_final_offset(int32_t v)
{
  if (v < -7) return -7;
  if (v > 7) return 7;
  return v;
}

/* Exact match to Light::SetColour (0xff92d..0xffa18). */
SJ_OPT_API uint8_t sj_dir_light_colour_byte(double v)
{
  float f = (float)v * 255.0f + 0.5f;
  if (!(255.0f > f)) return 0xffu; /* covers f >= 255.0f and NaN */
  if (f > 0.0f) return (uint8_t)(int)f;
  return 0u;
}

/* Opt 35: Exact match to AnimState::SetAddColour / SetMultColour (0xd8c49..0xd8d74). */
SJ_OPT_API uint32_t sj_anim_pack_rgba(double r, double g, double b, double a)
{
  uint32_t rb = (uint32_t)sj_dir_light_colour_byte(r);
  uint32_t gb = (uint32_t)sj_dir_light_colour_byte(g);
  uint32_t bb = (uint32_t)sj_dir_light_colour_byte(b);
  uint32_t ab = (uint32_t)sj_dir_light_colour_byte(a);
  return rb | (gb << 8) | (bb << 16) | (ab << 24);
}

/* Opt 40A/B & Opt 41 pure kernels (unit-tested in r9). */
SJ_OPT_API int sj_tagset_contains_u32(const uint32_t *arr, uint32_t n,
                                      uint32_t target)
{
  uint32_t lo = 0, hi = n;
  if (!arr || n == 0) return 0;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    if (arr[mid] < target)
      lo = mid + 1;
    else
      hi = mid;
  }
  return (lo < n && arr[lo] == target) ? 1 : 0;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API int sj_tagset_try_remove_u32(uint32_t *arr, uint32_t *n_ptr,
                                        uint8_t *dirty_ptr, uint32_t target)
{
  uint32_t n, lo = 0, hi, i;
  if (!arr || !n_ptr) return 0;
  n = *n_ptr;
  if (n == 0) return 0;
  hi = n;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    if (arr[mid] < target)
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo >= n || arr[lo] != target)
    return 0;
  for (i = lo; i + 1u < n; i++)
    arr[i] = arr[i + 1u];
  *n_ptr = n - 1u;
  if (dirty_ptr) *dirty_ptr = 1u;
  return 1;
}
#endif

SJ_OPT_API int sj_anim_colour_unchanged(uint32_t current_rgba, double r,
                                        double g, double b, double a,
                                        uint32_t *out_rgba)
{
  uint32_t packed = sj_anim_pack_rgba(r, g, b, a);
  if (out_rgba) *out_rgba = packed;
  return (packed == current_rgba) ? 1 : 0;
}

/* Opt 58: Bitwise-safe AnimState SetAddColour/SetMultColour RGBA dedup & 1-entry MRU. */
#ifndef STARVEJIT_OPT_UNIT_TEST
typedef struct SjAnimRgbaMru {
  const void *comp;
  uint64_t    r_bits;
  uint64_t    g_bits;
  uint64_t    b_bits;
  uint64_t    a_bits;
  uint32_t    packed_rgba;
  uint32_t    valid;
} SjAnimRgbaMru;
#endif

static inline uint64_t sj_f64_to_u64_bits(double v)
{
  uint64_t u;
  memcpy(&u, &v, sizeof(u));
  return u;
}

SJ_OPT_API int sj_anim_rgba_dedup_raw(uint32_t cur_rgba, double r, double g,
                                      double b, double a, uint32_t *out_rgba)
{
  /* Stock 0xd8c49 clamps NaN to 0xff and 0xb3e50 compares packed uint32_t
     directly against mAddColour (+0xac) / mMultColour (+0xb0), so exact
     packed uint32_t equality is bit-exact! */
  return sj_anim_colour_unchanged(cur_rgba, r, g, b, a, out_rgba);
}

SJ_OPT_API int sj_anim_rgba_mru_hit(const SjAnimRgbaMru *mru, const void *comp,
                                    uint32_t cur_rgba, double r, double g,
                                    double b, double a)
{
  if (!mru || !mru->valid || mru->comp != comp || mru->packed_rgba != cur_rgba)
    return 0;
  return (mru->r_bits == sj_f64_to_u64_bits(r) &&
          mru->g_bits == sj_f64_to_u64_bits(g) &&
          mru->b_bits == sj_f64_to_u64_bits(b) &&
          mru->a_bits == sj_f64_to_u64_bits(a)) ? 1 : 0;
}

SJ_OPT_API void sj_anim_rgba_mru_store(SjAnimRgbaMru *mru, const void *comp,
                                       double r, double g, double b, double a,
                                       uint32_t packed_rgba)
{
  if (!mru) return;
  /* Never cache NaN bit patterns in MRU. */
  if (isnan(r) || isnan(g) || isnan(b) || isnan(a)) {
    mru->valid = 0u;
    return;
  }
  mru->comp = comp;
  mru->r_bits = sj_f64_to_u64_bits(r);
  mru->g_bits = sj_f64_to_u64_bits(g);
  mru->b_bits = sj_f64_to_u64_bits(b);
  mru->a_bits = sj_f64_to_u64_bits(a);
  mru->packed_rgba = packed_rgba;
  mru->valid = 1u;
}

typedef struct SjHashedStr {
  uint32_t hash;
  uint32_t pad;
  const char *str;
} SjHashedStr;

/* Opt 49: Pure HashString 2048-slot intern cache & inline 12-tag SBO/heap
   sorted insert kernels (unit-tested in r11). */
#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_HS_INTERN_CACHE_SIZE 2048u
#define SJ_HS_INTERN_CACHE_MASK (SJ_HS_INTERN_CACHE_SIZE - 1u)

typedef struct SjHsInternSlot {
  uint32_t hash;
  uint32_t pad;
  const char *interned;
} SjHsInternSlot;
#endif

SJ_OPT_API const char *sj_hs_intern_cache_lookup(const SjHsInternSlot *cache,
                                                 uint32_t hash)
{
  const SjHsInternSlot *sl;
  if (!cache || hash == 0u) return NULL;
  sl = &cache[hash & SJ_HS_INTERN_CACHE_MASK];
  return (sl->hash == hash) ? sl->interned : NULL;
}

SJ_OPT_API void sj_hs_intern_cache_store(SjHsInternSlot *cache, uint32_t hash,
                                         const char *interned)
{
  SjHsInternSlot *sl;
  if (!cache || hash == 0u || !interned) return;
  sl = &cache[hash & SJ_HS_INTERN_CACHE_MASK];
  sl->hash = hash;
  sl->interned = interned;
}

/* Pure inline sorted insert into cTagSet (verified against 0x3463f0):
     +0x00..+0x2f : uint32_t inline_buf[12] (SBO)
     +0x30        : uint32_t *ptr (inline_buf or heap)
     +0x38        : uint32_t *heap
     +0x40        : uint32_t count
     +0x44        : uint32_t cap
     +0x48        : uint8_t  dirty
   Returns 1 if handled inline (inserted or already present), 0 if spill/grow needed. */
SJ_OPT_API int sj_tagset_try_insert_inline_u32(uint8_t *tagset, uint32_t hash)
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
  return 1;
}

/* Opt 50A/B: Pure DynamicShadow & AnimState:SetRayTestOnBB/Hide/Show leaf kernels
   (exact match to 0x147f60, 0x147fa0, 0xb5260, 0xb7610, 0xb3590). */
SJ_OPT_API void sj_dynshadow_set_size_raw(uint8_t *comp, float w, float h)
{
  if (!(w == *(const float *)(comp + 0x20))) {
    comp[0x2a] |= 0x02u;
    *(float *)(comp + 0x20) = w;
  }
  if (!(h == *(const float *)(comp + 0x24))) {
    comp[0x2a] |= 0x04u;
    *(float *)(comp + 0x24) = h;
  }
}

__attribute__((target("no-sse")))
SJ_OPT_API void sj_dynshadow_enable_raw(uint8_t *comp, int32_t en)
{
  uint8_t b = en ? 1u : 0u;
  if (comp[0x28] != b) {
    comp[0x2a] ^= 1u;
    comp[0x28] = b;
  }
}

__attribute__((target("no-sse")))
SJ_OPT_API void sj_anim_set_ray_test_on_bb_raw(uint8_t *comp, int32_t en)
{
  uint8_t b = en ? 1u : 0u;
  if (comp[0x98] != b) {
    *(uint32_t *)(comp + 0xa0) ^= 0x10000u;
    comp[0x98] = b;
  }
}

SJ_OPT_API int sj_anim_hide_inline(uint8_t *comp, uint32_t hash,
                                   const char *interned_str)
{
  uint8_t *m_anim = *(uint8_t **)(comp + 0xf0);
  SjHashedStr *beg, *end, *cap;
  size_t n, lo = 0, hi, i;

  if (!m_anim) return 0;
  beg = *(SjHashedStr **)(m_anim + 0x130);
  end = *(SjHashedStr **)(m_anim + 0x138);
  cap = *(SjHashedStr **)(m_anim + 0x140);
  n = (end > beg) ? (size_t)(end - beg) : 0;
  hi = n;

  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    if (beg[mid].hash < hash)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo < n && beg[lo].hash == hash)
    return 1; /* already hidden; dirty bit untouched */
  if (end == cap)
    return 0; /* realloc needed -> fallback to 0xb7610 */

  for (i = n; i > lo; i--)
    beg[i] = beg[i - 1u];
  beg[lo].hash = hash;
  beg[lo].pad = 0;
  beg[lo].str = interned_str;
  *(SjHashedStr **)(m_anim + 0x138) = end + 1;
  *(uint32_t *)(comp + 0xa0) |= 0x80u;
  return 1;
}

__attribute__((target("no-sse")))
SJ_OPT_API void sj_anim_show_inline(uint8_t *comp, uint32_t hash)
{
  uint8_t *m_anim = *(uint8_t **)(comp + 0xf0);
  SjHashedStr *beg, *end;
  size_t n, lo = 0, hi, i;

  if (!m_anim) return;
  beg = *(SjHashedStr **)(m_anim + 0x130);
  end = *(SjHashedStr **)(m_anim + 0x138);
  n = (end > beg) ? (size_t)(end - beg) : 0;
  hi = n;

  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    if (beg[mid].hash < hash)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo >= n || beg[lo].hash != hash)
    return; /* not hidden; dirty bit untouched */

  for (i = lo; i + 1u < n; i++) {
    uint64_t *dst = (uint64_t *)(void *)&beg[i];
    const uint64_t *src = (const uint64_t *)(const void *)&beg[i + 1u];
    dst[0] = src[0];
    dst[1] = src[1];
  }
  *(SjHashedStr **)(m_anim + 0x138) = end - 1;
  *(uint32_t *)(comp + 0xa0) |= 0x80u;
}

#if !defined(STARVEJIT_OPT_UNIT_TEST) && defined(STARVEJIT_HAS_DIRECT_CFUNC)

/* ComponentProxy::Resolve() matching Transform/Physics/AnimState/Map.
   Macro form ensures always-inline across both normal and target("no-sse") leaves.
   Returns NULL WITHOUT mutating proxy on stale/invalid component so caller
   returns -1 and deopts cleanly to Klei's original warning + traceback path. */
#define SJ_RESOLVE_COMP_PROXY(proxy_ptr, comp_out) do { \
  uint8_t *_p = (uint8_t *)(proxy_ptr); \
  uint8_t *_comp = *(uint8_t **)(_p + 0x08); \
  if (_comp) { \
    uint8_t *_sim = *(uint8_t **)(_p + 0x10); \
    if (_sim) { \
      uint32_t _step = *(const uint32_t *)(_sim + 0xa8); \
      if (_step > *(const uint32_t *)(_p + 0x1c)) { \
        uint8_t *_owner = *(uint8_t **)(_comp + 0x18); \
        if (_owner && *(const uint32_t *)(_owner + 0x08) == *(const uint32_t *)(_p + 0x18)) { \
          *(uint32_t *)(_p + 0x1c) = _step; \
        } else { \
          _comp = NULL; \
        } \
      } \
    } \
  } \
  (comp_out) = _comp; \
} while (0)

static inline __attribute__((always_inline)) uint8_t *
sj_resolve_comp_proxy(uint8_t *proxy)
{
  uint8_t *comp;
  SJ_RESOLVE_COMP_PROXY(proxy, comp);
  return comp;
}

/* --- Transform (4 intrinsics) --- */

static int32_t sj_dir_transform_get_world_pos(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  void *vfn;
  const float *pos;
  if (!comp) return -1;
  vfn = (*(void *const *const *)comp)[0xf8 / sizeof(void *)];
  if (vfn != (void *)(g_opt_pie + DST_OFF_DB_TRANSFORM_WPOS_VFN))
    return -1;
  pos = (const float *)(comp + 0x50);
  out[0] = (double)pos[0];
  out[1] = (double)pos[1];
  out[2] = (double)pos[2];
  return 0;
}

SJ_OPT_API int sj_phys_should_be_active(const uint8_t *phys);

/* Opt 64A + STARVEJIT-31: Mandatory leaf-C zero-Lua-reentry guard for
   Transform:SetPosition and Physics:Teleport (0x150cb0 / 0x1296b0). */
static inline int sj_dir_setpos_check_leaf_safe(const uint8_t *tr,
                                                const uint8_t *phys,
                                                float fx, float fy, float fz)
{
  return sj_dir_setpos_check_leaf_safe_impl(tr, phys, fx, fy, fz);
}

/* Opt 64A: Mandatory leaf-C guard for Physics velocity/damping setters that
   tail-call 0x128750 -> 0x1440e0 (cPhysicsWaker -> 0x12ac30 -> OnPhysicsWake). */
static inline int sj_phys_vel_is_leaf_safe(const uint8_t *comp)
{
  const uint8_t *waker = *(const uint8_t *const *)(comp + 0x20);
  return sj_phys_vel_is_leaf_safe_decide(waker != NULL,
                                         (waker && waker[0x68] != 0u) ? 1 : 0);
}

static int32_t sj_dir_transform_set_pos(void *proxy, double x, double y, double z)
{
  typedef void (*phys_setpos_fn)(void *phys, const float *pos, int flag);
  typedef void (*tr_setpos_fn)(void *comp, const float *pos);
  float fx = (float)x, fy = (float)y, fz = (float)z;
  uint8_t *comp;
  void *phys;
  float pos[3];
  if (!(fabsf(fx) <= FLT_MAX && fabsf(fy) <= FLT_MAX && fabsf(fz) <= FLT_MAX))
    return -1;
  comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  phys = *(void **)(comp + 0x28);
  if (!sj_dir_setpos_check_leaf_safe(comp, (const uint8_t *)phys, fx, fy, fz))
    return -1;
  pos[0] = fx; pos[1] = fy; pos[2] = fz;
  if (phys)
    ((phys_setpos_fn)(g_opt_pie + DST_OFF_DB_PHYS_SETPOS_FN))(phys, pos, 1);
  else
    ((tr_setpos_fn)(g_opt_pie + DST_OFF_DB_TRANSFORM_SETPOS_FN))(comp, pos);
  return 0;
}

static int32_t sj_dir_transform_get_rot(void *proxy, double *out)
{
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float rad, deg2rad;
  if (!comp) return -1;
  rad = *(const float *)(comp + 0x88);
  deg2rad = *(const float *)(g_opt_pie + DST_OFF_DB_DEG2RAD_F32);
  out[0] = (double)(rad / deg2rad);
  return 1;
}

static int32_t sj_dir_transform_set_rot(void *proxy, double deg)
{
  typedef void (*tr_setrot_fn)(void *comp, int a, int b, float deg_f);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  if (!sj_dir_setrot_check_leaf_safe_impl(comp))
    return -1; /* v1.1.7: platform children or enabled cPhysicsWaker -> deopt */
  ((tr_setrot_fn)(g_opt_pie + DST_OFF_DB_TRANSFORM_SETROT_FN))(comp, 1, 1, (float)deg);
  return 0;
}

/* --- Entity (7 intrinsics; NOFPR leaves compiled strictly no-sse!) --- */

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_has_tag(void *proxy, uint32_t hash)
{
  uint8_t *ent;
  uint32_t n, lo, hi;
  const uint32_t *base;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  n = *(const uint32_t *)(ent + 0x160);
  if (n == 0) return 0;
  base = *(const uint32_t *const *)(ent + 0x150);
  lo = 0;
  hi = n;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    if (base[mid] < hash)
      lo = mid + 1;
    else
      hi = mid;
  }
  return (lo < n && base[lo] == hash) ? 1 : 0;
}

static SjHsInternSlot g_hs_intern_cache[SJ_HS_INTERN_CACHE_SIZE];

static const char *sj_hs_intern_cached(uint32_t h, const char *s)
{
  typedef void (*hs_ctor_fn)(void *hs, const char *str);
  const char *cached;
  SjHashedStr hs;

  if (h == 0u)
    return *(const char *const *)(g_opt_pie + DST_OFF_DB_EMPTY_STR_PTR);
  cached = sj_hs_intern_cache_lookup(g_hs_intern_cache, h);
  if (cached)
    return cached;
  hs.hash = 0;
  hs.pad = 0;
  hs.str = *(const char *const *)(g_opt_pie + DST_OFF_DB_EMPTY_STR_PTR);
  ((hs_ctor_fn)(g_opt_pie + DST_OFF_DB_HASHSTR_CTOR_REG))(&hs, s);
  if (hs.hash == h && hs.str != NULL)
    sj_hs_intern_cache_store(g_hs_intern_cache, h, hs.str);
  return hs.str;
}

static SjTagAddSlot g_tag_add_cache[SJ_TAG_ADD_CACHE_SIZE];

static int32_t sj_dir_ent_add_tag(void *proxy, const char *tag_str)
{
  typedef void (*hs_ctor_fn)(void *hs, const char *s);
  typedef void (*tagset_add_fn)(void *tagset, const void *hs);
  struct { uint32_t hash; uint32_t pad; const char *str; } hs;
  uint8_t *ent;
  uint32_t n, h;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;

  if (g_opt_addtag_v2 && g_opt_addtag_fast) {
    /* Opt 68B: Unified pointer-indexed (hash + interned StringTable ptr) cache
       + single-binary-search merged presence check & inline sorted insert. */
    const char *istr = NULL;
    int rc;
    if (!tag_str || !tag_str[0]) {
      h = 0u;
      istr = *(const char *const *)(g_opt_pie + DST_OFF_DB_EMPTY_STR_PTR);
    } else if (!sj_tag_add_cache_lookup_r25(g_tag_add_cache, tag_str, &h, &istr)) {
      const unsigned char *p = (const unsigned char *)tag_str;
      size_t len = 0;
      h = 0u;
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
      istr = sj_hs_intern_cached(h, tag_str);
      if (istr)
        sj_tag_add_cache_store_r25(g_tag_add_cache, tag_str, len, h, istr);
    }
    rc = sj_tagset_add_merged_u32(ent + 0x120, h);
    if (rc == 1)
      return 0; /* already present -> skip invalidating ent+0x100/0x108 */
    if (rc == 0) {
      hs.hash = h;
      hs.pad = 0;
      hs.str = istr;
      ((tagset_add_fn)(g_opt_pie + DST_OFF_DB_TAGSET_ADD))(ent + 0x120, &hs);
    }
    *(uint64_t *)(ent + 0x100) = UINT64_MAX;
    *(uint64_t *)(ent + 0x108) = UINT64_MAX;
    if (g_opt_opt75b_r34)
      (void)sj_fe_bloom_add_tag_r34(&g_fe_added_bloom_r34, &g_fe_cell_epoch, h);
    else
      sj_fe_global_inval_r34();
    return 0;
  }

  h = sj_gcstr_strdata_hash_r34(tag_str);
  n = *(const uint32_t *)(ent + 0x160);
  if (n > 0) {
    const uint32_t *base = *(const uint32_t *const *)(ent + 0x150);
    if (sj_tagset_contains_u32(base, n, h))
      return 0;
  }

  if (g_opt_addtag_fast) {
    /* Opt 49: Register in global StringTable ONLY on 2048-entry cache miss,
       then inline sorted SBO/heap insert (calling 0x3463f0 ONLY on spill/grow). */
    const char *istr = sj_hs_intern_cached(h, tag_str);
    if (!sj_tagset_try_insert_inline_u32(ent + 0x120, h)) {
      hs.hash = h;
      hs.pad = 0;
      hs.str = istr;
      ((tagset_add_fn)(g_opt_pie + DST_OFF_DB_TAGSET_ADD))(ent + 0x120, &hs);
    }
  } else {
    hs.hash = 0;
    hs.pad = 0;
    hs.str = *(const char *const *)(g_opt_pie + DST_OFF_DB_EMPTY_STR_PTR);
    ((hs_ctor_fn)(g_opt_pie + DST_OFF_DB_HASHSTR_CTOR_REG))(&hs, tag_str);
    ((tagset_add_fn)(g_opt_pie + DST_OFF_DB_TAGSET_ADD))(ent + 0x120, &hs);
  }
  *(uint64_t *)(ent + 0x100) = UINT64_MAX;
  *(uint64_t *)(ent + 0x108) = UINT64_MAX;
  if (g_opt_opt75b_r34)
    (void)sj_fe_bloom_add_tag_r34(&g_fe_added_bloom_r34, &g_fe_cell_epoch, h);
  else
    sj_fe_global_inval_r34();
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_remove_tag(void *proxy, uint32_t hash)
{
  uint8_t *ent;
  uint32_t n, lo, hi, i;
  uint32_t *base;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  /* Opt 40B: Pure-GPR O(log N) binary search with early-exit when absent
     (eliminates 95%+ of SGTagsToEntTags RemoveTag calls in ~2ns, zero XMM). */
  n = *(const uint32_t *)(ent + 0x160);
  if (n == 0) return 0;
  base = *(uint32_t **)(ent + 0x150);
  lo = 0;
  hi = n;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    if (base[mid] < hash)
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo >= n || base[lo] != hash)
    return 0;
  for (i = lo; i + 1u < n; i++)
    base[i] = base[i + 1u];
  *(uint32_t *)(ent + 0x160) = n - 1u;
  ent[0x168] = 1u;
  *(uint64_t *)(ent + 0x100) = UINT64_MAX;
  *(uint64_t *)(ent + 0x108) = UINT64_MAX;
  if (!g_opt_opt75b_r34)
    sj_fe_global_inval_r34();
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_is_valid(void *proxy)
{
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  return (ent[0x1f4] == 0) ? 1 : 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_is_visible(void *proxy)
{
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 2; /* nil (Klei returns 0 Lua values on invalid entity) */
  return (ent[0xf8] != 0) ? 1 : 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_is_awake(void *proxy)
{
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  return (ent[0x1ac] == 0) ? 1 : 0;
}

static int32_t sj_dir_ent_get_guid(void *proxy, double *out)
{
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0; /* nil */
  out[0] = (double)(*(const uint32_t *)(ent + 0x08));
  return 1;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_show(void *proxy)
{
  typedef void (*ent_setvis_fn)(void *ent, uint8_t vis);
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  /* 0x1aa0e0 -> 0x1aa070 verified pure-GPR (0 XMM insns, 0 external calls). */
  ((ent_setvis_fn)(g_opt_pie + DST_OFF_DB_ENTITY_SETVIS_FN))(ent, 1);
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_hide(void *proxy)
{
  typedef void (*ent_setvis_fn)(void *ent, uint8_t vis);
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent) return 0;
  ((ent_setvis_fn)(g_opt_pie + DST_OFF_DB_ENTITY_SETVIS_FN))(ent, 0);
  return 0;
}

static int32_t sj_dir_ent_set_pristine(void *proxy)
{
  uint8_t *ent;
  SJ_RESOLVE_ENTITY_PROXY(proxy, ent);
  if (!ent || *(void *const *)(ent + 0x1b8) == NULL) return 0;
  ((ent_void_fn)(g_opt_pie + DST_OFF_ENT_SET_PRISTINE))(ent);
  return 0;
}

/* --- TheSim (3 intrinsics) --- */

static double sj_dir_sim_get_tick(void *proxy)
{
  const uint8_t *sim = *(const uint8_t *const *)proxy;
  return (double)(*(const uint32_t *)(sim + 0xb8));
}

static double sj_dir_sim_get_step(void *proxy)
{
  const uint8_t *sim = *(const uint8_t *const *)proxy;
  return (double)(*(const uint32_t *)(sim + 0xa8));
}

static double sj_dir_sim_get_tick_time(void *proxy)
{
  (void)proxy;
  return *(const double *)(g_opt_pie + DST_OFF_DB_TICK_TIME_F64);
}

/* --- Physics (10 intrinsics) --- */

static int32_t sj_dir_phys_set_motor_vel(void *proxy, double x, double y, double z)
{
  typedef void (*phys_mvel_fn)(void *comp, const float *vel);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  float vel[3];
  if (!comp || !sj_phys_vel_is_leaf_safe(comp)) return -1;
  vel[0] = (float)x; vel[1] = (float)y; vel[2] = (float)z;
  ((phys_mvel_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETMVEL_FN))(comp, vel);
  return 0;
}

static int32_t sj_dir_phys_get_motor_speed(void *proxy, double *out)
{
  typedef float (*phys_mspd_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)((phys_mspd_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_GETMSPD_FN))(comp);
  return 1;
}

static int32_t sj_dir_phys_set_coll_mask(void *proxy, int32_t mask)
{
  typedef void (*phys_setcmask_fn)(void *comp, int16_t mask);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_setcmask_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETCMASK_FN))(comp, (int16_t)mask);
  return 0;
}

static int32_t sj_dir_phys_collides_with(void *proxy, int32_t mask)
{
  typedef void (*phys_setcmask_fn)(void *comp, int16_t mask);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint16_t cur;
  if (!comp) return -1;
  cur = *(const uint16_t *)(comp + 0xac);
  ((phys_setcmask_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETCMASK_FN))(
      comp, (int16_t)(uint16_t)(cur | (uint16_t)mask));
  return 0;
}

static int32_t sj_dir_phys_clear_collides_with(void *proxy, int32_t mask)
{
  typedef void (*phys_setcmask_fn)(void *comp, int16_t mask);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint16_t cur;
  if (!comp) return -1;
  cur = *(const uint16_t *)(comp + 0xac);
  ((phys_setcmask_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETCMASK_FN))(
      comp, (int16_t)(uint16_t)(cur & (uint16_t)(~mask)));
  return 0;
}

static int32_t sj_dir_phys_clear_coll_mask(void *proxy)
{
  typedef void (*phys_setcmask_fn)(void *comp, int16_t mask);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_setcmask_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETCMASK_FN))(comp, 0);
  return 0;
}

static int32_t sj_dir_phys_stop(void *proxy)
{
  typedef void (*phys_void_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp || !sj_phys_vel_is_leaf_safe(comp)) return -1;
  ((phys_void_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_STOP_FN))(comp);
  return 0;
}

static int32_t sj_dir_phys_set_motor_vel_override(void *proxy, double x,
                                                  double y, double z)
{
  typedef void (*phys_mvel_fn)(void *comp, const float *vel);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  float vel[3];
  if (!comp || !sj_phys_vel_is_leaf_safe(comp)) return -1;
  vel[0] = (float)x; vel[1] = (float)y; vel[2] = (float)z;
  ((phys_mvel_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETMVELOVR_FN))(comp, vel);
  return 0;
}

static int32_t sj_dir_phys_clear_motor_vel_override(void *proxy)
{
  typedef void (*phys_void_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp || !sj_phys_vel_is_leaf_safe(comp)) return -1;
  ((phys_void_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_CLRMVELOVR_FN))(comp);
  return 0;
}

static int32_t sj_dir_phys_teleport(void *proxy, double x, double y, double z)
{
  typedef void (*phys_setpos_fn)(void *phys, const float *pos, int flag);
  typedef void (*phys_void_fn)(void *comp);
  float fx = (float)x, fy = (float)y, fz = (float)z;
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  float pos[3];
  if (!comp) return -1;
  if (!(fabsf(fx) <= FLT_MAX && fabsf(fy) <= FLT_MAX && fabsf(fz) <= FLT_MAX))
    return -1;
  if (!sj_dir_setpos_check_leaf_safe(*(const uint8_t *const *)(comp + 0x28),
                                     comp, fx, fy, fz))
    return -1;
  pos[0] = fx; pos[1] = fy; pos[2] = fz;
  ((phys_setpos_fn)(g_opt_pie + DST_OFF_DB_PHYS_SETPOS_FN))(comp, pos, 1);
  ((phys_void_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_TELEPOST_FN))(comp);
  return 0;
}

/* --- AnimState (2 intrinsics) --- */

__attribute__((target("no-sse")))
static int32_t sj_dir_anim_is_current_animation(void *proxy, uint32_t hash)
{
  uint8_t *comp;
  SJ_RESOLVE_COMP_PROXY(proxy, comp);
  if (!comp) return -1;
  return (*(const uint32_t *)(comp + 0x30) == hash) ? 1 : 0;
}

static int32_t sj_dir_anim_done(void *proxy)
{
  typedef uint8_t (*anim_done_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  return ((anim_done_fn)(g_opt_pie + DST_OFF_DB_ANIM_ANIMDONE_FN))(comp) ? 1 : 0;
}

/* --- Map (2 intrinsics) --- */

static double sj_dir_map_get_tile_at_point(void *proxy, double x, double y, double z)
{
  typedef uint16_t (*map_tile_fn)(void *map, const float *pos);
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  if (!map) return 0.0;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  return (double)((map_tile_fn)(g_opt_pie + DST_OFF_DB_MAP_GETTILEATPT_FN))(map, pos);
}

static int32_t sj_dir_map_is_visual_ground_at_point(void *proxy, double x,
                                                    double y, double z)
{
  typedef uint8_t (*map_visgnd_fn)(void *map, const float *pos);
  uint8_t *map = sj_resolve_comp_proxy((uint8_t *)proxy);
  float pos[3];
  if (!map) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  return ((map_visgnd_fn)(g_opt_pie + DST_OFF_DB_MAP_ISVISGNDATPT_FN))(map, pos) ? 1 : 0;
}

/* --- Scalar net_* (10 value() + 10 set() = 20 intrinsics) --- */

static inline void sj_nv_push_dirty_vec(void **owner_slot)
{
  typedef void (*vec_realloc_ins_fn)(void *vec, void **pos, void **val_ptr);
  void **vec = (void **)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_BEGIN);
  void **finish = (void **)vec[1];
  void **end_cap = (void **)vec[2];
  if (finish != end_cap) {
    *finish = *owner_slot;
    vec[1] = (void *)(finish + 1);
  } else {
    ((vec_realloc_ins_fn)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_REALLOC))(
        (void *)vec, finish, owner_slot);
  }
}

static void sj_nv_mark_dirty_and_queue(uint8_t *nv)
{
  uint8_t *owner = *(uint8_t **)(nv + 0x30);
  /* Opt 47A: Eventless NetVars (event_name.len == 0) only need replication bits
     (0x02 | 0x08) and owner[0x1a9] |= 0x02; skip bit 0x01, dirty_nv_vec push,
     lazy SjEntNetCache allocation, and ev_dirty_list completely! */
  if (g_opt_netvar_on && g_opt_netvar_evfast && !sj_nv_has_event_name(nv)) {
    nv[0x08] = 0x0au;
    if (!owner) return;
    owner[0x1a9] |= 0x02u;
    {
      SjEntNetCache *c = sj_ent_cache_get(owner, 0);
      if (c) sj_ent_cache_on_set(c, nv);
    }
    return;
  }
  nv[0x08] = 0x0bu;
  if (g_opt_netvar_on) {
    if (!owner) return;
    owner[0x1a9] |= 0x02u;
    {
      SjEntNetCache *c = sj_ent_cache_get(owner, 0);
      if (g_opt_nv_spawn_r27 &&
          sj_nv_preflush_should_skip_cache_r27(owner[0x1aa], c != NULL)) {
        int already_q = 0;
        int tracked = g_opt_emwu_preflush_r31
            ? sj_preflush_buf_record_r31(&g_preflush_ev_buf, owner, nv, &already_q)
            : 0;
        if (!tracked || !already_q) {
          void ***q_beg = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_BEGIN);
          void ***q_end = (void ***)(g_opt_pie + DST_OFF_DIRTY_NV_VEC_END);
          if (*q_end == *q_beg || *(*q_end - 1) != (void *)owner)
            sj_nv_push_dirty_vec((void **)(nv + 0x30));
        }
        return;
      }
      if (!c) {
        c = sj_ent_cache_get(owner, 1);
        if (c) sj_preflush_buf_drain_to_cache_r31(c, owner);
      }
      if (c) {
        if (!c->in_wall_queue) {
          sj_nv_push_dirty_vec((void **)(nv + 0x30));
          c->in_wall_queue = 1;
        }
        sj_ent_cache_on_set(c, nv);
      } else {
        sj_nv_push_dirty_vec((void **)(nv + 0x30));
      }
    }
  } else {
    sj_nv_push_dirty_vec((void **)(nv + 0x30));
  }
}

static double sj_dir_nv_float_val(void *nv)
{
  return (double)(*(const float *)((const uint8_t *)nv + 0x38));
}

static int32_t sj_dir_nv_float_set(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  float fv, old;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_FLOAT)
    return -1;
  fv = (float)v;
  old = *(const float *)(n + 0x38);
  if (!(fv == old)) {
    *(float *)(n + 0x38) = fv;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

static double sj_dir_nv_u8_val(void *nv)
{
  return (double)(*(const uint8_t *)((const uint8_t *)nv + 0x38));
}

static int32_t sj_dir_nv_byte_set(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  uint8_t val;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_BYTE)
    return -1;
  val = (uint8_t)(int32_t)v;
  if (n[0x38] != val) {
    n[0x38] = val;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

static int32_t sj_dir_nv_tinybyte_set(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  uint8_t val;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_TINYBYTE)
    return -1;
  val = (uint8_t)(int32_t)v;
  if (n[0x38] != val) {
    n[0x38] = val;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

static int32_t sj_dir_nv_smallbyte_set(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  uint8_t val;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_SMALLBYTE)
    return -1;
  val = (uint8_t)(int32_t)v;
  if (n[0x38] != val) {
    n[0x38] = val;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

static double sj_dir_nv_shortint_val(void *nv)
{
  return (double)(*(const int16_t *)((const uint8_t *)nv + 0x38));
}

static int32_t sj_dir_nv_shortint_set(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  int16_t val;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_SHORTINT)
    return -1;
  val = (int16_t)(int32_t)v;
  if (*(const int16_t *)(n + 0x38) != val) {
    *(int16_t *)(n + 0x38) = val;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

static double sj_dir_nv_ushortint_val(void *nv)
{
  return (double)(*(const uint16_t *)((const uint8_t *)nv + 0x38));
}

static int32_t sj_dir_nv_ushortint_set(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  uint16_t val;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_USHORTINT)
    return -1;
  val = (uint16_t)(int32_t)v;
  if (*(const uint16_t *)(n + 0x38) != val) {
    *(uint16_t *)(n + 0x38) = val;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

static double sj_dir_nv_int_val(void *nv)
{
  return (double)(*(const int32_t *)((const uint8_t *)nv + 0x38));
}

static int32_t sj_dir_nv_int_set(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  int32_t val;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_INT)
    return -1;
  val = (int32_t)v;
  if (*(const int32_t *)(n + 0x38) != val) {
    *(int32_t *)(n + 0x38) = val;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

static double sj_dir_nv_u32_val(void *nv)
{
  return (double)(*(const uint32_t *)((const uint8_t *)nv + 0x38));
}

static int32_t sj_dir_nv_uint_set(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  uint32_t val;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_UINT)
    return -1;
  val = (uint32_t)(int64_t)v;
  if (*(const uint32_t *)(n + 0x38) != val) {
    *(uint32_t *)(n + 0x38) = val;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_nv_bool_val(void *nv)
{
  const uint8_t *n = (const uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_BOOL)
    return -1;
  return (n[0x38] != 0) ? 1 : 0;
}

static int32_t sj_dir_nv_bool_set(void *nv, int32_t b)
{
  uint8_t *n = (uint8_t *)nv;
  uint8_t val;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_BOOL)
    return -1;
  val = (b != 0) ? 1u : 0u;
  if (n[0x38] != val) {
    n[0x38] = val;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

static int32_t sj_dir_nv_hash_set(void *nv, uint32_t hash)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_HASH)
    return -1;
  if (*(const uint32_t *)(n + 0x38) != hash) {
    *(uint32_t *)(n + 0x38) = hash;
    *(uint32_t *)(n + 0x3c) = 0u;
    *(uint64_t *)(n + 0x40) = 0ULL;
    sj_nv_mark_dirty_and_queue(n);
  } else if (n[0x08] & 0x04u) {
    sj_nv_mark_dirty_and_queue(n);
  }
  return 0;
}

/* --- Opt 39B: Direct-Bridge Scalar net_*:set_local(v) (+10 intrinsics) --- */

static inline void sj_nv_mark_set_local(uint8_t *n)
{
  uint8_t *owner;
  if (n[0x08] != 0x0bu)
    n[0x08] |= 0x0cu;
  owner = *(uint8_t **)(n + 0x30);
  if (owner && g_opt_netvar_on) {
    owner[0x1a8] |= 0x02u;
    SjEntNetCache *c = sj_ent_cache_get(owner, 0);
    if (c) sj_ent_cache_on_set_local(c, n);
  }
}

static int32_t sj_dir_nv_float_set_local(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_FLOAT)
    return -1;
  *(float *)(n + 0x38) = (float)v;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_byte_set_local(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_BYTE)
    return -1;
  n[0x38] = (uint8_t)(int32_t)v;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_tinybyte_set_local(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_TINYBYTE)
    return -1;
  n[0x38] = (uint8_t)(int32_t)v;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_smallbyte_set_local(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_SMALLBYTE)
    return -1;
  n[0x38] = (uint8_t)(int32_t)v;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_shortint_set_local(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_SHORTINT)
    return -1;
  *(int16_t *)(n + 0x38) = (int16_t)(int32_t)v;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_ushortint_set_local(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_USHORTINT)
    return -1;
  *(uint16_t *)(n + 0x38) = (uint16_t)(int32_t)v;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_int_set_local(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_INT)
    return -1;
  *(int32_t *)(n + 0x38) = (int32_t)v;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_uint_set_local(void *nv, double v)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_UINT)
    return -1;
  *(uint32_t *)(n + 0x38) = (uint32_t)(int64_t)v;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_bool_set_local(void *nv, int32_t b)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_BOOL)
    return -1;
  n[0x38] = (b != 0) ? 1u : 0u;
  sj_nv_mark_set_local(n);
  return 0;
}

static int32_t sj_dir_nv_hash_set_local(void *nv, uint32_t hash)
{
  uint8_t *n = (uint8_t *)nv;
  if (*(const uintptr_t *)n != g_opt_pie + DST_OFF_NV_VTBL_HASH)
    return -1;
  *(uint32_t *)(n + 0x38) = hash;
  *(uint32_t *)(n + 0x3c) = 0u;
  *(uint64_t *)(n + 0x40) = 0ULL;
  sj_nv_mark_set_local(n);
  return 0;
}

/* --- Opt 27: Direct-Bridge Round 2 (+42 Verified Leaf Intrinsics) --- */

/* SjHashedStr defined above for unit-testable Opt 50B kernels. */

/* Transform (+6) */
static int32_t sj_dir_transform_set_scale(void *proxy, double sx, double sy, double sz)
{
  typedef void (*tr_setscale_fn)(void *comp, const float *sc);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  const uint8_t *ent;
  float sc[3];
  if (!comp) return -1;
  ent = *(const uint8_t *const *)(comp + 0x18);
  if (ent && *(void *const *)(ent + 0xb0) != *(void *const *)(ent + 0xb8))
    return -1; /* STARVEJIT-AY: Linux UpdateTransform (0x15095d) loops ent->mFollowers -> Lua */
  sc[0] = (float)sx; sc[1] = (float)sy; sc[2] = (float)sz;
  ((tr_setscale_fn)(g_opt_pie + DST_OFF_DB_TRANSFORM_SETSCALE_FN))(comp, sc);
  return 0;
}

static int32_t sj_dir_transform_set_faced_impl(void *proxy, int faced)
{
  typedef void (*tr_setfaced_fn)(void *comp, int faced, int flag);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  int dec;
  if (!comp) return -1;
  dec = sj_dir_setfaced_decide_linux(comp, faced);
  if (dec <= 0)
    return dec;
  ((tr_setfaced_fn)(g_opt_pie + DST_OFF_DB_TRANSFORM_SETFACED_FN))(comp, faced, 0);
  return 0;
}

static int32_t sj_dir_transform_set_nofaced(void *proxy)    { return sj_dir_transform_set_faced_impl(proxy, 4); }
static int32_t sj_dir_transform_set_twofaced(void *proxy)   { return sj_dir_transform_set_faced_impl(proxy, 0); }
static int32_t sj_dir_transform_set_fourfaced(void *proxy)  { return sj_dir_transform_set_faced_impl(proxy, 1); }
static int32_t sj_dir_transform_set_sixfaced(void *proxy)   { return sj_dir_transform_set_faced_impl(proxy, 2); }
static int32_t sj_dir_transform_set_eightfaced(void *proxy) { return sj_dir_transform_set_faced_impl(proxy, 3); }

/* Physics (+6; SetActive & SetDontRemoveOnSleep intentionally excluded — they can invoke Lua OnPhysicsWake) */
static int32_t sj_dir_phys_get_radius(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x30));
  return 1;
}

static int32_t sj_dir_phys_set_mass(void *proxy, double mass)
{
  typedef void (*phys_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_setf_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETMASS_FN))(comp, (float)mass);
  return 0;
}

static int32_t sj_dir_phys_set_cgroup(void *proxy, int32_t grp)
{
  typedef void (*phys_seti_fn)(void *comp, int v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_seti_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETCGROUP_FN))(comp, (int)(int16_t)grp);
  return 0;
}

static int32_t sj_dir_phys_set_friction(void *proxy, double v)
{
  typedef void (*phys_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_setf_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETFRIC_FN))(comp, (float)v);
  return 0;
}

static int32_t sj_dir_phys_set_restitution(void *proxy, double v)
{
  typedef void (*phys_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_setf_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETREST_FN))(comp, (float)v);
  return 0;
}

static int32_t sj_dir_phys_set_damping(void *proxy, double v)
{
  typedef void (*phys_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp || !sj_phys_vel_is_leaf_safe(comp)) return -1;
  ((phys_setf_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETDAMP_FN))(comp, (float)v);
  return 0;
}

/* AnimState (+18) */
static int32_t sj_dir_anim_play_anim1(void *proxy, uint32_t hash)
{
  typedef void (*anim_play_fn)(void *comp, const SjHashedStr *hs, int loop);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = hash; hs.pad = 0; hs.str = NULL;
  ((anim_play_fn)(g_opt_pie + DST_OFF_DB_ANIM_PLAYANIM_FN))(comp, &hs, 0);
  return 0;
}

static int32_t sj_dir_anim_push_anim2(void *proxy, uint32_t hash, int32_t loop)
{
  typedef void (*anim_push_fn)(void *comp, const SjHashedStr *hs, int loop);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = hash; hs.pad = 0; hs.str = NULL;
  ((anim_push_fn)(g_opt_pie + DST_OFF_DB_ANIM_PUSHANIM_FN))(comp, &hs, loop ? 1 : 0);
  return 0;
}

static int32_t sj_dir_anim_set_build(void *proxy, uint32_t hash)
{
  typedef void (*anim_hs_fn)(void *comp, const SjHashedStr *hs);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = hash; hs.pad = 0; hs.str = NULL;
  ((anim_hs_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETBUILD_FN))(comp, &hs);
  return 0;
}

static int32_t sj_dir_anim_set_bank(void *proxy, uint32_t hash)
{
  typedef void (*anim_hs_fn)(void *comp, const SjHashedStr *hs);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = hash; hs.pad = 0; hs.str = NULL;
  ((anim_hs_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETBANK_FN))(comp, &hs);
  return 0;
}

static int32_t sj_dir_anim_set_layer(void *proxy, int32_t layer)
{
  typedef void (*anim_seti_fn)(void *comp, int64_t v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_seti_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETLAYER_FN))(comp, (int64_t)layer);
  return 0;
}

static int32_t sj_dir_anim_pause(void *proxy)
{
  typedef void (*anim_pause_fn)(void *comp, int pause);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_pause_fn)(g_opt_pie + DST_OFF_DB_ANIM_PAUSERES_FN))(comp, 1);
  return 0;
}

static int32_t sj_dir_anim_resume(void *proxy)
{
  typedef void (*anim_pause_fn)(void *comp, int pause);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_pause_fn)(g_opt_pie + DST_OFF_DB_ANIM_PAUSERES_FN))(comp, 0);
  return 0;
}

static int32_t sj_dir_anim_set_percent(void *proxy, const char *anim_str, double pct)
{
  typedef void (*anim_pct_fn)(void *comp, const SjHashedStr *hs, float pct);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = sj_gcstr_strdata_hash_r34(anim_str); hs.pad = 0; hs.str = NULL;
  ((anim_pct_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETPERCENT_FN))(comp, &hs, (float)pct);
  return 0;
}

static int32_t sj_dir_anim_set_time(void *proxy, double t)
{
  typedef void (*anim_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setf_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETTIME_FN))(comp, (float)t);
  return 0;
}

static int32_t sj_dir_anim_set_dt_mult(void *proxy, double m)
{
  typedef void (*anim_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setf_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETDTMUL_FN))(comp, (float)m);
  return 0;
}

static int32_t sj_dir_anim_override_symbol(void *proxy, const char *sym,
                                           const char *build, const char *new_sym)
{
  typedef void (*anim_ovr_fn)(void *comp, const SjHashedStr *s1,
                              const SjHashedStr *s2, const SjHashedStr *s3);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs1, hs2, hs3;
  if (!comp) return -1;
  hs1.hash = sj_gcstr_strdata_hash_r34(sym); hs1.pad = 0; hs1.str = NULL;
  hs2.hash = sj_gcstr_strdata_hash_r34(build); hs2.pad = 0; hs2.str = NULL;
  hs3.hash = sj_gcstr_strdata_hash_r34(new_sym); hs3.pad = 0; hs3.str = NULL;
  ((anim_ovr_fn)(g_opt_pie + DST_OFF_DB_ANIM_OVRSYM_FN))(comp, &hs1, &hs2, &hs3);
  return 0;
}

static int32_t sj_dir_anim_clear_override_symbol(void *proxy, const char *sym)
{
  typedef void (*anim_hs_fn)(void *comp, const SjHashedStr *hs);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = sj_gcstr_strdata_hash_r34(sym); hs.pad = 0; hs.str = NULL;
  ((anim_hs_fn)(g_opt_pie + DST_OFF_DB_ANIM_CLROVRSYM_FN))(comp, &hs);
  return 0;
}

static int32_t sj_dir_anim_set_final_offset(void *proxy, int32_t ofs)
{
  typedef void (*anim_seti_fn)(void *comp, int v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_seti_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETFINOFS_FN))(
      comp, sj_dir_clamp_final_offset(ofs));
  return 0;
}

static int32_t sj_dir_anim_set_sort_order(void *proxy, int32_t ord)
{
  typedef void (*anim_seti_fn)(void *comp, int v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_seti_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETSORTORD_FN))(
      comp, sj_dir_clamp_sort_order(ord));
  return 0;
}

static int32_t sj_dir_anim_set_orientation1(void *proxy, int32_t orient)
{
  typedef void (*anim_orient_fn)(void *comp, int orient, float angle);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_orient_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETORIENT_FN))(comp, orient, 0.0f);
  return 0;
}

static int32_t sj_dir_anim_clear_bloom(void *proxy)
{
  typedef void (*anim_bloom_fn)(void *comp, const char *handle);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  ((anim_bloom_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETBLOOM_FN))(comp, NULL);
  return 0;
}

static int32_t sj_dir_anim_set_bloom(void *proxy, const char *handle)
{
  typedef void (*anim_bloom_fn)(void *comp, const char *handle);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_bloom_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETBLOOM_FN))(comp, handle);
  return 0;
}

static int32_t sj_dir_anim_set_haunted(void *proxy, int32_t haunted)
{
  typedef void (*anim_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setf_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETHAUNT_FN))(comp, haunted ? 1.0f : 0.0f);
  return 0;
}

/* SoundEmitter (+3) */
static int32_t sj_dir_sound_play1(void *proxy, const char *ev_str)
{
  typedef void (*snd_play1_fn)(void *comp, const char *ev, void *unused,
                               int no_auto_kill, float vol);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((snd_play1_fn)(g_opt_pie + DST_OFF_DB_SOUND_PLAY1_FN))(comp, ev_str, NULL, 0, 1.0f);
  return 0;
}

static int32_t sj_dir_sound_kill(void *proxy, const char *name)
{
  typedef void (*snd_kill_fn)(void *comp, const SjHashedStr *hs);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  hs.hash = sj_gcstr_strdata_hash_r34(name); hs.pad = 0; hs.str = NULL;
  ((snd_kill_fn)(g_opt_pie + DST_OFF_DB_SOUND_KILL_FN))(comp, &hs);
  return 0;
}

static int32_t sj_dir_sound_kill_all(void *proxy)
{
  typedef void (*snd_void_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((snd_void_fn)(g_opt_pie + DST_OFF_DB_SOUND_KILLALL_FN))(comp);
  return 0;
}

/* DynamicShadow (+2; SetSize & Enable both inlined) */
static int32_t sj_dir_dynshadow_set_size(void *proxy, double w, double h)
{
  typedef void (*ds_size_fn)(void *comp, float w, float h);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  if (g_opt_spawn_c_direct) {
    sj_dynshadow_set_size_raw(comp, (float)w, (float)h);
  } else {
    ((ds_size_fn)(g_opt_pie + DST_OFF_DB_DYNSHAD_SETSIZE_FN))(comp, (float)w, (float)h);
  }
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_dynshadow_enable(void *proxy, int32_t en)
{
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  sj_dynshadow_enable_raw(comp, en);
  return 0;
}

/* Light (+5) */
static int32_t sj_dir_light_enable(void *proxy, int32_t en)
{
  typedef void (*light_en_fn)(void *comp, uint8_t en);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((light_en_fn)(g_opt_pie + DST_OFF_DB_LIGHT_ENABLE_FN))(comp, (uint8_t)(en ? 1 : 0));
  return 0;
}

static int32_t sj_dir_light_set_radius(void *proxy, double r)
{
  typedef void (*light_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((light_setf_fn)(g_opt_pie + DST_OFF_DB_LIGHT_SETRADIUS_FN))(comp, (float)r);
  return 0;
}

static int32_t sj_dir_light_set_falloff(void *proxy, double f)
{
  typedef void (*light_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((light_setf_fn)(g_opt_pie + DST_OFF_DB_LIGHT_SETFALLOFF_FN))(comp, (float)f);
  return 0;
}

static int32_t sj_dir_light_set_intensity(void *proxy, double v)
{
  typedef void (*light_setf_fn)(void *comp, float v);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((light_setf_fn)(g_opt_pie + DST_OFF_DB_LIGHT_SETINTENS_FN))(comp, (float)v);
  return 0;
}

static int32_t sj_dir_light_set_colour(void *proxy, double r, double g, double b)
{
  typedef void (*light_col_fn)(void *comp, const uint8_t *rgba);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint8_t rgba[4];
  if (!comp) return -1;
  rgba[0] = sj_dir_light_colour_byte(r);
  rgba[1] = sj_dir_light_colour_byte(g);
  rgba[2] = sj_dir_light_colour_byte(b);
  rgba[3] = 0xffu;
  ((light_col_fn)(g_opt_pie + DST_OFF_DB_LIGHT_SETCOLOUR_FN))(comp, rgba);
  return 0;
}

/* MiniMapEntity (+2; SetPriority is inlined pure-GPR NOFPRCLOBBER leaf) */
static int32_t sj_dir_minimap_set_icon(void *proxy, const char *icon)
{
  typedef void (*mm_icon_fn)(void *comp, const char *icon);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((mm_icon_fn)(g_opt_pie + DST_OFF_DB_MINIMAP_SETICON_FN))(comp, icon);
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_minimap_set_priority(void *proxy, int32_t prio)
{
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  uint8_t p = (uint8_t)(int8_t)prio;
  if (!comp) return -1;
  /* Exact match to 0x0dcf20: if (comp[0x20] != p) { comp[0x3a] |= 8; comp[0x20] = p; } */
  if (comp[0x20] != p) {
    comp[0x3a] |= 0x08u;
    comp[0x20] = p;
  }
  return 0;
}

/* --- Opt 35: Direct-Bridge Round 3 (+37 Verified Leaf Intrinsics: 93 -> 130) --- */

/* Entity (+5; SetCanSleep / SetInLimbo / SetClickable are pure-GPR NOFPRCLOBBER) */
__attribute__((target("no-sse")))
static int32_t sj_dir_ent_set_can_sleep(void *proxy, int32_t v)
{
  uint8_t *e;
  SJ_RESOLVE_ENTITY_PROXY(proxy, e);
  if (e)
    e[0x1ae] = v ? e[0x1b3] : 0u;
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_set_in_limbo(void *proxy, int32_t v)
{
  uint8_t *e;
  SJ_RESOLVE_ENTITY_PROXY(proxy, e);
  if (e)
    e[0x1b0] = v ? 1u : 0u;
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_ent_set_clickable(void *proxy, int32_t v)
{
  uint8_t *e;
  SJ_RESOLVE_ENTITY_PROXY(proxy, e);
  if (e)
    e[0x1af] = v ? 1u : 0u;
  return 0;
}

static int32_t sj_dir_ent_set_prefab_name(void *proxy, const char *name)
{
  typedef void (*ent_setstr_fn)(void *ent, const char *s);
  uint8_t *e;
  SJ_RESOLVE_ENTITY_PROXY(proxy, e);
  if (e) {
    if (g_opt_ent_spawn_r23 && name &&
        sj_ent_set_prefab_sso_fast(e, name, sj_gcstr_strdata_hash_r34(name)))
      return 0;
    ((ent_setstr_fn)(g_opt_pie + DST_OFF_DB_ENTITY_SETPREFAB_FN))(e, name);
  }
  return 0;
}

static int32_t sj_dir_ent_set_aabb(void *proxy, double rad, double h)
{
  typedef void (*ent_setaabb_fn)(void *ent, float rad, float h);
  uint8_t *e;
  SJ_RESOLVE_ENTITY_PROXY(proxy, e);
  if (e)
    ((ent_setaabb_fn)(g_opt_pie + DST_OFF_DB_ENTITY_SETAABB_FN))(e, (float)rad, (float)h);
  return 0;
}

/* Transform (+5) */
static int32_t sj_dir_transform_get_facing(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const int32_t *)(comp + 0x190));
  return 1;
}

static int32_t sj_dir_transform_get_facing_rot(void *proxy, double *out)
{
  typedef int (*tr_getfrot_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)((tr_getfrot_fn)(g_opt_pie + DST_OFF_DB_TRANSFORM_GETFROT_FN))(comp);
  return 1;
}

static int32_t sj_dir_transform_get_scale(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x70));
  out[1] = (double)(*(const float *)(comp + 0x74));
  out[2] = (double)(*(const float *)(comp + 0x78));
  return 0;
}

static int32_t sj_dir_transform_update(void *proxy)
{
  typedef void (*comp_void_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  const uint8_t *ent;
  if (!comp) return -1;
  ent = *(const uint8_t *const *)(comp + 0x18);
  if (ent && *(void *const *)(ent + 0xb0) != *(void *const *)(ent + 0xb8))
    return -1; /* STARVEJIT-AY: Linux UpdateTransform (0x15095d) loops ent->mFollowers -> Lua */
  ((comp_void_fn)(g_opt_pie + DST_OFF_DB_TRANSFORM_UPDATE_FN))(comp);
  return 0;
}

static int32_t sj_dir_transform_clear_hist(void *proxy)
{
  typedef void (*comp_void_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((comp_void_fn)(g_opt_pie + DST_OFF_DB_TRANSFORM_CLRHIST_FN))(comp);
  return 0;
}

/* Physics (+10; IsActive is pure-GPR NOFPRCLOBBER) */
__attribute__((target("no-sse")))
static int32_t sj_dir_phys_is_active(void *proxy)
{
  uint8_t *comp;
  SJ_RESOLVE_COMP_PROXY(proxy, comp);
  if (!comp) return -1;
  return (comp[0xa4] != 0) ? 1 : 0;
}

static int32_t sj_dir_phys_get_mass(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x34));
  return 1;
}

static int32_t sj_dir_phys_get_height(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x38));
  return 1;
}

static int32_t sj_dir_phys_get_coll_mask(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const int16_t *)(comp + 0xac));
  return 1;
}

static int32_t sj_dir_phys_get_coll_group(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const int16_t *)(comp + 0xb0));
  return 1;
}

static int32_t sj_dir_phys_get_velocity(void *proxy, double *out)
{
  /* Exact match to 0x12f803..0x12f808: NRVO hidden out-ptr in rdi, comp in rsi. */
  typedef void (*phys_getvel_fn)(float *out_vec3, void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  float vel[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
  if (!comp) return -1;
  ((phys_getvel_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_GETVEL_FN))(vel, comp);
  out[0] = (double)vel[0];
  out[1] = (double)vel[1];
  out[2] = (double)vel[2];
  return 0;
}

static int32_t sj_dir_phys_get_motor_vel(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x54));
  out[1] = (double)(*(const float *)(comp + 0x58));
  out[2] = (double)(*(const float *)(comp + 0x5c));
  return 0;
}

static int32_t sj_dir_phys_set_collides(void *proxy, int32_t v)
{
  typedef void (*phys_setb_fn)(void *comp, uint8_t b);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_setb_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETCOLL_FN))(comp, (uint8_t)(v ? 1u : 0u));
  return 0;
}

static int32_t sj_dir_phys_set_temp_mass0(void *proxy, int32_t v)
{
  typedef void (*phys_setb_fn)(void *comp, uint8_t b);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((phys_setb_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_SETTEMPM0_FN))(comp, (uint8_t)(v ? 1u : 0u));
  return 0;
}

static int32_t sj_dir_phys_clear_hist(void *proxy)
{
  typedef void (*comp_void_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((comp_void_fn)(g_opt_pie + DST_OFF_DB_PHYSICS_CLRHIST_FN))(comp);
  return 0;
}

/* AnimState (+10) */
static int32_t sj_dir_anim_hs_str_call(void *proxy, const char *s, uintptr_t fn_rva)
{
  typedef void (*hs_ctor_fn)(SjHashedStr *hs, const char *str);
  typedef void (*anim_hs_fn)(void *comp, const SjHashedStr *hs);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  if (g_opt_opt75a_r34 && s) {
    uint32_t h = sj_gcstr_strdata_hash_r34(s);
    hs.hash = h;
    hs.pad = 0;
    hs.str = sj_hs_intern_cached(h, s);
  } else {
    ((hs_ctor_fn)(g_opt_pie + DST_OFF_DB_HASHSTR_CTOR_REG))(&hs, s);
  }
  ((anim_hs_fn)(g_opt_pie + fn_rva))(comp, &hs);
  return 0;
}

static int32_t sj_dir_anim_hide(void *proxy, const char *s)
{
  typedef void (*anim_hs_fn)(void *comp, const SjHashedStr *hs);
  if (!g_opt_spawn_c_direct)
    return sj_dir_anim_hs_str_call(proxy, s, DST_OFF_DB_ANIM_HIDE_FN);
  {
    uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
    uint32_t h;
    const char *istr;
    if (!comp) return -1;
    h = sj_gcstr_strdata_hash_r34(s);
    /* Fast check if already hidden before even consulting StringTable. */
    {
      uint8_t *m_anim = *(uint8_t **)(comp + 0xf0);
      if (m_anim) {
        SjHashedStr *beg = *(SjHashedStr **)(m_anim + 0x130);
        SjHashedStr *end = *(SjHashedStr **)(m_anim + 0x138);
        size_t n = (end > beg) ? (size_t)(end - beg) : 0;
        size_t lo = 0, hi = n;
        while (lo < hi) {
          size_t mid = lo + ((hi - lo) >> 1);
          if (beg[mid].hash < h) lo = mid + 1u;
          else hi = mid;
        }
        if (lo < n && beg[lo].hash == h)
          return 0;
      }
    }
    istr = sj_hs_intern_cached(h, s);
    /* Opt 66C-3: Pre-reserve 8 slots (128B via Klei operator new) when hidden_layers
       is empty so multi-Hide prefabs (e.g. pigman.lua:768-770) do 1 alloc instead of 3! */
    if (g_opt_ent_spawn_r23) {
      uint8_t *m_anim = *(uint8_t **)(comp + 0xf0);
      if (m_anim && *(void **)(m_anim + 0x130) == NULL) {
        typedef void *(*op_new_fn)(size_t sz);
        uint8_t *mem = (uint8_t *)((op_new_fn)(g_opt_pie + DST_OFF_OP_NEW))(8u * sizeof(SjHashedStr));
        if (mem) {
          *(void **)(m_anim + 0x130) = mem;
          *(void **)(m_anim + 0x138) = mem;
          *(void **)(m_anim + 0x140) = mem + 8u * sizeof(SjHashedStr);
        }
      }
    }
    if (!sj_anim_hide_inline(comp, h, istr)) {
      SjHashedStr hs;
      hs.hash = h;
      hs.pad = 0;
      hs.str = istr;
      ((anim_hs_fn)(g_opt_pie + DST_OFF_DB_ANIM_HIDE_FN))(comp, &hs);
    }
    return 0;
  }
}

static int32_t sj_dir_anim_show_legacy(void *proxy, const char *s)
{
  return sj_dir_anim_hs_str_call(proxy, s, DST_OFF_DB_ANIM_SHOW_FN);
}

__attribute__((target("no-sse")))
static int32_t sj_dir_anim_show_fast(void *proxy, uint32_t hash)
{
  uint8_t *comp;
  SJ_RESOLVE_COMP_PROXY(proxy, comp);
  if (!comp) return -1;
  sj_anim_show_inline(comp, hash);
  return 0;
}

__attribute__((target("no-sse")))
static int32_t sj_dir_anim_set_ray_test_on_bb(void *proxy, int32_t en)
{
  uint8_t *comp;
  SJ_RESOLVE_COMP_PROXY(proxy, comp);
  if (!comp) return -1;
  sj_anim_set_ray_test_on_bb_raw(comp, en);
  return 0;
}

static int32_t sj_dir_anim_hide_sym(void *proxy, const char *s)  { return sj_dir_anim_hs_str_call(proxy, s, DST_OFF_DB_ANIM_HIDESYM_FN); }
static int32_t sj_dir_anim_show_sym(void *proxy, const char *s)  { return sj_dir_anim_hs_str_call(proxy, s, DST_OFF_DB_ANIM_SHOWSYM_FN); }

static int32_t sj_dir_anim_set_hue(void *proxy, double v)
{
  typedef void (*anim_setf_fn)(void *comp, float f);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setf_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETHUE_FN))(comp, (float)v);
  return 0;
}

static int32_t sj_dir_anim_set_saturation(void *proxy, double v)
{
  typedef void (*anim_setf_fn)(void *comp, float f);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setf_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETSAT_FN))(comp, (float)v);
  return 0;
}

static int32_t sj_dir_anim_set_brightness(void *proxy, double v)
{
  typedef void (*anim_setf_fn)(void *comp, float f);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((anim_setf_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETBRIGHT_FN))(comp, (float)v);
  return 0;
}

static int32_t sj_dir_anim_set_frame(void *proxy, double v)
{
  typedef void (*anim_seti_fn)(void *comp, int32_t f);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  int32_t f;
  if (!comp) return -1;
  f = (int32_t)v;
  if (f < 0) f = 0;
  ((anim_seti_fn)(g_opt_pie + DST_OFF_DB_ANIM_SETFRAME_FN))(comp, f);
  return 0;
}

static int32_t sj_dir_anim_get_layer(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  uint8_t *sub;
  if (!comp) return -1;
  sub = *(uint8_t **)(comp + 0xf0);
  if (!sub) return -1;
  out[0] = (double)(*(const int32_t *)(sub + 0x4c));
  return 1;
}

static int32_t sj_dir_anim_clear_all_override_symbols(void *proxy)
{
  typedef void (*comp_void_fn)(void *comp);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((comp_void_fn)(g_opt_pie + DST_OFF_DB_ANIM_CLRALLOVR_FN))(comp);
  return 0;
}

/* Light (+5; IsEnabled is pure-GPR NOFPRCLOBBER) */
__attribute__((target("no-sse")))
static int32_t sj_dir_light_is_enabled(void *proxy)
{
  uint8_t *comp;
  SJ_RESOLVE_COMP_PROXY(proxy, comp);
  if (!comp) return -1;
  return (comp[0x34] != 0) ? 1 : 0;
}

static int32_t sj_dir_light_get_radius(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x2c));
  return 1;
}

static int32_t sj_dir_light_get_falloff(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x24));
  return 1;
}

static int32_t sj_dir_light_get_intensity(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x28));
  return 1;
}

static int32_t sj_dir_light_enable_client_mod(void *proxy, int32_t v)
{
  typedef void (*light_setb_fn)(void *comp, uint8_t b);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  if (!comp) return -1;
  ((light_setb_fn)(g_opt_pie + DST_OFF_DB_LIGHT_ENCLIMOD_FN))(comp, (uint8_t)(v ? 1u : 0u));
  return 0;
}

/* SoundEmitter (+1) */
static int32_t sj_dir_sound_playing(void *proxy, const char *name)
{
  typedef void (*hs_ctor_fn)(SjHashedStr *hs, const char *str);
  typedef uint8_t (*snd_play_fn)(void *comp, const SjHashedStr *hs);
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  SjHashedStr hs;
  if (!comp) return -1;
  ((hs_ctor_fn)(g_opt_pie + DST_OFF_DB_HASHSTR_CTOR_REG))(&hs, name);
  return ((snd_play_fn)(g_opt_pie + DST_OFF_DB_SOUND_PLAYING_FN))(comp, &hs) ? 1 : 0;
}

/* Network (+1) */
static int32_t sj_dir_network_get_netid(void *proxy, double *out)
{
  uint8_t *comp = sj_resolve_comp_proxy((uint8_t *)proxy);
  void *const *vt;
  if (!comp) return -1;
  vt = *(void *const *const *)(comp + 0x20);
  if (!vt || vt[0x20 / sizeof(void *)] != (void *)(g_opt_pie + DST_OFF_NETIDOBJ_GET_ID))
    return -1;
  out[0] = (double)(int64_t)(*(const uint64_t *)(comp + 0x28));
  return 1;
}

#endif /* !STARVEJIT_OPT_UNIT_TEST && STARVEJIT_HAS_DIRECT_CFUNC */
