/* =========================================================================
** Opt 11: Win32 Mmap ZIP O(1) EOCD/CD Reader + Reusable LLP64 Zlib Engine
** ========================================================================= */

static inline uint16_t sj_rd16le(const uint8_t *p)
{
  return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t sj_rd32le(const uint8_t *p)
{
  return (uint32_t)p[0] |
         ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

static uint32_t sj_zip_path_hash(const char *s, size_t len)
{
  uint32_t h = 2166136261U;
  size_t i;
  for (i = 0; i < len; i++) {
    uint8_t c = (uint8_t)s[i];
    if (c == '\\') c = '/';
    if (c >= 'A' && c <= 'Z') c = (uint8_t)(c + 32);
    h ^= c;
    h *= 16777619U;
  }
  return h ? h : 1U;
}

static int sj_zip_path_eq(const char *a, size_t alen, const char *b, size_t blen)
{
  size_t i;
  if (alen != blen)
    return 0;
  for (i = 0; i < alen; i++) {
    uint8_t ca = (uint8_t)a[i];
    uint8_t cb = (uint8_t)b[i];
    if (ca == '\\') ca = '/';
    if (cb == '\\') cb = '/';
    if (ca >= 'A' && ca <= 'Z') ca = (uint8_t)(ca + 32);
    if (cb >= 'A' && cb <= 'Z') cb = (uint8_t)(cb + 32);
    if (ca != cb)
      return 0;
  }
  return 1;
}

SJ_SRV_API void sj_srv_zip_free(SjWinZipIndex *idx)
{
  if (!idx) return;
  free(idx->slots);
  memset(idx, 0, sizeof(*idx));
}

SJ_SRV_API int sj_srv_zip_parse(SjWinZipIndex *idx, const uint8_t *buf, size_t sz)
{
  size_t min_pos, pos;
  int found = 0;
  uint16_t nentries;
  uint32_t cd_size, cd_off;
  uint32_t cap, mask, i;
  size_t cur;

  memset(idx, 0, sizeof(*idx));
  if (!buf || sz < 22)
    return 0;

  min_pos = (sz > 65557) ? (sz - 65557) : 0;
  pos = sz - 22;
  for (;;) {
    if (sj_rd32le(buf + pos) == 0x06054b50U) {
      uint16_t comment_len = sj_rd16le(buf + pos + 20);
      if (pos + 22 + comment_len == sz) {
        found = 1;
        break;
      }
    }
    if (pos == min_pos)
      break;
    pos--;
  }
  if (!found)
    return 0;

  /* Reject multi-disk / ZIP64 sentinels cleanly. */
  if (sj_rd16le(buf + pos + 4) != 0 || sj_rd16le(buf + pos + 6) != 0)
    return 0;
  nentries = sj_rd16le(buf + pos + 10);
  cd_size  = sj_rd32le(buf + pos + 12);
  cd_off   = sj_rd32le(buf + pos + 16);
  if (nentries == 0xffffU || cd_size == 0xffffffffU || cd_off == 0xffffffffU)
    return 0;
  if ((uint64_t)cd_off + (uint64_t)cd_size > sz)
    return 0;

  cap = 64U;
  while (cap < (uint32_t)nentries * 2U) {
    if (cap > 0x1000000U)
      return 0;
    cap <<= 1;
  }
  idx->slots = (SjWinZipEntry *)calloc(cap, sizeof(SjWinZipEntry));
  if (!idx->slots)
    return 0;
  idx->base = buf;
  idx->size = sz;
  idx->cap  = cap;
  idx->mask = mask = cap - 1;

  cur = cd_off;
  for (i = 0; i < nentries; i++) {
    uint16_t method, nlen, elen, clen;
    uint32_t csz, usz, lhoff, h, slot;
    if (cur + 46 > (size_t)cd_off + cd_size) {
      sj_srv_zip_free(idx);
      return 0;
    }
    if (sj_rd32le(buf + cur) != 0x02014b50U) {
      sj_srv_zip_free(idx);
      return 0;
    }
    method = sj_rd16le(buf + cur + 10);
    csz    = sj_rd32le(buf + cur + 20);
    usz    = sj_rd32le(buf + cur + 24);
    nlen   = sj_rd16le(buf + cur + 28);
    elen   = sj_rd16le(buf + cur + 30);
    clen   = sj_rd16le(buf + cur + 32);
    lhoff  = sj_rd32le(buf + cur + 42);
    if (cur + 46 + nlen + elen + clen > (size_t)cd_off + cd_size) {
      sj_srv_zip_free(idx);
      return 0;
    }
    if (nlen > 0 && csz != 0xffffffffU && usz != 0xffffffffU && lhoff != 0xffffffffU) {
      h = sj_zip_path_hash((const char *)(buf + cur + 46), nlen);
      slot = h & mask;
      while (idx->slots[slot].hash != 0)
        slot = (slot + 1) & mask;
      idx->slots[slot].hash          = h;
      idx->slots[slot].local_hdr_off = lhoff;
      idx->slots[slot].comp_size     = csz;
      idx->slots[slot].uncomp_size   = usz;
      idx->slots[slot].method        = method;
      idx->slots[slot].name_len      = nlen;
      idx->slots[slot].name_off      = (uint32_t)(cur + 46);
      idx->count++;
    }
    cur += 46U + nlen + elen + clen;
  }
  return 1;
}

SJ_SRV_API const SjWinZipEntry *sj_srv_zip_find(const SjWinZipIndex *idx,
                                                const char *path)
{
  size_t len;
  uint32_t h, slot;

  if (!idx || !idx->slots || !path)
    return NULL;
  len = strlen(path);
  h = sj_zip_path_hash(path, len);
  slot = h & idx->mask;
  while (idx->slots[slot].hash != 0) {
    const SjWinZipEntry *e = &idx->slots[slot];
    if (e->hash == h &&
        sj_zip_path_eq((const char *)(idx->base + e->name_off), e->name_len, path, len)) {
      return e;
    }
    slot = (slot + 1) & idx->mask;
  }
  return NULL;
}

SJ_SRV_API int sj_srv_zip_get_data_slice(const SjWinZipIndex *idx,
                                         const SjWinZipEntry *ent,
                                         const uint8_t **out_ptr,
                                         uint32_t *out_comp_size)
{
  size_t lh, data_off;
  uint16_t nlen, elen;

  if (!idx || !idx->base || !ent || !out_ptr || !out_comp_size)
    return 0;
  lh = ent->local_hdr_off;
  if (lh + 30 > idx->size || sj_rd32le(idx->base + lh) != 0x04034b50U)
    return 0;
  nlen = sj_rd16le(idx->base + lh + 26);
  elen = sj_rd16le(idx->base + lh + 28);
  data_off = lh + 30 + nlen + elen;
  if (data_off + ent->comp_size > idx->size)
    return 0;
  *out_ptr = idx->base + data_off;
  *out_comp_size = ent->comp_size;
  return 1;
}

/* Built-in DST zlib 1.2.3 function pointers (verified in Opt 11 init). */
typedef int (*srv_z_inflate_init2_fn)(SjZStreamWin64 *strm, int wbits,
                                      const char *version, int stream_size);
typedef int (*srv_z_inflate_reset_fn)(SjZStreamWin64 *strm);
typedef int (*srv_z_inflate_fn)(SjZStreamWin64 *strm, int flush);
typedef int (*srv_z_inflate_end_fn)(SjZStreamWin64 *strm);

static srv_z_inflate_init2_fn g_srv_z_init2 = NULL;
static srv_z_inflate_reset_fn g_srv_z_reset = NULL;
static srv_z_inflate_fn       g_srv_z_inflate = NULL;
static srv_z_inflate_end_fn   g_srv_z_end = NULL;
static int                    g_srv_zlib_verified = 0;

static lua_CFunction          g_srv_orig_kleiloadlua = NULL;
static sj_dst_opt_chunk_load_cb_fn g_srv_chunk_load_cb = NULL;

void sj_dst_opt_win64_server_set_chunk_load_cb(sj_dst_opt_chunk_load_cb_fn cb)
{
  g_srv_chunk_load_cb = cb;
}
static SRWLOCK                g_srv_zip_lock = SRWLOCK_INIT;
static int                    g_srv_zip_init_done = 0;
static HANDLE                 g_srv_zip_hfile = INVALID_HANDLE_VALUE;
static HANDLE                 g_srv_zip_hmap = NULL;
static const uint8_t         *g_srv_zip_view = NULL;
static SjWinZipIndex          g_srv_scripts_zip;
static SjZStreamWin64         g_srv_zstrm;
static int                    g_srv_zstrm_ready = 0;
static uint8_t               *g_srv_inflate_buf = NULL;
static size_t                 g_srv_inflate_cap = 0;

static int sj_srv_zip_try_open_scripts(void)
{
  static const char *const candidates[] = {
    "../data/databundles/scripts.zip",
    "data/databundles/scripts.zip"
  };
  size_t i;

  if (g_srv_zip_init_done)
    return (g_srv_scripts_zip.slots != NULL);
  g_srv_zip_init_done = 1;

  for (i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
    LARGE_INTEGER fsz;
    HANDLE hf = CreateFileA(candidates[i], GENERIC_READ, FILE_SHARE_READ,
                            NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE)
      continue;
    if (!GetFileSizeEx(hf, &fsz) || fsz.QuadPart < 22 || fsz.QuadPart > (256LL << 20)) {
      CloseHandle(hf);
      continue;
    }
    HANDLE hm = CreateFileMappingA(hf, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!hm) {
      CloseHandle(hf);
      continue;
    }
    const uint8_t *view = (const uint8_t *)MapViewOfFile(hm, FILE_MAP_READ, 0, 0, 0);
    if (!view) {
      CloseHandle(hm);
      CloseHandle(hf);
      continue;
    }
    if (!sj_srv_zip_parse(&g_srv_scripts_zip, view, (size_t)fsz.QuadPart)) {
      UnmapViewOfFile(view);
      CloseHandle(hm);
      CloseHandle(hf);
      continue;
    }
    g_srv_zip_hfile = hf;
    g_srv_zip_hmap  = hm;
    g_srv_zip_view  = view;
    return 1;
  }
  return 0;
}

static int sj_srv_loose_file_exists(const char *rel_path)
{
  char buf[512];
  if (GetFileAttributesA(rel_path) != INVALID_FILE_ATTRIBUTES)
    return 1;
  if (snprintf(buf, sizeof(buf), "../data/%s", rel_path) < (int)sizeof(buf) &&
      GetFileAttributesA(buf) != INVALID_FILE_ATTRIBUTES)
    return 1;
  if (snprintf(buf, sizeof(buf), "data/%s", rel_path) < (int)sizeof(buf) &&
      GetFileAttributesA(buf) != INVALID_FILE_ATTRIBUTES)
    return 1;
  return 0;
}

static int sj_srv_kleiloadlua_hook(lua_State *L)
{
  const char *fname = luaL_checklstring(L, 1, NULL);
  const char *modname = luaL_optlstring(L, 2, NULL, NULL);
  const char *assetname = luaL_optlstring(L, 3, NULL, NULL);

  /* Fall back to stock for mod-manifest loads or non-scripts/ paths. */
  if (!fname || (modname && assetname) || strncmp(fname, "scripts/", 8) != 0)
    return g_srv_orig_kleiloadlua(L);

  if (sj_srv_loose_file_exists(fname))
    return g_srv_orig_kleiloadlua(L);

  AcquireSRWLockExclusive(&g_srv_zip_lock);
  if (!sj_srv_zip_try_open_scripts()) {
    ReleaseSRWLockExclusive(&g_srv_zip_lock);
    return g_srv_orig_kleiloadlua(L);
  }

  {
    const SjWinZipEntry *ent = sj_srv_zip_find(&g_srv_scripts_zip, fname);
    const uint8_t *comp_ptr = NULL;
    uint32_t comp_sz = 0;
    const char *lua_buf = NULL;
    size_t lua_len = 0;
    int ok = 0;

    if (ent && sj_srv_zip_get_data_slice(&g_srv_scripts_zip, ent, &comp_ptr, &comp_sz)) {
      if (ent->method == 0 && comp_sz == ent->uncomp_size) {
        lua_buf = (const char *)comp_ptr;
        lua_len = ent->uncomp_size;
        ok = 1;
      } else if (ent->method == 8 && g_srv_zlib_verified && ent->uncomp_size <= (32U << 20)) {
        size_t need = (size_t)ent->uncomp_size + 1U;
        if (need > g_srv_inflate_cap) {
          size_t new_cap = g_srv_inflate_cap ? g_srv_inflate_cap : 65536U;
          while (new_cap < need)
            new_cap *= 2U;
          uint8_t *nb = (uint8_t *)realloc(g_srv_inflate_buf, new_cap);
          if (nb) {
            g_srv_inflate_buf = nb;
            g_srv_inflate_cap = new_cap;
          }
        }
        if (g_srv_inflate_buf && g_srv_inflate_cap >= need) {
          int zrc;
          if (!g_srv_zstrm_ready) {
            memset(&g_srv_zstrm, 0, sizeof(g_srv_zstrm));
            zrc = g_srv_z_init2(&g_srv_zstrm, -15, "1.2.3", (int)sizeof(SjZStreamWin64));
            if (zrc == 0)
              g_srv_zstrm_ready = 1;
          } else {
            zrc = g_srv_z_reset(&g_srv_zstrm);
          }
          if (g_srv_zstrm_ready && zrc == 0) {
            g_srv_zstrm.next_in   = comp_ptr;
            g_srv_zstrm.avail_in  = comp_sz;
            g_srv_zstrm.next_out  = g_srv_inflate_buf;
            g_srv_zstrm.avail_out = ent->uncomp_size;
            zrc = g_srv_z_inflate(&g_srv_zstrm, 4 /* Z_FINISH */);
            if (zrc == 1 /* Z_STREAM_END */ && g_srv_zstrm.total_out == ent->uncomp_size) {
              g_srv_inflate_buf[ent->uncomp_size] = 0;
              lua_buf = (const char *)g_srv_inflate_buf;
              lua_len = ent->uncomp_size;
              ok = 1;
            } else {
              g_srv_z_end(&g_srv_zstrm);
              g_srv_zstrm_ready = 0;
            }
          }
        }
      }
    }

    if (ok) {
      char stack_copy[16384];
      char *heap_copy = NULL;
      const char *load_src = lua_buf;
      int lrc;

      /* Release SRWLOCK BEFORE calling any Lua API (luaL_loadbuffer can
         longjmp on OOM; STORED view is immutable, DEFLATE buffer is shared). */
      if (ent->method == 8) {
        if (lua_len <= sizeof(stack_copy)) {
          memcpy(stack_copy, lua_buf, lua_len);
          load_src = stack_copy;
        } else {
          heap_copy = (char *)malloc(lua_len);
          if (heap_copy) {
            memcpy(heap_copy, lua_buf, lua_len);
            load_src = heap_copy;
          } else {
            ReleaseSRWLockExclusive(&g_srv_zip_lock);
            return g_srv_orig_kleiloadlua(L);
          }
        }
      }
      ReleaseSRWLockExclusive(&g_srv_zip_lock);

      lrc = luaL_loadbuffer(L, load_src, lua_len, fname);
      free(heap_copy);
      if (g_srv_chunk_load_cb)
        g_srv_chunk_load_cb(L);
      if (lrc == 0)
        starvejit_setfuncsource(L, -1, fname);
      return 1;
    }
  }

  ReleaseSRWLockExclusive(&g_srv_zip_lock);
  return g_srv_orig_kleiloadlua(L);
}

static int sj_srv_install_opt11_loadlua(void)
{
  static const uint8_t sig_reset[8]   = {0x48, 0x85, 0xc9, 0x74, 0x5a, 0x48, 0x8b, 0x51};
  static const uint8_t sig_init2[8]   = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x83};
  static const uint8_t sig_inflate[8] = {0x89, 0x54, 0x24, 0x10, 0x53, 0x41, 0x55, 0x41};
  static const uint8_t sig_end[8]     = {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b};
  static const uint8_t sig_kll[16]    = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c,
    0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57
  };
  uintptr_t orig = 0;

  if (!sj_srv_verify_bytes(g_srv_rvas->zip.zlib_inflate_reset, sig_reset, 8, "zlib::inflateReset") ||
      !sj_srv_verify_bytes(g_srv_rvas->zip.zlib_inflate_init2, sig_init2, 8, "zlib::inflateInit2_") ||
      !sj_srv_verify_bytes(g_srv_rvas->zip.zlib_inflate, sig_inflate, 8, "zlib::inflate") ||
      !sj_srv_verify_bytes(g_srv_rvas->zip.zlib_inflate_end, sig_end, 8, "zlib::inflateEnd")) {
    return 0;
  }
  g_srv_z_reset   = (srv_z_inflate_reset_fn)(g_srv_base + g_srv_rvas->zip.zlib_inflate_reset);
  g_srv_z_init2   = (srv_z_inflate_init2_fn)(g_srv_base + g_srv_rvas->zip.zlib_inflate_init2);
  g_srv_z_inflate = (srv_z_inflate_fn)(g_srv_base + g_srv_rvas->zip.zlib_inflate);
  g_srv_z_end     = (srv_z_inflate_end_fn)(g_srv_base + g_srv_rvas->zip.zlib_inflate_end);
  g_srv_zlib_verified = 1;

  if (!sj_srv_install_detour(g_srv_rvas->zip.kleiloadlua, sig_kll, sizeof(sig_kll), 10,
                             (uintptr_t)sj_srv_kleiloadlua_hook, &orig,
                             "kleiloadlua")) {
    return 0;
  }
  g_srv_orig_kleiloadlua = (lua_CFunction)orig;
  return 1;
}

/* =========================================================================
** Opt 12: cAnimManager::FindBuild & FindAnim Self-Verifying O(1) Caches
** ========================================================================= */

#define SJ_SRV_ANIM_BUILD_CACHE_SZ 64U
#define SJ_SRV_ANIM_ANIM_CACHE_SZ  128U

typedef struct SjSrvBuildCacheSlot {
  const void             *mgr;
  const SjMsvcBuildEntry *beg;
  const SjMsvcBuildEntry *end;
  uint32_t                hash;
  uint32_t                idx;
} SjSrvBuildCacheSlot;

typedef struct SjSrvAnimCacheSlot {
  const void            *mgr;
  const SjMsvcBankEntry *beg;
  const SjMsvcBankEntry *end;
  uint32_t               bank_hash;
  uint32_t               anim_hash;
  uint32_t               bank_idx;
  uint32_t               anim_idx;
} SjSrvAnimCacheSlot;

static SjSrvBuildCacheSlot g_srv_build_cache[SJ_SRV_ANIM_BUILD_CACHE_SZ];
static SjSrvAnimCacheSlot  g_srv_anim_cache[SJ_SRV_ANIM_ANIM_CACHE_SZ];

SJ_SRV_API void sj_srv_anim_cache_reset(void)
{
  memset(g_srv_build_cache, 0, sizeof(g_srv_build_cache));
  memset(g_srv_anim_cache, 0, sizeof(g_srv_anim_cache));
}

SJ_SRV_API void *sj_srv_anim_cache_lookup_build(const void *mgr,
                                                const SjMsvcBuildEntry *beg,
                                                const SjMsvcBuildEntry *end,
                                                uint32_t hash, int *out_hit)
{
  uint32_t slot = (hash * 2654435761u) & (SJ_SRV_ANIM_BUILD_CACHE_SZ - 1u);
  const SjSrvBuildCacheSlot *s = &g_srv_build_cache[slot];
  if (s->mgr == mgr && s->beg == beg && s->end == end && s->hash == hash) {
    size_t n = (end > beg) ? (size_t)(end - beg) : 0;
    if (s->idx < n && beg[s->idx].hash == hash) {
      if (out_hit) *out_hit = 1;
      return beg[s->idx].build_ptr;
    }
  }
  if (out_hit) *out_hit = 0;
  return NULL;
}

SJ_SRV_API void sj_srv_anim_cache_store_build(const void *mgr,
                                              const SjMsvcBuildEntry *beg,
                                              const SjMsvcBuildEntry *end,
                                              uint32_t hash, uint32_t idx)
{
  uint32_t slot = (hash * 2654435761u) & (SJ_SRV_ANIM_BUILD_CACHE_SZ - 1u);
  SjSrvBuildCacheSlot *s = &g_srv_build_cache[slot];
  s->mgr = mgr; s->beg = beg; s->end = end; s->hash = hash; s->idx = idx;
}

SJ_SRV_API const SjMsvcAnimEntry *sj_srv_anim_cache_lookup_anim(
    const void *mgr, const SjMsvcBankEntry *beg, const SjMsvcBankEntry *end,
    uint32_t bank_hash, uint32_t anim_hash, int *out_hit)
{
  uint32_t key = bank_hash ^ (anim_hash * 2654435761u);
  uint32_t slot = (key ^ (key >> 16)) & (SJ_SRV_ANIM_ANIM_CACHE_SZ - 1u);
  const SjSrvAnimCacheSlot *s = &g_srv_anim_cache[slot];
  if (s->mgr == mgr && s->beg == beg && s->end == end &&
      s->bank_hash == bank_hash && s->anim_hash == anim_hash) {
    size_t nb = (end > beg) ? (size_t)(end - beg) : 0;
    if (s->bank_idx < nb && beg[s->bank_idx].hash == bank_hash) {
      const SjMsvcBankEntry *b = &beg[s->bank_idx];
      size_t na = (b->anim_end > b->anim_beg) ? (size_t)(b->anim_end - b->anim_beg) : 0;
      if (s->anim_idx < na && b->anim_beg[s->anim_idx].hash == anim_hash) {
        if (out_hit) *out_hit = 1;
        return &b->anim_beg[s->anim_idx];
      }
    }
  }
  if (out_hit) *out_hit = 0;
  return NULL;
}

SJ_SRV_API void sj_srv_anim_cache_store_anim(
    const void *mgr, const SjMsvcBankEntry *beg, const SjMsvcBankEntry *end,
    uint32_t bank_hash, uint32_t anim_hash, uint32_t bank_idx, uint32_t anim_idx)
{
  uint32_t key = bank_hash ^ (anim_hash * 2654435761u);
  uint32_t slot = (key ^ (key >> 16)) & (SJ_SRV_ANIM_ANIM_CACHE_SZ - 1u);
  SjSrvAnimCacheSlot *s = &g_srv_anim_cache[slot];
  s->mgr = mgr; s->beg = beg; s->end = end;
  s->bank_hash = bank_hash; s->anim_hash = anim_hash;
  s->bank_idx = bank_idx; s->anim_idx = anim_idx;
}

typedef void *(*srv_find_build_fn)(void *mgr, const SjMsvcHashedString *hs);
typedef void *(*srv_find_anim_fn)(void *mgr, const SjMsvcHashedString *bank,
                                  const SjMsvcHashedString *anim, int32_t facing);
typedef void *(*srv_get_facing_fn)(const void *bank_anim, int32_t facing);

static srv_find_build_fn g_srv_orig_find_build = NULL;
static srv_find_anim_fn  g_srv_orig_find_anim  = NULL;

static void *sj_srv_find_build_fast(void *mgr, const SjMsvcHashedString *hs)
{
  const uint8_t *m = (const uint8_t *)mgr;
  const SjMsvcBuildEntry *beg = *(const SjMsvcBuildEntry *const *)(m + 0xe0);
  const SjMsvcBuildEntry *end = *(const SjMsvcBuildEntry *const *)(m + 0xe8);
  uint32_t hash = hs->hash;
  int hit = 0;
  void *res = sj_srv_anim_cache_lookup_build(mgr, beg, end, hash, &hit);
  if (hit)
    return res;

  if (beg && end > beg) {
    size_t lo = 0, hi = (size_t)(end - beg);
    while (lo < hi) {
      size_t mid = lo + ((hi - lo) >> 1);
      if (beg[mid].hash < hash) lo = mid + 1;
      else hi = mid;
    }
    if (lo < (size_t)(end - beg) && beg[lo].hash == hash) {
      sj_srv_anim_cache_store_build(mgr, beg, end, hash, (uint32_t)lo);
      return beg[lo].build_ptr;
    }
  }
  return g_srv_orig_find_build(mgr, hs);
}

static void *sj_srv_find_anim_fast(void *mgr, const SjMsvcHashedString *bank,
                                   const SjMsvcHashedString *anim, int32_t facing)
{
  const uint8_t *m = (const uint8_t *)mgr;
  const SjMsvcBankEntry *beg = *(const SjMsvcBankEntry *const *)(m + 0xc0);
  const SjMsvcBankEntry *end = *(const SjMsvcBankEntry *const *)(m + 0xc8);
  uint32_t bh = bank->hash, ah = anim->hash;
  int hit = 0;
  const SjMsvcAnimEntry *ae = sj_srv_anim_cache_lookup_anim(mgr, beg, end, bh, ah, &hit);
  if (hit) {
    return ((srv_get_facing_fn)(g_srv_base + g_srv_rvas->anim.get_facing))(
        &ae->bank_anim_data[0], facing);
  }

  if (beg && end > beg) {
    size_t blo = 0, bhi = (size_t)(end - beg);
    while (blo < bhi) {
      size_t mid = blo + ((bhi - blo) >> 1);
      if (beg[mid].hash < bh) blo = mid + 1;
      else bhi = mid;
    }
    if (blo < (size_t)(end - beg) && beg[blo].hash == bh) {
      const SjMsvcAnimEntry *ab = beg[blo].anim_beg;
      const SjMsvcAnimEntry *ae_end = beg[blo].anim_end;
      if (ab && ae_end > ab) {
        size_t alo = 0, ahi = (size_t)(ae_end - ab);
        while (alo < ahi) {
          size_t mid = alo + ((ahi - alo) >> 1);
          if (ab[mid].hash < ah) alo = mid + 1;
          else ahi = mid;
        }
        if (alo < (size_t)(ae_end - ab) && ab[alo].hash == ah) {
          sj_srv_anim_cache_store_anim(mgr, beg, end, bh, ah,
                                       (uint32_t)blo, (uint32_t)alo);
          return ((srv_get_facing_fn)(g_srv_base + g_srv_rvas->anim.get_facing))(
              &ab[alo].bank_anim_data[0], facing);
        }
      }
    }
  }
  return g_srv_orig_find_anim(mgr, bank, anim, facing);
}

static int sj_srv_install_opt12_anim_cache(int *out_build, int *out_anim)
{
  static const uint8_t sig_fb[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83,
    0xec, 0x30, 0x4c, 0x8b, 0x89, 0xe8, 0x00, 0x00
  };
  static const uint8_t sig_fa[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
    0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57
  };
  static const uint8_t sig_gf[8] = {
    0x83, 0xfa, 0x08, 0x77, 0x3e, 0x4c, 0x8d, 0x05
  };
  uintptr_t o_fb = 0, o_fa = 0;
  int ok_b = 0, ok_a = 0;

  sj_srv_anim_cache_reset();
  if (sj_srv_install_detour(g_srv_rvas->anim.find_build, sig_fb, sizeof(sig_fb), 10,
                            (uintptr_t)sj_srv_find_build_fast, &o_fb,
                            "cAnimManager::FindBuild")) {
    g_srv_orig_find_build = (srv_find_build_fn)o_fb;
    ok_b = 1;
  }
  if (sj_srv_verify_bytes(g_srv_rvas->anim.get_facing, sig_gf, 8, "cAnimBank::GetFacing") &&
      sj_srv_install_detour(g_srv_rvas->anim.find_anim, sig_fa, sizeof(sig_fa), 10,
                            (uintptr_t)sj_srv_find_anim_fast, &o_fa,
                            "cAnimManager::FindAnim")) {
    g_srv_orig_find_anim = (srv_find_anim_fn)o_fa;
    ok_a = 1;
  }
  *out_build = ok_b;
  *out_anim = ok_a;
  return (ok_b || ok_a);
}

/* =========================================================================
** Opt 13: Fast C++ Proxy Hot Paths
**   - EntityProxy::HasAnyTag & HasAllTags (zero-Lua-API TValue loop)
**   - PhysicsProxy::SetCollisionMask (zero-Lua-API TValue OR loop)
**   - EntityProxy::SetParent (zero-Lua-API TValue fast path)
**   - PathfinderProxy::IsClear (zero-Lua-API TValue + direct GCtab scan)
**   - SimProxy::FindEntities_Registered (reusable vector + gather_ints)
** ========================================================================= */

SJ_SRV_API int sj_srv_tagset_match_multi(const uint32_t *tags, uint32_t count,
                                         const uint32_t *query, size_t nq,
                                         int require_all)
{
  size_t i;
  if (!query || nq == 0 || !tags || count == 0)
    return 0;
  if (require_all) {
    for (i = 0; i < nq; i++) {
      if (!sj_srv_tagset_has_tag(tags, count, query[i]))
        return 0;
    }
    return 1;
  }
  for (i = 0; i < nq; i++) {
    if (sj_srv_tagset_has_tag(tags, count, query[i]))
      return 1;
  }
  return 0;
}

/* Pathfinder::IsClear flag hash table (verified @ 0x06c271..0x06c325) */
SJ_SRV_API int sj_srv_pf_apply_flag_hash(uint8_t flags[6], uint32_t hash, uint8_t val)
{
  switch (hash) {
    case 0x2583a46fu: flags[0] = val; return 1; /* ignorecreep  -> [rdi+0] */
    case 0x6080a217u: flags[1] = val; return 1; /* ignorewalls  -> [rdi+1] */
    case 0xdb2e7e95u: flags[2] = val; return 1; /* allowocean   -> [rdi+2] */
    case 0x9390a778u: flags[3] = val; return 1; /* flags[3]     -> [rdi+3] */
    case 0x173fbd9du: flags[4] = val; return 1; /* ignoreland   -> [rdi+4] */
    case 0x5784f61fu: flags[5] = val; return 1; /* flags[5]     -> [rdi+5] */
    default: return 0;
  }
}

typedef int (*srv_proxy_mfn_t)(void *proxy, lua_State *L);
static srv_proxy_mfn_t g_srv_orig_has_any_tag    = NULL;
static srv_proxy_mfn_t g_srv_orig_has_all_tags   = NULL;
static srv_proxy_mfn_t g_srv_orig_set_cmask      = NULL;
static srv_proxy_mfn_t g_srv_orig_set_parent     = NULL;
static srv_proxy_mfn_t g_srv_orig_pf_isclear     = NULL;
static srv_proxy_mfn_t g_srv_orig_find_ents_reg  = NULL;
static srv_proxy_mfn_t g_srv_orig_map_tcoords    = NULL;
static srv_proxy_mfn_t g_srv_orig_map_txy        = NULL;

/* Opt 13 v2 (R30B Opt 73E): Trailing-nil trim length kernel for toarrayornil (0x11cda0). */
SJ_SRV_API int sj_srv_toarrayornil_trim_len(const uint8_t *is_nil_flags, int top)
{
  int n = top;
  if (!is_nil_flags || n <= 0)
    return 0;
  while (n > 0 && is_nil_flags[n - 1] != 0u)
    n--;
  return n;
}

static int sj_srv_map_get_tcoords_hook(void *proxy, lua_State *L)
{
  /* Win64 MSVC sret ABI: (rcx=map, rdx=out_f2, r8=in_pos3) verified @ 0x06deb8! */
  typedef float *(*map_tcoords_fn)(void *map, float out2[2], const float pos[3]);
  TValue *base = L->base;
  TValue *top  = L->top;
  if ((top - base) >= 3 &&
      tvisnumber(&base[0]) && tvisnumber(&base[1]) && tvisnumber(&base[2])) {
    void *map = *(void **)((uint8_t *)proxy + 0x08);
    if (map) {
      float pos[3], out[2];
      pos[0] = (float)numberVnum(&base[0]);
      pos[1] = (float)numberVnum(&base[1]);
      pos[2] = (float)numberVnum(&base[2]);
      out[0] = 0.0f; out[1] = 0.0f;
      ((map_tcoords_fn)(g_srv_base + g_srv_rvas->direct.fn_map_get_tcoords))(map, out, pos);
      setnumV(&base[0], (double)out[0]);
      setnumV(&base[1], (double)out[1]);
      L->top = base + 2;
      return 2;
    }
  }
  return g_srv_orig_map_tcoords(proxy, L);
}

static int sj_srv_map_get_txy_hook(void *proxy, lua_State *L)
{
  typedef void (*map_txy_fn)(void *map, const float pos[3], int32_t *out_x, int32_t *out_y);
  TValue *base = L->base;
  TValue *top  = L->top;
  if ((top - base) >= 3 &&
      tvisnumber(&base[0]) && tvisnumber(&base[1]) && tvisnumber(&base[2])) {
    void *map = *(void **)((uint8_t *)proxy + 0x08);
    if (map) {
      float pos[3];
      int32_t tx = 0, ty = 0;
      pos[0] = (float)numberVnum(&base[0]);
      pos[1] = (float)numberVnum(&base[1]);
      pos[2] = (float)numberVnum(&base[2]);
      ((map_txy_fn)(g_srv_base + g_srv_rvas->direct.fn_map_get_txy))(map, pos, &tx, &ty);
      setnumV(&base[0], (double)tx);
      setnumV(&base[1], (double)ty);
      L->top = base + 2;
      return 2;
    }
  }
  return g_srv_orig_map_txy(proxy, L);
}

static int sj_srv_toarrayornil_hook(lua_State *L)
{
  TValue *base = L->base;
  int n = (int)(L->top - base);
  while (n > 0 && tvisnil(&base[n - 1]))
    n--;
  if (n <= 0)
    return 0;
  lua_createtable(L, n, 0);
  {
    GCtab *res = tabV(L->top - 1);
    base = L->base; /* reload after potential stack grow / GC */
    if (res && res->asize > (uint32_t)n && !isblack(obj2gco(res))) {
      TValue *arr = tvref(res->array);
      int i;
      for (i = 0; i < n; i++)
        arr[i + 1].u64 = base[i].u64;
      return 1;
    }
  }
  {
    int i;
    for (i = 1; i <= n; i++) {
      lua_pushvalue(L, i);
      lua_rawseti(L, -2, i);
    }
    return 1;
  }
}

static int sj_srv_ent_has_multitag_fast(void *proxy, lua_State *L,
                                        int require_all, srv_proxy_mfn_t orig)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  ptrdiff_t nargs;
  uint32_t q[16];
  ptrdiff_t i;
  const SjMsvcTagSet *ts;

  if (!ent) {
    lua_pushboolean(L, 0);
    return 1;
  }
  nargs = L->top - L->base;
  if (nargs <= 0) {
    lua_pushboolean(L, 0);
    return 1;
  }
  if (nargs > 16)
    return orig(proxy, L);

  for (i = 0; i < nargs; i++) {
    const TValue *tv = L->base + i;
    if (tvisstr(tv)) {
      const GCstr *s = strV(tv);
      q[i] = sj_srv_string_hash_len(strdata(s), s->len);
    } else if (tvisnum(tv)) {
      q[i] = (uint32_t)(int64_t)numV(tv);
    } else {
      return orig(proxy, L);
    }
  }
  ts = (const SjMsvcTagSet *)(ent + 0x150);
  lua_pushboolean(L, sj_srv_tagset_match_multi(ts->data, ts->count, q,
                                               (size_t)nargs, require_all));
  return 1;
}

static int sj_srv_ent_has_any_tag_hook(void *proxy, lua_State *L)
{
  return sj_srv_ent_has_multitag_fast(proxy, L, 0, g_srv_orig_has_any_tag);
}

static int sj_srv_ent_has_all_tags_hook(void *proxy, lua_State *L)
{
  return sj_srv_ent_has_multitag_fast(proxy, L, 1, g_srv_orig_has_all_tags);
}

static int sj_srv_phys_set_cmask_hook(void *proxy, lua_State *L)
{
  typedef void (*set_cmask_fn)(void *, uint16_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  const TValue *tv;
  uint16_t mask = 0;

  if (!comp)
    return g_srv_orig_set_cmask(proxy, L);
  for (tv = L->base; tv < L->top; tv++) {
    if (!tvisnum(tv))
      return g_srv_orig_set_cmask(proxy, L);
    mask |= (uint16_t)(int64_t)numV(tv);
  }
  ((set_cmask_fn)(g_srv_base + g_srv_rvas->direct.fn_phys_set_cmask))(comp, mask);
  return 0;
}

static int sj_srv_ent_set_parent_hook(void *proxy, lua_State *L)
{
  typedef void (*set_parent_fn)(void *, void *, uint8_t);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  ptrdiff_t nargs;

  if (!ent)
    return 0;
  nargs = L->top - L->base;
  if (nargs <= 0 || tvisnil(L->base)) {
    ((set_parent_fn)(g_srv_base + g_srv_rvas->proxies.ent_set_parent_cpp))(ent, NULL, 0);
    return 0;
  }
  if (tvisudata(L->base)) {
    GCudata *ud = udataV(L->base);
    if (ud->len >= 0x18u) {
      const uint8_t *payload = (const uint8_t *)uddata(ud);
      if (*(void *const *)(payload + 0x08) ==
          (const void *)(g_srv_base + g_srv_rvas->luna[SJ_WIN64_LUNA_ENTITY].tag_rva)) {
        void *parent_proxy = *(void *const *)(payload + 0x00);
        if (parent_proxy) {
          uint8_t *parent_ent = sj_srv_ent_resolve(parent_proxy);
          if (parent_ent) {
            uint8_t flag = 0;
            if (nargs >= 2 && !tvisnil(L->base + 1) && !tvisfalse(L->base + 1))
              flag = 1;
            ((set_parent_fn)(g_srv_base + g_srv_rvas->proxies.ent_set_parent_cpp))(
                ent, parent_ent, flag);
            return 0;
          }
          return 0;
        }
      }
    }
  }
  return g_srv_orig_set_parent(proxy, L);
}

static int sj_srv_pf_parse_flags_tab(const GCtab *t, uint8_t flags[6])
{
  uint32_t hi;
  if (!t)
    return 0;
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(t)) {
    const SJShape *sh = sj_tab_shape(t);
    const TValue *slots = tvref(t->array);
    uint32_t nk = (uint32_t)sh->nkeys;
    for (hi = 0; hi < nk; hi++) {
      if (tvisnil(&slots[hi]))
        continue;
      if (!tvisbool(&slots[hi]))
        return 0;
      {
        const GCstr *ks = sh->keys[hi];
        uint32_t h = sj_srv_string_hash_len(strdata(ks), ks->len);
        sj_srv_pf_apply_flag_hash(flags, h, tvistrue(&slots[hi]) ? 1 : 0);
      }
    }
    return 1;
  }
#endif
  if (t->asize > 0) {
    /* If array part has non-nil entries, fall back to stock lua_next */
    uint32_t ai;
    const TValue *arr = tvref(t->array);
    for (ai = 0; ai < t->asize; ai++) {
      if (!tvisnil(&arr[ai]))
        return 0;
    }
  }
  {
    uint32_t hmask = t->hmask;
    const Node *nodes = noderef(t->node);
    if (hmask > 0) {
      for (hi = 0; hi <= hmask; hi++) {
        const Node *nd = &nodes[hi];
        if (tvisnil(&nd->val))
          continue;
        if (!tvisstr(&nd->key))
          return 0;
        if (!tvisbool(&nd->val))
          return 0;
        {
          const GCstr *ks = strV(&nd->key);
          uint32_t h = sj_srv_string_hash_len(strdata(ks), ks->len);
          sj_srv_pf_apply_flag_hash(flags, h, tvistrue(&nd->val) ? 1 : 0);
        }
      }
    }
  }
  return 1;
}

static int sj_srv_pf_isclear_hook(void *proxy, lua_State *L)
{
  typedef void (*w2t_fn)(void *pf, const float pos[3], int32_t out_xy[2]);
  typedef uint8_t (*isclear_fn)(void *pf, const int32_t p1[3],
                                const int32_t p2[3], const uint8_t flags[6]);
  ptrdiff_t nargs = L->top - L->base;
  uint8_t flags[6] = {0, 0, 0, 0, 0, 0};
  float p1[3], p2[3];
  int32_t t1[3] = {2, 0, 0}, t2[3] = {2, 0, 0};
  void *pf;
  int i;

  if (nargs < 6)
    return g_srv_orig_pf_isclear(proxy, L);
  for (i = 0; i < 6; i++) {
    if (!tvisnum(L->base + i))
      return g_srv_orig_pf_isclear(proxy, L);
  }
  if (nargs >= 7 && !tvisnil(L->base + 6)) {
    const TValue *ftv = L->base + 6;
    if (!tvistab(ftv) || !sj_srv_pf_parse_flags_tab(tabV(ftv), flags))
      return g_srv_orig_pf_isclear(proxy, L);
  }

  p1[0] = (float)numV(L->base + 0);
  p1[1] = (float)numV(L->base + 1);
  p1[2] = (float)numV(L->base + 2);
  p2[0] = (float)numV(L->base + 3);
  p2[1] = (float)numV(L->base + 4);
  p2[2] = (float)numV(L->base + 5);

  pf = *(void **)((uint8_t *)proxy + 0x08);
  if (!pf)
    return g_srv_orig_pf_isclear(proxy, L);
  ((w2t_fn)(g_srv_base + g_srv_rvas->proxies.pf_world_to_tile))(pf, p1, &t1[1]);
  ((w2t_fn)(g_srv_base + g_srv_rvas->proxies.pf_world_to_tile))(pf, p2, &t2[1]);
  lua_pushboolean(L, ((isclear_fn)(g_srv_base + g_srv_rvas->proxies.pf_is_clear_cpp))(
                         pf, t1, t2, flags) ? 1 : 0);
  return 1;
}

static SjMsvcPtrVec g_srv_fereg_vec = { NULL, NULL, NULL, NULL };
static int g_srv_fereg_in_use = 0;

#ifdef STARVEJIT_HAS_DIRECT_TAB_RET
/* Item #9b: Direct-Bridge SJ_DRET_TAB leaf for Win64 Sim:FindEntities_Registered. */
static void *sj_srv_dir_sim_find_entities_reg(void *sim_proxy, lua_State *L,
                                              double x, double y, double z,
                                              double rad_d, double reg_d)
{
  typedef void (*em_fereg_fn)(void *em, const float pos[3], float radius,
                              uint16_t reg_id, SjMsvcPtrVec *out_vec);
  uint8_t *sim, *em;
  const GCtab *et;
  float pos[3], radius;
  uint16_t reg_id;
  size_t count, i;
  GCtab *out_t;

  if (!g_srv_direct_findent_reg_ok || !sim_proxy || !L || g_srv_fereg_in_use)
    return NULL;
  sim = *(uint8_t **)sim_proxy;
  em  = sim ? *(uint8_t **)(sim + 0x78) : NULL;
  if (!em)
    return NULL;
  if (g_srv_lua_cache_g != G(L))
    return NULL;
  et = sj_current_plain_ents(L, g_srv_ents_key_ref);
  if (!et)
    return NULL;

  pos[0] = (float)x;
  pos[1] = (float)y;
  pos[2] = (float)z;
  radius = (float)rad_d;
  reg_id = (reg_d >= 0.0 && reg_d < 65536.0) ? (uint16_t)(int64_t)reg_d : 0xffffu;

  g_srv_fereg_in_use = 1;
  if (!g_srv_fereg_vec.begin && g_srv_vec_reserve)
    g_srv_vec_reserve(&g_srv_fereg_vec, 64);
  g_srv_fereg_vec.end = g_srv_fereg_vec.begin;

  ((em_fereg_fn)(g_srv_base + g_srv_rvas->proxies.em_find_ents_reg))(
      em, pos, radius, reg_id, &g_srv_fereg_vec);

  count = (g_srv_fereg_vec.begin && g_srv_fereg_vec.end > g_srv_fereg_vec.begin)
              ? (size_t)(g_srv_fereg_vec.end - g_srv_fereg_vec.begin)
              : 0u;
  if (count == 0u) {
    g_srv_fereg_vec.end = g_srv_fereg_vec.begin;
    g_srv_fereg_in_use = 0;
    return starvejit_tab_new_array_nothrow(L, 0u);
  }
  if (count > 65536u) {
    g_srv_fereg_vec.end = g_srv_fereg_vec.begin;
    g_srv_fereg_in_use = 0;
    return NULL;
  }

  out_t = (GCtab *)starvejit_tab_new_array_nothrow(L, (uint32_t)count);
  if (!out_t || out_t->asize <= (uint32_t)count) {
    g_srv_fereg_vec.end = g_srv_fereg_vec.begin;
    g_srv_fereg_in_use = 0;
    return NULL;
  }

  {
    void **ents = g_srv_fereg_vec.begin;
    TValue *arr = tvref(out_t->array);
    uint32_t out_i = 1u;
    for (i = 0u; i < count; i++) {
      uint32_t guid = *(const uint32_t *)((const uint8_t *)ents[i] + 0x08);
      cTValue *value = sj_lj_tab_getu32_fast(et, guid);
      if (value && !tvisnil(value))
        arr[out_i++].u64 = value->u64;
    }
  }

  g_srv_fereg_vec.end = g_srv_fereg_vec.begin;
  g_srv_fereg_in_use = 0;
  return (void *)out_t;
}
#endif

/* 2A-08 + R3 P1-8/P2-17: Cold (>256) protected result table builder invoked via
   lua_cpcall (zero pre-call GC alloc) so heap-allocated `guids` is ALWAYS freed
   even if lua_getfield("Ents"), non-table Ents check, or lua_createtable raises. */
typedef struct SjSrvFeregBuildCtx {
  const uint32_t *guids;
  size_t          count;
  int             res_ref;
} SjSrvFeregBuildCtx;

static int sj_srv_fereg_build_table_c(lua_State *L)
{
  SjSrvFeregBuildCtx *ctx = (SjSrvFeregBuildCtx *)lua_touserdata(L, 1);
  const uint32_t *guids = ctx->guids;
  size_t count = ctx->count;
  size_t i;
  int ents_idx, res_idx, out_i = 1;

  lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
  ents_idx = lua_gettop(L);
  if (!lua_istable(L, ents_idx))
    return luaL_error(L, "global 'Ents' must be a table");
  lua_createtable(L, (count > (size_t)INT32_MAX) ? INT32_MAX : (int)count, 0);
  res_idx = lua_gettop(L);

  for (i = 0u; i < count; i++) {
    uint32_t guid = guids[i];
    if (guid <= (uint32_t)INT32_MAX) {
      lua_rawgeti(L, ents_idx, (int)guid);
    } else {
      lua_pushnumber(L, (lua_Number)guid);
      lua_rawget(L, ents_idx);
    }
    if (!lua_isnil(L, -1))
      lua_rawseti(L, res_idx, out_i++);
    else
      lua_pop(L, 1);
  }
  ctx->res_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pop(L, 1); /* pop Ents */
  return 0;
}

#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
static uint64_t g_srv_ut_fereg_allocs = 0u;
static uint64_t g_srv_ut_fereg_frees = 0u;
#endif

static int sj_srv_sim_find_ents_reg_hook(void *proxy, lua_State *L)
{
  typedef void (*em_fereg_fn)(void *em, const float pos[3], float radius,
                              uint16_t reg_id, SjMsvcPtrVec *out_vec);
  ptrdiff_t nargs = L->top - L->base;
  uint8_t *sim, *em;
  float pos[3], radius;
  double reg_d;
  uint16_t reg_id;
  size_t count, i;
  uint32_t guid_stack[256];
  uint32_t *guids = guid_stack;
  int ents_idx, res_idx;

  if (nargs < 5 || !tvisnum(L->base + 0) || !tvisnum(L->base + 1) ||
      !tvisnum(L->base + 2) || !tvisnum(L->base + 3) || !tvisnum(L->base + 4)) {
    return g_srv_orig_find_ents_reg(proxy, L);
  }
  sim = *(uint8_t **)proxy;
  em  = sim ? *(uint8_t **)(sim + 0x78) : NULL;
  if (!em || g_srv_fereg_in_use)
    return g_srv_orig_find_ents_reg(proxy, L);

  pos[0] = (float)numV(L->base + 0);
  pos[1] = (float)numV(L->base + 1);
  pos[2] = (float)numV(L->base + 2);
  radius = (float)numV(L->base + 3);
  reg_d  = numV(L->base + 4);
  reg_id = (reg_d >= 0.0 && reg_d < 65536.0) ? (uint16_t)(int64_t)reg_d : 0xffffu;

  /* Reuse persistent vector buffer across calls (zero malloc/free per call!),
     guarded by g_srv_fereg_in_use and released BEFORE calling Lua C-API (A-07). */
  g_srv_fereg_in_use = 1;
  if (!g_srv_fereg_vec.begin && g_srv_vec_reserve)
    g_srv_vec_reserve(&g_srv_fereg_vec, 64);
  g_srv_fereg_vec.end = g_srv_fereg_vec.begin;

  ((em_fereg_fn)(g_srv_base + g_srv_rvas->proxies.em_find_ents_reg))(
      em, pos, radius, reg_id, &g_srv_fereg_vec);

  count = (g_srv_fereg_vec.begin && g_srv_fereg_vec.end > g_srv_fereg_vec.begin)
              ? (size_t)(g_srv_fereg_vec.end - g_srv_fereg_vec.begin)
              : 0u;

  if (count > 0u) {
    if (count > 256u) {
      guids = (uint32_t *)malloc(count * sizeof(uint32_t));
#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
      if (guids) g_srv_ut_fereg_allocs++;
#endif
    }
    if (guids) {
      void **ents = g_srv_fereg_vec.begin;
      for (i = 0u; i < count; i++)
        guids[i] = *(const uint32_t *)((const uint8_t *)ents[i] + 0x08);
    }
  }
  g_srv_fereg_vec.end = g_srv_fereg_vec.begin;
  g_srv_fereg_in_use = 0;

  if (count > 0u && !guids)
    return g_srv_orig_find_ents_reg(proxy, L);

  if (guids != guid_stack) {
    /* 2A-08 + R3 P2-17: Cold heap-backed path (>256 results) runs inside
       lua_cpcall (zero pre-call GC alloc) so `guids` is ALWAYS freed even on
       OOM / _G.__index error / non-table Ents. */
    SjSrvFeregBuildCtx ctx;
    int rc;
    ctx.guids = guids;
    ctx.count = count;
    ctx.res_ref = LUA_NOREF;
    rc = lua_cpcall(L, sj_srv_fereg_build_table_c, &ctx);
    free(guids);
#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
    g_srv_ut_fereg_frees++;
#endif
    if (rc != 0) {
      if (ctx.res_ref != LUA_NOREF)
        luaL_unref(L, LUA_REGISTRYINDEX, ctx.res_ref);
      return lua_error(L);
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, ctx.res_ref);
    luaL_unref(L, LUA_REGISTRYINDEX, ctx.res_ref);
    return 1;
  }

  if (count == 0u) {
    lua_createtable(L, 0, 0);
    return 1;
  }

  lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
  ents_idx = lua_gettop(L);
  if (!lua_istable(L, ents_idx)) {
    lua_pop(L, 1);
    return luaL_error(L, "global 'Ents' must be a table");
  }
  lua_createtable(L, (count > (size_t)INT32_MAX) ? INT32_MAX : (int)count, 0);
  res_idx = lua_gettop(L);

  {
    int out_i = 1;
    for (i = 0u; i < count; i++) {
      uint32_t guid = guids[i];
      if (guid <= (uint32_t)INT32_MAX) {
        lua_rawgeti(L, ents_idx, (int)guid);
      } else {
        lua_pushnumber(L, (lua_Number)guid);
        lua_rawget(L, ents_idx);
      }
      if (!lua_isnil(L, -1))
        lua_rawseti(L, res_idx, out_i++);
      else
        lua_pop(L, 1);
    }
  }
  lua_remove(L, ents_idx);
  return 1;
}

static int sj_srv_install_opt13_proxies(void)
{
  static const uint8_t sig_any[16] = {
    0x40, 0x56, 0x57, 0x41, 0x55, 0x48, 0x83, 0xec,
    0x40, 0x48, 0x8b, 0xf9, 0x48, 0x8b, 0x49, 0x08
  };
  static const uint8_t sig_all[16] = {
    0x40, 0x56, 0x57, 0x41, 0x54, 0x48, 0x83, 0xec,
    0x40, 0x48, 0x8b, 0xf9, 0x48, 0x8b, 0x49, 0x08
  };
  static const uint8_t sig_cm[16] = {
    0x48, 0x89, 0x6c, 0x24, 0x20, 0x56, 0x48, 0x83,
    0xec, 0x20, 0x48, 0x8b, 0xf2, 0x48, 0x8b, 0xe9
  };
  static const uint8_t sig_sp[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x56, 0x48, 0x83,
    0xec, 0x20, 0x48, 0x8b, 0xd9, 0x48, 0x8b, 0x49
  };
  static const uint8_t sig_sp_cpp[8] = {
    0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74
  };
  static const uint8_t sig_pf[16] = {
    0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x10, 0x48,
    0x89, 0x70, 0x18, 0x57, 0x48, 0x81, 0xec, 0xb0
  };
  static const uint8_t sig_w2t[8] = {
    0x48, 0x8b, 0x41, 0x20, 0xf3, 0x0f, 0x10, 0x25
  };
  static const uint8_t sig_pfc[8] = {
    0x4c, 0x89, 0x4c, 0x24, 0x20, 0x48, 0x89, 0x4c
  };
  static const uint8_t sig_fer[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74,
    0x24, 0x10, 0x57, 0x48, 0x81, 0xec, 0x80, 0x00
  };
  static const uint8_t sig_emfer[8] = {
    0x40, 0x57, 0x48, 0x83, 0xec, 0x60, 0x0f, 0xb7
  };
  uintptr_t orig = 0;
  int n = 0;

  if (sj_srv_install_detour(g_srv_rvas->proxies.ent_has_any_tag, sig_any, sizeof(sig_any), 9,
                            (uintptr_t)sj_srv_ent_has_any_tag_hook, &orig,
                            "EntityProxy::HasAnyTag")) {
    g_srv_orig_has_any_tag = (srv_proxy_mfn_t)orig;
    n++;
  }
  if (sj_srv_install_detour(g_srv_rvas->proxies.ent_has_all_tags, sig_all, sizeof(sig_all), 9,
                            (uintptr_t)sj_srv_ent_has_all_tags_hook, &orig,
                            "EntityProxy::HasAllTags")) {
    g_srv_orig_has_all_tags = (srv_proxy_mfn_t)orig;
    n++;
  }
  if (sj_srv_install_detour(g_srv_rvas->proxies.phys_set_cmask_proxy, sig_cm, sizeof(sig_cm), 10,
                            (uintptr_t)sj_srv_phys_set_cmask_hook, &orig,
                            "PhysicsProxy::SetCollisionMask")) {
    g_srv_orig_set_cmask = (srv_proxy_mfn_t)orig;
    n++;
  }
  if (sj_srv_verify_bytes(g_srv_rvas->proxies.ent_set_parent_cpp, sig_sp_cpp, 8, "cEntity::SetParent") &&
      sj_srv_install_detour(g_srv_rvas->proxies.ent_set_parent_proxy, sig_sp, sizeof(sig_sp), 10,
                            (uintptr_t)sj_srv_ent_set_parent_hook, &orig,
                            "EntityProxy::SetParent")) {
    g_srv_orig_set_parent = (srv_proxy_mfn_t)orig;
    n++;
  }
  if (sj_srv_verify_bytes(g_srv_rvas->proxies.pf_world_to_tile, sig_w2t, 8, "cPF::WorldToTile") &&
      sj_srv_verify_bytes(g_srv_rvas->proxies.pf_is_clear_cpp, sig_pfc, 8, "cPF::IsClear") &&
      sj_srv_install_detour(g_srv_rvas->proxies.pf_is_clear_proxy, sig_pf, sizeof(sig_pf), 7,
                            (uintptr_t)sj_srv_pf_isclear_hook, &orig,
                            "PathfinderProxy::IsClear")) {
    g_srv_orig_pf_isclear = (srv_proxy_mfn_t)orig;
    n++;
  }
  if (sj_srv_verify_bytes(g_srv_rvas->proxies.em_find_ents_reg, sig_emfer, 8, "cEM::FindEntsReg") &&
      sj_srv_install_detour(g_srv_rvas->proxies.sim_find_ents_reg, sig_fer, sizeof(sig_fer), 10,
                            (uintptr_t)sj_srv_sim_find_ents_reg_hook, &orig,
                            "SimProxy::FindEntities_Registered")) {
    g_srv_orig_find_ents_reg = (srv_proxy_mfn_t)orig;
    n++;
  }
  /* Opt 13 v2 (R30B Opt 73E): Fast zero-Lua-API TValue hooks (+3 -> 9 total) */
  {
    static const uint8_t sig_mtc[16] = {
      0x48,0x89,0x5c,0x24,0x10, 0x57, 0x48,0x83,0xec,0x40,
      0x48,0x8b,0xfa, 0x48,0x8b,0xd9
    };
    static const uint8_t sig_mtc_cpp[8] = {
      0x4c,0x8b,0x89,0xa0,0x01,0x00,0x00, 0xf3
    };
    static const uint8_t sig_mtxy[16] = {
      0x48,0x89,0x5c,0x24,0x10, 0x57, 0x48,0x83,0xec,0x30,
      0x48,0x8b,0xfa, 0x48,0x8b,0xd9
    };
    static const uint8_t sig_mtxy_cpp[8] = {
      0x48,0x8b,0x81,0xa0,0x01,0x00,0x00, 0xf3
    };
    static const uint8_t sig_taon[16] = {
      0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x20,
      0x48,0x8b,0xf9, 0xe8,0x00,0x00
    };
    static const uint8_t mask_taon[16] = {
      0xff,0xff,0xff,0xff,0xff, 0xff, 0xff,0xff,0xff,0xff,
      0xff,0xff,0xff, 0xff,0x00,0x00
    };
    if (sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_get_tcoords, sig_mtc_cpp, 8, "Map::GetTileCoords_cpp") &&
        sj_srv_install_detour(g_srv_rvas->proxies.map_get_tcoords_proxy, sig_mtc, sizeof(sig_mtc), 10,
                              (uintptr_t)sj_srv_map_get_tcoords_hook, &orig,
                              "MapProxy::GetTileCoordsAtPoint")) {
      g_srv_orig_map_tcoords = (srv_proxy_mfn_t)orig;
      n++;
    }
    if (sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_get_txy, sig_mtxy_cpp, 8, "Map::GetTileXY_cpp") &&
        sj_srv_install_detour(g_srv_rvas->proxies.map_get_txy_proxy, sig_mtxy, sizeof(sig_mtxy), 10,
                              (uintptr_t)sj_srv_map_get_txy_hook, &orig,
                              "MapProxy::GetTileXYAtPoint")) {
      g_srv_orig_map_txy = (srv_proxy_mfn_t)orig;
      n++;
    }
    if (sj_srv_install_detour_masked(g_srv_rvas->proxies.lua_toarrayornil, sig_taon, mask_taon,
                                     sizeof(sig_taon), 10,
                                     (uintptr_t)sj_srv_toarrayornil_hook, &orig,
                                     "toarrayornil")) {
      n++;
    }
  }
  return n;
}

