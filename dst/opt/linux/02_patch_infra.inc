/* =========================================================================
** Shared state & detour / patch infrastructure
** ========================================================================= */

static uintptr_t g_opt_pie = 0;
static uint8_t *g_opt_tramp = NULL;
static size_t g_opt_tramp_used = 0;
static size_t g_opt_tramp_cap = 0;

static inline uint64_t sj_mono_ns(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int env_enabled_default_on(const char *name)
{
  const char *v = getenv(name);
  if (!v || !v[0]) return 1;
  return strcmp(v, "0") != 0;
}

static int env_opt_enabled(const char *opt_var, const char *no_var)
{
  const char *no = getenv(no_var);
  if (no && no[0] && strcmp(no, "0") != 0)
    return 0;
  return env_enabled_default_on(opt_var);
}

static int env_int_default(const char *name, int def_val)
{
  const char *v = getenv(name);
  char *endp = NULL;
  long parsed;
  if (!v || !v[0]) return def_val;
  parsed = strtol(v, &endp, 10);
  if (endp == v || parsed < 0) return def_val;
  if (parsed > 1000000L) parsed = 1000000L;
  return (int)parsed;
}

static uint8_t *opt_alloc_near_trampoline(uintptr_t near_addr, size_t sz)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  uintptr_t step = 0x200000UL;
  uintptr_t max_off = 0x60000000UL;
  uintptr_t off;
  size_t map_sz = (sz + (size_t)pagesz - 1) & ~((size_t)pagesz - 1);

  for (off = step; off <= max_off; off += step) {
    uintptr_t candidates[2];
    int n = 0, k;
    candidates[n++] = (near_addr + off) & ~((uintptr_t)pagesz - 1);
    if (near_addr > off + 0x100000UL)
      candidates[n++] = (near_addr - off) & ~((uintptr_t)pagesz - 1);

    for (k = 0; k < n; k++) {
      void *mem = mmap((void *)candidates[k], map_sz,
                       PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
      if (mem == MAP_FAILED) continue;
      intptr_t diff = (intptr_t)((uintptr_t)mem - near_addr);
      if (diff >= -0x70000000L && diff <= 0x70000000L) {
        g_opt_tramp_cap = map_sz;
        g_opt_tramp_used = 0;
        return (uint8_t *)mem;
      }
      munmap(mem, map_sz);
    }
  }
  return NULL;
}

static uint8_t *opt_tramp_alloc(size_t n)
{
  size_t aligned = (n + 15u) & ~(size_t)15u;
  if (!g_opt_tramp || g_opt_tramp_used + aligned > g_opt_tramp_cap)
    return NULL;
  uint8_t *p = g_opt_tramp + g_opt_tramp_used;
  g_opt_tramp_used += aligned;
  return p;
}

static int opt_verify_bytes(uintptr_t rva, const uint8_t *expected, size_t len,
                            const char *name)
{
  const uint8_t *site = (const uint8_t *)(g_opt_pie + rva);
  if (memcmp(site, expected, len) != 0) {
    fprintf(stderr,
            "[StarveJIT] Engine opt skipped (%s @ 0x%lx): prologue mismatch\n",
            name, (unsigned long)rva);
    return 0;
  }
  return 1;
}

static int opt_install_dropin(uintptr_t rva, const uint8_t *expected,
                              size_t expected_len, void *hook_fn,
                              const char *name)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  uint8_t *site = (uint8_t *)(g_opt_pie + rva);
  uintptr_t pstart, pend;
  uint8_t *stub;
  uintptr_t target = (uintptr_t)hook_fn;
  intptr_t rel;
  int32_t rel32;

  if (expected_len < 9 ||
      expected[0] != 0xf3 || expected[1] != 0x0f ||
      expected[2] != 0x1e || expected[3] != 0xfa)
    return 0;
  if (!opt_verify_bytes(rva, expected, expected_len, name))
    return 0;

  stub = opt_tramp_alloc(16);
  if (!stub) return 0;

  rel = (intptr_t)(stub - (site + 9));
  if (rel < INT32_MIN || rel > INT32_MAX) return 0;
  rel32 = (int32_t)rel;

  /* Trampoline stub: jmp qword ptr [rip+0]; <uint64_t target>; nop; nop */
  stub[0] = 0xff;
  stub[1] = 0x25;
  stub[2] = 0x00;
  stub[3] = 0x00;
  stub[4] = 0x00;
  stub[5] = 0x00;
  memcpy(stub + 6, &target, sizeof(target));
  stub[14] = 0x90;
  stub[15] = 0x90;

  pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
  pend = (((uintptr_t)site + 16) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
  if (mprotect((void *)pstart, pend - pstart,
               PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
    return 0;

  /* Preserve endbr64 at site[0..3]; patch jmp rel32 at site[4..8]. */
  site[4] = 0xe9;
  memcpy(site + 5, &rel32, sizeof(rel32));

  __builtin___clear_cache((char *)site, (char *)(site + 16));
  mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
  return 1;
}

static int opt_install_callorig(uintptr_t rva, const uint8_t *expected,
                                size_t stolen_len, void *hook_fn,
                                void **out_orig_fn, const char *name)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  uint8_t *site = (uint8_t *)(g_opt_pie + rva);
  uintptr_t pstart, pend;
  uint8_t *hook_stub, *orig_stub;
  uintptr_t target = (uintptr_t)hook_fn;
  intptr_t rel_hook, rel_back;
  int32_t rel32_hook, rel32_back;
  size_t k;

  if (stolen_len < 5 || stolen_len > 16) return 0;
  if (expected[0] != 0xf3 || expected[1] != 0x0f ||
      expected[2] != 0x1e || expected[3] != 0xfa)
    return 0;
  if (!opt_verify_bytes(rva, expected, 4 + stolen_len, name))
    return 0;

  hook_stub = opt_tramp_alloc(16);
  orig_stub = opt_tramp_alloc(32);
  if (!hook_stub || !orig_stub) return 0;

  rel_hook = (intptr_t)(hook_stub - (site + 9));
  /* orig_stub layout: [0..3] endbr64, [4..4+stolen_len-1] stolen bytes,
     [4+stolen_len..8+stolen_len] jmp rel32 back to site + 4 + stolen_len */
  rel_back = (intptr_t)((site + 4 + stolen_len) - (orig_stub + 4 + stolen_len + 5));
  if (rel_hook < INT32_MIN || rel_hook > INT32_MAX ||
      rel_back < INT32_MIN || rel_back > INT32_MAX)
    return 0;

  rel32_hook = (int32_t)rel_hook;
  rel32_back = (int32_t)rel_back;

  /* Indirect jump stub to C hook */
  hook_stub[0] = 0xff;
  hook_stub[1] = 0x25;
  hook_stub[2] = 0x00;
  hook_stub[3] = 0x00;
  hook_stub[4] = 0x00;
  hook_stub[5] = 0x00;
  memcpy(hook_stub + 6, &target, sizeof(target));
  hook_stub[14] = 0x90;
  hook_stub[15] = 0x90;

  /* Call-original stub (IBT-safe with leading endbr64) */
  memset(orig_stub, 0x90, 32);
  orig_stub[0] = 0xf3;
  orig_stub[1] = 0x0f;
  orig_stub[2] = 0x1e;
  orig_stub[3] = 0xfa;
  memcpy(orig_stub + 4, expected + 4, stolen_len);
  orig_stub[4 + stolen_len] = 0xe9;
  memcpy(orig_stub + 4 + stolen_len + 1, &rel32_back, sizeof(rel32_back));

  *out_orig_fn = (void *)orig_stub;

  pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
  pend = (((uintptr_t)site + 4 + stolen_len) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
  if (mprotect((void *)pstart, pend - pstart,
               PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
    return 0;

  site[4] = 0xe9;
  memcpy(site + 5, &rel32_hook, sizeof(rel32_hook));
  for (k = 9; k < 4 + stolen_len; k++)
    site[k] = 0x90;

  __builtin___clear_cache((char *)site, (char *)(site + 4 + stolen_len));
  mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
  return 1;
}

static int opt_verify_vtable_slot(uintptr_t slot_rva, uintptr_t expected_fn_rva,
                                  const char *name)
{
  void *const *slot = (void *const *)(g_opt_pie + slot_rva);
  void *expected = (void *)(g_opt_pie + expected_fn_rva);
  if (*slot != expected) {
    fprintf(stderr,
            "[StarveJIT] Engine opt skipped (%s vtable @ 0x%lx): slot mismatch\n",
            name, (unsigned long)slot_rva);
    return 0;
  }
  return 1;
}

static int opt_patch_vtable_slot(uintptr_t slot_rva, uintptr_t expected_fn_rva,
                                 void *new_fn, void **out_old_fn,
                                 const char *name)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  void **slot = (void **)(g_opt_pie + slot_rva);
  uintptr_t pstart, pend;

  if (!opt_verify_vtable_slot(slot_rva, expected_fn_rva, name))
    return 0;

  pstart = ((uintptr_t)slot) & ~((uintptr_t)pagesz - 1);
  pend = (((uintptr_t)slot + sizeof(void *)) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
  if (mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_WRITE) != 0)
    return 0;

  if (out_old_fn) *out_old_fn = *slot;
  *slot = new_fn;

  mprotect((void *)pstart, pend - pstart, PROT_READ);
  return 1;
}

static int opt_patch_code_byte(uintptr_t rva, uint8_t expected_old,
                               uint8_t new_byte)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  uint8_t *site = (uint8_t *)(g_opt_pie + rva);
  uintptr_t pstart, pend;

  if (*site != expected_old) return 0;

  pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
  pend = (((uintptr_t)site + 1) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
  if (mprotect((void *)pstart, pend - pstart,
               PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
    return 0;

  *site = new_byte;
  __builtin___clear_cache((char *)site, (char *)(site + 1));
  mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
  return 1;
}

static int opt_patch_code_bytes(uintptr_t rva, const uint8_t *expected,
                                size_t expected_len, const uint8_t *patch,
                                size_t patch_len, const char *name)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  uint8_t *site = (uint8_t *)(g_opt_pie + rva);
  uintptr_t pstart, pend;

  if (patch_len == 0 || patch_len > expected_len) return 0;
  if (!opt_verify_bytes(rva, expected, expected_len, name))
    return 0;

  pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
  pend = (((uintptr_t)site + patch_len) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
  if (mprotect((void *)pstart, pend - pstart,
               PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
    return 0;

  memcpy(site, patch, patch_len);
  __builtin___clear_cache((char *)site, (char *)(site + patch_len));
  mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
  return 1;
}

static int opt_patch_call_rel32(uintptr_t call_site_rva,
                                const uint8_t *expected_5b,
                                void *target_fn, const char *name)
{
  uint8_t *stub;
  uintptr_t tgt = (uintptr_t)target_fn;
  uintptr_t site_addr = g_opt_pie + call_site_rva;
  intptr_t rel;
  int32_t rel32;
  uint8_t patch[5];

  if (!opt_verify_bytes(call_site_rva, expected_5b, 5, name))
    return 0;
  stub = opt_tramp_alloc(16);
  if (!stub)
    return 0;
  /* movabs rax, target_fn; jmp rax */
  stub[0] = 0x48; stub[1] = 0xb8;
  memcpy(stub + 2, &tgt, sizeof(tgt));
  stub[10] = 0xff; stub[11] = 0xe0;
  rel = (intptr_t)((uintptr_t)stub - (site_addr + 5u));
  if (rel < INT32_MIN || rel > INT32_MAX)
    return 0;
  rel32 = (int32_t)rel;
  patch[0] = 0xe8;
  memcpy(patch + 1, &rel32, sizeof(rel32));
  return opt_patch_code_bytes(call_site_rva, expected_5b, 5, patch, 5, name);
}

/* =========================================================================
** Opt 1: Dead Headless Server Render-Culling QuadTree Bypass
** ========================================================================= */

static void sj_qt_noop(void)
{
}

static uint8_t sj_qt_add_child(void *scene, void *child, uint8_t arg3)
{
  typedef uint8_t (*scene_add_base_fn)(void *, void *, uint8_t);
  uint8_t ok;
  *(uint32_t *)(g_opt_pie + DST_OFF_SCENE_ADD_COUNTER) += 1u;
  ok = ((scene_add_base_fn)(g_opt_pie + DST_OFF_SCENE_ADD_BASE))(scene, child, arg3);
  if (ok) {
    /* Preserve GetWorldMatrix (0x99bd0) fast-path invariant:
       child->qt_node (+0x90) != NULL and child->dirty (+0xc0) = 1. */
    *(void **)((uint8_t *)child + 0x90) = *(void **)((uint8_t *)scene + 0xc8);
    *((uint8_t *)child + 0xc0) = 1;
  }
  return ok;
}

static uint8_t sj_qt_remove_child(void *scene, void *child)
{
  typedef uint8_t (*scene_rem_base_fn)(void *, void *);
  uint8_t ok = ((scene_rem_base_fn)(g_opt_pie + DST_OFF_SCENE_REM_BASE))(scene, child);
  if (ok) {
    *(void **)((uint8_t *)child + 0x90) = NULL;
  }
  return ok;
}

static int install_opt_quadtree(void)
{
  static const uint8_t p_dirty[12]  = { 0xf3,0x0f,0x1e,0xfa, 0x48,0x83,0xec,0x18, 0x48,0x83,0xbe,0x90 };
  static const uint8_t p_query[12]  = { 0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0x4d,0x89, 0xc6,0x41,0x55,0x49 };
  static const uint8_t p_gen[12]    = { 0xf3,0x0f,0x1e,0xfa, 0x41,0x56,0xb9,0x08, 0x00,0x00,0x00,0x41 };
  static const uint8_t p_add[12]    = { 0xf3,0x0f,0x1e,0xfa, 0x55,0x0f,0xb6,0xd2, 0x48,0x89,0xf5,0x53 };
  static const uint8_t p_rem[12]    = { 0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x48, 0x89,0xfd,0x53,0x48 };

  /* Atomic verification of all 5 entrypoints before patching any. */
  if (!opt_verify_bytes(DST_OFF_QT_MARK_DIRTY, p_dirty, sizeof(p_dirty), "qt_mark_dirty") ||
      !opt_verify_bytes(DST_OFF_QT_QUERY, p_query, sizeof(p_query), "qt_query") ||
      !opt_verify_bytes(DST_OFF_QT_GENERATE, p_gen, sizeof(p_gen), "qt_generate") ||
      !opt_verify_bytes(DST_OFF_QT_ADD_CHILD, p_add, sizeof(p_add), "qt_add_child") ||
      !opt_verify_bytes(DST_OFF_QT_REM_CHILD, p_rem, sizeof(p_rem), "qt_rem_child"))
    return 0;

  return opt_install_dropin(DST_OFF_QT_MARK_DIRTY, p_dirty, sizeof(p_dirty), (void *)sj_qt_noop, "qt_mark_dirty") &&
         opt_install_dropin(DST_OFF_QT_QUERY, p_query, sizeof(p_query), (void *)sj_qt_noop, "qt_query") &&
         opt_install_dropin(DST_OFF_QT_GENERATE, p_gen, sizeof(p_gen), (void *)sj_qt_noop, "qt_generate") &&
         opt_install_dropin(DST_OFF_QT_ADD_CHILD, p_add, sizeof(p_add), (void *)sj_qt_add_child, "qt_add_child") &&
         opt_install_dropin(DST_OFF_QT_REM_CHILD, p_rem, sizeof(p_rem), (void *)sj_qt_remove_child, "qt_rem_child");
}

/* =========================================================================
** Opt 2: Matrix4x4::Multiply Unaligned SSE2 Vectorization
** ========================================================================= */

SJ_OPT_API float *sj_mat4_mul(float *out, const float *a, const float *b)
{
  /* Row-major 4x4 multiply: out[i][j] = sum_k a[i][k] * b[k][j].
     All inputs are loaded with unaligned SSE2 loads and all 4 output rows
     are computed in registers before storing, guaranteeing 100% safety for
     out == a, out == b, out == a == b, and 4-byte-aligned callers. */
  __m128 b0 = _mm_loadu_ps(b + 0);
  __m128 b1 = _mm_loadu_ps(b + 4);
  __m128 b2 = _mm_loadu_ps(b + 8);
  __m128 b3 = _mm_loadu_ps(b + 12);

  __m128 a0 = _mm_loadu_ps(a + 0);
  __m128 a1 = _mm_loadu_ps(a + 4);
  __m128 a2 = _mm_loadu_ps(a + 8);
  __m128 a3 = _mm_loadu_ps(a + 12);

  __m128 r0 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(0,0,0,0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(1,1,1,1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(2,2,2,2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a0, a0, _MM_SHUFFLE(3,3,3,3)), b3));

  __m128 r1 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(0,0,0,0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(1,1,1,1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(2,2,2,2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a1, a1, _MM_SHUFFLE(3,3,3,3)), b3));

  __m128 r2 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(0,0,0,0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(1,1,1,1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(2,2,2,2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a2, a2, _MM_SHUFFLE(3,3,3,3)), b3));

  __m128 r3 = _mm_add_ps(
      _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(0,0,0,0)), b0),
                     _mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(1,1,1,1)), b1)),
          _mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(2,2,2,2)), b2)),
      _mm_mul_ps(_mm_shuffle_ps(a3, a3, _MM_SHUFFLE(3,3,3,3)), b3));

  _mm_storeu_ps(out + 0, r0);
  _mm_storeu_ps(out + 4, r1);
  _mm_storeu_ps(out + 8, r2);
  _mm_storeu_ps(out + 12, r3);
  return out;
}

static int install_opt_mat4(void)
{
  static const uint8_t p_mat4[12] = { 0xf3,0x0f,0x1e,0xfa, 0xf3,0x0f,0x10,0x66, 0x30,0xf3,0x44,0x0f };
  return opt_install_dropin(DST_OFF_MAT4_MUL, p_mat4, sizeof(p_mat4),
                            (void *)sj_mat4_mul, "mat4_mul");
}

/* =========================================================================
** Opt 3: ContactProcessedCallback Bit-Flag Fast Path
** ========================================================================= */

static uint8_t sj_contact_processed_cb(uint8_t *cp, uint8_t *body0, uint8_t *body1)
{
  typedef void (*on_phys_coll_fn)(void *sim, void *e0, void *e1,
                                  const float *posB, const float *posA,
                                  const float *normB, int32_t lifeTime);
  uint8_t *e0 = *(uint8_t **)(body0 + 0x108);
  uint8_t *e1 = *(uint8_t **)(body1 + 0x108);
  uint32_t f0, f1;
  void *sim;
  float posB[3], posA[3], normB[3];
  int32_t lifeTime;

  if (!e0 || !e1) return 0;

  /* PhysicsComponent::SetCollisionCallback (0x128e70) keeps bit 0x8
     (CF_CUSTOM_MATERIAL_CALLBACK) at btCollisionObject+0xe0 in exact sync
     with PhysicsComponent::m_hasCollisionCallback (+0xb6). */
  f0 = *(const uint32_t *)(body0 + 0xe0);
  f1 = *(const uint32_t *)(body1 + 0xe0);
  if (!((f0 | f1) & 0x8u)) return 0;

  sim = (f0 & 0x8u) ? *(void **)(e0 + 0xc8) : *(void **)(e1 + 0xc8);
  if (!sim) return 0;

  memcpy(posB, cp + 0x30, sizeof(posB));
  memcpy(posA, cp + 0x20, sizeof(posA));
  memcpy(normB, cp + 0x40, sizeof(normB));
  lifeTime = *(const int32_t *)(cp + 0x98);

  ((on_phys_coll_fn)(g_opt_pie + DST_OFF_ON_PHYS_COLL))(
      sim, e0, e1, posB, posA, normB, lifeTime);
  return 0;
}

static int install_opt_contact(void)
{
  static const uint8_t p_cb[12] = { 0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56, 0x41,0x55,0x41,0x54 };
  return opt_install_dropin(DST_OFF_CONTACT_CB, p_cb, sizeof(p_cb),
                            (void *)sj_contact_processed_cb, "contact_cb");
}

static int g_opt_profile_cpp = 0;

static inline uint64_t sj_prof_now_ns(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

typedef struct SjCppProfEmwu {
  uint32_t raw_n;
  uint32_t count;
  uint32_t skip_notinq;
  uint32_t skip_nopend;
  uint32_t n_inc1;
  uint32_t n_incN;
  uint32_t n_mask;
  uint32_t n_rbtree;
  uint32_t n_early_skip;
  uint32_t n_filter_calls;
  uint32_t n_filter_rc1;
  uint32_t n_filter_rc0;
  uint32_t n_filter_rcm1;
  uint32_t n_gctab_hit;
  uint32_t n_gctab_fb;
  uint32_t n_batch_fast;
  uint32_t ev_cache_cnt;
  uint32_t n_to_fire_ents;
  uint32_t n_push_ev;
  char     sample_ev[48];
  uint32_t sample_ev_cnt;
  uint64_t ns_scan;
  uint64_t ns_collect;
  uint64_t ns_filter;
  uint64_t ns_fire;
} SjCppProfEmwu;

typedef struct SjCppProfEmpu {
  int active;
  uint32_t flush_calls;
  uint32_t n_add;
  uint32_t n_rem;
  uint32_t n_postflush;
  uint32_t n_add_awake;
  uint32_t n_add_awake_fast;
  uint32_t ew_calls;
  uint32_t ew_predefer;
  uint32_t ew_skip;
  uint32_t ew_defer;
  uint32_t ew_lua;
  uint32_t pw_calls;
  uint32_t pw_skip;
  uint32_t pw_lua;
  uint32_t pd_calls;
  uint32_t pd_k;
  uint32_t pd_reps;
  uint32_t pd_top_free_tid;
  uint64_t pd_top_free_ns;
  uint32_t pu_calls;
  uint32_t pu_filter_cnt;
  uint32_t pu_top_tid[2];
  uint64_t pu_top_ns[2];
  uint64_t ns_flush;
  uint64_t ns_postflush;
  uint64_t ns_add_awake;
  uint64_t ns_pd_total;
  uint64_t ns_pd_p1;
  uint64_t ns_pd_p2;
  uint64_t ns_pd_p3;
  uint64_t ns_pd_bcast;
  uint64_t ns_pd_lsr;
  uint64_t ns_pd_free;
  uint64_t ns_pu_comps;
  uint64_t ns_check_sleep;
  uint64_t ns_ew_skip;
  uint64_t ns_pw_skip;
} SjCppProfEmpu;

typedef struct SjCppProfPhys {
  int active;
  uint32_t defer_cnt;
  uint32_t defer_added;
  uint32_t aabb_calls;
  uint32_t aabb_active;
  uint32_t aabb_escaped;
  uint32_t aabb_esc_null;
  uint32_t aabb_esc_st2;
  uint32_t aabb_esc_diag;
  uint32_t aabb_esc_oob;
  uint32_t aabb_mt_fired;
  uint32_t bp_calc_calls;
  uint32_t bp_collide_calls;
  uint32_t bp_mt_fired;
  uint32_t bp_work;
  uint32_t bp_new_pairs;
  uint32_t disp_calls;
  uint32_t disp_total;
  uint32_t disp_par;
  uint32_t disp_ser;
  uint32_t disp_ser_cf;
  uint32_t disp_ser_nsh;
  uint32_t disp_ser_av;
  uint32_t disp_ser_cc;
  uint32_t disp_ser_cmp;
  uint32_t disp_ser_s0t;
  uint32_t disp_ser_s1t;
  uint64_t disp_ser_vt;
  uint32_t disp_null_par;
  uint32_t disp_null_staged;
  uint32_t disp_bvh_par;
  uint32_t disp_bvh_hit;
  uint32_t sync_total;
  uint32_t sync_skipped;
  uint32_t bpi_calls;
  uint32_t bpi_n_isl;
  uint32_t bpi_max_mans;
  uint32_t bpi_total_mans;
  uint32_t bpi_giant_fired;
  uint32_t bpi_giant_fallback;
  uint32_t bpi_giant_nc;
  uint32_t bpi_small_mt;
  uint32_t bpi_kin_isl;
  uint64_t ns_defer;
  uint64_t ns_step;
  uint64_t ns_aabb;
  uint64_t ns_bp_calc;
  uint64_t ns_bp_collide;
  uint64_t ns_disp_total;
  uint64_t ns_disp_p1;
  uint64_t ns_disp_p2;
  uint64_t ns_disp_p3;
  uint64_t ns_bpi_total;
  uint64_t ns_bpi_build;
  uint64_t ns_bpi_sort;
  uint64_t ns_giant_setup;
  uint64_t ns_giant_color;
  uint64_t ns_giant_iters;
  uint64_t ns_giant_finish;
  uint64_t ns_small_isl;
  uint64_t ns_kin_isl;
  uint64_t ns_pred_c;
  uint64_t ns_calc_isl;
  uint64_t ns_integ;
  uint64_t ns_sync_m;
} SjCppProfPhys;

static SjCppProfEmwu g_prof_emwu;
static SjCppProfEmpu g_prof_empu;
static SjCppProfPhys g_prof_phys;

static int g_opt_emwu_v2     = 1;
static int g_opt_empu_v4     = 1;
static int g_opt_bullet_v4   = 1;
static int g_opt_find_ent_v2   = 1;
static int g_opt_bullet_v5     = 1;
static int g_opt_empu_v5       = 1;
static int g_opt_direct_r17    = 1;
static int g_opt_loadlua_fast  = 1;
static int g_opt_spawn_r18     = 1;
static int g_opt_direct_r18    = 1;
static int g_opt_phys_empu_r18 = 1;
static int g_opt_find_ent_v3   = 1;
static int g_opt_phys_wake_ro_v2    = 1;
static int g_opt_direct_r19         = 1;
static int g_opt_em_update_r19      = 1;
static int g_opt_rm3_serialize_fast = 1;
static int g_opt_loadlua_v2         = 1;
static int g_opt_nv_lua_set_fast    = 1;
static int g_opt_direct_r20         = 1;
static int g_opt_rm3_ser_v2         = 1;
static int g_opt_phys_sleep_skip    = 1;
static int g_opt_multitag_fast      = 1;
static int g_opt_direct_r21         = 1;
static int g_opt_nv_slab_32k        = 1;
static int g_opt_anim_lookup_cache  = 1;
static int g_opt_phys_setmask_fast  = 1;
static int g_opt_findents_reg_fast  = 1;
static int g_opt_pf_isclear_fast    = 1;
static int g_opt_bt_aligned_slab    = 1;
static int g_opt_luna_thunk_fast    = 1;
static int g_opt_ent_spawn_r23      = 1;
static int g_opt_rm3_ser_v3         = 1;
static int g_opt_bt_step_fast       = 1;
static int g_opt_luna_thunk_r24     = 1;
static int g_opt_direct_r24         = 1;
static int g_opt_addcomp_v2         = 1;
static int g_opt_addtag_v2          = 1;
static int g_opt_phys_setshape_fast = 1;
static int g_opt_direct_r25         = 1;
static int g_opt_direct_r26         = 1;
static int g_opt_bt_integ_fast      = 1;
static int g_opt_empu_v6            = 1;
static int g_opt_sleep_findents_r26 = 1;
static int g_opt_spawn_r26          = 1;
static int g_opt_bt_phys_r27        = 1;
static int g_opt_empu_v7            = 1;
static int g_opt_nv_spawn_r27       = 1;
static int g_opt_luna_thunk_v2      = 1;
static int g_opt_direct_r27         = 1;
static int g_opt_empu_phase_a_r28   = 1;
static int g_opt_bt_bulk_r28        = 1;
static int g_opt_nv_evstr_slab_r28  = 1;
static int g_opt_rm3_full_r28       = 1;
static int g_opt_misc_r28           = 1;
static int g_opt_r28_71a            = 1;
static int g_opt_bt_phys_r29        = 1;
static int g_opt_empu_flush_r29     = 1;
static int g_opt_spawnprefab_r29    = 1;
static int g_opt_setparent_defer_r29 = 1;
static int g_opt_phys_mask_inplace_r30 = 1;
static int g_opt_findents_v4_r30       = 1;
static int g_opt_empu_emwu_r30         = 1;
static int g_opt_bt_barrier_r30        = 1;
static int g_opt_direct_r30            = 1;
static int g_opt_emwu_preflush_r31     = 1;
static int g_opt_bt_sync_slab_r31      = 1;
static int g_opt_empu_pd_rm3_r31       = 1;
static int g_opt_findents_v5_r31       = 1;
static int g_opt_empu_rm3_r31          = 1;
static int g_opt_opt74e_r33            = 1;
static int g_opt_prefault_idle_r33     = 1;
static int g_opt_opt75a_r34            = 1;
static int g_opt_opt75b_r34            = 1;
static int g_opt_opt75c_r34            = 1;
static int g_opt_opt75d_r34            = 1;
static int g_ent_pad_idx_ok_r34        = 0;
static int g_rm3_pad_gen_ok_r34        = 0;
static int g_rm3_send_ser_hooked_r34   = 0;
static int g_rm3_preser_patched_r34    = 0;
static int g_direct_bridge_r34_ok      = 0;
static int g_kleimalloc_fast_ok_r34    = 0;
static uint32_t g_prefault_frame_ctr_r33 = 0u;
static int g_prefault_init_done_r33    = 0;
static uint64_t g_fe_cell_epoch        = 1ULL;
static uint64_t g_fe_added_bloom_r34   = 0ULL;
#define SJ_FE_POS_EPOCH_SLOTS_R34 256u
#define SJ_FE_POS_EPOCH_MASK_R34  (SJ_FE_POS_EPOCH_SLOTS_R34 - 1u)
static uint64_t g_fe_pos_epochs_r34[SJ_FE_POS_EPOCH_SLOTS_R34];
static int g_fe_inval_hooks_ok         = 0;
static int g_em_update_ent_pos_hooked_r31 = 0;
static int g_in_flush_pending_r31      = 0;
static void sj_fe_cell_snap_clear_r31(int free_mem);
static int g_direct_bridge_r28_ok   = 0;
static int g_direct_bridge_r28_71a_ok = 0;
static int g_direct_bridge_r30_ok   = 0;
static int g_direct_bridge_r33_ok   = 0;
static int g_opt_empu_v6_phase_b_ok = 0;
static int g_opt_empu_v7_pd_loop2_patched = 0;
static int g_bt_solver_convert_ok   = 0;
static int g_rm3_vismask_r29_hooked = 0;
#ifndef STARVEJIT_OPT_UNIT_TEST
static pthread_t g_opt_main_tid;
static int g_opt_main_tid_valid = 0;
#endif
static int g_bt_integ_hooked        = 0;
static int g_bt_pred_contacts_hooked = 0;
static int g_phys_suppress_wake_lua = 0;
static int g_phys_update_active_hooked = 0;

