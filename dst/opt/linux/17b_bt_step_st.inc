/* =========================================================================
** Opt 67B: Fast Bullet Step Pipeline (applyDamping, predictIntegratedTransform,
**          createPredictiveContacts, and O(N) btUnionFind::sortIslands)
** ========================================================================= */

typedef void (*bt_apply_damping_fn)(void *body, float dt);
typedef void (*bt_pred_integ_fn)(const void *body, float dt, void *out_tr);
typedef void (*bt_create_pred_fn)(void *world, float dt);
typedef void (*bt_uf_sort_fn)(void *uf);

static bt_apply_damping_fn g_orig_bt_apply_damping = NULL;
static bt_pred_integ_fn    g_orig_bt_pred_integ    = NULL;
static bt_create_pred_fn   g_orig_bt_create_pred   = NULL;
static bt_uf_sort_fn       g_orig_bt_uf_sort       = NULL;
static SjBtDampCache       g_bt_damp_cache;
static int32_t            *g_bt_uf_counts          = NULL;
static SjBtUfElem         *g_bt_uf_tmp             = NULL;
static int                 g_bt_uf_cap             = 0;

static void sj_bt_apply_damping_hook(void *body_ptr, float dt)
{
  uint8_t *body = (uint8_t *)body_ptr;
  float lin_d, ang_d;
  if (!g_opt_bt_step_fast || !body || body[0x1e0] != 0u) {
    g_orig_bt_apply_damping(body_ptr, dt);
    return;
  }
  lin_d = *(const float *)(body + 0x1d8);
  ang_d = *(const float *)(body + 0x1dc);
  if (lin_d != 0.0f) {
    float f = sj_bt_damping_factor_cached(&g_bt_damp_cache, lin_d, dt);
    *(float *)(body + 0x154) *= f;
    *(float *)(body + 0x158) *= f;
    *(float *)(body + 0x15c) *= f;
  }
  if (ang_d != 0.0f) {
    float f = sj_bt_damping_factor_cached(&g_bt_damp_cache, ang_d, dt);
    *(float *)(body + 0x164) *= f;
    *(float *)(body + 0x168) *= f;
    *(float *)(body + 0x16c) *= f;
  }
}

static void sj_bt_pred_integ_hook(const void *body_ptr, float dt, void *out_tr)
{
  if (g_opt_bt_step_fast &&
      sj_bt_predict_integrated_zero_angvel((const uint8_t *)body_ptr, dt, (uint8_t *)out_tr))
    return;
  g_orig_bt_pred_integ(body_ptr, dt, out_tr);
}

static void sj_bt_create_pred_contacts_hook(void *world_ptr, float dt)
{
  uint8_t *world = (uint8_t *)world_ptr;
  int32_t n, i;
  uint8_t **bodies;
  uint8_t use_ccd;

  if (!g_opt_bt_step_fast || !world ||
      *(const int32_t *)(world + 0x1ac) > 0 ||
      *(void *const *)(world + 0x1b8) != NULL) {
    g_orig_bt_create_pred(world_ptr, dt);
    return;
  }

  world[0x1c0] = 1u;
  *(void **)(world + 0x1b8) = NULL;
  *(uint64_t *)(world + 0x1ac) = 0ULL;

  n = *(const int32_t *)(world + 0x144);
  if (n <= 0)
    return;
  bodies = *(uint8_t ***)(world + 0x150);
  use_ccd = world[0x40];
  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    *(float *)(body + 0x110) = 1.0f;
    if (use_ccd) {
      int32_t act = *(const int32_t *)(body + 0xec);
      if (act != 5 && act != 2 && (body[0xe0] & 3u) == 0u) {
        float ccd = *(const float *)(body + 0x118);
        if (!(ccd * ccd == 0.0f)) {
          g_orig_bt_create_pred(world_ptr, dt);
          return;
        }
      }
    }
  }
}

static void sj_bt_uf_sort_islands_hook(void *uf_ptr)
{
  uint8_t *uf = (uint8_t *)uf_ptr;
  int n;
  SjBtUfElem *elems;

  if (!g_opt_bt_step_fast || !uf) {
    g_orig_bt_uf_sort(uf_ptr);
    return;
  }
  n = *(const int32_t *)(uf + 0x04);
  if (n <= 0)
    return;
  elems = *(SjBtUfElem **)(uf + 0x10);
  if (!elems)
    return;
  if (n > g_bt_uf_cap) {
    int new_cap = (n < 2048) ? 2048 : (n + (n >> 1));
    int32_t *nc = (int32_t *)realloc(g_bt_uf_counts, (size_t)new_cap * sizeof(int32_t));
    SjBtUfElem *nt = (SjBtUfElem *)realloc(g_bt_uf_tmp, (size_t)new_cap * sizeof(SjBtUfElem));
    if (nc) g_bt_uf_counts = nc;
    if (nt) g_bt_uf_tmp = nt;
    if (nc && nt) {
      g_bt_uf_cap = new_cap;
    } else {
      g_orig_bt_uf_sort(uf_ptr);
      return;
    }
  }
  if (!sj_bt_uf_sort_islands_kernel(elems, n, g_bt_uf_counts, g_bt_uf_tmp))
    g_orig_bt_uf_sort(uf_ptr);
}

static int install_opt_bt_step_fast(void)
{
  /* 0x36e6e0: endbr64; push rbx (1B); movaps xmm1,xmm0 (3B); mov rbx,rdi (3B) -> 7B stolen */
  static const uint8_t p_damp[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x53,0x0f,0x28,0xc8,0x48,0x89,0xfb, 0x48,0x83,0xec,0x10,0xf3
  };
  /* 0x36d5d0: endbr64; push r15 (2B); movaps xmm5,xmm0 (3B) -> 5B stolen */
  static const uint8_t p_pred_i[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x0f,0x28,0xe8, 0x66,0x0f,0xef,0xdb,0x41,0x56,0x41
  };
  /* 0x366f60: endbr64; push r15 (2B); push r14 (2B); push r13 (2B) -> 6B stolen */
  static const uint8_t p_pred_c[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55, 0x41,0x54,0x55,0x31,0xed,0x53
  };
  /* 0x3c5830: endbr64; push r15 (2B); push r14 (2B); push r13 (2B) -> 6B stolen */
  static const uint8_t p_uf[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55, 0x41,0x54,0x55,0x53,0x48,0x83
  };
  void *orig = NULL;
  int ok = 0;

  memset(&g_bt_damp_cache, 0, sizeof(g_bt_damp_cache));
  if (opt_install_callorig(DST_OFF_BT_APPLY_DAMPING, p_damp, 7,
                           (void *)sj_bt_apply_damping_hook, &orig, "bt_apply_damping_67b")) {
    g_orig_bt_apply_damping = (bt_apply_damping_fn)orig;
    ok |= 1;
  }
  orig = NULL;
  if (opt_install_callorig(DST_OFF_BT_PREDICT_INTEGRATED, p_pred_i, 5,
                           (void *)sj_bt_pred_integ_hook, &orig, "bt_pred_integ_67b")) {
    g_orig_bt_pred_integ = (bt_pred_integ_fn)orig;
    ok |= 2;
  }
  orig = NULL;
  if (opt_install_callorig(DST_OFF_BT_PRED_CONTACTS, p_pred_c, 6,
                           (void *)sj_bt_create_pred_contacts_hook, &orig, "bt_create_pred_67b")) {
    g_orig_bt_create_pred = (bt_create_pred_fn)orig;
    g_bt_pred_contacts_hooked = 1;
    ok |= 4;
  }
  orig = NULL;
  if (opt_install_callorig(DST_OFF_BT_UF_SORT_ISLANDS, p_uf, 6,
                           (void *)sj_bt_uf_sort_islands_hook, &orig, "bt_uf_sort_67b")) {
    g_orig_bt_uf_sort = (bt_uf_sort_fn)orig;
    ok |= 8;
  }
  return ok;
}

/* =========================================================================
** Opt 68C: Physics::SetShape Duplicate Inertia/MassProps/Tensor Elimination
** (0x12a5fb..0x12a623) + Cached-AABB btCompoundShape::calculateLocalInertia
** ========================================================================= */
typedef void (*bt_comp_calc_inertia_fn)(const void *shape, float mass,
                                        float *out_inertia);
static bt_comp_calc_inertia_fn g_orig_bt_comp_calc_inertia = NULL;

static void sj_bt_compound_calc_inertia_hook(const void *shape, float mass,
                                             float *out_inertia)
{
  const uint8_t *s = (const uint8_t *)shape;
  int32_t num_children = *(const int32_t *)(s + 0x1c);
  void *const *vtbl = *(void *const *const *)s;
  if (num_children > 0 &&
      vtbl[0x10 / sizeof(void *)] == (void *)(g_opt_pie + DST_OFF_BT_COMP_GET_AABB) &&
      vtbl[0x60 / sizeof(void *)] == (void *)(g_opt_pie + DST_OFF_BT_COMP_GET_MARGIN)) {
    sj_bt_compound_calc_inertia_r25((const float *)(s + 0x38),
                                    (const float *)(s + 0x48),
                                    *(const float *)(s + 0x64),
                                    mass, out_inertia);
    return;
  }
  g_orig_bt_comp_calc_inertia(shape, mass, out_inertia);
}

static int install_opt_phys_setshape_fast(void)
{
  /* 68C-1: Exact 40B duplicate block at cPhysicsComponent::SetShape 0x12a5fb..0x12a623:
       mov rdi, [rbp+0x88]; mov rax, [rdi]; call [rax+0x40];
       mov rdi, [rbp+0x78]; movss xmm0, [rsp+0x4]; mov rsi, r12; call 0x36ebe0;
       mov rdi, [rbp+0x78]; call 0x36ed70 */
  static const uint8_t p_dup40[40] = {
    0x48,0x8b,0xbd,0x88,0x00,0x00,0x00,
    0x48,0x8b,0x07,
    0xff,0x50,0x40,
    0x48,0x8b,0x7d,0x78,
    0xf3,0x0f,0x10,0x44,0x24,0x04,
    0x4c,0x89,0xe6,
    0xe8,0xc6,0x45,0x24,0x00,
    0x48,0x8b,0x7d,0x78,
    0xe8,0x4d,0x47,0x24,0x00
  };
  /* Exact 39B + 1 NOP inline replacement updating only CF_STATIC_OBJECT (bit 0)
     of rb->m_collisionFlags ([rb+0xe0]) identically to 0x36ebe0:
       mov    rdi, [rbp+0x78]           (4B)
       mov    eax, [rdi+0xe0]           (6B)
       and    eax, -2                   (3B)
       pxor   xmm1, xmm1                (4B)
       movss  xmm0, [rsp+0x4]           (6B)
       ucomiss xmm0, xmm1               (3B)
       jp     +5                        (2B)
       jne    +3                        (2B)
       or     eax, 1                    (3B)
       mov    [rdi+0xe0], eax           (6B)
       nop                              (1B) */
  static const uint8_t r_flags40[40] = {
    0x48,0x8b,0x7d,0x78,
    0x8b,0x87,0xe0,0x00,0x00,0x00,
    0x83,0xe0,0xfe,
    0x66,0x0f,0xef,0xc9,
    0xf3,0x0f,0x10,0x44,0x24,0x04,
    0x0f,0x2e,0xc1,
    0x7a,0x05,
    0x75,0x03,
    0x83,0xc8,0x01,
    0x89,0x87,0xe0,0x00,0x00,0x00,
    0x90
  };
  int ok = 0;
  void *old_fn = NULL;

  if (opt_patch_code_bytes(DST_OFF_PHYS_SETSHAPE_DUP_SITE, p_dup40, sizeof(p_dup40),
                           r_flags40, sizeof(r_flags40), "phys_setshape_dedup_68c"))
    ok |= 1;

  /* 68C-2: Patch btCompoundShape::calculateLocalInertia vtable slot (+0x40). */
  if (opt_verify_vtable_slot(DST_OFF_BT_COMP_SHAPE_VTBL + 0x10UL,
                             DST_OFF_BT_COMP_GET_AABB, "bt_comp_getaabb_68c") &&
      opt_verify_vtable_slot(DST_OFF_BT_COMP_SHAPE_VTBL + 0x60UL,
                             DST_OFF_BT_COMP_GET_MARGIN, "bt_comp_getmargin_68c") &&
      opt_patch_vtable_slot(DST_OFF_BT_COMP_SHAPE_VTBL + 0x40UL,
                            DST_OFF_BT_COMP_CALC_INERTIA,
                            (void *)sj_bt_compound_calc_inertia_hook,
                            &old_fn, "bt_comp_calc_inertia_68c")) {
    g_orig_bt_comp_calc_inertia = (bt_comp_calc_inertia_fn)old_fn;
    ok |= 2;
  }
  return ok;
}

/* =========================================================================
** Opt 69B: Fused Bullet integrateTransforms (0x3662f0) + updateInertiaTensor
** (0x36ed70) + updateActivationState (0x364210)
** ========================================================================= */
typedef void (*bt_integ_tr_fn)(void *world, float dt);
typedef void (*bt_upd_inert_fn)(void *body);
typedef void (*bt_upd_act_fn)(void *world, float dt);
static bt_integ_tr_fn  g_orig_bt_integrate_transforms = NULL;
static bt_upd_inert_fn g_orig_bt_update_inertia       = NULL;
static bt_upd_act_fn   g_orig_bt_update_activation    = NULL;

static void sj_bt_integrate_transforms_hook(void *world_ptr, float dt)
{
  typedef void (*bt_proceed_fn)(void *body, const uint8_t *tr);
  uint8_t *w = (uint8_t *)world_ptr;
  int32_t n = *(const int32_t *)(w + 0x144);
  uint8_t **bodies;
  int32_t i;
  int use_ccd;

  if (n <= 0)
    return;
  /* If continuous predictive manifolds are active, defer to stock so post-loop runs. */
  if (w[0x17b] != 0 && *(const int32_t *)(w + 0x1ac) > 0) {
    g_orig_bt_integrate_transforms(world_ptr, dt);
    return;
  }

  bodies = *(uint8_t ***)(w + 0x150);
  use_ccd = (w[0x40] != 0) ? 1 : 0;

  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    int32_t act;
    if (i + 2 < n)
      __builtin_prefetch(bodies[i + 2], 1, 1);
    *(float *)(body + 0x110) = 1.0f; /* m_hitFraction = 1.0f */
    act = *(const int32_t *)(body + 0xec);
    if (act == 5 || act == 2 || ((*(const uint32_t *)(body + 0xe0)) & 3u) != 0u)
      continue;
    if (sj_bt_integrate_body_zero_angvel_r26(body, dt, use_ccd))
      continue;
    /* Fallback for rare rotating / CCD-active body: stock predict + proceed. */
    {
      uint8_t pred_tr[64];
      if (g_orig_bt_pred_integ)
        g_orig_bt_pred_integ(body, dt, pred_tr);
      else
        ((bt_pred_integ_fn)(g_opt_pie + DST_OFF_BT_PREDICT_INTEGRATED))(body, dt, pred_tr);
      ((bt_proceed_fn)(g_opt_pie + DST_OFF_BT_PROCEED_TO_TR))(body, pred_tr);
    }
  }
}

static void sj_bt_update_inertia_hook(void *body_ptr)
{
  if (sj_bt_update_inertia_tensor_fast_r26((uint8_t *)body_ptr))
    return;
  g_orig_bt_update_inertia(body_ptr);
}

static void sj_bt_update_activation_hook(void *world_ptr, float dt)
{
  uint8_t *w = (uint8_t *)world_ptr;
  int32_t n = *(const int32_t *)(w + 0x144);
  uint8_t **bodies;
  uint8_t disable_deact;
  float deact_time;
  int32_t i;

  if (n <= 0)
    return;
  bodies = *(uint8_t ***)(w + 0x150);
  disable_deact = *(const uint8_t *)(g_opt_pie + DST_OFF_BT_DISABLE_DEACT_B);
  deact_time = *(const float *)(g_opt_pie + DST_OFF_BT_DEACT_TIME_F32);

  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    if (i + 2 < n)
      __builtin_prefetch(bodies[i + 2], 1, 1);
    if (!body)
      continue;
    sj_bt_update_activation_body_r26(body, dt, disable_deact, deact_time);
  }
}

static int install_opt_bt_integ_fast(void)
{
  /* 69B-1: 0x3662f0: endbr64; push r15 (2B); mov r15, rdi (3B) -> 5B stolen */
  static const uint8_t p_integ[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x49,0x89,0xff, 0x41,0x56,0x41,0x55,0x41,0x54,0x55
  };
  /* 69B-2: 0x36ed70: endbr64; movss xmm1, [rdi+0x18] (5B) -> 5B stolen */
  static const uint8_t p_inert[16] = {
    0xf3,0x0f,0x1e,0xfa, 0xf3,0x0f,0x10,0x4f,0x18, 0xf3,0x0f,0x10,0x77,0x1c,0xc7,0x87
  };
  /* 69B-3: 0x364210: endbr64; push r12 (2B); push rbp (1B); push rbx (1B); sub rsp, 0x10 (4B) -> 8B stolen */
  static const uint8_t p_act[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x53,0x48,0x83,0xec,0x10, 0x8b,0x87,0x44,0x01
  };
  static const uint8_t endbr64[4] = { 0xf3,0x0f,0x1e,0xfa };
  void *orig = NULL;
  int ok = 0;

  if (opt_verify_bytes(DST_OFF_BT_PROCEED_TO_TR, endbr64, 4, "bt_proceed_69b") &&
      opt_install_callorig(DST_OFF_BT_INTEG_TRANSFORMS, p_integ, 5,
                           (void *)sj_bt_integrate_transforms_hook, &orig,
                           "bt_integ_tr_69b")) {
    g_orig_bt_integrate_transforms = (bt_integ_tr_fn)orig;
    g_bt_integ_hooked = 1;
    ok |= 1;
  }
  orig = NULL;
  if (opt_install_callorig(DST_OFF_BT_UPDATE_INERTIA, p_inert, 5,
                           (void *)sj_bt_update_inertia_hook, &orig,
                           "bt_upd_inert_69b")) {
    g_orig_bt_update_inertia = (bt_upd_inert_fn)orig;
    ok |= 2;
  }
  orig = NULL;
  if (opt_install_callorig(DST_OFF_BT_UPDATE_ACT_STATE, p_act, 8,
                           (void *)sj_bt_update_activation_hook, &orig,
                           "bt_upd_act_69b")) {
    g_orig_bt_update_activation = (bt_upd_act_fn)orig;
    ok |= 4;
  }
  return ok;
}

/* =========================================================================
** Opt 70A: Bullet Physics Wave 5
**   70A-1: predictUnconstrainedMotion (0x364150, vtable 0x521df8+0x118)
**   70A-3: Fast cEntityManager::UpdateEntityPosition (0x1bb060)
**   70A-4: SSE2 btDbvtBroadphase::calculateOverlappingPairs cleanup loop (0x3949d2)
** ========================================================================= */
typedef void (*bt_pred_uncon_fn)(void *world, float dt);
static bt_pred_uncon_fn g_orig_bt_pred_uncon = NULL;
static SjBtDampCache g_bt_pred_damp_cache;

static void sj_bt_predict_unconstrained_motion_hook(void *world, float dt)
{
  typedef void (*bt_apply_damp_fn)(void *body, float dt);
  typedef void (*bt_pred_tr_fn)(void *body, float dt, void *out_tr);
  uint8_t *w = (uint8_t *)world;
  int n, i;
  uint8_t **bodies;
  bt_apply_damp_fn apply_damp;
  bt_pred_tr_fn pred_tr;

  if (!g_opt_bt_phys_r27 || !w) {
    g_orig_bt_pred_uncon(world, dt);
    return;
  }
  n = *(const int *)(w + 0x144);
  if (n <= 0)
    return;
  bodies = *(uint8_t ***)(w + 0x150);
  if (!bodies)
    return;
  apply_damp = (bt_apply_damp_fn)(g_opt_pie + DST_OFF_BT_APPLY_DAMPING_FN);
  pred_tr    = (bt_pred_tr_fn)(g_opt_pie + DST_OFF_BT_PRED_INTEG_TR_FN);

  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    if (i + 2 < n)
      __builtin_prefetch(bodies[i + 2], 1, 1);
    if (!body || (body[0xe0] & 0x03u) != 0u)
      continue;
    if (!sj_bt_predict_unconstrained_body_r27(body, dt, &g_bt_pred_damp_cache)) {
      apply_damp(body, dt);
      pred_tr(body, dt, body + 0x48);
    }
  }
}

typedef void (*em_update_ent_pos_fn)(void *em, void *ent,
                                     const float *old_pos, const float *new_pos);
static em_update_ent_pos_fn g_orig_em_update_ent_pos = NULL;

static void sj_em_update_entity_pos_hook(void *em, void *ent,
                                         const float *old_pos,
                                         const float *new_pos)
{
  uint8_t *e = (uint8_t *)ent;
  uint8_t *m = (uint8_t *)em;
  float dx, dy, dz;
  static const float k_eps = 1.1920928955078125e-07f; /* 0x445e0c (FLT_EPSILON) */

  if (!g_opt_bt_phys_r27 || !m || !e || !old_pos || !new_pos) {
    g_orig_em_update_ent_pos(em, ent, old_pos, new_pos);
    return;
  }
  if (e[0x1b1] == 0u)
    return;
  dx = new_pos[0] - old_pos[0];
  dy = new_pos[1] - old_pos[1];
  dz = new_pos[2] - old_pos[2];
  if (fabsf(dx) <= k_eps && fabsf(dy) <= k_eps && fabsf(dz) <= k_eps)
    return;
  sj_fe_inval_pos_cells_r34(e, *(const uint8_t *const *)(m + 0x1b0),
                            old_pos[0], old_pos[2], new_pos[0], new_pos[2]);

  if (g_orig_sh_update_pos &&
      sj_em_update_pos_can_fast_r27(e, m[0x220], dx, dy, dz)) {
    void *sh = *(void **)(m + 0x1b0);
    if (sh) {
      float xz[2];
      xz[0] = *(const float *)(e + 0x1e8);
      xz[1] = *(const float *)(e + 0x1f0);
      sj_sh_update_pos_hook(sh, e, xz);
      return;
    }
  }
  /* Opt 74B-1: Classified-child passthrough for UpdateEntityPosition when root
     has only transformless classified children (e.g. inventoryitem_classified). */
  if (g_opt_bt_sync_slab_r31 && g_orig_sh_update_pos &&
      *(const void *const *)(e + 0x70) != *(const void *const *)(e + 0x78) &&
      *(const void *const *)(e + 0x90) == *(const void *const *)(e + 0x98) &&
      !(*(const void *const *)(e + 0x1d0) != NULL && e[0x1ac] == 0u) &&
      (m[0x220] == 0u || (dx * dx + dy * dy + dz * dz <= 1.0f)) &&
      sj_ent_children_all_classified_r31(e)) {
    int root_has_pw = 0;
    uint32_t rn = *(const uint32_t *)(e + 0x160);
    if (rn > 0u) {
      const uint32_t *rtags = *(const uint32_t *const *)(e + 0x150);
      if (!rtags) {
        root_has_pw = 1;
      } else {
        uint32_t lo = 0u, hi = rn;
        while (lo < hi) {
          uint32_t mid = lo + ((hi - lo) >> 1);
          if (rtags[mid] < DST_TAG_HASH_PLATFORM_WALK) lo = mid + 1u;
          else hi = mid;
        }
        if (lo < rn && rtags[lo] == DST_TAG_HASH_PLATFORM_WALK)
          root_has_pw = 1;
      }
    }
    if (!root_has_pw) {
      void *sh = *(void **)(m + 0x1b0);
      if (sh) {
        float xz[2];
        void **cbeg = *(void ***)(e + 0x70);
        void **cend = *(void ***)(e + 0x78);
        xz[0] = *(const float *)(e + 0x1e8);
        xz[1] = *(const float *)(e + 0x1f0);
        sj_sh_update_pos_hook(sh, e, xz);
        for (; cbeg < cend; cbeg++) {
          uint8_t *ch = (uint8_t *)(*cbeg);
          if (ch && ch[0x1b1] != 0u) {
            float cxz[2];
            cxz[0] = *(const float *)(ch + 0x1e8);
            cxz[1] = *(const float *)(ch + 0x1f0);
            sj_sh_update_pos_hook(sh, ch, cxz);
          }
        }
        return;
      }
    }
  }
  g_orig_em_update_ent_pos(em, ent, old_pos, new_pos);
}

static void sj_bt_dbvt_cleanup_pairs_r27(uint8_t *bp, uint8_t *pc_arr,
                                         void *disp, int32_t num_clean)
{
  typedef void (*rem_pair_fn)(void *pc, void *p0, void *p1, void *disp);
  int32_t cnt = *(const int32_t *)(pc_arr + 0x04);
  int32_t cid = *(const int32_t *)(bp + 0x114);
  int32_t r13 = 0;
  int32_t idx;

  if (cnt <= 0) {
    *(int32_t *)(bp + 0x114) = 0;
    return;
  }
  if (num_clean <= 0) {
    *(int32_t *)(bp + 0x114) = (cid + num_clean) % cnt;
    return;
  }

  idx = cid % cnt;
  if (idx < 0) idx += cnt;

  while (r13 < num_clean) {
    uint8_t *pairs = *(uint8_t **)(pc_arr + 0x10);
    uint8_t *pair = pairs + (size_t)idx * 0x20u;
    uint8_t *p0 = *(uint8_t **)(pair + 0x00);
    uint8_t *p1 = *(uint8_t **)(pair + 0x08);
    const uint8_t *n0 = *(const uint8_t *const *)(p0 + 0x40);
    const uint8_t *n1 = *(const uint8_t *const *)(p1 + 0x40);
    int32_t next_idx = sj_bt_dbvt_next_idx_r27(idx, cnt);
    if (r13 + 1 < num_clean) {
      uint8_t *npair = pairs + (size_t)next_idx * 0x20u;
      __builtin_prefetch(npair, 0, 1);
      __builtin_prefetch(*(void *const *)(npair + 0x00), 0, 1);
      __builtin_prefetch(*(void *const *)(npair + 0x08), 0, 1);
    }
    if (sj_bt_dbvt_aabb_overlap_sse2_r27(
            (const float *)(n0 + 0x00), (const float *)(n0 + 0x10),
            (const float *)(n1 + 0x00), (const float *)(n1 + 0x10))) {
      r13++;
      idx = next_idx;
    } else {
      void *pc = *(void **)(bp + 0xe0);
      void *const *pc_vtbl = *(void *const *const *)pc;
      ((rem_pair_fn)pc_vtbl[0x18 / sizeof(void *)])(pc, p0, p1, disp);
      num_clean--;
      cnt = *(const int32_t *)(pc_arr + 0x04);
      if (r13 >= num_clean || cnt <= 0)
        break;
      cid = *(const int32_t *)(bp + 0x114);
      idx = (cid + r13) % cnt;
      if (idx < 0) idx += cnt;
    }
  }
  if (cnt <= 0) {
    *(int32_t *)(bp + 0x114) = 0;
  } else {
    cid = *(const int32_t *)(bp + 0x114);
    *(int32_t *)(bp + 0x114) = (cid + num_clean) % cnt;
  }
}

static int install_opt_bt_phys_r27(void)
{
  static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
  /* 70A-3: 0x1bb060: endbr64; push r12 (2B); push rbp (1B); push rbx (1B); sub rsp, 0x20 (4B) -> 8B stolen */
  static const uint8_t p_upd_epos[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x53,0x48,0x83,0xec,0x20, 0x64,0x48,0x8b,0x04
  };
  /* 70A-4: 0x3949d2: xor r13d, r13d (3B); nopl (%rax) (3B); mov 0x114(%rbp), %eax (6B); add %r13d, %eax (3B) */
  static const uint8_t p_dbvt_clean[15] = {
    0x45,0x31,0xed, 0x0f,0x1f,0x00,
    0x8b,0x85,0x14,0x01,0x00,0x00,
    0x44,0x01,0xe8
  };
  void *orig = NULL;
  int ok = 0;

  /* 70A-1: Hook btDiscreteDynamicsWorld::predictUnconstrainedMotion via vtable slot. */
  if (opt_verify_bytes(DST_OFF_BT_APPLY_DAMPING_FN, endbr64, 4, "bt_apply_damp_70a") &&
      opt_verify_bytes(DST_OFF_BT_PRED_INTEG_TR_FN, endbr64, 4, "bt_pred_tr_70a") &&
      opt_patch_vtable_slot(DST_OFF_BT_PRED_UNCON_SLOT, DST_OFF_BT_PRED_UNCON_FN,
                            (void *)sj_bt_predict_unconstrained_motion_hook,
                            &orig, "bt_pred_uncon_70a")) {
    g_orig_bt_pred_uncon = (bt_pred_uncon_fn)orig;
    ok |= 1;
  }

  /* 70A-3: Hook cEntityManager::UpdateEntityPosition (0x1bb060). */
  orig = NULL;
  if (opt_install_callorig(DST_OFF_EM_UPDATE_ENT_POS_FN, p_upd_epos, 8,
                           (void *)sj_em_update_entity_pos_hook, &orig,
                           "em_upd_ent_pos_70a")) {
    g_orig_em_update_ent_pos = (em_update_ent_pos_fn)orig;
    g_em_update_ent_pos_hooked_r31 = 1;
    ok |= 2;
  }

  /* 70A-4: Mid-jmp trampoline at 0x3949d2 replacing btDbvtBroadphase cleanup loop. */
  if (opt_verify_bytes(DST_OFF_BT_DBVT_CLEANUP_SITE, p_dbvt_clean,
                       sizeof(p_dbvt_clean), "bt_dbvt_clean_70a")) {
    uint8_t *stub = opt_tramp_alloc(48);
    if (stub) {
      uintptr_t fn_addr = (uintptr_t)sj_bt_dbvt_cleanup_pairs_r27;
      intptr_t rel_end = (intptr_t)((g_opt_pie + DST_OFF_BT_DBVT_CLEANUP_END) -
                                    (uintptr_t)(stub + 42));
      if (rel_end >= INT32_MIN && rel_end <= INT32_MAX) {
        int32_t r_end = (int32_t)rel_end;
        memset(stub, 0x90, 48);
        /* 0: push rbx (disp now at 8(%rsp)) */
        stub[0] = 0x53;
        /* 1..3: mov rdi, rbp (bp) */
        stub[1] = 0x48; stub[2] = 0x89; stub[3] = 0xef;
        /* 4..6: mov rsi, r12 (pc_arr) */
        stub[4] = 0x4c; stub[5] = 0x89; stub[6] = 0xe6;
        /* 7..11: mov rdx, [rsp+8] (disp) */
        stub[7] = 0x48; stub[8] = 0x8b; stub[9] = 0x54; stub[10] = 0x24; stub[11] = 0x08;
        /* 12..13: mov ecx, ebx (num_clean) */
        stub[12] = 0x89; stub[13] = 0xd9;
        /* 14..16: mov rbx, rsp */
        stub[14] = 0x48; stub[15] = 0x89; stub[16] = 0xe3;
        /* 17..20: and rsp, -16 (16-byte ABI stack alignment) */
        stub[17] = 0x48; stub[18] = 0x83; stub[19] = 0xe4; stub[20] = 0xf0;
        /* 21..30: movabs rax, sj_bt_dbvt_cleanup_pairs_r27 */
        stub[21] = 0x48; stub[22] = 0xb8;
        memcpy(stub + 23, &fn_addr, sizeof(fn_addr));
        /* 31..32: call rax */
        stub[31] = 0xff; stub[32] = 0xd0;
        /* 33..35: mov rsp, rbx */
        stub[33] = 0x48; stub[34] = 0x89; stub[35] = 0xdc;
        /* 36: pop rbx */
        stub[36] = 0x5b;
        /* 37..41: jmp 0x394a90 */
        stub[37] = 0xe9;
        memcpy(stub + 38, &r_end, sizeof(r_end));
        if (opt_patch_mid_jmp(DST_OFF_BT_DBVT_CLEANUP_SITE, p_dbvt_clean,
                              sizeof(p_dbvt_clean), stub, 6, "bt_dbvt_clean_70a"))
          ok |= 4;
      }
    }
  }
  return ok;
}

/* Opt 69D-2: Fast cEntity::SetParent component vtbl[0x78] loop skipping noop
   0x06ea10 (endbr64; ret) components. */
static void sj_ent_notify_parent_changed_r26(void *ent_ptr)
{
  typedef void (*comp_onparent_vfn)(void *comp, void *parent);
  uint8_t *ent = (uint8_t *)ent_ptr;
  void **cbeg = *(void ***)(ent + 0xd0);
  void **cend = *(void ***)(ent + 0xd8);
  void *noop = (void *)(g_opt_pie + DST_OFF_COMP_ONPARENT_NOOP);
  for (; cbeg < cend; cbeg++) {
    void *c = *cbeg;
    void *fn78 = (*(void *const *const *)c)[0x78 / sizeof(void *)];
    if (fn78 != noop)
      ((comp_onparent_vfn)fn78)(c, *(void **)(ent + 0x88));
  }
}

static int install_opt_setparent_noop_skip(void)
{
  static const uint8_t p_noop[5] = { 0xf3,0x0f,0x1e,0xfa, 0xc3 };
  static const uint8_t p_l1[16] = {
    0x4c,0x8b,0xa5,0xd0,0x00,0x00,0x00,
    0x4c,0x3b,0xa5,0xd8,0x00,0x00,0x00,
    0x74,0x26
  };
  static const uint8_t p_l2[16] = {
    0x48,0x8b,0x9d,0xd0,0x00,0x00,0x00,
    0x48,0x3b,0x9d,0xd8,0x00,0x00,0x00,
    0x74,0x1d
  };
  static const uintptr_t sites[2] = { DST_OFF_ENT_SETPARENT_LOOP1, DST_OFF_ENT_SETPARENT_LOOP2 };
  static const uintptr_t ends[2]  = { DST_OFF_ENT_SETPARENT_LOOP1_END, DST_OFF_ENT_SETPARENT_LOOP2_END };
  const uint8_t *pats[2] = { p_l1, p_l2 };
  int i, ok = 0;

  if (!opt_verify_bytes(DST_OFF_COMP_ONPARENT_NOOP, p_noop, sizeof(p_noop), "comp_onparent_noop_69d"))
    return 0;

  for (i = 0; i < 2; i++) {
    uint8_t *stub = opt_tramp_alloc(32);
    uintptr_t fn_p = (uintptr_t)sj_ent_notify_parent_changed_r26;
    intptr_t rel_end;
    int32_t r_end;
    if (!stub) continue;
    rel_end = (intptr_t)((g_opt_pie + ends[i]) - (uintptr_t)(stub + 20));
    if (rel_end < INT32_MIN || rel_end > INT32_MAX) continue;
    r_end = (int32_t)rel_end;
    memset(stub, 0x90, 32);
    /* 0..2: mov rdi, rbp (ent) */
    stub[0] = 0x48; stub[1] = 0x89; stub[2] = 0xef;
    /* 3..12: movabs rax, sj_ent_notify_parent_changed_r26 */
    stub[3] = 0x48; stub[4] = 0xb8;
    memcpy(stub + 5, &fn_p, sizeof(fn_p));
    /* 13..14: call rax */
    stub[13] = 0xff; stub[14] = 0xd0;
    /* 15..19: jmp ends[i] */
    stub[15] = 0xe9;
    memcpy(stub + 16, &r_end, sizeof(r_end));
    if (opt_patch_mid_jmp(sites[i], pats[i], 16, stub, 5, "ent_setparent_noop_69d"))
      ok |= (1 << i);
  }
  return ok;
}

static int install_opt_wake_pace(int budget)
{
  /* 0x1aa6e9: pop rbx; pop rbp; pop r12; ret (5B) */
  static const uint8_t p_ret[5] = {
    0x5b,0x5d,0x41,0x5c,0xc3
  };
  /* 0x1aa750: lea rdx, [rip+0x29e6f9] ("OnEntitySleep"); jmp 0x1aa78e (9B) */
  static const uint8_t p_sleep[9] = {
    0x48,0x8d,0x15,0xf9,0xe6,0x29,0x00, 0xeb,0x35
  };
  /* 0x1aa787: lea rdx, [rip+0x29e6d0] ("OnEntityWake"); ...; call lua_getfield (31B) */
  static const uint8_t p_wake[31] = {
    0x48,0x8d,0x15,0xd0,0xe6,0x29,0x00,
    0x48,0x8b,0x83,0xc8,0x00,0x00,0x00,
    0xbe,0xee,0xd8,0xff,0xff,
    0x48,0x8b,0xb8,0xd8,0x00,0x00,0x00,
    0xe8,0x7a,0x64,0x27,0x00
  };
  /* 0x1b7300: endbr64; push r15 (2B); mov ecx, 0x151 (5B) -> 7B stolen after endbr64 */
  static const uint8_t p_wall[16] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57, 0xb9,0x51,0x01,0x00,0x00, 0x48,0x8d,0x15,0x8e,0x21
  };
  static const uint8_t p_clear[12] = {
    0xf3,0x0f,0x1e,0xfa, 0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54
  };
  static const char *const k_exempt[6] = {
    "player", "CLASSIFIED", "FX", "INLIMBO", "NOCLICK", "world"
  };
  uint8_t *st_sleep, *st_wake;
  uintptr_t fn_sleep  = (uintptr_t)sj_on_entity_sleep_intercept;
  uintptr_t fn_wake   = (uintptr_t)sj_on_entity_wake_intercept;
  uintptr_t str_sleep = g_opt_pie + DST_OFF_STR_ON_ENTITY_SLEEP;
  uintptr_t str_wake  = g_opt_pie + DST_OFF_STR_ON_ENTITY_WAKE;
  intptr_t rel_sleep_tail, rel_wake_ret, rel_wake_tail;
  int32_t r32_sleep_tail, r32_wake_ret, r32_wake_tail;
  void *orig_wall = NULL;
  int i;

  if (budget <= 0) return 0;

  /* Verify all target sites before patching anything. */
  if (!opt_verify_bytes(DST_OFF_ENT_SETSLEEP_RET, p_ret, sizeof(p_ret), "ent_setsleep_ret") ||
      !opt_verify_bytes(DST_OFF_ENT_SLEEP_BRANCH, p_sleep, sizeof(p_sleep), "ent_sleep_branch") ||
      !opt_verify_bytes(DST_OFF_ENT_WAKE_BRANCH, p_wake, sizeof(p_wake), "ent_wake_branch") ||
      !opt_verify_bytes(DST_OFF_EM_WALL_UPDATE, p_wall, sizeof(p_wall), "em_wall_update") ||
      (!g_em_clear_hooked &&
       !opt_verify_bytes(DST_OFF_EM_CLEAR, p_clear, sizeof(p_clear), "em_clear")))
    return 0;
  if (!g_em_dtor_hooked &&
      (!opt_verify_vtable_slot(DST_OFF_EM_VTBL + 0x00, DST_OFF_EM_DTOR, "em_dtor") ||
       !opt_verify_vtable_slot(DST_OFF_EM_VTBL + 0x08, DST_OFF_EM_DEL_DTOR, "em_del_dtor")))
    return 0;

  st_sleep = opt_tramp_alloc(48);
  st_wake  = opt_tramp_alloc(48);
  if (!st_sleep || !st_wake)
    return 0;

  /* Sleep-cancel + Opt 54A no-op skip stub (38 bytes):
       mov rdi, rbx
       movabs rax, sj_on_entity_sleep_intercept
       call rax
       test eax, eax
       jnz 0x1aa6e9 (pop rbx; pop rbp; pop r12; ret)
       movabs rdx, g_opt_pie + 0x448e50 ("OnEntitySleep")
       jmp 0x1aa78e */
  {
    intptr_t rel_sleep_ret = (intptr_t)((g_opt_pie + DST_OFF_ENT_SETSLEEP_RET) - (uintptr_t)(st_sleep + 23));
    int32_t r32_sleep_ret;
    rel_sleep_tail = (intptr_t)((g_opt_pie + DST_OFF_ENT_LUA_CALL_TAIL) - (uintptr_t)(st_sleep + 38));
    /* Wake-pace stub (38 bytes):
         mov rdi, rbx
         movabs rax, sj_on_entity_wake_intercept
         call rax
         test eax, eax
         jnz 0x1aa6e9 (pop rbx; pop rbp; pop r12; ret)
         movabs rdx, g_opt_pie + 0x448e5e ("OnEntityWake")
         jmp 0x1aa78e */
    rel_wake_ret  = (intptr_t)((g_opt_pie + DST_OFF_ENT_SETSLEEP_RET)  - (uintptr_t)(st_wake + 23));
    rel_wake_tail = (intptr_t)((g_opt_pie + DST_OFF_ENT_LUA_CALL_TAIL) - (uintptr_t)(st_wake + 38));
    if (rel_sleep_ret  < INT32_MIN || rel_sleep_ret  > INT32_MAX ||
        rel_sleep_tail < INT32_MIN || rel_sleep_tail > INT32_MAX ||
        rel_wake_ret   < INT32_MIN || rel_wake_ret   > INT32_MAX ||
        rel_wake_tail  < INT32_MIN || rel_wake_tail  > INT32_MAX)
      return 0;
    r32_sleep_ret  = (int32_t)rel_sleep_ret;
    r32_sleep_tail = (int32_t)rel_sleep_tail;
    r32_wake_ret   = (int32_t)rel_wake_ret;
    r32_wake_tail  = (int32_t)rel_wake_tail;

    memset(st_sleep, 0x90, 48);
    st_sleep[0]  = 0x48; st_sleep[1]  = 0x89; st_sleep[2]  = 0xdf;
    st_sleep[3]  = 0x48; st_sleep[4]  = 0xb8;
    memcpy(st_sleep + 5, &fn_sleep, sizeof(fn_sleep));
    st_sleep[13] = 0xff; st_sleep[14] = 0xd0;
    st_sleep[15] = 0x85; st_sleep[16] = 0xc0;
    st_sleep[17] = 0x0f; st_sleep[18] = 0x85;
    memcpy(st_sleep + 19, &r32_sleep_ret, sizeof(r32_sleep_ret));
    st_sleep[23] = 0x48; st_sleep[24] = 0xba;
    memcpy(st_sleep + 25, &str_sleep, sizeof(str_sleep));
    st_sleep[33] = 0xe9;
    memcpy(st_sleep + 34, &r32_sleep_tail, sizeof(r32_sleep_tail));
  }

  memset(st_wake, 0x90, 48);
  st_wake[0]  = 0x48; st_wake[1]  = 0x89; st_wake[2]  = 0xdf;
  st_wake[3]  = 0x48; st_wake[4]  = 0xb8;
  memcpy(st_wake + 5, &fn_wake, sizeof(fn_wake));
  st_wake[13] = 0xff; st_wake[14] = 0xd0;
  st_wake[15] = 0x85; st_wake[16] = 0xc0;
  st_wake[17] = 0x0f; st_wake[18] = 0x85;
  memcpy(st_wake + 19, &r32_wake_ret, sizeof(r32_wake_ret));
  st_wake[23] = 0x48; st_wake[24] = 0xba;
  memcpy(st_wake + 25, &str_wake, sizeof(str_wake));
  st_wake[33] = 0xe9;
  memcpy(st_wake + 34, &r32_wake_tail, sizeof(r32_wake_tail));

  for (i = 0; i < 6; i++)
    g_wake_exempt_hashes[i] = sj_dst_string_hash(k_exempt[i], strlen(k_exempt[i]));

  sj_wake_fifo_init(&g_wake_fifo, budget);

  if (!ensure_em_dtor_hooked() ||
      !ensure_em_clear_hooked() ||
      !opt_install_callorig(DST_OFF_EM_WALL_UPDATE, p_wall, 7,
                            (void *)sj_em_wall_update_hook, &orig_wall,
                            "em_wall_update") ||
      !opt_patch_mid_jmp(DST_OFF_ENT_SLEEP_BRANCH, p_sleep, sizeof(p_sleep),
                         st_sleep, 9, "ent_sleep_cancel") ||
      !opt_patch_mid_jmp(DST_OFF_ENT_WAKE_BRANCH, p_wake, sizeof(p_wake),
                         st_wake, 7, "ent_wake_pace")) {
    g_wake_fifo.active = 0;
    return 0;
  }

  g_orig_em_wall_update = (em_wall_update_fn)orig_wall;
  g_wake_branch_hooked = 1;
  g_sleep_branch_hooked = 1;
  return 1;
}

/* =========================================================================
** Opt 21: Bullet Physics Overhaul (21A, 21B, 21C, 21D)
** ========================================================================= */

typedef void (*bt_algo_dtor_fn)(void *algo);
typedef void (*bt_algo_process_fn)(void *algo, const void *body0Wrap,
                                   const void *body1Wrap,
                                   const void *dispatchInfo, void *resultOut);
typedef void (*bt_algo_get_manifolds_fn)(void *algo, void *manifoldArray);
typedef void (*bt_upd_single_aabb_fn)(void *world, void *colObj);

static bt_algo_dtor_fn          g_orig_bt_cc_dtor          = NULL;
static bt_algo_dtor_fn          g_orig_bt_cc_del_dtor      = NULL;
static bt_algo_process_fn       g_orig_bt_cc_process       = NULL;
static bt_algo_get_manifolds_fn g_orig_bt_cc_get_manifolds = NULL;

static bt_algo_dtor_fn          g_orig_bt_comp_dtor          = NULL;
static bt_algo_dtor_fn          g_orig_bt_comp_del_dtor      = NULL;
static bt_algo_process_fn       g_orig_bt_comp_process       = NULL;
static bt_algo_get_manifolds_fn g_orig_bt_comp_get_manifolds = NULL;

static bt_upd_single_aabb_fn    g_orig_bt_upd_single_aabb  = NULL;

/* Pure analytical closest-point contact between two 3D capsules/spheres.
   c0, u0 (unit axis), h0 (half-height; 0 for sphere), r0 (outer radius).
   normalOnB points from body1 (B) toward body0 (A); pointOnB lies on B. */
SJ_OPT_API void sj_bt_capsule_capsule_contact(const float c0[3], const float u0[3],
                                              float h0, float r0,
                                              const float c1[3], const float u1[3],
                                              float h1, float r1,
                                              float normalOnB[3], float pointOnB[3],
                                              float *out_depth)
{
  float p0[3], p1[3];

  if (h0 <= 0.0f && h1 <= 0.0f) {
    /* Sphere vs Sphere */
    p0[0] = c0[0]; p0[1] = c0[1]; p0[2] = c0[2];
    p1[0] = c1[0]; p1[1] = c1[1]; p1[2] = c1[2];
  } else if (u0[0] == 0.0f && u0[2] == 0.0f && u1[0] == 0.0f && u1[2] == 0.0f &&
             fabsf(u0[1]) > 0.99999f && fabsf(u1[1]) > 0.99999f) {
    /* Fast-path: vertical parallel Y-capsules (99.9% of DST server entities). */
    float a0 = c0[1] - h0, b0 = c0[1] + h0;
    float a1 = c1[1] - h1, b1 = c1[1] + h1;
    float y0, y1;
    if (b0 < a1) {
      y0 = b0; y1 = a1;
    } else if (b1 < a0) {
      y0 = a0; y1 = b1;
    } else {
      float lo = (a0 > a1) ? a0 : a1;
      float hi = (b0 < b1) ? b0 : b1;
      y0 = y1 = 0.5f * (lo + hi);
    }
    p0[0] = c0[0]; p0[1] = y0; p0[2] = c0[2];
    p1[0] = c1[0]; p1[1] = y1; p1[2] = c1[2];
  } else {
    /* General 3D segment-segment closest points (Ericson RTCD 5.1.9).
       Segment 0: [c0 - h0*u0, c0 + h0*u0], parameter s in [-h0, +h0].
       Segment 1: [c1 - h1*u1, c1 + h1*u1], parameter t in [-h1, +h1]. */
    float rx = c0[0] - c1[0];
    float ry = c0[1] - c1[1];
    float rz = c0[2] - c1[2];
    float b = u0[0]*u1[0] + u0[1]*u1[1] + u0[2]*u1[2];
    float c = u0[0]*rx + u0[1]*ry + u0[2]*rz;
    float f = u1[0]*rx + u1[1]*ry + u1[2]*rz;
    float s = 0.0f, t = 0.0f;

    if (h0 <= 0.0f) {
      s = 0.0f;
      t = f;
      if (t < -h1) t = -h1;
      else if (t > h1) t = h1;
    } else if (h1 <= 0.0f) {
      t = 0.0f;
      s = -c;
      if (s < -h0) s = -h0;
      else if (s > h0) s = h0;
    } else {
      float denom = 1.0f - b * b;
      if (denom > 1e-6f) {
        s = (b * f - c) / denom;
        if (s < -h0) s = -h0;
        else if (s > h0) s = h0;
      } else {
        /* Nearly parallel: pick midpoint of projected overlap on segment 0. */
        float q_lo = -c - fabsf(b) * h1;
        float q_hi = -c + fabsf(b) * h1;
        if (q_lo < -h0) q_lo = -h0;
        if (q_hi > h0)  q_hi = h0;
        s = (q_lo <= q_hi) ? (0.5f * (q_lo + q_hi)) : ((q_lo > h0) ? h0 : -h0);
      }
      t = b * s + f;
      if (t < -h1) {
        t = -h1;
        s = -b * h1 - c;
        if (s < -h0) s = -h0;
        else if (s > h0) s = h0;
      } else if (t > h1) {
        t = h1;
        s = b * h1 - c;
        if (s < -h0) s = -h0;
        else if (s > h0) s = h0;
      }
    }
    p0[0] = c0[0] + s * u0[0];
    p0[1] = c0[1] + s * u0[1];
    p0[2] = c0[2] + s * u0[2];
    p1[0] = c1[0] + t * u1[0];
    p1[1] = c1[1] + t * u1[1];
    p1[2] = c1[2] + t * u1[2];
  }

  {
    float dx = p0[0] - p1[0];
    float dy = p0[1] - p1[1];
    float dz = p0[2] - p1[2];
    float dist_sq = dx*dx + dy*dy + dz*dz;
    float dist = sqrtf(dist_sq);
    float nx, ny, nz;

    if (dist > 1e-6f) {
      float inv = 1.0f / dist;
      nx = dx * inv;
      ny = dy * inv;
      nz = dz * inv;
    } else {
      /* Matches Bullet btSphereSphereCollisionAlgorithm fallback (1, 0, 0). */
      nx = 1.0f; ny = 0.0f; nz = 0.0f;
    }
    normalOnB[0] = nx;
    normalOnB[1] = ny;
    normalOnB[2] = nz;
    pointOnB[0] = p1[0] + nx * r1;
    pointOnB[1] = p1[1] + ny * r1;
    pointOnB[2] = p1[2] + nz * r1;
    *out_depth = dist - (r0 + r1);
  }
}

/* Pure analytical contact between Capsule/Sphere and StaticPlane (dot(N, X) = planeD).
   If is_swapped == 0: body0 = Capsule/Sphere, body1 = Plane (normalOnB = +N).
   If is_swapped != 0: body0 = Plane, body1 = Capsule/Sphere (normalOnB = -N). */
SJ_OPT_API void sj_bt_capsule_plane_contact(const float c[3], const float u[3],
                                            float h, float r,
                                            const float planeN[3], float planeD,
                                            int is_swapped,
                                            float normalOnB[3], float pointOnB[3],
                                            float *out_depth)
{
  float pe[3];
  float signed_dist;

  if (h > 0.0f) {
    float un = u[0]*planeN[0] + u[1]*planeN[1] + u[2]*planeN[2];
    float sign = (un >= 0.0f) ? -h : h;
    pe[0] = c[0] + sign * u[0];
    pe[1] = c[1] + sign * u[1];
    pe[2] = c[2] + sign * u[2];
  } else {
    pe[0] = c[0]; pe[1] = c[1]; pe[2] = c[2];
  }

  signed_dist = (pe[0]*planeN[0] + pe[1]*planeN[1] + pe[2]*planeN[2]) - planeD;
  *out_depth = signed_dist - r;

  if (!is_swapped) {
    normalOnB[0] = planeN[0];
    normalOnB[1] = planeN[1];
    normalOnB[2] = planeN[2];
    pointOnB[0] = pe[0] - signed_dist * planeN[0];
    pointOnB[1] = pe[1] - signed_dist * planeN[1];
    pointOnB[2] = pe[2] - signed_dist * planeN[2];
  } else {
    normalOnB[0] = -planeN[0];
    normalOnB[1] = -planeN[1];
    normalOnB[2] = -planeN[2];
    pointOnB[0] = pe[0] - r * planeN[0];
    pointOnB[1] = pe[1] - r * planeN[1];
    pointOnB[2] = pe[2] - r * planeN[2];
  }
}

/* Compute world center and world Y-axis of (parentTr * childTr).
   Bullet btTransform layout: 3 rows of 4 floats (basis 0..11) + origin (12..15). */
static inline void sj_bt_compose_center_yaxis(const float *pTr, const float *cTr,
                                              float out_center[3], float out_yaxis[3])
{
  /* center = pR * cT + pT */
  float cx = cTr[12], cy = cTr[13], cz = cTr[14];
  out_center[0] = pTr[0]*cx + pTr[1]*cy + pTr[2]*cz + pTr[12];
  out_center[1] = pTr[4]*cx + pTr[5]*cy + pTr[6]*cz + pTr[13];
  out_center[2] = pTr[8]*cx + pTr[9]*cy + pTr[10]*cz + pTr[14];

  /* yaxis = pR * (cR * (0,1,0)) = pR * (cTr[1], cTr[5], cTr[9]) */
  float ux = cTr[1], uy = cTr[5], uz = cTr[9];
  out_yaxis[0] = pTr[0]*ux + pTr[1]*uy + pTr[2]*uz;
  out_yaxis[1] = pTr[4]*ux + pTr[5]*uy + pTr[6]*uz;
  out_yaxis[2] = pTr[8]*ux + pTr[9]*uy + pTr[10]*uz;
}

static inline int sj_bt_extract_single_cap_or_sphere(const uint8_t *comp_shape,
                                                     const float *parent_tr,
                                                     float out_c[3], float out_u[3],
                                                     float *out_h, float *out_r)
{
  const uint8_t *child;
  const uint8_t *cs;
  int stype;
  const float *scale, *dims;

  if (*(const int *)(comp_shape + 0x08) != 31) /* COMPOUND_SHAPE_PROXYTYPE */
    return 0;
  if (*(const int *)(comp_shape + 0x1c) != 1)  /* m_children.m_size == 1 */
    return 0;
  child = *(const uint8_t *const *)(comp_shape + 0x28);
  if (!child) return 0;
  cs = *(const uint8_t *const *)(child + 0x40);
  if (!cs) return 0;
  stype = *(const int *)(cs + 0x08);
  if (stype != 8 && stype != 10) /* SPHERE=8, CAPSULE=10 */
    return 0;
  if (stype == 10 && *(const int *)(cs + 0x40) != 1) /* Y-capsule only */
    return 0;
  scale = (const float *)(cs + 0x18);
  if (scale[0] != 1.0f || scale[1] != 1.0f || scale[2] != 1.0f)
    return 0;

  dims = (const float *)(cs + 0x28);
  sj_bt_compose_center_yaxis(parent_tr, (const float *)child, out_c, out_u);
  *out_r = dims[0];
  *out_h = (stype == 10) ? dims[1] : 0.0f;
  return 1;
}

static void sj_bt_release_owned_manifold(uint8_t *algo)
{
  typedef void (*disp_release_fn)(void *disp, void *manifold);
  if (algo[0x40] != 0) {
    void *m = *(void **)(algo + 0x38);
    algo[0x40] = 0;
    *(void **)(algo + 0x38) = NULL;
    if (m) {
      void *disp = *(void **)(algo + 0x08);
      if (disp) {
        void *const *vtbl = *(void *const *const *)disp;
        ((disp_release_fn)vtbl[0x20 / sizeof(void *)])(disp, m);
      }
    }
  }
}

static void sj_bt_manifold_array_push(void *manifoldArray, void *m)
{
  typedef void *(*bt_alloc_fn)(size_t sz, int align);
  typedef void  (*bt_free_fn)(void *ptr);
  uint8_t *arr = (uint8_t *)manifoldArray;
  int sz = *(int *)(arr + 0x04);
  int cap = *(int *)(arr + 0x08);
  void **data = *(void ***)(arr + 0x10);

  if (sz >= cap) {
    int new_cap = (cap > 0) ? (cap * 2) : 4;
    void **ndata = (void **)((bt_alloc_fn)(g_opt_pie + DST_OFF_BT_ALIGNED_ALLOC))(
        (size_t)new_cap * sizeof(void *), 16);
    if (!ndata) return;
    if (sz > 0 && data)
      memcpy(ndata, data, (size_t)sz * sizeof(void *));
    if (data && arr[0x18] != 0)
      ((bt_free_fn)(g_opt_pie + DST_OFF_BT_ALIGNED_FREE))(data);
    *(void ***)(arr + 0x10) = ndata;
    *(int *)(arr + 0x08) = new_cap;
    arr[0x18] = 1;
    data = ndata;
  }
  data[sz] = m;
  *(int *)(arr + 0x04) = sz + 1;
}

static void sj_bt_emit_contact_and_refresh(uint8_t *algo,
                                           const uint8_t *body0Wrap,
                                           const uint8_t *body1Wrap,
                                           uint8_t *resultOut,
                                           const float normalOnB[3],
                                           const float pointOnB[3],
                                           float depth, float skip_thresh)
{
  typedef void *(*disp_new_manifold_fn)(void *disp, const void *b0, const void *b1);
  typedef void  (*add_contact_fn)(void *res, const float *n, const float *p, float d);
  typedef void  (*refresh_fn)(void *manifold, const void *trA, const void *trB);
  void *m = *(void **)(algo + 0x38);
  float n4[4], p4[4];

  if (!m) {
    if (depth > skip_thresh)
      return;
    {
      void *disp = *(void **)(algo + 0x08);
      void *const *dvtbl = *(void *const *const *)disp;
      const void *obj0 = *(const void *const *)(body0Wrap + 0x10);
      const void *obj1 = *(const void *const *)(body1Wrap + 0x10);
      m = ((disp_new_manifold_fn)dvtbl[0x18 / sizeof(void *)])(disp, obj0, obj1);
      if (!m) return;
      *(void **)(algo + 0x38) = m;
      algo[0x40] = 1;
    }
  }

  *(void **)(resultOut + 0x08) = m;
  *(int *)(resultOut + 0x20) = -1;
  *(int *)(resultOut + 0x24) = -1;
  *(int *)(resultOut + 0x28) = 0;
  *(int *)(resultOut + 0x2c) = 0;

  n4[0] = normalOnB[0]; n4[1] = normalOnB[1]; n4[2] = normalOnB[2]; n4[3] = 0.0f;
  p4[0] = pointOnB[0];  p4[1] = pointOnB[1];  p4[2] = pointOnB[2];  p4[3] = 0.0f;
  {
    void *const *rvtbl = *(void *const *const *)resultOut;
    ((add_contact_fn)rvtbl[0x20 / sizeof(void *)])(resultOut, n4, p4, depth);
  }

  if (algo[0x40] != 0 && *(const int *)((const uint8_t *)m + 0x318) > 0) {
    const uint8_t *w0 = *(const uint8_t *const *)(resultOut + 0x10);
    const uint8_t *w1 = *(const uint8_t *const *)(resultOut + 0x18);
    const uint8_t *o0 = *(const uint8_t *const *)(w0 + 0x10);
    const uint8_t *o1 = *(const uint8_t *const *)(w1 + 0x10);
    const void *trA = (*(const void *const *)((const uint8_t *)m + 0x308) == (const void *)o0)
                          ? (const void *)(o0 + 0x08)
                          : (const void *)(o1 + 0x08);
    const void *trB = (*(const void *const *)((const uint8_t *)m + 0x308) == (const void *)o0)
                          ? (const void *)(o1 + 0x08)
                          : (const void *)(o0 + 0x08);
    ((refresh_fn)(g_opt_pie + DST_OFF_BT_MANIFOLD_REFRESH))(m, trA, trB);
  }
}

/* Opt 21A hooks on btCompoundCompoundCollisionAlgorithm */
static void sj_bt_cc_dtor_hook(void *algo)
{
  sj_bt_release_owned_manifold((uint8_t *)algo);
  g_orig_bt_cc_dtor(algo);
}

static void sj_bt_cc_del_dtor_hook(void *algo)
{
  sj_bt_release_owned_manifold((uint8_t *)algo);
  g_orig_bt_cc_del_dtor(algo);
}

static void sj_bt_cc_get_manifolds_hook(void *algo, void *manifoldArray)
{
  uint8_t *a = (uint8_t *)algo;
  if (a[0x40] != 0 && *(void **)(a + 0x38) != NULL)
    sj_bt_manifold_array_push(manifoldArray, *(void **)(a + 0x38));
  g_orig_bt_cc_get_manifolds(algo, manifoldArray);
}

static int g_opt_spawn_bullet_dbvt = 0;

SJ_OPT_API int sj_bt_compound_needs_dbvt(const void *compound_shape)
{
  const uint8_t *s = (const uint8_t *)compound_shape;
  if (!s) return 0;
  return (*(void *const *)(s + 0x58) == NULL) ? 1 : 0;
}

/* Lazy on-demand btDbvt construction when Opt 28A skips btDbvt in SetShape
   and a Compound-vs-Compound pair later falls through to stock 0x3c7d70. */
static void sj_bt_compound_ensure_dbvt(uint8_t *shape)
{
  typedef void *(*bt_alloc_fn)(size_t sz, int align);
  typedef void (*bt_dbvt_ctor_fn)(void *dbvt);
  typedef void *(*bt_dbvt_ins_fn)(void *dbvt, const float vol[8], void *data);
  typedef void (*bt_get_aabb_fn)(const void *sh, const float *tr,
                                 float *aabbMin, float *aabbMax);
  void *dbvt;
  int32_t i, n;
  uint8_t *children;

  if (!shape || *(void **)(shape + 0x58) != NULL)
    return;

  dbvt = ((bt_alloc_fn)(g_opt_pie + DST_OFF_BT_ALIGNED_ALLOC))(0x60u, 16);
  if (!dbvt) return;
  ((bt_dbvt_ctor_fn)(g_opt_pie + DST_OFF_BT_DBVT_CTOR))(dbvt);
  *(void **)(shape + 0x58) = dbvt;

  n = *(const int32_t *)(shape + 0x1c);
  children = *(uint8_t **)(shape + 0x28);
  if (n <= 0 || !children)
    return;

  for (i = 0; i < n; i++) {
    uint8_t *child = children + (size_t)i * 0x58u;
    const void *child_shape = *(const void *const *)(child + 0x40);
    float vol[8];
    if (!child_shape) continue;
    {
      bt_get_aabb_fn get_aabb =
          (bt_get_aabb_fn)(*(void *const *const *)child_shape)[2];
      get_aabb(child_shape, (const float *)child, &vol[0], &vol[4]);
    }
    *(void **)(child + 0x50) =
        ((bt_dbvt_ins_fn)(g_opt_pie + DST_OFF_BT_DBVT_INSERT))(
            dbvt, vol, (void *)(intptr_t)i);
  }
}

static int g_bt_cc_rem_children_ok = 0;

SJ_OPT_API int sj_bt_cc_cache_can_recover(int cache_size, int rem_children_ok,
                                          int sh0_single, int sh1_single)
{
  if (!sh0_single || !sh1_single)
    return 0;
  if (cache_size == 0)
    return 1;
  if (cache_size > 0 && rem_children_ok)
    return 2;
  return 0;
}

static void sj_bt_cc_process_hook(void *algo, const void *body0Wrap,
                                  const void *body1Wrap,
                                  const void *dispatchInfo, void *resultOut)
{
  typedef void (*bt_cc_rem_children_fn)(void *algo);
  uint8_t *a = (uint8_t *)algo;
  const uint8_t *w0 = (const uint8_t *)body0Wrap;
  const uint8_t *w1 = (const uint8_t *)body1Wrap;
  const uint8_t *s0 = *(const uint8_t *const *)(w0 + 0x08);
  const uint8_t *s1 = *(const uint8_t *const *)(w1 + 0x08);
  const uint8_t *cache = *(const uint8_t *const *)(a + 0x10);
  float c0[3], u0[3], h0, r0, c1[3], u1[3], h1, r1;

  if (s0 && s1 && cache &&
      sj_bt_extract_single_cap_or_sphere(s0, *(const float *const *)(w0 + 0x18), c0, u0, &h0, &r0) &&
      sj_bt_extract_single_cap_or_sphere(s1, *(const float *const *)(w1 + 0x18), c1, u1, &h1, &r1)) {
    int csz = *(const int *)(cache + 0x0c);
    int rec = sj_bt_cc_cache_can_recover(csz, g_bt_cc_rem_children_ok, 1, 1);
    if (rec == 2) {
      /* Opt 48A: Clear stale child algorithm(s) & their manifolds via
         btCompoundCompoundCollisionAlgorithm::removeChildAlgorithms (0x3c7c70)
         so 1-child Capsule/Sphere pairs never stay permanently disqualified! */
      ((bt_cc_rem_children_fn)(g_opt_pie + DST_OFF_BT_CC_REMOVE_CHILDREN))(a);
      csz = *(const int *)(cache + 0x0c);
    }
    if (csz == 0) {
      float normalOnB[3], pointOnB[3], depth;
      *(int *)(a + 0x44) = *(const int *)(s0 + 0x60);
      *(int *)(a + 0x48) = *(const int *)(s1 + 0x60);
      sj_bt_capsule_capsule_contact(c0, u0, h0, r0, c1, u1, h1, r1,
                                    normalOnB, pointOnB, &depth);
      sj_bt_emit_contact_and_refresh(a, w0, w1, (uint8_t *)resultOut,
                                     normalOnB, pointOnB, depth,
                                     (r0 + r1) * 0.05f + 0.05f);
      return;
    }
  }

  sj_bt_release_owned_manifold(a);
  if (g_opt_spawn_bullet_dbvt) {
    if (sj_bt_compound_needs_dbvt(s0))
      sj_bt_compound_ensure_dbvt((uint8_t *)(uintptr_t)s0);
    if (sj_bt_compound_needs_dbvt(s1))
      sj_bt_compound_ensure_dbvt((uint8_t *)(uintptr_t)s1);
  }
  g_orig_bt_cc_process(algo, body0Wrap, body1Wrap, dispatchInfo, resultOut);
}

/* Opt 21B hooks on btCompoundCollisionAlgorithm (Capsule/Sphere vs StaticPlane) */
static void sj_bt_comp_dtor_hook(void *algo)
{
  sj_bt_release_owned_manifold((uint8_t *)algo);
  g_orig_bt_comp_dtor(algo);
}

static void sj_bt_comp_del_dtor_hook(void *algo)
{
  sj_bt_release_owned_manifold((uint8_t *)algo);
  g_orig_bt_comp_del_dtor(algo);
}

static void sj_bt_comp_get_manifolds_hook(void *algo, void *manifoldArray)
{
  uint8_t *a = (uint8_t *)algo;
  if (a[0x40] != 0 && *(void **)(a + 0x38) != NULL)
    sj_bt_manifold_array_push(manifoldArray, *(void **)(a + 0x38));
  g_orig_bt_comp_get_manifolds(algo, manifoldArray);
}

static void sj_bt_comp_process_hook(void *algo, const void *body0Wrap,
                                    const void *body1Wrap,
                                    const void *dispatchInfo, void *resultOut)
{
  uint8_t *a = (uint8_t *)algo;
  const uint8_t *w0 = (const uint8_t *)body0Wrap;
  const uint8_t *w1 = (const uint8_t *)body1Wrap;
  int swapped = (a[0x30] != 0);
  const uint8_t *compWrap  = swapped ? w1 : w0;
  const uint8_t *otherWrap = swapped ? w0 : w1;
  const uint8_t *compShape = *(const uint8_t *const *)(compWrap + 0x08);
  const uint8_t *otherShape = *(const uint8_t *const *)(otherWrap + 0x08);
  float c[3], u[3], h, r;

  if (compShape && otherShape &&
      *(const int *)(otherShape + 0x08) == 28 && /* STATIC_PLANE_PROXYTYPE */
      *(const int *)(compShape + 0x60) == *(const int *)(a + 0x44) &&
      sj_bt_extract_single_cap_or_sphere(compShape, *(const float *const *)(compWrap + 0x18),
                                         c, u, &h, &r)) {
    const float *pTr = *(const float *const *)(otherWrap + 0x18);
    float lnx = *(const float *)(otherShape + 0x3c);
    float lny = *(const float *)(otherShape + 0x40);
    float lnz = *(const float *)(otherShape + 0x44);
    float lconst = *(const float *)(otherShape + 0x4c);
    float wn[3], wd;
    float normalOnB[3], pointOnB[3], depth;

    wn[0] = pTr[0]*lnx + pTr[1]*lny + pTr[2]*lnz;
    wn[1] = pTr[4]*lnx + pTr[5]*lny + pTr[6]*lnz;
    wn[2] = pTr[8]*lnx + pTr[9]*lny + pTr[10]*lnz;
    wd = (wn[0]*pTr[12] + wn[1]*pTr[13] + wn[2]*pTr[14]) + lconst;

    sj_bt_capsule_plane_contact(c, u, h, r, wn, wd, swapped,
                                normalOnB, pointOnB, &depth);
    sj_bt_emit_contact_and_refresh(a, w0, w1, (uint8_t *)resultOut,
                                   normalOnB, pointOnB, depth,
                                   r * 0.05f + 0.05f);
    return;
  }

  sj_bt_release_owned_manifold(a);
  g_orig_bt_comp_process(algo, body0Wrap, body1Wrap, dispatchInfo, resultOut);
}

/* Opt 21C: SSE2 btDbvtBroadphase::collideTT + inline collision filter check */
SJ_OPT_API int sj_bt_aabb_overlap_sse2(const float min0[4], const float max0[4],
                                       const float min1[4], const float max1[4])
{
  __m128 mn0 = _mm_loadu_ps(min0);
  __m128 mx0 = _mm_loadu_ps(max0);
  __m128 mn1 = _mm_loadu_ps(min1);
  __m128 mx1 = _mm_loadu_ps(max1);
  __m128 sep = _mm_or_ps(_mm_cmpnle_ps(mn0, mx1), _mm_cmpnle_ps(mn1, mx0));
  return (_mm_movemask_ps(sep) & 0x7) == 0;
}

SJ_OPT_API int sj_bt_aabb_contains_sse2(const float outerMin[4], const float outerMax[4],
                                        const float innerMin[4], const float innerMax[4])
{
  __m128 omn = _mm_loadu_ps(outerMin);
  __m128 omx = _mm_loadu_ps(outerMax);
  __m128 imn = _mm_loadu_ps(innerMin);
  __m128 imx = _mm_loadu_ps(innerMax);
  __m128 out = _mm_or_ps(_mm_cmpnle_ps(omn, imn), _mm_cmpnle_ps(imx, omx));
  return (_mm_movemask_ps(out) & 0x7) == 0;
}

typedef struct SjDbvtNode {
  float mins[4];
  float maxs[4];
  struct SjDbvtNode *parent;
  struct SjDbvtNode *child0; /* or btDbvtProxy* when child1 == NULL */
  struct SjDbvtNode *child1;
} SjDbvtNode;

typedef struct SjDbvtStackPair {
  const SjDbvtNode *a;
  const SjDbvtNode *b;
} SjDbvtStackPair;

static void sj_dbvt_collide_pair(const SjDbvtNode *rootA, const SjDbvtNode *rootB,
                                 uint8_t *bp, uint8_t *pairCache,
                                 void *(*add_pair_fn)(void *, void *, void *),
                                 int has_filter_cb)
{
  SjDbvtStackPair inline_stk[2048];
  SjDbvtStackPair *stk = inline_stk;
  size_t cap = 2048;
  size_t sp = 0;

  stk[sp].a = rootA;
  stk[sp].b = rootB;
  sp++;

  while (sp > 0) {
    const SjDbvtNode *a = stk[--sp].a;
    const SjDbvtNode *b = stk[sp].b;

    if (sp + 4u > cap) {
      size_t ncap = cap * 2u;
      SjDbvtStackPair *nstk;
      if (stk == inline_stk) {
        nstk = (SjDbvtStackPair *)malloc(ncap * sizeof(SjDbvtStackPair));
        if (nstk) memcpy(nstk, inline_stk, sp * sizeof(SjDbvtStackPair));
      } else {
        nstk = (SjDbvtStackPair *)realloc(stk, ncap * sizeof(SjDbvtStackPair));
      }
      if (!nstk) break;
      stk = nstk;
      cap = ncap;
    }

    if (a == b) {
      if (a->child1 != NULL) {
        stk[sp].a = a->child0; stk[sp].b = a->child0; sp++;
        stk[sp].a = a->child1; stk[sp].b = a->child1; sp++;
        stk[sp].a = a->child0; stk[sp].b = a->child1; sp++;
      }
      continue;
    }

    if (!sj_bt_aabb_overlap_sse2(a->mins, a->maxs, b->mins, b->maxs))
      continue;

    if (a->child1 != NULL) {
      if (b->child1 != NULL) {
        stk[sp].a = a->child0; stk[sp].b = b->child0; sp++;
        stk[sp].a = a->child1; stk[sp].b = b->child0; sp++;
        stk[sp].a = a->child0; stk[sp].b = b->child1; sp++;
        stk[sp].a = a->child1; stk[sp].b = b->child1; sp++;
      } else {
        stk[sp].a = a->child0; stk[sp].b = b; sp++;
        stk[sp].a = a->child1; stk[sp].b = b; sp++;
      }
    } else if (b->child1 != NULL) {
      stk[sp].a = a; stk[sp].b = b->child0; sp++;
      stk[sp].a = a; stk[sp].b = b->child1; sp++;
    } else {
      uint8_t *p0 = (uint8_t *)a->child0;
      uint8_t *p1 = (uint8_t *)b->child0;
      if (!has_filter_cb) {
        int16_t g0 = *(const int16_t *)(p0 + 0x08);
        int16_t m0 = *(const int16_t *)(p0 + 0x0a);
        int16_t g1 = *(const int16_t *)(p1 + 0x08);
        int16_t m1 = *(const int16_t *)(p1 + 0x0a);
        if ((g0 & m1) == 0 || (g1 & m0) == 0)
          continue;
      }
      add_pair_fn(pairCache, p0, p1);
      *(int *)(bp + 0xfc) += 1;
    }
  }

  if (stk != inline_stk)
    free(stk);
}

/* Opt 55A: Lock-free read-only btHashedOverlappingPairCache probe (0x3969c0). */
static inline int32_t sj_asr32(int32_t v, int shift)
{
  return (v < 0) ? ~(~v >> shift) : (v >> shift);
}

SJ_OPT_API uint32_t sj_bt_pair_hash_raw(int32_t id0, int32_t id1)
{
  int32_t lo = (id0 <= id1) ? id0 : id1;
  int32_t hi = (id0 <= id1) ? id1 : id0;
  uint32_t k = ((uint32_t)hi << 16) | (uint32_t)lo;
  int32_t key;
  k = k + ~(k << 15);
  key = (int32_t)k;
  k = (uint32_t)(key ^ sj_asr32(key, 10));
  k = k + (k << 3);
  key = (int32_t)k;
  k = (uint32_t)(key ^ sj_asr32(key, 6));
  k = k + ~(k << 11);
  key = (int32_t)k;
  return (uint32_t)(key ^ sj_asr32(key, 16));
}

SJ_OPT_API int sj_bt_paircache_contains_raw(const void *pairCache,
                                            const void *p0, const void *p1)
{
  const uint8_t *pc = (const uint8_t *)pairCache;
  int32_t id0, id1, lo, hi, cap, ht_size, bucket, idx;
  const int32_t *ht_data, *next_data;
  const uint8_t *pairs;

  if (!pc || !p0 || !p1)
    return 0;
  cap = *(const int32_t *)(pc + 0x10);
  ht_size = *(const int32_t *)(pc + 0x3c);
  if (cap <= 0 || ht_size <= 0)
    return 0;
  id0 = *(const int32_t *)((const uint8_t *)p0 + 0x18);
  id1 = *(const int32_t *)((const uint8_t *)p1 + 0x18);
  lo = (id0 <= id1) ? id0 : id1;
  hi = (id0 <= id1) ? id1 : id0;
  bucket = (int32_t)(sj_bt_pair_hash_raw(lo, hi) & (uint32_t)(cap - 1));
  if (bucket < 0 || bucket >= ht_size)
    return 0;
  ht_data = *(const int32_t *const *)(pc + 0x48);
  if (!ht_data)
    return 0;
  idx = ht_data[bucket];
  if (idx == -1)
    return 0;
  pairs = *(const uint8_t *const *)(pc + 0x18);
  next_data = *(const int32_t *const *)(pc + 0x68);
  while (idx != -1) {
    const uint8_t *pair = pairs + (size_t)idx * 0x20u;
    const uint8_t *pr0 = *(const uint8_t *const *)(pair + 0x00);
    const uint8_t *pr1 = *(const uint8_t *const *)(pair + 0x08);
    if (*(const int32_t *)(pr0 + 0x18) == lo &&
        *(const int32_t *)(pr1 + 0x18) == hi)
      return 1;
    idx = next_data[idx];
  }
  return 0;
}

static int sj_dbvt_collide_trees_mt(const SjDbvtNode *root0,
                                    const SjDbvtNode *root1,
                                    uint8_t *bp, uint8_t *pairCache,
                                    void *(*add_pair_fn)(void *, void *, void *));

static void sj_dbvt_collide_trees(void *broadphase)
{
  typedef void *(*add_pair_fn_t)(void *, void *, void *);
  uint8_t *bp = (uint8_t *)broadphase;
  const SjDbvtNode *root0 = *(const SjDbvtNode *const *)(bp + 0x08);
  const SjDbvtNode *root1 = *(const SjDbvtNode *const *)(bp + 0x68);
  uint8_t *pairCache;
  void *const *pc_vtbl;
  add_pair_fn_t add_pair_fn;
  int has_filter_cb;

  if (!root0) return;
  pairCache = *(uint8_t **)(bp + 0xe0);
  if (!pairCache) return;
  pc_vtbl = *(void *const *const *)pairCache;
  add_pair_fn = (add_pair_fn_t)pc_vtbl[0x10 / sizeof(void *)];
  has_filter_cb = (*(void *const *)(pairCache + 0x28) != NULL);

  if (g_opt_bullet_mt_v3 && !has_filter_cb &&
      *(void **)pairCache == (void *)(g_opt_pie + DST_OFF_BT_PAIRCACHE_VTBL)) {
    uint64_t bt0 = __builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0) ? sj_prof_now_ns() : 0;
    if (__builtin_expect(bt0 != 0, 0)) g_prof_phys.bp_collide_calls++;
    if (sj_dbvt_collide_trees_mt(root0, root1, bp, pairCache, add_pair_fn)) {
      if (__builtin_expect(bt0 != 0, 0)) {
        g_prof_phys.bp_mt_fired++;
        g_prof_phys.ns_bp_collide += sj_prof_now_ns() - bt0;
      }
      return;
    }
    if (__builtin_expect(bt0 != 0, 0)) {
      if (root1)
        sj_dbvt_collide_pair(root0, root1, bp, pairCache, add_pair_fn, has_filter_cb);
      sj_dbvt_collide_pair(root0, root0, bp, pairCache, add_pair_fn, has_filter_cb);
      g_prof_phys.ns_bp_collide += sj_prof_now_ns() - bt0;
      return;
    }
  }

  {
    uint64_t bt0 = __builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0) ? sj_prof_now_ns() : 0;
    if (__builtin_expect(bt0 != 0, 0)) g_prof_phys.bp_collide_calls++;
    if (root1)
      sj_dbvt_collide_pair(root0, root1, bp, pairCache, add_pair_fn, has_filter_cb);
    sj_dbvt_collide_pair(root0, root0, bp, pairCache, add_pair_fn, has_filter_cb);
    if (__builtin_expect(bt0 != 0, 0))
      g_prof_phys.ns_bp_collide += sj_prof_now_ns() - bt0;
  }
}

/* Opt 21D: SSE2 btCapsuleShape::getAabb + btTriangleMeshShape::getAabb + Fat-AABB skip */
SJ_OPT_API void sj_bt_capsule_get_aabb_raw(const float dims[3], int up_axis,
                                           float margin, const float trans[16],
                                           float aabbMin[4], float aabbMax[4])
{
  int rad_axis = (up_axis + 2) % 3;
  float r = dims[rad_axis];
  float hx = r, hy = r, hz = r;
  if (up_axis == 0) hx += dims[0];
  else if (up_axis == 1) hy += dims[1];
  else hz += dims[2];
  hx += margin;
  hy += margin;
  hz += margin;

  {
    __m128 abs_mask = _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff));
    __m128 r0 = _mm_and_ps(_mm_loadu_ps(trans + 0), abs_mask);
    __m128 r1 = _mm_and_ps(_mm_loadu_ps(trans + 4), abs_mask);
    __m128 r2 = _mm_and_ps(_mm_loadu_ps(trans + 8), abs_mask);
    __m128 he = _mm_set_ps(0.0f, hz, hy, hx);
    __m128 p0 = _mm_mul_ps(r0, he);
    __m128 p1 = _mm_mul_ps(r1, he);
    __m128 p2 = _mm_mul_ps(r2, he);
    /* Transpose 3x3 sums to compute [dot(r0,he), dot(r1,he), dot(r2,he), 0] */
    __m128 t0 = _mm_unpacklo_ps(p0, p1);
    __m128 t1 = _mm_unpackhi_ps(p0, p1);
    __m128 t2 = _mm_unpacklo_ps(p2, _mm_setzero_ps());
    __m128 t3 = _mm_unpackhi_ps(p2, _mm_setzero_ps());
    __m128 c0 = _mm_movelh_ps(t0, t2);
    __m128 c1 = _mm_movehl_ps(t2, t0);
    __m128 c2 = _mm_movelh_ps(t1, t3);
    __m128 ext = _mm_add_ps(_mm_add_ps(c0, c1), c2);
    __m128 org = _mm_loadu_ps(trans + 12);
    __m128 mn = _mm_sub_ps(org, ext);
    __m128 mx = _mm_add_ps(org, ext);
    _mm_storeu_ps(aabbMin, mn);
    _mm_storeu_ps(aabbMax, mx);
    aabbMin[3] = 0.0f;
    aabbMax[3] = 0.0f;
  }
}

static void sj_bt_capsule_get_aabb_hook(const void *shape, const float *trans,
                                        float *aabbMin, float *aabbMax)
{
  typedef float (*get_margin_fn)(const void *);
  const uint8_t *s = (const uint8_t *)shape;
  void *const *vtbl = *(void *const *const *)s;
  void *gm = vtbl[0x60 / sizeof(void *)];
  float margin = (gm == (void *)(g_opt_pie + DST_OFF_BT_CONVEX_GET_MARGIN))
                     ? *(const float *)(s + 0x38)
                     : ((get_margin_fn)gm)(shape);
  sj_bt_capsule_get_aabb_raw((const float *)(s + 0x28), *(const int *)(s + 0x40),
                             margin, trans, aabbMin, aabbMax);
}

SJ_OPT_API void sj_bt_trimesh_get_aabb_raw(const float localMin[3],
                                           const float localMax[3],
                                           float margin, const float trans[16],
                                           float aabbMin[4], float aabbMax[4])
{
  float hx = 0.5f * (localMax[0] - localMin[0]) + margin;
  float hy = 0.5f * (localMax[1] - localMin[1]) + margin;
  float hz = 0.5f * (localMax[2] - localMin[2]) + margin;
  float cx = 0.5f * (localMax[0] + localMin[0]);
  float cy = 0.5f * (localMax[1] + localMin[1]);
  float cz = 0.5f * (localMax[2] + localMin[2]);

  __m128 abs_mask = _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff));
  __m128 m0 = _mm_loadu_ps(trans + 0);
  __m128 m1 = _mm_loadu_ps(trans + 4);
  __m128 m2 = _mm_loadu_ps(trans + 8);
  __m128 org = _mm_loadu_ps(trans + 12);

  /* World center = R * localCenter + T */
  __m128 lc = _mm_set_ps(0.0f, cz, cy, cx);
  __m128 d0 = _mm_mul_ps(m0, lc);
  __m128 d1 = _mm_mul_ps(m1, lc);
  __m128 d2 = _mm_mul_ps(m2, lc);
  __m128 z = _mm_setzero_ps();
  __m128 u0 = _mm_unpacklo_ps(d0, d1);
  __m128 u1 = _mm_unpackhi_ps(d0, d1);
  __m128 u2 = _mm_unpacklo_ps(d2, z);
  __m128 u3 = _mm_unpackhi_ps(d2, z);
  __m128 ctr = _mm_add_ps(org, _mm_add_ps(_mm_add_ps(_mm_movelh_ps(u0, u2),
                                                     _mm_movehl_ps(u2, u0)),
                                          _mm_movelh_ps(u1, u3)));

  /* World half-extents = |R| * localHalfExtents */
  __m128 he = _mm_set_ps(0.0f, hz, hy, hx);
  __m128 p0 = _mm_mul_ps(_mm_and_ps(m0, abs_mask), he);
  __m128 p1 = _mm_mul_ps(_mm_and_ps(m1, abs_mask), he);
  __m128 p2 = _mm_mul_ps(_mm_and_ps(m2, abs_mask), he);
  __m128 t0 = _mm_unpacklo_ps(p0, p1);
  __m128 t1 = _mm_unpackhi_ps(p0, p1);
  __m128 t2 = _mm_unpacklo_ps(p2, z);
  __m128 t3 = _mm_unpackhi_ps(p2, z);
  __m128 ext = _mm_add_ps(_mm_add_ps(_mm_movelh_ps(t0, t2),
                                     _mm_movehl_ps(t2, t0)),
                          _mm_movelh_ps(t1, t3));

  _mm_storeu_ps(aabbMin, _mm_sub_ps(ctr, ext));
  _mm_storeu_ps(aabbMax, _mm_add_ps(ctr, ext));
  aabbMin[3] = 0.0f;
  aabbMax[3] = 0.0f;
}

static void sj_bt_trimesh_get_aabb_hook(const void *shape, const float *trans,
                                        float *aabbMin, float *aabbMax)
{
  typedef float (*get_margin_fn)(const void *);
  const uint8_t *s = (const uint8_t *)shape;
  void *const *vtbl = *(void *const *const *)s;
  void *gm = vtbl[0x60 / sizeof(void *)];
  float margin = (gm == (void *)(g_opt_pie + DST_OFF_BT_CONCAVE_GET_MARGIN))
                     ? *(const float *)(s + 0x18)
                     : ((get_margin_fn)gm)(shape);
  sj_bt_trimesh_get_aabb_raw((const float *)(s + 0x1c), (const float *)(s + 0x2c),
                             margin, trans, aabbMin, aabbMax);
}

/* Opt 59C-1: SSE2 continuous AABB merge (m_worldTransform + m_interpolationWorldTransform). */
SJ_OPT_API void sj_bt_merge_aabb_sse2(float mn[4], float mx[4],
                                      const float mn2[4], const float mx2[4])
{
  __m128 a_mn = _mm_loadu_ps(mn);
  __m128 a_mx = _mm_loadu_ps(mx);
  __m128 b_mn = _mm_loadu_ps(mn2);
  __m128 b_mx = _mm_loadu_ps(mx2);
  _mm_storeu_ps(mn, _mm_min_ps(a_mn, b_mn));
  _mm_storeu_ps(mx, _mm_max_ps(a_mx, b_mx));
  mn[3] = 0.0f;
  mx[3] = 0.0f;
}

static inline void sj_bt_compute_body_aabb_ex(const uint8_t *co,
                                              const uint8_t *shape,
                                              uint8_t w_flag40,
                                              float thresh,
                                              float mn[4], float mx[4])
{
  typedef void (*get_aabb_fn)(const void *shape, const void *tr, float *mn, float *mx);
  void *const *svtbl = *(void *const *const *)shape;
  get_aabb_fn ga = (get_aabb_fn)svtbl[0x10 / sizeof(void *)];
  ga(shape, co + 0x08, mn, mx);
  /* Exact match to stock 0x388350..0x3883f0: when m_useContinuous (w+0x40) != 0
     and co->m_internalType (co+0x100) == CO_RIGID_BODY (2) and dynamic
     ((co->m_collisionFlags & 3) == 0), merge interpolation transform AABB. */
  if (w_flag40 != 0 && *(const int *)(co + 0x100) == 2 &&
      (*(const int *)(co + 0xe0) & 3) == 0 &&
      memcmp(co + 0x08, co + 0x48, 64) != 0) {
    float mn2[4], mx2[4];
    ga(shape, co + 0x48, mn2, mx2);
    sj_bt_merge_aabb_sse2(mn, mx, mn2, mx2);
  }
  mn[0] -= thresh; mn[1] -= thresh; mn[2] -= thresh; mn[3] = 0.0f;
  mx[0] += thresh; mx[1] += thresh; mx[2] += thresh; mx[3] = 0.0f;
}

static void sj_bt_upd_single_aabb_hook(void *world, void *colObj)
{
  uint8_t *w = (uint8_t *)world;
  uint8_t *co = (uint8_t *)colObj;
  uint8_t *bp = *(uint8_t **)(w + 0x60);
  uint8_t *proxy = *(uint8_t **)(co + 0xc0);
  uint8_t *shape = *(uint8_t **)(co + 0xc8);

  if (bp && proxy && shape &&
      *(void **)bp == (void *)(g_opt_pie + DST_OFF_BT_DBVT_VTBL) &&
      (g_opt_bullet_v4 || w[0x40] == 0 || *(const int *)(co + 0x100) != 2)) {
    uint8_t *leaf = *(uint8_t **)(proxy + 0x40);
    int stage = *(int *)(proxy + 0x58);
    if (leaf && stage != 2) {
      float mn[4], mx[4];
      float thresh = *(const float *)(g_opt_pie + DST_OFF_BT_CONTACT_THRESH_F32);
      sj_bt_compute_body_aabb_ex(co, shape, w[0x40], thresh, mn, mx);

      if ((*(const int *)(co + 0xe0) & 1) == 0) {
        float dx = mx[0] - mn[0], dy = mx[1] - mn[1], dz = mx[2] - mn[2];
        float diag_sq = dx*dx + dy*dy + dz*dz;
        if (!(diag_sq < *(const float *)(g_opt_pie + DST_OFF_BT_MAX_DIAG_SQ_F32))) {
          g_orig_bt_upd_single_aabb(world, colObj);
          return;
        }
      }

      if (sj_bt_aabb_contains_sse2((const float *)(leaf + 0x00),
                                   (const float *)(leaf + 0x10), mn, mx)) {
        int cur_stage = *(int *)(bp + 0xec);
        *(uint32_t *)(bp + 0x104) += 1u;
        memcpy(proxy + 0x1c, mn, 16);
        memcpy(proxy + 0x2c, mx, 16);
        if (stage != cur_stage) {
          void *prev = *(void **)(proxy + 0x48);
          void *next = *(void **)(proxy + 0x50);
          void *head;
          if (prev) *(void **)((uint8_t *)prev + 0x50) = next;
          else      *(void **)(bp + 0xc8 + (size_t)stage * 8u) = next;
          if (next) *(void **)((uint8_t *)next + 0x48) = prev;
          head = *(void **)(bp + 0xc8 + (size_t)cur_stage * 8u);
          *(void **)(proxy + 0x48) = NULL;
          *(void **)(proxy + 0x50) = head;
          *(int *)(proxy + 0x58) = cur_stage;
          if (head) *(void **)((uint8_t *)head + 0x48) = proxy;
          *(void **)(bp + 0xc8 + (size_t)cur_stage * 8u) = proxy;
        }
        return;
      }
    }
  }
  g_orig_bt_upd_single_aabb(world, colObj);
}

static int install_opt_bullet_narrow(void)
{
  int ok = 0;

  /* 21A: btCompoundCompoundCollisionAlgorithm */
  if (opt_verify_vtable_slot(DST_OFF_BT_CC_VTBL + 0x00, DST_OFF_BT_CC_DTOR, "bt_cc_dtor") &&
      opt_verify_vtable_slot(DST_OFF_BT_CC_VTBL + 0x08, DST_OFF_BT_CC_DEL_DTOR, "bt_cc_del_dtor") &&
      opt_verify_vtable_slot(DST_OFF_BT_CC_VTBL + 0x10, DST_OFF_BT_CC_PROCESS, "bt_cc_process") &&
      opt_verify_vtable_slot(DST_OFF_BT_CC_VTBL + 0x20, DST_OFF_BT_CC_GET_MANIFOLDS, "bt_cc_get_man")) {
    void *o0 = NULL, *o1 = NULL, *o2 = NULL, *o3 = NULL;
    if (opt_patch_vtable_slot(DST_OFF_BT_CC_VTBL + 0x00, DST_OFF_BT_CC_DTOR, (void *)sj_bt_cc_dtor_hook, &o0, "bt_cc_dtor") &&
        opt_patch_vtable_slot(DST_OFF_BT_CC_VTBL + 0x08, DST_OFF_BT_CC_DEL_DTOR, (void *)sj_bt_cc_del_dtor_hook, &o1, "bt_cc_del_dtor") &&
        opt_patch_vtable_slot(DST_OFF_BT_CC_VTBL + 0x10, DST_OFF_BT_CC_PROCESS, (void *)sj_bt_cc_process_hook, &o2, "bt_cc_process") &&
        opt_patch_vtable_slot(DST_OFF_BT_CC_VTBL + 0x20, DST_OFF_BT_CC_GET_MANIFOLDS, (void *)sj_bt_cc_get_manifolds_hook, &o3, "bt_cc_get_man")) {
      g_orig_bt_cc_dtor          = (bt_algo_dtor_fn)o0;
      g_orig_bt_cc_del_dtor      = (bt_algo_dtor_fn)o1;
      g_orig_bt_cc_process       = (bt_algo_process_fn)o2;
      g_orig_bt_cc_get_manifolds = (bt_algo_get_manifolds_fn)o3;
      ok |= 1;
    }
  }

  /* 21B: btCompoundCollisionAlgorithm (Capsule/Sphere vs StaticPlane) */
  if (opt_verify_vtable_slot(DST_OFF_BT_COMP_VTBL + 0x00, DST_OFF_BT_COMP_DTOR, "bt_comp_dtor") &&
      opt_verify_vtable_slot(DST_OFF_BT_COMP_VTBL + 0x08, DST_OFF_BT_COMP_DEL_DTOR, "bt_comp_del_dtor") &&
      opt_verify_vtable_slot(DST_OFF_BT_COMP_VTBL + 0x10, DST_OFF_BT_COMP_PROCESS, "bt_comp_process") &&
      opt_verify_vtable_slot(DST_OFF_BT_COMP_VTBL + 0x20, DST_OFF_BT_COMP_GET_MANIFOLDS, "bt_comp_get_man")) {
    void *o0 = NULL, *o1 = NULL, *o2 = NULL, *o3 = NULL;
    if (opt_patch_vtable_slot(DST_OFF_BT_COMP_VTBL + 0x00, DST_OFF_BT_COMP_DTOR, (void *)sj_bt_comp_dtor_hook, &o0, "bt_comp_dtor") &&
        opt_patch_vtable_slot(DST_OFF_BT_COMP_VTBL + 0x08, DST_OFF_BT_COMP_DEL_DTOR, (void *)sj_bt_comp_del_dtor_hook, &o1, "bt_comp_del_dtor") &&
        opt_patch_vtable_slot(DST_OFF_BT_COMP_VTBL + 0x10, DST_OFF_BT_COMP_PROCESS, (void *)sj_bt_comp_process_hook, &o2, "bt_comp_process") &&
        opt_patch_vtable_slot(DST_OFF_BT_COMP_VTBL + 0x20, DST_OFF_BT_COMP_GET_MANIFOLDS, (void *)sj_bt_comp_get_manifolds_hook, &o3, "bt_comp_get_man")) {
      g_orig_bt_comp_dtor          = (bt_algo_dtor_fn)o0;
      g_orig_bt_comp_del_dtor      = (bt_algo_dtor_fn)o1;
      g_orig_bt_comp_process       = (bt_algo_process_fn)o2;
      g_orig_bt_comp_get_manifolds = (bt_algo_get_manifolds_fn)o3;
      ok |= 2;
    }
  }

  /* 21C: SSE2 btDbvtBroadphase::collideTT at 0x394b18 */
  {
    static const uint8_t p_dbvt[16] = {
      0x48,0x8b,0x5d,0x08, 0x4c,0x8b,0x65,0x68, 0x48,0x85,0xdb, 0x0f,0x84,0x44,0xfe,0xff
    };
    if (opt_verify_bytes(DST_OFF_BT_DBVT_COLLIDE_SITE, p_dbvt, sizeof(p_dbvt), "bt_dbvt_collide")) {
      uint8_t *stub = opt_tramp_alloc(32);
      if (stub) {
        uintptr_t fn_col = (uintptr_t)sj_dbvt_collide_trees;
        intptr_t rel = (intptr_t)((g_opt_pie + DST_OFF_BT_DBVT_COLLIDE_DONE) - (uintptr_t)(stub + 20));
        if (rel >= INT32_MIN && rel <= INT32_MAX) {
          int32_t r32 = (int32_t)rel;
          memset(stub, 0x90, 32);
          stub[0]  = 0x48; stub[1]  = 0x89; stub[2]  = 0xef;
          stub[3]  = 0x48; stub[4]  = 0xb8;
          memcpy(stub + 5, &fn_col, sizeof(fn_col));
          stub[13] = 0xff; stub[14] = 0xd0;
          stub[15] = 0xe9;
          memcpy(stub + 16, &r32, sizeof(r32));
          if (opt_patch_mid_jmp(DST_OFF_BT_DBVT_COLLIDE_SITE, p_dbvt,
                                sizeof(p_dbvt), stub, 8, "bt_dbvt_collide"))
            ok |= 4;
        }
      }
    }
  }

  /* 21D: SSE2 Capsule/TriMesh getAabb + updateSingleAabb fat-AABB containment skip */
  if (opt_patch_vtable_slot(DST_OFF_BT_CAPSULE_GET_AABB_SL, DST_OFF_BT_CAPSULE_GET_AABB_FN,
                            (void *)sj_bt_capsule_get_aabb_hook, NULL, "bt_capsule_aabb"))
    ok |= 8;
  if (opt_patch_vtable_slot(DST_OFF_BT_TRIMESH_GET_AABB_S1, DST_OFF_BT_TRIMESH_GET_AABB_FN,
                            (void *)sj_bt_trimesh_get_aabb_hook, NULL, "bt_trimesh_aabb1"))
    ok |= 8;
  if (opt_patch_vtable_slot(DST_OFF_BT_TRIMESH_GET_AABB_S2, DST_OFF_BT_TRIMESH_GET_AABB_FN,
                            (void *)sj_bt_trimesh_get_aabb_hook, NULL, "bt_trimesh_aabb2"))
    ok |= 8;
  {
    /* 0x388200: endbr64; push r13; push r12; push rbp (5B stolen) */
    static const uint8_t p_usa[12] = {
      0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55, 0x48,0x89,0xf5
    };
    void *orig_usa = NULL;
    if (opt_install_callorig(DST_OFF_BT_UPD_SINGLE_AABB, p_usa, 5,
                             (void *)sj_bt_upd_single_aabb_hook, &orig_usa,
                             "bt_upd_single_aabb")) {
      g_orig_bt_upd_single_aabb = (bt_upd_single_aabb_fn)orig_usa;
      ok |= 8;
    }
  }

  return ok;
}

