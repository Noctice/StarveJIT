#ifndef SJ_BULLET_ADJ_UNIT_TEST
/* Build 765779 uses resource indices for the primary depth/stencil target.
** The two direct calls to 0x3796c0 interpret those indices as GL names.
** After consecutive WM_SIZE messages a name can be reused before the old
** resource is retired, and the deferred destructor deletes the new buffer.
** Leave both manager releases and both invalidations intact. The manager
** handles shared depth/stencil and separate buffers, including shutdown. */
#define SJ_PRIMARY_RELEASE_RVA 0x3369u
static const uint8_t sj_primary_release[] = {
  /* Depth (+0xcc), including the manager release at 0x338d. */
  0x8b,0x93,0xcc,0,0,0,0x83,0xfa,0xff,0x74,0x28,0x48,0x8b,0x8b,0x80,0,0,0,
  0xe8,0x40,0x63,0x37,0,0x8b,0x93,0xcc,0,0,0,0x48,0x8b,0x8b,0x10,1,0,0,
  0xe8,0xfe,0x98,1,0,0xc7,0x83,0xcc,0,0,0,0xff,0xff,0xff,0xff,
  /* Stencil (+0xd0), including the manager release at 0x33c0. */
  0x8b,0x93,0xd0,0,0,0,0x83,0xfa,0xff,0x74,0x28,0x48,0x8b,0x8b,0x80,0,0,0,
  0xe8,0x0d,0x63,0x37,0,0x8b,0x93,0xd0,0,0,0,0x48,0x8b,0x8b,0x10,1,0,0,
  0xe8,0xcb,0x98,1,0,0xc7,0x83,0xd0,0,0,0,0xff,0xff,0xff,0xff
};

static const struct {
  uintptr_t rva;
  uint8_t sig[16];
} sj_renderbuffer_checks[] = {
  /* Registration, GL name assignment, and resource release. */
  { 0x380ae4, { 0x48,0x8b,0x8e,0xc8,1,0,0,0x48,0x8b,0xd3,0xe8,0xcd,0xc3,0xc9,0xff,0x8b } },
  { 0x37a366, { 0x48,0x8b,0x5c,0x24,0x40,0x48,0x8b,0x74,0x24,0x50,0x89,1,0xb0,1,0x48,0x83 } },
  { 0x01cc90, { 0x83,0xfa,0xff,0x0f,0x84,0x22,1,0,0,0x56,0x57,0x48,0x83,0xec,0x38,0x48 } },
  /* Deferred retirement -> destructor -> glDeleteRenderbuffers. */
  { 0x37f8e5, { 0x48,0x85,0xff,0x74,0x10,0x48,0x8b,0xcf,0xe8,0x6e,0x4b,0,0,0x48,0x8b,0xcf } },
  { 0x384464, { 0x8b,0x11,0x83,0xfa,0xff,0x74,9,0x48,0x8b,0x49,8,0xe8,0x4c,0x52,0xff,0xff } },
  { 0x3796d4, { 0x48,0x8d,0x54,0x24,0x38,0xb9,1,0,0,0,0xff,0x15,0x7c,0x20,0x14,0 } }
};

static int sj_install_renderbuffer_release(void)
{
  const char *name = "RenderbufferRelease";
  uint8_t *site = (uint8_t *)(g_opt_exe_base + SJ_PRIMARY_RELEASE_RVA);
  const size_t len = sizeof(sj_primary_release);
  DWORD old_prot, ignored;
  size_t i;
  int ok;

  if (!sj_opt_verify_bytes(SJ_PRIMARY_RELEASE_RVA, sj_primary_release, len, name) ||
      !sj_opt_verify_vtable_slot(0x53e350, 2, 0x37f7d0, name))
    return 0;
  for (i = 0; i < sizeof(sj_renderbuffer_checks)/sizeof(sj_renderbuffer_checks[0]); ++i)
    if (!sj_opt_verify_bytes(sj_renderbuffer_checks[i].rva, sj_renderbuffer_checks[i].sig,
                             sizeof(sj_renderbuffer_checks[i].sig), name))
      return 0;

  /* Both calls are on one page. Install together before rendering starts. */
  if (!VirtualProtect(site, len, PAGE_EXECUTE_READWRITE, &old_prot)) {
    if (g_opt_log) g_opt_log("EngineOpt skip %s: VirtualProtect failed (err=%lu)",
                             name, (unsigned long)GetLastError());
    return 0;
  }
  memset(site + (0x337b - SJ_PRIMARY_RELEASE_RVA), 0x90, 5);
  memset(site + (0x33ae - SJ_PRIMARY_RELEASE_RVA), 0x90, 5);
  ok = FlushInstructionCache(GetCurrentProcess(), site, len);
  if (!ok) {
    memcpy(site, sj_primary_release, len);
    FlushInstructionCache(GetCurrentProcess(), site, len);
  }
  if (!VirtualProtect(site, len, old_prot, &ignored) && g_opt_log)
    g_opt_log("EngineOpt %s: restoring protection failed (err=%lu)",
              name, (unsigned long)GetLastError());
  return ok;
}

/* =========================================================================
** Local SSE2 Matrix4x4::Multiply Helper (used by Opt 7 Bloom Occluder Culling;
** engine-wide Matrix4x4 detours are owned by sj_dst_opt_win64_engine_init).
** ========================================================================= */

static float *sj_mat4_mul_win64(float *out, const float *a, const float *b)
{
  /* Row-major 4x4 multiply: out[i][j] = sum_k a[i][k] * b[k][j].
     Unaligned SSE2 loads/stores with all 4 output rows computed before
     writing so out == a, out == b, and out == a == b are 100% safe. */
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

/* =========================================================================
** Client Opt 3 Session Callback (invoked from Unified Engine UpdateGC hook)
**   - Tracks live (cSimulation*, lua_State*) for Opt 3 pacing (decoupled from
**     STARVEJIT_DST_JIT_FRAME_BUDGET).
** ========================================================================= */

static void sj_client_on_sim_update_gc(void *sim, lua_State *L)
{
  sj_pace_reset_frame_budget();
  if (!sim)
    return;
  if (L) {
    g_pace_sim = sim;
    g_pace_sim_L = L;
    if (g_opt3_ready && g_pace_join_complete && sj_is_pure_client() &&
        !sj_client_has_local_player()) {
      sj_pace_reset_join_state();
    }
  } else if (g_pace_sim == sim) {
    sj_pace_clear_sim_ref();
  }
}

/* =========================================================================
** Opt 7: 100%-Bit-Identical Bloom Occluder Culling
** ========================================================================= */

typedef void           (*set_render_target_fn)(void *renderer, int32_t rt_handle, int32_t clear_mode);
typedef const float   *(*get_matrix_fn)(void *renderer, int32_t idx);
typedef uint8_t        (*does_anim_bloom_fn)(void *anim_data);
typedef void           (*drawable_render_fn)(void *self, void *renderer, void *a3,
                                             void *a4, void *a5, uintptr_t a6);

static set_render_target_fn g_orig_set_render_target = NULL;
static get_matrix_fn        g_get_matrix = NULL;
static does_anim_bloom_fn   g_does_anim_bloom = NULL;
static drawable_render_fn   g_orig_anim_render = NULL;
static drawable_render_fn   g_orig_vfx_render = NULL;
static drawable_render_fn   g_orig_image_render = NULL;

static SjBloomState g_bloom;

/* Lazily compute PV = P * V for the current camera/view on the renderer's
   matrix stack (renderer+0x870 = depth, +0x874 = view_id stack). Never calls
   GetMatrix when depth == 0 (avoids engine assert inside SetRenderTarget). */
static int sj_bloom_ensure_pv(void *renderer)
{
  const uint8_t *r = (const uint8_t *)renderer;
  uint32_t depth;
  int32_t view_id;
  const float *P;
  const float *V;

  if (!r || !g_get_matrix) {
    g_bloom.fullscreen = 1;
    return 0;
  }
  depth = *(const uint32_t *)(r + 0x870);
  if (depth == 0 || depth > 32U) {
    g_bloom.fullscreen = 1;
    return 0;
  }
  view_id = *(const int32_t *)(r + 0x874 + (size_t)(depth - 1U) * 4U);
  if (g_bloom.pv_valid && g_bloom.last_view_id == view_id)
    return 1;

  P = g_get_matrix(renderer, 1);
  V = g_get_matrix(renderer, 0);
  if (!P || !V) {
    g_bloom.fullscreen = 1;
    return 0;
  }
  sj_mat4_mul_win64(g_bloom.pv, P, V);
  g_bloom.last_view_id = view_id;
  g_bloom.pv_valid = 1;
  return 1;
}

static void sj_set_render_target_hook(void *renderer, int32_t rt_handle, int32_t clear_mode)
{
  if (renderer && *(const uint32_t *)((const uint8_t *)renderer + 0x938) == 1U)
    sj_bloom_reset(&g_bloom);
  g_orig_set_render_target(renderer, rt_handle, clear_mode);
}

static void sj_anim_render_bloom_hook(void *self, void *renderer, void *a3,
                                      void *a4, void *a5, uintptr_t a6)
{
  if (renderer && self &&
      *(const uint32_t *)((const uint8_t *)renderer + 0x938) == 1U) {
    const uint8_t *d = (const uint8_t *)self;
    int is_bloomer =
      (*(const float *)(d + 0xa8) != 0.0f) ||
      (d[0x1c3] != 0) ||
      (*(const int32_t *)(d + 0xd0) != -1) ||
      (*(const uint64_t *)(d + 0x1f8) != 0 && g_does_anim_bloom(self) != 0);

    if (is_bloomer) {
      if (!g_bloom.fullscreen && sj_bloom_ensure_pv(renderer)) {
        const float *m = (const float *)(d + 0x18);
        float he = 8.0f * sj_bloom_mat4_max_scale(m);
        float cx = m[3], cy = m[7], cz = m[11];
        sj_bloom_add_world_aabb(&g_bloom, g_bloom.pv,
                                cx - he, cy - he, cz - he,
                                cx + he, cy + he, cz + he);
      }
    } else if (d[0x131] == 0) { /* mDepthWrite == 0 */
      if (g_bloom.count == 0 && !g_bloom.fullscreen)
        return;
      if (!g_bloom.fullscreen && sj_bloom_ensure_pv(renderer)) {
        const float *m = (const float *)(d + 0x18);
        float he = 6.0f * sj_bloom_mat4_max_scale(m);
        float cx = m[3], cy = m[7], cz = m[11];
        SjBloomRect rect;
        if (sj_bloom_project_aabb(g_bloom.pv,
                                  cx - he, cy - he, cz - he,
                                  cx + he, cy + he, cz + he, &rect)) {
          if (!sj_bloom_overlaps_any(&g_bloom, &rect))
            return;
        }
      }
    }
  }
  g_orig_anim_render(self, renderer, a3, a4, a5, a6);
}

static void sj_vfx_render_bloom_hook(void *self, void *renderer, void *a3,
                                     void *a4, void *a5, uintptr_t a6)
{
  if (renderer && self && !g_bloom.fullscreen &&
      *(const uint32_t *)((const uint8_t *)renderer + 0x938) == 1U) {
    const uint8_t *d = (const uint8_t *)self;
    const uint8_t *vfx_def = *(const uint8_t *const *)(d + 0x60);
    uint32_t num = *(const uint32_t *)(d + 0x6c);

    if (vfx_def && vfx_def[0x42] != 0 && num != 0) {
      /* Verified at 0x1400b4a64 / 0x1400b4c72: [self+0x80] is AoS float[3*num]
         particle positions; vfx_def[0x41] selects emitter-local space ([self+0x18]). */
      const float *pos = *(const float *const *)(d + 0x80);
      if (!pos || num > 4096U || !sj_bloom_ensure_pv(renderer)) {
        g_bloom.fullscreen = 1;
      } else {
        float minx = pos[0], maxx = pos[0];
        float miny = pos[1], maxy = pos[1];
        float minz = pos[2], maxz = pos[2];
        uint32_t i;
        float pv_local[16];
        const float *pv_use = g_bloom.pv;

        for (i = 1; i < num; i++) {
          float px = pos[i * 3U + 0U];
          float py = pos[i * 3U + 1U];
          float pz = pos[i * 3U + 2U];
          if (px < minx) minx = px;
          if (px > maxx) maxx = px;
          if (py < miny) miny = py;
          if (py > maxy) maxy = py;
          if (pz < minz) minz = pz;
          if (pz > maxz) maxz = pz;
        }
        if (vfx_def[0x41] != 0) {
          sj_mat4_mul_win64(pv_local, g_bloom.pv, (const float *)(d + 0x18));
          pv_use = pv_local;
        }
        sj_bloom_add_world_aabb(&g_bloom, pv_use,
                                minx - 2.5f, miny - 2.5f, minz - 2.5f,
                                maxx + 2.5f, maxy + 2.5f, maxz + 2.5f);
      }
    }
  }
  g_orig_vfx_render(self, renderer, a3, a4, a5, a6);
}

static void sj_image_render_bloom_hook(void *self, void *renderer, void *a3,
                                       void *a4, void *a5, uintptr_t a6)
{
  if (renderer && self && !g_bloom.fullscreen &&
      *(const uint32_t *)((const uint8_t *)renderer + 0x938) == 1U) {
    const uint8_t *img_def = *(const uint8_t *const *)((const uint8_t *)self + 0x18);
    if (img_def && img_def[0x35] != 0)
      g_bloom.fullscreen = 1;
  }
  g_orig_image_render(self, renderer, a3, a4, a5, a6);
}

static int sj_install_opt7_bloom_cull(void)
{
  static const uint8_t sig_set_rt[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
    0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48
  };
  static const uint8_t sig_get_mat[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83,
    0xec, 0x20, 0x83, 0xb9, 0x70, 0x08, 0x00, 0x00
  };
  static const uint8_t sig_bloom_sym[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
    0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57
  };
  uintptr_t o_rt = 0, o_anim = 0, o_vfx = 0, o_img = 0;

  if (!sj_opt_verify_bytes(0x379fb0UL, sig_set_rt, sizeof(sig_set_rt), "SetRenderTarget") ||
      !sj_opt_verify_bytes(0x01e6e0UL, sig_get_mat, sizeof(sig_get_mat), "GetMatrix") ||
      !sj_opt_verify_bytes(0x0f2f80UL, sig_bloom_sym, sizeof(sig_bloom_sym), "DoesAnimHaveAnyBloomingSymbol") ||
      !sj_opt_verify_vtable_slot(0x4d1350UL, 0, 0x0f4080UL, "cRenderAnimData::Render") ||
      !sj_opt_verify_vtable_slot(0x4ccfe0UL, 0, 0x0b4910UL, "cVFXEffect::Render") ||
      !sj_opt_verify_vtable_slot(0x4cff90UL, 0, 0x0e4700UL, "cImageDrawable::Render")) {
    return 0;
  }

  sj_bloom_reset(&g_bloom);
  g_get_matrix      = (get_matrix_fn)(g_opt_exe_base + 0x01e6e0UL);
  g_does_anim_bloom = (does_anim_bloom_fn)(g_opt_exe_base + 0x0f2f80UL);

  if (!sj_opt_install_detour(0x379fb0UL, sig_set_rt, sizeof(sig_set_rt), 5,
                             (uintptr_t)sj_set_render_target_hook, &o_rt,
                             "SetRenderTarget")) {
    return 0;
  }
  g_orig_set_render_target = (set_render_target_fn)o_rt;

  if (!sj_opt_patch_vtable_slot(0x4ccfe0UL, 0, 0x0b4910UL,
                                (uintptr_t)sj_vfx_render_bloom_hook, &o_vfx,
                                "cVFXEffect::Render")) {
    return 0;
  }
  g_orig_vfx_render = (drawable_render_fn)o_vfx;

  if (!sj_opt_patch_vtable_slot(0x4cff90UL, 0, 0x0e4700UL,
                                (uintptr_t)sj_image_render_bloom_hook, &o_img,
                                "cImageDrawable::Render")) {
    return 0;
  }
  g_orig_image_render = (drawable_render_fn)o_img;

  if (!sj_opt_patch_vtable_slot(0x4d1350UL, 0, 0x0f4080UL,
                                (uintptr_t)sj_anim_render_bloom_hook, &o_anim,
                                "cRenderAnimData::Render")) {
    return 0;
  }
  g_orig_anim_render = (drawable_render_fn)o_anim;

  return 1;
}

/* =========================================================================
** Opt 8: GLES2 Uniform Value Cache + Hash-Slot Cache + fastanim_bones Trim
** ========================================================================= */

typedef void (*gl_use_program_fn)(uint32_t program);
typedef void (*gl_uniform1f_fn)(int32_t location, float v0);
typedef void (*gl_uniform_fv_fn)(int32_t location, int32_t count, const float *value);
typedef void (*gl_uniform_mat_fv_fn)(int32_t location, int32_t count,
                                     uint8_t transpose, const float *value);

typedef void (*apply_uniform_list_fn)(void *stage, void *defs_vec,
                                      void *utable, void *render_state);
typedef void (*apply_uniforms_fn)(void *shader, void *utable, void *render_state);

typedef void (*draw_anim_frame_fn)(
  void *a1, const uint8_t *frame, uintptr_t a3, uintptr_t a4,
  uintptr_t a5,  uintptr_t a6,  uintptr_t a7,  uintptr_t a8,
  uintptr_t a9,  uintptr_t a10, uintptr_t a11, uintptr_t a12,
  uintptr_t a13, uintptr_t a14, uintptr_t a15, uintptr_t a16,
  uintptr_t a17, uintptr_t a18, uintptr_t a19, uintptr_t a20,
  uintptr_t a21, uintptr_t a22, uintptr_t a23, uintptr_t a24,
  uintptr_t a25, uintptr_t a26);

static gl_use_program_fn    *g_iat_glUseProgram = NULL;
static gl_uniform1f_fn      *g_iat_glUniform1f = NULL;
static gl_uniform_fv_fn     *g_iat_glUniform1fv = NULL;
static gl_uniform_fv_fn     *g_iat_glUniform2fv = NULL;
static gl_uniform_fv_fn     *g_iat_glUniform3fv = NULL;
static gl_uniform_fv_fn     *g_iat_glUniform4fv = NULL;
static gl_uniform_mat_fv_fn *g_iat_glUniformMatrix2fv = NULL;
static gl_uniform_mat_fv_fn *g_iat_glUniformMatrix3fv = NULL;
static gl_uniform_mat_fv_fn *g_iat_glUniformMatrix4fv = NULL;

static apply_uniform_list_fn g_orig_apply_uniform_list = NULL;
static apply_uniforms_fn     g_orig_apply_uniforms = NULL;
static draw_anim_frame_fn    g_orig_draw_anim_frame = NULL;

static SjUniformValCache  g_uc_val_cache;
static SjUniformSlotCache g_uc_slot_cache;
static DWORD              g_fastanim_tls_idx = TLS_OUT_OF_INDEXES;

static inline int sj_get_fastanim_bone_count(void)
{
  if (g_fastanim_tls_idx == TLS_OUT_OF_INDEXES)
    return 0;
  return (int)(intptr_t)TlsGetValue(g_fastanim_tls_idx);
}

static inline void sj_set_fastanim_bone_count(int count)
{
  if (g_fastanim_tls_idx != TLS_OUT_OF_INDEXES)
    TlsSetValue(g_fastanim_tls_idx, (LPVOID)(intptr_t)count);
}

#include "sj_anim_mesh_win64.h"

/* The normal DrawAnimFrame callers ignore RAX. Only the verified child
   loop consumes it, as the extra byte distance past the current child. */
static uintptr_t sj_draw_anim_frame_hook(
  void *a1, const uint8_t *frame, uintptr_t a3, uintptr_t a4,
  uintptr_t a5,  uintptr_t a6,  uintptr_t a7,  uintptr_t a8,
  uintptr_t a9,  uintptr_t a10, uintptr_t a11, uintptr_t a12,
  uintptr_t a13, uintptr_t a14, uintptr_t a15, uintptr_t a16,
  uintptr_t a17, uintptr_t a18, uintptr_t a19, uintptr_t a20,
  uintptr_t a21, uintptr_t a22, uintptr_t a23, uintptr_t a24,
  uintptr_t a25, uintptr_t a26)
{
  int prev = sj_get_fastanim_bone_count();
  int next = 0;

  /* Only the outer frame owns an AnimState. Recursive frames inherit
     the parent's float guard, and supply attachment transform + offset. */
  int scope = 0;
  SjMeshFamily family = {(const void *)a7, 0, 0}, *saved = g_mesh_family;
  if (!a26 && saved && saved->skip) {
    if (a5 == saved->next+0x70) {
      --saved->skip;
      saved->next += SJ_MESH_CHILD_BYTES;
      return 0;
    }
    saved->skip = 0;
  }
  if (g_mesh_enabled && a26) sj_mesh_maintain(a1);
  if (g_mesh_enabled && g_mesh_skip_transparent && (uint32_t)a22 == 2 &&
      (uint32_t)a21 == 6 && a26 && !a13 && !a14 && !a24 &&
      !(uint8_t)a18 && !(uint8_t)a19 && !(uint8_t)a20 &&
      sj_mesh_empty_colour_pass(a1, (const float *)a3, (void *)a16,
                                (const void *)a6, (const void *)a7)) {
    ++g_mesh.skipped_colour_passes;
    return 0;
  }
  int pass = SJ_MESH_NORMAL;
  if (g_mesh_enabled && g_mesh_set_stencil && (uint32_t)a22 == 2 && a26 && !(uint8_t)a18 &&
      frame && sj_mesh_fade_frame(sj_mesh_u32(frame, 0x20))) {
    if ((uint32_t)a21 == 7 && g_mesh_stencil) pass = SJ_MESH_STENCIL;
    if ((uint32_t)a21 == 6 && g_mesh_composite) pass = SJ_MESH_COMPOSITE;
  }
  if (g_mesh_enabled && !a24 && !(uint8_t)a19 && !(uint8_t)a20 &&
      ((uint32_t)a22 == 1 || pass != SJ_MESH_NORMAL) && a5 && a1 &&
      ((a26 && !a13 && !a14 && !sj_mesh_u32((const void *)(a5-0xb8), 0)) ||
       (!a26 && g_mesh_children && g_mesh_depth && g_mesh_depth < 8 &&
        a13 && a14 && a15 && (uint32_t)a25 == UINT32_MAX))) {
    SjMeshArgs args = { a11, a12, a13, a14, a15, a18, a21, a25, a26, pass };
    if (pass == SJ_MESH_NORMAL) { ++g_mesh_depth; scope = 1; }
    uint32_t consumed = sj_mesh_draw(a1, frame, (const void *)a3, (const uint32_t *)a4,
                                    (const uint8_t *)a5, (const void *)a6, (const void *)a7,
                                    (void *)a8, (void **)a9, (const void *)a10, (void *)a16,
                                    (uint8_t)a17, (uint32_t *)a23, &args);
    if (consumed) {
      if (scope) --g_mesh_depth;
      return (consumed-1)*SJ_MESH_CHILD_BYTES;
    }
  }

  if (frame) {
    uint32_t n = *(const uint32_t *)(frame + 0x20);
    next = sj_fastanim_bone_vec4_count_from_n(n);
  }
  sj_set_fastanim_bone_count(next);
  g_mesh_family = scope && a7 && g_mesh_children ? &family : NULL;
  g_orig_draw_anim_frame(a1, frame, a3, a4,
                         a5, a6, a7, a8, a9, a10, a11, a12,
                         a13, a14, a15, a16, a17, a18, a19, a20,
                         a21, a22, a23, a24, a25, a26);
  g_mesh_family = saved;
  sj_set_fastanim_bone_count(prev);
  if (scope) --g_mesh_depth;
  return 0;
}

/* Build 765779 has two identical reloads of the parent element (RSI).
   Use the second reload for both a successful draw and a missing frame.
   The original loop still adds one child and tests the vector end. Neither
   the vector nor any child object is edited. Only the recursive call uses
   this private return value, so call the hook directly at this site. */
static const uint8_t sj_child_loop[] = {
    0xe8,0xb7,0xf1,0xff,0xff, 0x48,0x8b,0xb4,0x24,0xd0,0x00,0x00,0x00, 0xeb,0x08,
    0x48,0x8b,0xb4,0x24,0xd0,0x00,0x00,0x00, 0x48,0x81,0xc3,0x20,0x01,0x00,0x00,
    0x48,0x3b,0x5f,0x38, 0x0f,0x85,0x74,0xfc,0xff,0xff
};
static uint8_t g_draw_redirect[5];
static uint8_t g_child_step[] = {
    0x48,0xb8,0,0,0,0,0,0,0,0, /* mov rax, sj_draw_anim_frame_hook */
    0xff,0xd0,                   /* call rax */
    0x48,0x01,0xc3              /* add rbx, rax */
};

#define SJ_CHILD_LOOP_RVA 0xf3f24u
#define SJ_DRAW_ANIM_RVA 0xf30e0u

static int sj_install_child_advance(void)
{
  uintptr_t target = (uintptr_t)sj_draw_anim_frame_hook;
  uint8_t *site = (uint8_t *)(g_opt_exe_base + SJ_CHILD_LOOP_RVA);
  DWORD old_prot;
  if (!sj_opt_verify_bytes(SJ_CHILD_LOOP_RVA, sj_child_loop, sizeof(sj_child_loop),
                           "Child animation loop")) return 0;
  memcpy(g_child_step+2, &target, sizeof(target));
  if (!VirtualProtect(site, sizeof(g_child_step), PAGE_EXECUTE_READWRITE, &old_prot)) return 0;
  memcpy(site, g_child_step, sizeof(g_child_step));
  FlushInstructionCache(GetCurrentProcess(), site, sizeof(g_child_step));
  VirtualProtect(site, sizeof(g_child_step), old_prot, &old_prot);
  return 1;
}

static void sj_apply_uniform_list_opt(const void *shader, uint32_t gl_prog,
                                      uint8_t *stage, uint8_t *defs_vec,
                                      uint8_t *utable, void *render_state)
{
  const uint32_t *idx_it  = *(const uint32_t *const *)(stage + 0x40);
  const uint32_t *idx_end = *(const uint32_t *const *)(stage + 0x48);
  const uint8_t *defs_base;
  uint32_t num_buckets;
  const uint8_t *const *buckets;
  uint8_t *stacks_begin;
  uint8_t *stacks_end;
  uint32_t num_slots;

  if (idx_it == idx_end)
    return;

  defs_base    = *(const uint8_t *const *)(defs_vec + 0x08);
  num_buckets  = *(const uint32_t *)(utable + 0x8018);
  buckets      = *(const uint8_t *const *const *)(utable + 0x8010);
  stacks_begin = *(uint8_t **)(utable + 0x8388);
  stacks_end   = *(uint8_t **)(utable + 0x8390);

  if (!defs_base || num_buckets == 0 || !buckets ||
      !stacks_begin || stacks_end < stacks_begin) {
    g_orig_apply_uniform_list(stage, defs_vec, utable, render_state);
    return;
  }

  num_slots = (uint32_t)((size_t)(stacks_end - stacks_begin) / 0x90U);
  sj_uc_slot_validate_table(&g_uc_slot_cache, utable, num_slots);

  for (; idx_it != idx_end; idx_it++) {
    uint32_t u_idx = *idx_it;
    const uint8_t *def = defs_base + (size_t)u_idx * 0x48U;
    uint8_t *b_begin = *(uint8_t **)(def + 0x30);
    uint8_t *b_end   = *(uint8_t **)(def + 0x38);
    int32_t type = *(const int32_t *)(def + 0x00);
    uint8_t *b;

    if (b_end <= b_begin)
      continue;

    for (b = b_begin; b < b_end; b += 0x18U) {
      uint32_t hash = *(const uint32_t *)(b + 0x00);
      uint32_t slot_idx = 0;
      const uint8_t *st;
      uint32_t depth;
      const uint8_t *top;
      uint32_t ver, prev_ver;
      const float *data;
      int32_t gl_loc;
      int force_upload;
      int32_t count;
      size_t byte_size;

      if (!sj_uc_slot_lookup(&g_uc_slot_cache, hash, num_slots, &slot_idx)) {
        uint32_t bkt = hash % num_buckets;
        const uint8_t *node = buckets[bkt];
        const uint8_t *end_sentinel = buckets[num_buckets];

        while (node != NULL) {
          if (*(const uint32_t *)(node + 0x00) == hash)
            break;
          node = *(const uint8_t *const *)(node + 0x08);
        }
        if (node == NULL || node == end_sentinel) {
          g_orig_apply_uniform_list(stage, defs_vec, utable, render_state);
          return;
        }
        slot_idx = *(const uint32_t *)(node + 0x04);
        if (slot_idx >= num_slots) {
          g_orig_apply_uniform_list(stage, defs_vec, utable, render_state);
          return;
        }
        sj_uc_slot_insert(&g_uc_slot_cache, hash, slot_idx);
      }

      st = stacks_begin + (size_t)slot_idx * 0x90U;
      depth = *(const uint32_t *)(st + 0x88);
      if (depth == 0) {
        g_orig_apply_uniform_list(stage, defs_vec, utable, render_state);
        return;
      }

      top = (st + 0x08) + ((size_t)(depth - 1U) << 4);
      ver = *(const uint32_t *)(top + 0x00);
      prev_ver = *(uint32_t *)(b + 0x10);
      if (prev_ver == ver)
        continue;

      *(uint32_t *)(b + 0x10) = ver;
      data = *(const float *const *)(top + 0x08);
      gl_loc = *(const int32_t *)(b + 0x14);
      force_upload = (prev_ver == 0U || prev_ver == 0xffffffffU);

      switch (type) {
      case 0:
      case 1:
        if (!sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, 4U, force_upload)) {
          (*g_iat_glUniform1f)(gl_loc, data[0]);
        }
        break;

      case 2: {
        intptr_t diff = *(const uint8_t *const *)(def + 0x18) -
                        *(const uint8_t *const *)(def + 0x10);
        count = (int32_t)(diff / 24);
        if (count < 1) count = 1;
        byte_size = (size_t)count * 8U;
        if (byte_size > 64U ||
            !sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, byte_size, force_upload)) {
          (*g_iat_glUniform2fv)(gl_loc, count, data);
        }
        break;
      }

      case 3: {
        intptr_t diff = *(const uint8_t *const *)(def + 0x18) -
                        *(const uint8_t *const *)(def + 0x10);
        count = (int32_t)(diff / 24);
        if (count < 1) count = 1;
        byte_size = (size_t)count * 12U;
        if (byte_size > 64U ||
            !sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, byte_size, force_upload)) {
          (*g_iat_glUniform3fv)(gl_loc, count, data);
        }
        break;
      }

      case 4: {
        intptr_t diff = *(const uint8_t *const *)(def + 0x18) -
                        *(const uint8_t *const *)(def + 0x10);
        count = (int32_t)(diff / 24);
        if (count < 1) count = 1;
        if (hash == SJ_FASTANIM_BONES_HASH) {
          int32_t trimmed = sj_fastanim_trim_count(count, sj_get_fastanim_bone_count());
          (*g_iat_glUniform4fv)(gl_loc, trimmed, data);
        } else {
          byte_size = (size_t)count * 16U;
          if (byte_size > 64U ||
              !sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                          gl_prog, gl_loc, (uint16_t)type,
                                          data, byte_size, force_upload)) {
            (*g_iat_glUniform4fv)(gl_loc, count, data);
          }
        }
        break;
      }

      case 5:
        if (!sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, 4U, force_upload)) {
          (*g_iat_glUniform1fv)(gl_loc, 1, data);
        }
        break;

      case 6:
        if (!sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, 16U, force_upload)) {
          (*g_iat_glUniform2fv)(gl_loc, 2, data);
        }
        break;

      case 7:
        if (!sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, 36U, force_upload)) {
          (*g_iat_glUniform3fv)(gl_loc, 3, data);
        }
        break;

      case 8:
        if (!sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, 64U, force_upload)) {
          (*g_iat_glUniform4fv)(gl_loc, 4, data);
        }
        break;

      case 10:
        if (!sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, 16U, force_upload)) {
          (*g_iat_glUniformMatrix2fv)(gl_loc, 1, 1, data);
        }
        break;

      case 15:
        if (!sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, 36U, force_upload)) {
          (*g_iat_glUniformMatrix3fv)(gl_loc, 1, 1, data);
        }
        break;

      case 20:
        if (!sj_uc_val_check_and_update(&g_uc_val_cache, shader, defs_base,
                                        gl_prog, gl_loc, (uint16_t)type,
                                        data, 64U, force_upload)) {
          (*g_iat_glUniformMatrix4fv)(gl_loc, 1, 0, data);
        }
        break;

      default:
        /* Restore version so original ApplyUniformList handles error path. */
        *(uint32_t *)(b + 0x10) = prev_ver;
        g_orig_apply_uniform_list(stage, defs_vec, utable, render_state);
        return;
      }
    }
  }
}

static void sj_apply_uniforms_hook(void *shader, void *utable, void *render_state)
{
  uint8_t *s = (uint8_t *)shader;
  uint8_t *rs = (uint8_t *)render_state;
  uint32_t gl_prog;

  if (!s || !utable || !rs) {
    g_orig_apply_uniforms(shader, utable, render_state);
    return;
  }

  gl_prog = *(const uint32_t *)(s + 0xec);
  if (*(uint32_t *)(rs + 0x18) != *(const uint32_t *)(rs + 0x1c)) {
    (*g_iat_glUseProgram)(gl_prog);
    *(uint32_t *)(rs + 0x18) = *(const uint32_t *)(rs + 0x1c);
  }

  sj_apply_uniform_list_opt(shader, gl_prog, s + 0x08, s + 0x158,
                            (uint8_t *)utable, render_state);
  sj_apply_uniform_list_opt(shader, gl_prog, s + 0x60, s + 0x158,
                            (uint8_t *)utable, render_state);
}

static int sj_install_opt8_uniform_cache(void)
{
  static const uint8_t sig_apply_uniforms[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
    0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57
  };
  static const uint8_t sig_apply_list[16] = {
    0x48, 0x8b, 0xc4, 0x4c, 0x89, 0x40, 0x18, 0x48,
    0x89, 0x50, 0x10, 0x53, 0x57, 0x48, 0x81, 0xec
  };
  uintptr_t o_apply = 0, o_apply2 = 0;

  if (!sj_opt_verify_bytes(0x387610UL, sig_apply_uniforms, sizeof(sig_apply_uniforms), "cShader::ApplyUniforms") ||
      !sj_opt_verify_bytes(0x386f90UL, sig_apply_list, sizeof(sig_apply_list), "cShader::ApplyUniformList") ||
      !sj_opt_verify_vtable_slot(0x53f988UL, 0, 0x387610UL, "cShader::ApplyUniforms_vt1")) {
    return 0;
  }

  g_iat_glUniform1f        = (gl_uniform1f_fn *)(g_opt_exe_base + 0x4bb590UL);
  g_iat_glUniform2fv       = (gl_uniform_fv_fn *)(g_opt_exe_base + 0x4bb598UL);
  g_iat_glUniform3fv       = (gl_uniform_fv_fn *)(g_opt_exe_base + 0x4bb5a0UL);
  g_iat_glUniform4fv       = (gl_uniform_fv_fn *)(g_opt_exe_base + 0x4bb5a8UL);
  g_iat_glUniformMatrix2fv = (gl_uniform_mat_fv_fn *)(g_opt_exe_base + 0x4bb5b0UL);
  g_iat_glUniformMatrix3fv = (gl_uniform_mat_fv_fn *)(g_opt_exe_base + 0x4bb5b8UL);
  g_iat_glUniformMatrix4fv = (gl_uniform_mat_fv_fn *)(g_opt_exe_base + 0x4bb5c0UL);
  g_iat_glUniform1fv       = (gl_uniform_fv_fn *)(g_opt_exe_base + 0x4bb5c8UL);
  g_iat_glUseProgram       = (gl_use_program_fn *)(g_opt_exe_base + 0x4bb628UL);

  if (!*g_iat_glUniform1f || !*g_iat_glUniform2fv || !*g_iat_glUniform3fv ||
      !*g_iat_glUniform4fv || !*g_iat_glUniformMatrix2fv || !*g_iat_glUniformMatrix3fv ||
      !*g_iat_glUniformMatrix4fv || !*g_iat_glUniform1fv || !*g_iat_glUseProgram) {
    if (g_opt_log)
      g_opt_log("EngineOpt skip UniformCache: unresolved GLESv2 IAT slot");
    return 0;
  }

  memset(&g_uc_val_cache, 0, sizeof(g_uc_val_cache));
  memset(&g_uc_slot_cache, 0, sizeof(g_uc_slot_cache));
  g_orig_apply_uniform_list = (apply_uniform_list_fn)(g_opt_exe_base + 0x386f90UL);

  if (!sj_opt_patch_vtable_slot(0x53f988UL, 0, 0x387610UL,
                                (uintptr_t)sj_apply_uniforms_hook, &o_apply,
                                "cShader::ApplyUniforms_vt1")) {
    return 0;
  }
  g_orig_apply_uniforms = (apply_uniforms_fn)o_apply;

  /* Patch derived shader vtable sharing cShader::ApplyUniforms (0x53f9f0). */
  if (sj_opt_verify_vtable_slot(0x53f9f0UL, 0, 0x387610UL, "cShader::ApplyUniforms_vt2")) {
    sj_opt_patch_vtable_slot(0x53f9f0UL, 0, 0x387610UL,
                             (uintptr_t)sj_apply_uniforms_hook, &o_apply2,
                             "cShader::ApplyUniforms_vt2");
  }

  return 1;
}

/* Opt 8B and AnimMeshCache share one detour and can run independently. */
static int sj_install_draw_anim(int trim, int mesh)
{
  static const uint8_t sig[16] = {
    0x4c, 0x89, 0x4c, 0x24, 0x20, 0x4c, 0x89, 0x44,
    0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10, 0x48
  };
  uintptr_t orig = 0;
  if (!sj_opt_verify_bytes(SJ_DRAW_ANIM_RVA, sig, sizeof(sig), "DrawAnimFrame"))
    return 0;
  if (mesh) mesh = sj_mesh_install();
  if (trim) g_fastanim_tls_idx = TlsAlloc();
  if (!mesh && g_fastanim_tls_idx == TLS_OUT_OF_INDEXES) return 0;
  if (!sj_opt_install_detour(SJ_DRAW_ANIM_RVA, sig, sizeof(sig), sizeof(g_draw_redirect),
                             (uintptr_t)sj_draw_anim_frame_hook, &orig, "DrawAnimFrame")) {
    if (g_fastanim_tls_idx != TLS_OUT_OF_INDEXES) TlsFree(g_fastanim_tls_idx);
    g_fastanim_tls_idx = TLS_OUT_OF_INDEXES;
    return 0;
  }
  g_orig_draw_anim_frame = (draw_anim_frame_fn)orig;
  memcpy(g_draw_redirect, (const void *)(g_opt_exe_base + SJ_DRAW_ANIM_RVA), sizeof(g_draw_redirect));
  g_mesh_enabled = mesh;
  if (mesh && g_mesh_siblings && !sj_opt_env_is_disabled("STARVEJIT_DST_ANIM_CHILD_ADVANCE")) {
    g_mesh_child_advance = sj_install_child_advance();
    if (g_opt_log)
      g_opt_log("AnimMeshCache child_advance=%s", g_mesh_child_advance ? "ON" : "SKIP");
  }
  return g_fastanim_tls_idx != TLS_OUT_OF_INDEXES;
}

/* =========================================================================
** Public Entrypoints (Client-Only Hooks: Opt 3, Opt 7, Opt 8)
** ========================================================================= */

void sj_dst_opt_win64_yield_draw_anim_frame(void)
{
  static const uint8_t orig_prolog[5] = { 0x4c, 0x89, 0x4c, 0x24, 0x20 };
  DWORD old_prot = 0;
  uint8_t *site, *child;
  size_t len;
  if (!g_opt_exe_base || !g_orig_draw_anim_frame || !g_draw_redirect[0])
    return;
  /* Both sites share a page in 765779. A direct child call would bypass
  ** the new owner even after the DrawAnimFrame prologue was restored.
  ** Check ownership of both patches before changing either one. */
  site = (uint8_t *)(g_opt_exe_base + SJ_DRAW_ANIM_RVA);
  child = (uint8_t *)(g_opt_exe_base + SJ_CHILD_LOOP_RVA);
  if (memcmp(site, g_draw_redirect, sizeof(g_draw_redirect)) ||
      (g_mesh_child_advance && memcmp(child, g_child_step, sizeof(g_child_step))))
    return;
  len = g_mesh_child_advance ? SJ_CHILD_LOOP_RVA - SJ_DRAW_ANIM_RVA + sizeof(g_child_step)
                             : sizeof(orig_prolog);
  if (VirtualProtect(site, len, PAGE_EXECUTE_READWRITE, &old_prot)) {
    if (g_mesh_child_advance) {
      memcpy(child, sj_child_loop, sizeof(g_child_step));
      g_mesh_child_advance = 0;
    }
    memcpy(site, orig_prolog, sizeof(orig_prolog));
    FlushInstructionCache(GetCurrentProcess(), site, len);
    VirtualProtect(site, len, old_prot, &old_prot);
    /* Keep the original trampoline valid for any draw already in flight. */
    g_draw_redirect[0] = 0;
    if (InterlockedExchange(&g_mesh_enabled, 0)) sj_mesh_clear_sources();
    if (g_fastanim_tls_idx != TLS_OUT_OF_INDEXES)
      TlsSetValue(g_fastanim_tls_idx, (LPVOID)0);
    if (g_opt_log)
      g_opt_log("Client BoneTrim/AnimMeshCache: yielded DrawAnimFrame for native plugin compatibility");
  }
}

void sj_dst_opt_win64_on_lua_close(lua_State *L)
{
  if (!g_opt_exe_base)
    return;
  if (L == NULL || g_pace_sim_L == L) {
    sj_pace_clear_sim_ref();
    sj_pace_reset_join_state();
    if (g_opt3_ready && g_pending.active) {
      int can_dealloc = 0;
      if (g_pending.rm != NULL && g_pending.peer != NULL &&
          *(void *const *)((const uint8_t *)g_pending.rm + 0x08) == g_pending.peer &&
          sj_rakpeer_is_active(g_pending.peer)) {
        can_dealloc = 1;
      }
      sj_pending_release(can_dealloc);
    }
  }
}

void sj_dst_opt_win64_install(uintptr_t exe_base, int is_client,
                              sj_dst_opt_log_fn log_fn)
{
  LARGE_INTEGER freq;
  int opt3_pace = 0, opt3_phys_defer = 0;
  int opt7_bloom = 0;
  int opt8_uc = 0, opt8_bones = 0;
  int want_opt3, want_opt7, want_opt8;
  int want_mesh, want_release, release = 0;
  const char *budget_env;

  if (!exe_base || !is_client)
    return;

  g_opt_exe_base = exe_base;
  g_opt_log = log_fn;

  if (sj_opt_env_is_disabled("STARVEJIT_DST_ENGINE_OPT")) {
    if (g_opt_log)
      g_opt_log("Client render/net opts: disabled (STARVEJIT_DST_ENGINE_OPT=0)");
    return;
  }

  QueryPerformanceFrequency(&freq);
  g_qpc_freq = (freq.QuadPart > 0) ? (int64_t)freq.QuadPart : 10000000LL;

  want_opt7 = !sj_opt_env_is_disabled("STARVEJIT_DST_OPT_BLOOM_CULL");
  want_opt8 = !sj_opt_env_is_disabled("STARVEJIT_DST_OPT_UNIFORM_CACHE");
  want_mesh = !sj_opt_env_is_disabled("STARVEJIT_DST_OPT_ANIM_MESH_CACHE");

  g_client_net_budget_ms = 5.0;
  budget_env = getenv("STARVEJIT_DST_CLIENT_NET_BUDGET_MS");
  if (budget_env && budget_env[0] != '\0') {
    char *endp = NULL;
    double val = strtod(budget_env, &endp);
    if (endp != budget_env && val > 0.0 && val < 10000.0)
      g_client_net_budget_ms = val;
    else
      g_client_net_budget_ms = 0.0;
  }
  want_opt3 = (g_client_net_budget_ms > 0.0);

  want_release = !sj_opt_env_is_disabled("STARVEJIT_DST_OPT_RENDERBUFFER_RELEASE");
  if (want_release)
    release = sj_install_renderbuffer_release();
  if (want_opt3) {
    opt3_pace = sj_install_opt3_net_pacing(&opt3_phys_defer);
    if (opt3_pace)
      sj_dst_opt_win64_server_set_sim_gc_cb(sj_client_on_sim_update_gc);
  }
  if (want_opt7)
    opt7_bloom = sj_install_opt7_bloom_cull();
  if (want_opt8)
    opt8_uc = sj_install_opt8_uniform_cache();
  if (opt8_uc || want_mesh)
    opt8_bones = sj_install_draw_anim(opt8_uc, want_mesh);

  sj_opt_seal_island();

  if (g_opt_log) {
    char pace_buf[48];
    if (!want_opt3)
      snprintf(pace_buf, sizeof(pace_buf), "OFF");
    else if (opt3_pace)
      snprintf(pace_buf, sizeof(pace_buf), "%.1fms%s",
               g_client_net_budget_ms, opt3_phys_defer ? "+PhysDefer" : "");
    else
      snprintf(pace_buf, sizeof(pace_buf), "SKIP");

    g_opt_log("Client render/net opts: NetPace=%s BloomCull=%s UniformCache=%s%s AnimMeshCache=%s RenderbufferRelease=%s",
              pace_buf,
              !want_opt7 ? "OFF" : (opt7_bloom ? "ON" : "SKIP"),
              !want_opt8 ? "OFF" : (opt8_uc    ? "ON" : "SKIP"),
              (want_opt8 && opt8_uc && opt8_bones) ? "+BoneTrim" : "",
              !want_mesh ? "OFF" : (g_mesh_enabled ? "ON" : "SKIP"),
              !want_release ? "OFF" : (release ? "ON" : "SKIP"));
  }
}

#endif /* !SJ_BULLET_ADJ_UNIT_TEST */
