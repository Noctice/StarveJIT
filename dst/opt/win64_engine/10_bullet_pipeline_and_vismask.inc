/* =========================================================================
** Opt 17: Bullet Step Pipeline Fast (bullet-step-fast: applyDamping,
**         predictIntegratedTransform, createPredictiveContacts, sortIslands)
** ========================================================================= */

/* Opt 17-1: Bit-exact 8-slot direct-mapped cache for powf(1.0f - damp, dt) */
SJ_SRV_API float sj_srv_bt_damping_factor_cached(SjSrvBtDampCache *c,
                                                 float damp, float dt)
{
  uint32_t db = 0u, tb = 0u, idx;
  float factor;
  if (damp == 0.0f && isfinite(dt))
    return 1.0f;
  memcpy(&db, &damp, sizeof(db));
  memcpy(&tb, &dt, sizeof(tb));
  if (c) {
    idx = (db ^ (tb * 2654435761u)) & (SJ_SRV_BT_DAMP_CACHE_SIZE - 1u);
    if (c->slots[idx].valid &&
        c->slots[idx].damp_bits == db &&
        c->slots[idx].dt_bits == tb) {
      return c->slots[idx].factor;
    }
    factor = powf(1.0f - damp, dt);
    c->slots[idx].damp_bits = db;
    c->slots[idx].dt_bits = tb;
    c->slots[idx].factor = factor;
    c->slots[idx].valid = 1u;
    return factor;
  }
  return powf(1.0f - damp, dt);
}

/* Opt 17-2: Zero-angular-velocity fast path for btRigidBody::predictIntegratedTransform
   (MSVC x64 layout verified @ 0x374670: worldTransform @ +0x10..+0x48,
    linearVelocity @ +0x160..+0x168, angularVelocity @ +0x170..+0x178). */
SJ_SRV_API int sj_srv_bt_predict_integrated_zero_angvel(const uint8_t *body,
                                                        float dt, uint8_t *out_tr)
{
  uint32_t ax, ay, az;
  float b00, b01, b02, b10, b11, b12, b20, b21, b22;
  float ox, oy, oz, vx, vy, vz;
  if (!body || !out_tr)
    return 0;
  memcpy(&ax, body + 0x170, 4u);
  memcpy(&ay, body + 0x174, 4u);
  memcpy(&az, body + 0x178, 4u);
  if (((ax | ay | az) & 0x7fffffffu) != 0u)
    return 0;
  /* Copy 3x3 basis rows first (safe even if out_tr aliases body+0x10). */
  memcpy(&b00, body + 0x10, 4u); memcpy(&b01, body + 0x14, 4u); memcpy(&b02, body + 0x18, 4u);
  memcpy(&b10, body + 0x20, 4u); memcpy(&b11, body + 0x24, 4u); memcpy(&b12, body + 0x28, 4u);
  memcpy(&b20, body + 0x30, 4u); memcpy(&b21, body + 0x34, 4u); memcpy(&b22, body + 0x38, 4u);
  memcpy(&ox,  body + 0x40, 4u); memcpy(&oy,  body + 0x44, 4u); memcpy(&oz,  body + 0x48, 4u);
  memcpy(&vx,  body + 0x160, 4u); memcpy(&vy, body + 0x164, 4u); memcpy(&vz, body + 0x168, 4u);
  *(float *)(out_tr + 0x00) = b00; *(float *)(out_tr + 0x04) = b01;
  *(float *)(out_tr + 0x08) = b02; *(uint32_t *)(out_tr + 0x0c) = 0u;
  *(float *)(out_tr + 0x10) = b10; *(float *)(out_tr + 0x14) = b11;
  *(float *)(out_tr + 0x18) = b12; *(uint32_t *)(out_tr + 0x1c) = 0u;
  *(float *)(out_tr + 0x20) = b20; *(float *)(out_tr + 0x24) = b21;
  *(float *)(out_tr + 0x28) = b22; *(uint32_t *)(out_tr + 0x2c) = 0u;
  *(float *)(out_tr + 0x30) = ox + vx * dt;
  *(float *)(out_tr + 0x34) = oy + vy * dt;
  *(float *)(out_tr + 0x38) = oz + vz * dt;
  *(uint32_t *)(out_tr + 0x3c) = 0u;
  return 1;
}

/* Opt 17-4: O(N) path-compression + already-sorted check + counting sort
   replacing O(N log N) quicksort in btUnionFind::sortIslands (0x3c1b00). */
SJ_SRV_API int sj_srv_bt_uf_sort_islands_kernel(SjSrvBtUfElem *elems, int n,
                                                int32_t *counts,
                                                SjSrvBtUfElem *tmp)
{
  int i, sorted = 1, prev = 0;
  int32_t acc;
  if (!elems || n <= 0)
    return 1;
  for (i = 0; i < n; i++) {
    int32_t x = i;
    int32_t p = elems[x].m_id;
    if (p < 0 || p >= n)
      return 0;
    while (p != x) {
      int32_t gp = elems[p].m_id;
      if (gp < 0 || gp >= n)
        return 0;
      elems[x].m_id = gp;
      x = gp;
      p = elems[x].m_id;
      if (p < 0 || p >= n)
        return 0;
    }
    elems[i].m_id = x;
    if (i > 0 && x < prev)
      sorted = 0;
    prev = x;
  }
  if (sorted || n <= 1)
    return 1;
  if (!counts || !tmp)
    return 0;
  memset(counts, 0, (size_t)n * sizeof(int32_t));
  for (i = 0; i < n; i++)
    counts[elems[i].m_id]++;
  acc = 0;
  for (i = 0; i < n; i++) {
    int32_t c = counts[i];
    counts[i] = acc;
    acc += c;
  }
  for (i = 0; i < n; i++) {
    int32_t dst = counts[elems[i].m_id]++;
    tmp[dst] = elems[i];
  }
  memcpy(elems, tmp, (size_t)n * sizeof(SjSrvBtUfElem));
  return 1;
}

typedef void (*srv_bt_apply_damp_fn)(void *body, float dt);
typedef void (*srv_bt_pred_integ_fn)(const void *body, float dt, void *out_tr);
typedef void (*srv_bt_create_pred_fn)(void *world, float dt);
typedef void (*srv_bt_uf_sort_fn)(void *uf);

static srv_bt_apply_damp_fn  g_srv_orig_bt_apply_damp  = NULL;
static srv_bt_pred_integ_fn  g_srv_orig_bt_pred_integ  = NULL;
static srv_bt_create_pred_fn g_srv_orig_bt_create_pred = NULL;
static srv_bt_uf_sort_fn     g_srv_orig_bt_uf_sort     = NULL;
static SjSrvBtDampCache      g_srv_bt_damp_cache;
static int32_t              *g_srv_bt_uf_counts        = NULL;
static SjSrvBtUfElem        *g_srv_bt_uf_tmp           = NULL;
static int                   g_srv_bt_uf_cap           = 0;

static void sj_srv_bt_apply_damping_hook(void *body_ptr, float dt)
{
  uint8_t *body = (uint8_t *)body_ptr;
  float lin_d, ang_d;
  /* Exact MSVC btRigidBody offsets verified @ 0x373500 */
  if (!body || body[0x1f8] != 0u) {
    g_srv_orig_bt_apply_damp(body_ptr, dt);
    return;
  }
  lin_d = *(const float *)(body + 0x1f0);
  ang_d = *(const float *)(body + 0x1f4);
  if (lin_d != 0.0f) {
    float f = sj_srv_bt_damping_factor_cached(&g_srv_bt_damp_cache, lin_d, dt);
    *(float *)(body + 0x160) *= f;
    *(float *)(body + 0x164) *= f;
    *(float *)(body + 0x168) *= f;
  }
  if (ang_d != 0.0f) {
    float f = sj_srv_bt_damping_factor_cached(&g_srv_bt_damp_cache, ang_d, dt);
    *(float *)(body + 0x170) *= f;
    *(float *)(body + 0x174) *= f;
    *(float *)(body + 0x178) *= f;
  }
}

static void sj_srv_bt_pred_integ_hook(const void *body_ptr, float dt, void *out_tr)
{
  if (sj_srv_bt_predict_integrated_zero_angvel((const uint8_t *)body_ptr, dt, (uint8_t *)out_tr))
    return;
  g_srv_orig_bt_pred_integ(body_ptr, dt, out_tr);
}

static void sj_srv_bt_create_pred_contacts_hook(void *world_ptr, float dt)
{
  uint8_t *world = (uint8_t *)world_ptr;
  int32_t n, i;
  uint8_t **bodies;
  uint8_t use_ccd;

  /* Exact MSVC offsets verified @ 0x37a930..0x37aae5 */
  if (!world ||
      *(const int32_t *)(world + 0x1ac) > 0 ||
      *(void *const *)(world + 0x1b8) != NULL) {
    g_srv_orig_bt_create_pred(world_ptr, dt);
    return;
  }

  world[0x1c0] = 1u;
  *(void **)(world + 0x1b8) = NULL;
  *(uint32_t *)(world + 0x1ac) = 0u;
  *(uint32_t *)(world + 0x1b0) = 0u;

  n = *(const int32_t *)(world + 0x144);
  if (n <= 0)
    return;
  bodies = *(uint8_t ***)(world + 0x150);
  use_ccd = world[0x40];
  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    *(float *)(body + 0x118) = 1.0f;
    if (use_ccd) {
      int32_t act = *(const int32_t *)(body + 0xf4);
      if (act != 5 && act != 2 && (body[0xe8] & 3u) == 0u) {
        float ccd = *(const float *)(body + 0x120);
        if (!(ccd * ccd == 0.0f)) {
          g_srv_orig_bt_create_pred(world_ptr, dt);
          return;
        }
      }
    }
  }
}

static void sj_srv_bt_uf_sort_islands_hook(void *uf_ptr)
{
  uint8_t *uf = (uint8_t *)uf_ptr;
  int n;
  SjSrvBtUfElem *elems;

  if (!uf) {
    g_srv_orig_bt_uf_sort(uf_ptr);
    return;
  }
  n = *(const int32_t *)(uf + 0x04);
  if (n <= 0)
    return;
  elems = *(SjSrvBtUfElem **)(uf + 0x10);
  if (!elems)
    return;
  if (n > g_srv_bt_uf_cap) {
    int new_cap = (n < 2048) ? 2048 : (n + (n >> 1));
    int32_t *nc = (int32_t *)realloc(g_srv_bt_uf_counts, (size_t)new_cap * sizeof(int32_t));
    SjSrvBtUfElem *nt = (SjSrvBtUfElem *)realloc(g_srv_bt_uf_tmp, (size_t)new_cap * sizeof(SjSrvBtUfElem));
    if (nc) g_srv_bt_uf_counts = nc;
    if (nt) g_srv_bt_uf_tmp = nt;
    if (nc && nt) {
      g_srv_bt_uf_cap = new_cap;
    } else {
      g_srv_orig_bt_uf_sort(uf_ptr);
      return;
    }
  }
  if (!sj_srv_bt_uf_sort_islands_kernel(elems, n, g_srv_bt_uf_counts, g_srv_bt_uf_tmp))
    g_srv_orig_bt_uf_sort(uf_ptr);
}

static int sj_srv_install_opt17_bt_step_fast(void)
{
  static const uint8_t sig_damp[16] = {
    0x40, 0x53, 0x48, 0x81, 0xec, 0x80, 0x00, 0x00,
    0x00, 0x0f, 0x29, 0x74, 0x24, 0x70, 0x44, 0x0f
  };
  static const uint8_t sig_pred_i[16] = {
    0x48, 0x83, 0xec, 0x38, 0x49, 0x8b, 0xc0, 0x48,
    0x8d, 0x91, 0x60, 0x01, 0x00, 0x00, 0x4c, 0x8d
  };
  static const uint8_t sig_pred_c[16] = {
    0x40, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x57,
    0x48, 0x81, 0xec, 0x30, 0x03, 0x00, 0x00, 0x45
  };
  static const uint8_t sig_uf[16] = {
    0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x63,
    0x59, 0x04, 0x45, 0x33, 0xc0, 0x4c, 0x8b, 0xd1
  };
  uintptr_t orig = 0;
  int n = 0;

  memset(&g_srv_bt_damp_cache, 0, sizeof(g_srv_bt_damp_cache));
  if (sj_srv_install_detour(g_srv_rvas->bullet.apply_damping, sig_damp, sizeof(sig_damp), 9,
                            (uintptr_t)sj_srv_bt_apply_damping_hook, &orig,
                            "btRigidBody::applyDamping")) {
    g_srv_orig_bt_apply_damp = (srv_bt_apply_damp_fn)orig;
    n++;
  }
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->bullet.predict_integrated, sig_pred_i, sizeof(sig_pred_i), 7,
                            (uintptr_t)sj_srv_bt_pred_integ_hook, &orig,
                            "btRigidBody::predictIntegratedTransform")) {
    g_srv_orig_bt_pred_integ = (srv_bt_pred_integ_fn)orig;
    n++;
  }
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->bullet.create_pred_cont, sig_pred_c, sizeof(sig_pred_c), 8,
                            (uintptr_t)sj_srv_bt_create_pred_contacts_hook, &orig,
                            "btDiscreteDynamicsWorld::createPredictiveContacts")) {
    g_srv_orig_bt_create_pred = (srv_bt_create_pred_fn)orig;
    n++;
  }
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->bullet.uf_sort_islands, sig_uf, sizeof(sig_uf), 6,
                            (uintptr_t)sj_srv_bt_uf_sort_islands_hook, &orig,
                            "btUnionFind::sortIslands")) {
    g_srv_orig_bt_uf_sort = (srv_bt_uf_sort_fn)orig;
    n++;
  }
  return n;
}

/* =========================================================================
** Opt 18: Bullet Integration & Activation Fast (bt-integ-fast, MSVC x64)
**   - Fused btDiscreteDynamicsWorld::integrateTransforms (0x376740)
**   - btRigidBody::updateInertiaTensor identity-basis fast path (0x374720)
**   - Fused btDiscreteDynamicsWorld::updateActivationState (0x376500)
** ========================================================================= */

SJ_SRV_API int sj_srv_bt_integrate_body_zero_angvel(uint8_t *body, float dt,
                                                    int use_ccd)
{
  uint32_t wx, wy, wz;
  float nx, ny, nz;

  /* Require non-static/non-kinematic (m_collisionFlags +0xe8). */
  if ((*(const uint32_t *)(body + 0xe8) & 3u) != 0u)
    return 0;

  /* Require CCD inactive on this body (m_ccdMotionThreshold +0x120). */
  if (use_ccd) {
    float ccd = *(const float *)(body + 0x120);
    if ((ccd * ccd) != 0.0f)
      return 0;
  }

  /* Check m_angularVelocity (+0x170..+0x178) == (0, 0, 0) (both +0.0f and -0.0f). */
  memcpy(&wx, body + 0x170, 4);
  memcpy(&wy, body + 0x174, 4);
  memcpy(&wz, body + 0x178, 4);
  if (((wx | wy | wz) & 0x7fffffffu) != 0u)
    return 0;

  /* Predicted origin: m_worldTransform.origin (+0x40) + m_linearVelocity (+0x160) * dt. */
  nx = *(const float *)(body + 0x40) + *(const float *)(body + 0x160) * dt;
  ny = *(const float *)(body + 0x44) + *(const float *)(body + 0x164) * dt;
  nz = *(const float *)(body + 0x48) + *(const float *)(body + 0x168) * dt;

  /* Inlined proceedToTransform (0x375390 -> 0x374da0 for non-kinematic):
     1. m_interpolationWorldTransform (+0x50..+0x8f) = newTransform
     2. m_interpolationLinearVelocity (+0x90) = m_linearVelocity (+0x160)
     3. m_interpolationAngularVelocity (+0xa0) = m_angularVelocity (+0x170)
     4. m_worldTransform.origin (+0x40..+0x4f) = newOrigin (basis unchanged -> skip updateInertiaTensor!) */
  memcpy(body + 0x50, body + 0x10, 48u);
  *(float *)(body + 0x80) = nx;
  *(float *)(body + 0x84) = ny;
  *(float *)(body + 0x88) = nz;
  *(uint32_t *)(body + 0x8c) = 0u;
  memcpy(body + 0x90, body + 0x160, 16u);
  memcpy(body + 0xa0, body + 0x170, 16u);
  *(float *)(body + 0x40) = nx;
  *(float *)(body + 0x44) = ny;
  *(float *)(body + 0x48) = nz;
  *(uint32_t *)(body + 0x4c) = 0u;
  return 1;
}

SJ_SRV_API int sj_srv_bt_update_inertia_tensor_fast(uint8_t *body)
{
  uint32_t b00, b01, b02, b10, b11, b12, b20, b21, b22;
  float ix, iy, iz;

  /* m_worldTransform.basis rows at +0x10, +0x20, +0x30 (MSVC x64). */
  memcpy(&b00, body + 0x10, 4);
  memcpy(&b01, body + 0x14, 4);
  memcpy(&b02, body + 0x18, 4);
  memcpy(&b10, body + 0x20, 4);
  memcpy(&b11, body + 0x24, 4);
  memcpy(&b12, body + 0x28, 4);
  memcpy(&b20, body + 0x30, 4);
  memcpy(&b21, body + 0x34, 4);
  memcpy(&b22, body + 0x38, 4);

  if (b00 != 0x3f800000u || b11 != 0x3f800000u || b22 != 0x3f800000u)
    return 0;
  if (((b01 | b02 | b10 | b12 | b20 | b21) & 0x7fffffffu) != 0u)
    return 0;

  /* m_invInertiaLocal at +0x1c0..+0x1c8 (MSVC x64). */
  ix = *(const float *)(body + 0x1c0);
  iy = *(const float *)(body + 0x1c4);
  iz = *(const float *)(body + 0x1c8);
  if (!(fabsf(ix) <= FLT_MAX && fabsf(iy) <= FLT_MAX && fabsf(iz) <= FLT_MAX))
    return 0;

  /* m_invInertiaTensorWorld at +0x130..+0x15f (diagonal +0x130, +0x144, +0x158). */
  memset(body + 0x130, 0, 48u);
  *(float *)(body + 0x130) = ix;
  *(float *)(body + 0x144) = iy;
  *(float *)(body + 0x158) = iz;
  return 1;
}

static inline void sj_srv_bt_set_act_state_inline(uint8_t *body, int32_t new_state)
{
  int32_t cur = *(const int32_t *)(body + 0xf4);
  if ((uint32_t)(cur - 4) > 1u)
    *(int32_t *)(body + 0xf4) = new_state;
}

SJ_SRV_API void sj_srv_bt_update_activation_body(uint8_t *body, float dt,
                                                 uint8_t disable_deact,
                                                 float deact_time)
{
  int32_t state = *(const int32_t *)(body + 0xf4);

  if (((uint32_t)(state - 2) & ~2u) != 0u) {
    float vx = *(const float *)(body + 0x160);
    float vy = *(const float *)(body + 0x164);
    float vz = *(const float *)(body + 0x168);
    float lt = *(const float *)(body + 0x20c);
    float lv2 = vx * vx + vy * vy + vz * vz;
    if (lt * lt > lv2) {
      float wx = *(const float *)(body + 0x170);
      float wy = *(const float *)(body + 0x174);
      float wz = *(const float *)(body + 0x178);
      float at = *(const float *)(body + 0x210);
      float av2 = wx * wx + wy * wy + wz * wz;
      if (at * at > av2) {
        *(float *)(body + 0xf8) += dt;
      } else {
        *(float *)(body + 0xf8) = 0.0f;
        sj_srv_bt_set_act_state_inline(body, 0);
        state = *(const int32_t *)(body + 0xf4);
      }
    } else {
      *(float *)(body + 0xf8) = 0.0f;
      sj_srv_bt_set_act_state_inline(body, 0);
      state = *(const int32_t *)(body + 0xf4);
    }
  }

  if (state == 4)
    return;

  if (!disable_deact && !(deact_time == 0.0f)) {
    if ((uint32_t)(state - 2) <= 1u || *(const float *)(body + 0xf8) > deact_time) {
      if ((*(const uint32_t *)(body + 0xe8) & 3u) != 0u) {
        sj_srv_bt_set_act_state_inline(body, 2);
      } else if (state == 1) {
        sj_srv_bt_set_act_state_inline(body, 3);
      } else if (*(const int32_t *)(body + 0xf4) == 2) {
        *(int32_t *)(body + 0x128) += 2;
        memset(body + 0x160, 0, 32u);
      }
      return;
    }
  }
  sj_srv_bt_set_act_state_inline(body, 1);
}

typedef void (*srv_bt_integ_tr_fn)(void *world, float dt);
typedef void (*srv_bt_upd_inert_fn)(void *body);
typedef void (*srv_bt_upd_act_fn)(void *world, float dt);
typedef void (*srv_bt_proceed_fn)(void *body, const uint8_t *tr);

static srv_bt_integ_tr_fn  g_srv_orig_bt_integ_tr   = NULL;
static srv_bt_upd_inert_fn g_srv_orig_bt_upd_inert  = NULL;
static srv_bt_upd_act_fn   g_srv_orig_bt_upd_act    = NULL;

static void sj_srv_bt_integrate_transforms_hook(void *world_ptr, float dt)
{
  uint8_t *w = (uint8_t *)world_ptr;
  int32_t n = *(const int32_t *)(w + 0x144);
  uint8_t **bodies;
  int32_t i;
  int use_ccd;

  if (n <= 0)
    return;
  if (w[0x17b] != 0u && *(const int32_t *)(w + 0x1ac) > 0) {
    g_srv_orig_bt_integ_tr(world_ptr, dt);
    return;
  }

  bodies = *(uint8_t ***)(w + 0x150);
  use_ccd = (w[0x40] != 0u) ? 1 : 0;

  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    int32_t act;
    if (i + 2 < n)
      __builtin_prefetch(bodies[i + 2], 1, 1);
    *(float *)(body + 0x118) = 1.0f; /* m_hitFraction = 1.0f */
    act = *(const int32_t *)(body + 0xf4);
    if (act == 5 || act == 2 || ((*(const uint32_t *)(body + 0xe8)) & 3u) != 0u)
      continue;
    if (sj_srv_bt_integrate_body_zero_angvel(body, dt, use_ccd))
      continue;
    {
      uint8_t pred_tr[64];
      if (g_srv_orig_bt_pred_integ)
        g_srv_orig_bt_pred_integ(body, dt, pred_tr);
      else
        ((srv_bt_pred_integ_fn)(g_srv_base + g_srv_rvas->bullet.predict_integrated))(body, dt, pred_tr);
      ((srv_bt_proceed_fn)(g_srv_base + g_srv_rvas->bullet.proceed_to_tr))(body, pred_tr);
    }
  }
}

static void sj_srv_bt_update_inertia_hook(void *body_ptr)
{
  if (sj_srv_bt_update_inertia_tensor_fast((uint8_t *)body_ptr))
    return;
  g_srv_orig_bt_upd_inert(body_ptr);
}

static void sj_srv_bt_update_activation_hook(void *world_ptr, float dt)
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
  disable_deact = *(const uint8_t *)(g_srv_base + g_srv_rvas->bullet.disable_deact_b);
  deact_time = *(const float *)(g_srv_base + g_srv_rvas->bullet.deact_time_f32);

  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    if (i + 2 < n)
      __builtin_prefetch(bodies[i + 2], 1, 1);
    if (!body)
      continue;
    sj_srv_bt_update_activation_body(body, dt, disable_deact, deact_time);
  }
}

static int sj_srv_install_opt18_bt_integ_fast(void)
{
  static const uint8_t sig_integ[16] = {
    0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x48,
    0x89, 0x68, 0x10, 0x48, 0x89, 0x70, 0x18, 0x57
  };
  static const uint8_t sig_proceed[5] = {
    0xe9, 0x0b, 0xfa, 0xff, 0xff
  };
  static const uint8_t sig_inert[16] = {
    0x48, 0x8b, 0xc4, 0x48, 0x81, 0xec, 0xd8, 0x00,
    0x00, 0x00, 0x0f, 0x29, 0x70, 0xe8, 0x0f, 0x29
  };
  static const uint8_t sig_act[16] = {
    0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x7c,
    0x24, 0x20, 0x41, 0x54, 0x48, 0x83, 0xec, 0x60
  };
  uintptr_t orig = 0;
  int n = 0;

  if (sj_srv_verify_bytes(g_srv_rvas->bullet.proceed_to_tr, sig_proceed, sizeof(sig_proceed),
                          "btRigidBody::proceedToTransform") &&
      sj_srv_install_detour(g_srv_rvas->bullet.integ_transforms, sig_integ, sizeof(sig_integ), 11,
                            (uintptr_t)sj_srv_bt_integrate_transforms_hook, &orig,
                            "btDDW::integrateTransforms")) {
    g_srv_orig_bt_integ_tr = (srv_bt_integ_tr_fn)orig;
    n++;
  }
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->bullet.update_inertia, sig_inert, sizeof(sig_inert), 10,
                            (uintptr_t)sj_srv_bt_update_inertia_hook, &orig,
                            "btRigidBody::updateInertiaTensor")) {
    g_srv_orig_bt_upd_inert = (srv_bt_upd_inert_fn)orig;
    n++;
  }
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->bullet.update_act_state, sig_act, sizeof(sig_act), 10,
                            (uintptr_t)sj_srv_bt_update_activation_hook, &orig,
                            "btDDW::updateActivationState")) {
    g_srv_orig_bt_upd_act = (srv_bt_upd_act_fn)orig;
    n++;
  }
  return n;
}

/* =========================================================================
** Opt 19: Physics SetShape & Compound Inertia Fast (phys-setshape-fast)
**   - 19A: cPhysicsComponent::SetShape (0x09bc0b) 39B duplicate inertia /
**          setMassProps / updateInertiaTensor elimination (inline CF_STATIC_OBJECT)
**   - 19B: btCompoundShape::calculateLocalInertia (vtable slot 7) cached
**          m_localAabbMin (+0x40), m_localAabbMax (+0x50), m_collisionMargin (+0x6c)
** ========================================================================= */

#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
SJ_SRV_API uint32_t sj_srv_phys_setshape_fix_flags(uint32_t cur_flags, float mass)
{
  uint32_t flags = cur_flags & ~1u;
  if (mass == 0.0f)
    flags |= 1u;
  return flags;
}
#endif

SJ_SRV_API void sj_srv_bt_compound_calc_inertia(const float local_aabb_min[3],
                                                const float local_aabb_max[3],
                                                float margin, float mass,
                                                float out_inertia[3])
{
  float hx = (local_aabb_max[0] - local_aabb_min[0]) * 0.5f + margin;
  float hy = (local_aabb_max[1] - local_aabb_min[1]) * 0.5f + margin;
  float hz = (local_aabb_max[2] - local_aabb_min[2]) * 0.5f + margin;
  float cx = (local_aabb_max[0] + local_aabb_min[0]) * 0.5f;
  float cy = (local_aabb_max[1] + local_aabb_min[1]) * 0.5f;
  float cz = (local_aabb_max[2] + local_aabb_min[2]) * 0.5f;
  float ax_min = cx - hx, ax_max = cx + hx;
  float ay_min = cy - hy, ay_max = cy + hy;
  float az_min = cz - hz, az_max = cz + hz;
  float lx = (ax_max - ax_min) * 0.5f;
  float ly = (ay_max - ay_min) * 0.5f;
  float lz = (az_max - az_min) * 0.5f;
  float m12 = mass / 12.0f;
  float lx2, ly2, lz2;

  lx = lx + lx;
  ly = ly + ly;
  lz = lz + lz;
  lx2 = lx * lx;
  ly2 = ly * ly;
  lz2 = lz * lz;
  out_inertia[0] = m12 * (ly2 + lz2);
  out_inertia[1] = m12 * (lx2 + lz2);
  out_inertia[2] = m12 * (lx2 + ly2);
}

typedef void (*srv_bt_comp_calc_iner_fn)(const void *shape, float mass, float *out_inertia);
static srv_bt_comp_calc_iner_fn g_srv_orig_bt_comp_calc_iner = NULL;

static void sj_srv_bt_compound_calc_inertia_hook(const void *shape, float mass,
                                                 float *out_inertia)
{
  const uint8_t *s = (const uint8_t *)shape;
  const uintptr_t *vt = *(const uintptr_t *const *)s;
  int32_t n_children = *(const int32_t *)(s + 0x1c);

  if (n_children > 0 &&
      vt[1] == (g_srv_base + g_srv_rvas->bullet.comp_get_aabb) &&
      vt[11] == (g_srv_base + g_srv_rvas->bullet.comp_get_margin)) {
    sj_srv_bt_compound_calc_inertia((const float *)(s + 0x40),
                                    (const float *)(s + 0x50),
                                    *(const float *)(s + 0x6c),
                                    mass, out_inertia);
    return;
  }
  g_srv_orig_bt_comp_calc_iner(shape, mass, out_inertia);
}

static int sj_srv_install_opt19_phys_setshape_fast(void)
{
  static const uint8_t exp_dup_tmpl[39] = {
    0x48, 0x8b, 0x8b, 0x88, 0x00, 0x00, 0x00, /* mov rcx, [rbx+0x88] */
    0x48, 0x8b, 0x01,                         /* mov rax, [rcx] */
    0xff, 0x50, 0x38,                         /* call [rax+0x38] */
    0x48, 0x8b, 0x4b, 0x78,                   /* mov rcx, [rbx+0x78] */
    0x4c, 0x8d, 0x44, 0x24, 0x20,             /* lea r8, [rsp+0x20] */
    0x0f, 0x28, 0xcf,                         /* movaps xmm1, xmm7 */
    0xe8, 0x00, 0x00, 0x00, 0x00,             /* call btRigidBody::setMassProps (masked) */
    0x48, 0x8b, 0x4b, 0x78,                   /* mov rcx, [rbx+0x78] */
    0xe8, 0x00, 0x00, 0x00, 0x00              /* call btRigidBody::updateInertiaTensor (computed) */
  };
  static const uint8_t mask_dup[39] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff,
    0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff,
    0xff, 0x00, 0x00, 0x00, 0x00,
    0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff
  };
  uint8_t exp_dup[39];
  int32_t rel_upd_iner;
  static const uint8_t patch_dup[39] = {
    0x48, 0x8b, 0x4b, 0x78,                   /* mov rcx, [rbx+0x78] */
    0x8b, 0x81, 0xe8, 0x00, 0x00, 0x00,       /* mov eax, [rcx+0xe8] */
    0x83, 0xe0, 0xfe,                         /* and eax, -2 */
    0x66, 0x0f, 0xef, 0xc0,                   /* pxor xmm0, xmm0 */
    0x0f, 0x2e, 0xf8,                         /* ucomiss xmm7, xmm0 */
    0x7a, 0x05,                               /* jp +5 (NaN -> clear bit 0) */
    0x75, 0x03,                               /* jne +3 */
    0x83, 0xc8, 0x01,                         /* or eax, 1 */
    0x89, 0x81, 0xe8, 0x00, 0x00, 0x00,       /* mov [rcx+0xe8], eax */
    0x90, 0x90, 0x90, 0x90, 0x90, 0x90        /* 6 NOPs */
  };
  uintptr_t orig = 0;
  int n = 0;

  memcpy(exp_dup, exp_dup_tmpl, sizeof(exp_dup));
  rel_upd_iner = (int32_t)((intptr_t)g_srv_rvas->bullet.update_inertia -
                           (intptr_t)(g_srv_rvas->bullet.phys_setshape_dup + 39));
  memcpy(exp_dup + 35, &rel_upd_iner, 4);

  if (sj_srv_patch_bytes_masked(g_srv_rvas->bullet.phys_setshape_dup, exp_dup, mask_dup,
                                sizeof(exp_dup), 0, patch_dup, sizeof(patch_dup),
                                "cPhysics::SetShape_dup"))
    n++;

  if (sj_srv_verify_vtable_slot(g_srv_rvas->bullet.comp_shape_vtbl, 1,
                                g_srv_rvas->bullet.comp_get_aabb, "btCompound::getAabb") &&
      sj_srv_verify_vtable_slot(g_srv_rvas->bullet.comp_shape_vtbl, 11,
                                g_srv_rvas->bullet.comp_get_margin, "btCompound::getMargin") &&
      sj_srv_patch_vtable_slot(g_srv_rvas->bullet.comp_shape_vtbl, 7,
                               g_srv_rvas->bullet.comp_calc_iner,
                               (uintptr_t)sj_srv_bt_compound_calc_inertia_hook,
                               &orig, "btCompound::calcLocalInertia")) {
    g_srv_orig_bt_comp_calc_iner = (srv_bt_comp_calc_iner_fn)orig;
    n++;
  }
  return n;
}

/* =========================================================================
** Opt 20: Bullet Physics Wave 5 (bt-phys-w5, MSVC x64)
**   - 20A: btDiscreteDynamicsWorld::predictUnconstrainedMotion (vtable slot 22)
**          powf skip + memo + inline zero-angVel predictIntegratedTransform
**   - 20B: cEntityManager::UpdateEntityPosition (0x117810) root fast path +
**          SpatialHash::UpdateEntityPosition (0x116880) O(1) same-cell skip
**   - 20C: btDbvtBroadphase::collide cleanup loop (0x391c88 -> 0x391d17)
**          SSE2 AABB overlap + branchless modular increment (eliminates idiv)
** ========================================================================= */

SJ_SRV_API int sj_srv_bt_predict_unconstrained_body(uint8_t *body, float dt,
                                                    SjSrvBtDampCache *dc)
{
  float avx, avy, avz, lin_damp, ang_damp;

  if (!body || !dc)
    return 0;
  /* MSVC m_additionalDamping (+0x1f8) -> delegate to stock applyDamping. */
  if (body[0x1f8] != 0u)
    return 0;
  if (!(dt >= 0.0f && dt < 1e30f))
    return 0;
  avx = *(const float *)(body + 0x170);
  avy = *(const float *)(body + 0x174);
  avz = *(const float *)(body + 0x178);
  if (avx != 0.0f || avy != 0.0f || avz != 0.0f)
    return 0;

  /* MSVC m_linearDamping (+0x1f0), m_angularDamping (+0x1f4). */
  lin_damp = *(const float *)(body + 0x1f0);
  ang_damp = *(const float *)(body + 0x1f4);
  if (!(lin_damp >= 0.0f && lin_damp <= 1.0f) ||
      !(ang_damp >= 0.0f && ang_damp <= 1.0f))
    return 0;

  if (lin_damp != 0.0f) {
    float f = sj_srv_bt_damping_factor_cached(dc, lin_damp, dt);
    *(float *)(body + 0x160) *= f;
    *(float *)(body + 0x164) *= f;
    *(float *)(body + 0x168) *= f;
  }
  return sj_srv_bt_predict_integrated_zero_angvel(body, dt, body + 0x50);
}

/* Opt 25 (Opt 74B-1): Check whether every child in MSVC ent+0x88..0x90 is a
   transformless, lightless classified child (e.g., inventoryitem_classified)
   skipped by UpdateWorldTransform (0x089573: ch+0x1d8 == NULL) and free of
   grandchildren, platform children, light/scene node (+0x1e8), and platform_walk tag. */
SJ_SRV_API int sj_srv_ent_children_all_classified(const uint8_t *ent)
{
  void *const *cbeg;
  void *const *cend;
  void *const *it;
  if (!ent) return 0;
  cbeg = *(void *const *const *)(ent + 0x88);
  cend = *(void *const *const *)(ent + 0x90);
  if (cbeg == cend) return 1;
  if (!cbeg || cend < cbeg) return 0;
  for (it = cbeg; it < cend; it++) {
    const uint8_t *ch = (const uint8_t *)(*it);
    const SjMsvcTagSet *ts;
    if (!ch || ch[0x20c] != 0u)
      return 0;
    if (*(const void *const *)(ch + 0x1d8) != NULL) /* mTransform */
      return 0;
    if (*(const void *const *)(ch + 0x88) != *(const void *const *)(ch + 0x90)) /* grandchildren */
      return 0;
    if (*(const void *const *)(ch + 0xb0) != *(const void *const *)(ch + 0xb8)) /* platform children */
      return 0;
    if (*(const void *const *)(ch + 0x1e8) != NULL) /* mLight / mSceneNode */
      return 0;
    ts = (const SjMsvcTagSet *)(ch + 0x150);
    if (ts->count > 0u) {
      if (!ts->data || sj_srv_tagset_has_tag(ts->data, ts->count, SRV_TAG_HASH_PLATFORM_WALK))
        return 0;
    }
  }
  return 1;
}

SJ_SRV_API int sj_srv_em_update_pos_can_fast(const uint8_t *ent,
                                             uint8_t em_wake_enabled,
                                             float dx, float dy, float dz)
{
  const SjMsvcTagSet *ts;
  if (!ent)
    return 0;
  /* MSVC cEntity: platform children (+0xb0/+0xb8), children (+0x88/+0x90). */
  if (*(const void *const *)(ent + 0xb0) != *(const void *const *)(ent + 0xb8))
    return 0;
  if (*(const void *const *)(ent + 0x88) != *(const void *const *)(ent + 0x90) &&
      !sj_srv_ent_children_all_classified(ent))
    return 0;
  /* MSVC map/ocean node (+0x1e8) & inactive byte (+0x1c4). */
  if (*(const void *const *)(ent + 0x1e8) != NULL && ent[0x1c4] == 0u)
    return 0;
  if (em_wake_enabled != 0u) {
    float dist_sq = dx * dx + dy * dy + dz * dz;
    if (!(dist_sq <= 1.0f))
      return 0;
  }
  ts = (const SjMsvcTagSet *)(ent + 0x150);
  if (ts->count > 0u) {
    if (!ts->data || sj_srv_tagset_has_tag(ts->data, ts->count, SRV_TAG_HASH_PLATFORM_WALK))
      return 0;
  }
  return 1;
}

SJ_SRV_API int sj_srv_bt_dbvt_aabb_overlap_sse2(const float a_min[4],
                                                const float a_max[4],
                                                const float b_min[4],
                                                const float b_max[4])
{
  __m128 amin = _mm_loadu_ps(a_min);
  __m128 amax = _mm_loadu_ps(a_max);
  __m128 bmin = _mm_loadu_ps(b_min);
  __m128 bmax = _mm_loadu_ps(b_max);
  __m128 sep = _mm_or_ps(_mm_cmpnge_ps(amax, bmin),
                         _mm_cmpnge_ps(bmax, amin));
  return (_mm_movemask_ps(sep) & 0x7) == 0 ? 1 : 0;
}

SJ_SRV_API int32_t sj_srv_bt_dbvt_next_idx(int32_t idx, int32_t cnt)
{
  if (cnt <= 0)
    return 0;
  idx++;
  return (idx >= cnt) ? 0 : idx;
}

typedef void (*srv_bt_pred_uncon_fn)(void *world, float dt);
typedef void (*srv_em_upd_pos_fn)(void *em, void *ent,
                                  const float *old_pos, const float *new_pos);
typedef void (*srv_sh_upd_pos_fn)(void *sh, void *ent, const float *xz);

static srv_bt_pred_uncon_fn g_srv_orig_bt_pred_uncon = NULL;
static srv_em_upd_pos_fn    g_srv_orig_em_upd_pos    = NULL;
static srv_sh_upd_pos_fn    g_srv_orig_sh_upd_pos    = NULL;
static SjSrvBtDampCache     g_srv_bt_pred_damp_cache;

static void sj_srv_bt_predict_uncon_hook(void *world, float dt)
{
  uint8_t *w = (uint8_t *)world;
  int32_t n, i;
  uint8_t **bodies;
  srv_bt_apply_damp_fn apply_damp;
  srv_bt_pred_integ_fn pred_tr;

  if (!w) {
    g_srv_orig_bt_pred_uncon(world, dt);
    return;
  }
  n = *(const int32_t *)(w + 0x144);
  if (n <= 0)
    return;
  bodies = *(uint8_t ***)(w + 0x150);
  if (!bodies)
    return;
  apply_damp = g_srv_orig_bt_apply_damp
      ? g_srv_orig_bt_apply_damp
      : (srv_bt_apply_damp_fn)(g_srv_base + g_srv_rvas->bullet.apply_damping);
  pred_tr = g_srv_orig_bt_pred_integ
      ? g_srv_orig_bt_pred_integ
      : (srv_bt_pred_integ_fn)(g_srv_base + g_srv_rvas->bullet.predict_integrated);

  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    if (i + 2 < n)
      __builtin_prefetch(bodies[i + 2], 1, 1);
    if (!body || ((*(const uint32_t *)(body + 0xe8)) & 3u) != 0u)
      continue;
    if (!sj_srv_bt_predict_unconstrained_body(body, dt, &g_srv_bt_pred_damp_cache)) {
      apply_damp(body, dt);
      pred_tr(body, dt, body + 0x50);
    }
  }
}

static void sj_srv_sh_update_ent_pos_hook(void *sh_ptr, void *ent, const float *xz)
{
  const uint8_t *sh = (const uint8_t *)sh_ptr;
  float cell_sz;
  int32_t cx, cz;
  const uint8_t *head, *node, *lb;

  if (!sh || !ent || !xz) {
    g_srv_orig_sh_upd_pos(sh_ptr, ent, xz);
    return;
  }
  cell_sz = *(const float *)(sh + 0x38);
  cx = (int32_t)floorf(xz[0] / cell_sz);
  cz = (int32_t)floorf(xz[1] / cell_sz);

  /* MSVC std::map<cEntity*, pair<int,int>> lookup at sh+0x28 (_Tree head). */
  head = *(const uint8_t *const *)(sh + 0x28);
  if (head) {
    lb = head;
    node = *(const uint8_t *const *)(head + 0x08);
    while (node[0x29] == 0u) {
      if (*(const void *const *)(node + 0x18) < ent) {
        node = *(const uint8_t *const *)(node + 0x10);
      } else {
        lb = node;
        node = *(const uint8_t *const *)(node + 0x00);
      }
    }
    if (lb != head && *(const void *const *)(lb + 0x18) == ent) {
      uint64_t packed = *(const uint64_t *)(lb + 0x20);
      if ((int32_t)packed == cx && (int32_t)(packed >> 32) == cz)
        return; /* Same SpatialHash cell -> O(1) instant return! */
    }
  }
  g_srv_fe_cell_epoch++;
  g_srv_orig_sh_upd_pos(sh_ptr, ent, xz);
}

static void sj_srv_em_update_ent_pos_hook(void *em, void *ent,
                                          const float *old_pos,
                                          const float *new_pos)
{
  static const float k_eps = 1.1920928955078125e-07f; /* FLT_EPSILON */
  uint8_t *m = (uint8_t *)em;
  uint8_t *e = (uint8_t *)ent;
  float dx, dy, dz;

  if (!m || !e || !old_pos || !new_pos) {
    g_srv_fe_cell_epoch++;
    g_srv_orig_em_upd_pos(em, ent, old_pos, new_pos);
    return;
  }
  if (e[0x1c9] == 0u)
    return;
  dx = new_pos[0] - old_pos[0];
  dy = new_pos[1] - old_pos[1];
  dz = new_pos[2] - old_pos[2];
  if (fabsf(dx) <= k_eps && fabsf(dy) <= k_eps && fabsf(dz) <= k_eps)
    return;

  sj_srv_fe_on_pos_change(old_pos[0], old_pos[2], new_pos[0], new_pos[2],
                          g_srv_fe_last_cell_sz);
  if (g_srv_orig_sh_upd_pos &&
      sj_srv_em_update_pos_can_fast(e, m[0x268], dx, dy, dz)) {
    void *sh = *(void **)(m + 0x208);
    if (sh) {
      float xz[2];
      xz[0] = *(const float *)(e + 0x200);
      xz[1] = *(const float *)(e + 0x208);
      sj_srv_sh_update_ent_pos_hook(sh, ent, xz);
      return;
    }
  }
  g_srv_orig_em_upd_pos(em, ent, old_pos, new_pos);
}

static void sj_srv_bt_dbvt_cleanup_pairs(uint8_t *bp, uint8_t *pc_arr,
                                         void *disp, int32_t num_clean)
{
  typedef void (*rem_pair_fn)(void *pc, void *p0, void *p1, void *disp);
  int32_t cnt = *(const int32_t *)(pc_arr + 0x04);
  int32_t cid = *(const int32_t *)(bp + 0x114);
  int32_t done = 0;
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

  while (done < num_clean) {
    uint8_t *pairs = *(uint8_t **)(pc_arr + 0x10);
    uint8_t *pair = pairs + (size_t)idx * 0x20u;
    uint8_t *p0 = *(uint8_t **)(pair + 0x00);
    uint8_t *p1 = *(uint8_t **)(pair + 0x08);
    const uint8_t *n0 = *(const uint8_t *const *)(p0 + 0x40);
    const uint8_t *n1 = *(const uint8_t *const *)(p1 + 0x40);
    int32_t next_idx = sj_srv_bt_dbvt_next_idx(idx, cnt);
    if (done + 1 < num_clean) {
      uint8_t *npair = pairs + (size_t)next_idx * 0x20u;
      __builtin_prefetch(npair, 0, 1);
      __builtin_prefetch(*(void *const *)(npair + 0x00), 0, 1);
      __builtin_prefetch(*(void *const *)(npair + 0x08), 0, 1);
    }
    if (sj_srv_bt_dbvt_aabb_overlap_sse2(
            (const float *)(n0 + 0x00), (const float *)(n0 + 0x10),
            (const float *)(n1 + 0x00), (const float *)(n1 + 0x10))) {
      done++;
      idx = next_idx;
    } else {
      void *pc = *(void **)(bp + 0xe0);
      void *const *pc_vtbl = *(void *const *const *)pc;
      /* MSVC btOverlappingPairCache::removeOverlappingPair is vtbl slot 2 (+0x10). */
      ((rem_pair_fn)pc_vtbl[2])(pc, p0, p1, disp);
      num_clean--;
      cnt = *(const int32_t *)(pc_arr + 0x04);
      if (done >= num_clean || cnt <= 0)
        break;
      cid = *(const int32_t *)(bp + 0x114);
      idx = (cid + done) % cnt;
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

static int sj_srv_install_opt20_bt_phys_w5(void)
{
  static const uint8_t sig_pred_u[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x18, 0x56, 0x48, 0x83,
    0xec, 0x30, 0x33, 0xdb, 0x0f, 0x29, 0x74, 0x24
  };
  static const uint8_t sig_em_pos[16] = {
    0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83,
    0xec, 0x30, 0x80, 0xba, 0xc9, 0x01, 0x00, 0x00
  };
  static const uint8_t sig_sh_pos[16] = {
    0x48, 0x89, 0x54, 0x24, 0x10, 0x53, 0x55, 0x56,
    0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57
  };
  static const uint8_t sig_dbvt_cln[16] = {
    0x85, 0xf6, 0x7e, 0x6a, 0x0f, 0x1f, 0x40, 0x00,
    0x8b, 0x87, 0x14, 0x01, 0x00, 0x00, 0x03, 0xc3
  };
  uintptr_t orig = 0;
  int n = 0;

  memset(&g_srv_bt_pred_damp_cache, 0, sizeof(g_srv_bt_pred_damp_cache));

  /* 20A: btDiscreteDynamicsWorld::predictUnconstrainedMotion (vtable 0x4b9470 slot 22) */
  if (sj_srv_verify_bytes(g_srv_rvas->bullet.pred_uncon, sig_pred_u, sizeof(sig_pred_u),
                          "btDDW::predictUnconstrainedMotion") &&
      sj_srv_patch_vtable_slot(g_srv_rvas->bullet.ddw_vtable, 22, g_srv_rvas->bullet.pred_uncon,
                               (uintptr_t)sj_srv_bt_predict_uncon_hook, &orig,
                               "btDDW::predictUnconVt")) {
    g_srv_orig_bt_pred_uncon = (srv_bt_pred_uncon_fn)orig;
    n++;
  }

  /* 20B: SpatialHash::UpdateEntityPosition + cEntityManager::UpdateEntityPosition */
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->spatial.sh_upd_ent_pos, sig_sh_pos, sizeof(sig_sh_pos), 10,
                            (uintptr_t)sj_srv_sh_update_ent_pos_hook, &orig,
                            "SpatialHash::UpdateEntityPosition")) {
    g_srv_orig_sh_upd_pos = (srv_sh_upd_pos_fn)orig;
    orig = 0;
    if (sj_srv_install_detour(g_srv_rvas->spatial.em_upd_ent_pos, sig_em_pos, sizeof(sig_em_pos), 10,
                              (uintptr_t)sj_srv_em_update_ent_pos_hook, &orig,
                              "cEntityManager::UpdateEntityPosition")) {
      g_srv_orig_em_upd_pos = (srv_em_upd_pos_fn)orig;
      n++;
    }
  }

  /* 20C: btDbvtBroadphase::collide SSE2 cleanup mid-jmp trampoline (0x391c88 -> 0x391d17) */
  if (sj_srv_verify_bytes(g_srv_rvas->bullet.dbvt_clean_site, sig_dbvt_cln,
                          sizeof(sig_dbvt_cln), "btDbvt::cleanup_site")) {
    uint8_t *stub = sj_srv_alloc_island_bytes(64);
    if (stub) {
      uint8_t *site = (uint8_t *)(g_srv_base + g_srv_rvas->bullet.dbvt_clean_site);
      intptr_t rel = (intptr_t)(stub - (site + 5));
      if (rel >= INT32_MIN && rel <= INT32_MAX) {
        uintptr_t fn_addr = (uintptr_t)sj_srv_bt_dbvt_cleanup_pairs;
        uintptr_t end_addr = g_srv_base + g_srv_rvas->bullet.dbvt_clean_end;
        int32_t rel32 = (int32_t)rel;
        uint8_t jmp8[8];
        memset(stub, 0x90, 64);
        /* Win64 ABI trampoline: save rbx, align rsp & reserve 32B shadow space,
           call sj_srv_bt_dbvt_cleanup_pairs(rdi, rbp, r13, esi), restore & jmp end. */
        stub[0] = 0x53;                                     /* push rbx */
        stub[1] = 0x48; stub[2] = 0x89; stub[3] = 0xe3;     /* mov rbx, rsp */
        stub[4] = 0x48; stub[5] = 0x83; stub[6] = 0xe4; stub[7] = 0xf0; /* and rsp, -16 */
        stub[8] = 0x48; stub[9] = 0x83; stub[10] = 0xec; stub[11] = 0x20; /* sub rsp, 0x20 */
        stub[12] = 0x48; stub[13] = 0x89; stub[14] = 0xf9;  /* mov rcx, rdi */
        stub[15] = 0x48; stub[16] = 0x89; stub[17] = 0xea;  /* mov rdx, rbp */
        stub[18] = 0x4d; stub[19] = 0x89; stub[20] = 0xe8;  /* mov r8, r13 */
        stub[21] = 0x41; stub[22] = 0x89; stub[23] = 0xf1;  /* mov r9d, esi */
        stub[24] = 0x48; stub[25] = 0xb8;                   /* movabs rax, fn_addr */
        memcpy(stub + 26, &fn_addr, sizeof(fn_addr));
        stub[34] = 0xff; stub[35] = 0xd0;                   /* call rax */
        stub[36] = 0x48; stub[37] = 0x89; stub[38] = 0xdc;  /* mov rsp, rbx */
        stub[39] = 0x5b;                                    /* pop rbx */
        stub[40] = 0xff; stub[41] = 0x25;                   /* jmp [rip+0] -> end_addr */
        stub[42] = 0x00; stub[43] = 0x00; stub[44] = 0x00; stub[45] = 0x00;
        memcpy(stub + 46, &end_addr, sizeof(end_addr));
        FlushInstructionCache(GetCurrentProcess(), stub, 64);

        jmp8[0] = 0xe9;
        memcpy(jmp8 + 1, &rel32, 4);
        jmp8[5] = 0x90; jmp8[6] = 0x90; jmp8[7] = 0x90;
        if (sj_srv_patch_bytes(g_srv_rvas->bullet.dbvt_clean_site, sig_dbvt_cln,
                               sizeof(sig_dbvt_cln), 0, jmp8, sizeof(jmp8),
                               "btDbvt::cleanup_midjmp"))
          n++;
      }
    }
  }
  return n;
}

/* =========================================================================
** Opt 21: Physics In-Place Collision Mask/Group Update (phys-mask-inplace,
**         R30B Opt 73A) — eliminates RemoveFromWorld + AddToWorld O(N) pair
**         teardown & btDbvt remove/reinsert churn on mask/group toggles.
** ========================================================================= */

SJ_SRV_API int sj_srv_phys_mask_pair_matches(int16_t g0, int16_t m0,
                                             int16_t g1, int16_t m1)
{
  return ((((uint16_t)g0 & (uint16_t)m1) != 0u) &&
          (((uint16_t)g1 & (uint16_t)m0) != 0u)) ? 1 : 0;
}

SJ_SRV_API int sj_srv_phys_mask_inplace_plan(int16_t old_grp, int16_t old_msk,
                                             int16_t new_grp, int16_t new_msk,
                                             int *out_bits_cleared,
                                             int *out_bits_added)
{
  uint16_t og = (uint16_t)old_grp, om = (uint16_t)old_msk;
  uint16_t ng = (uint16_t)new_grp, nm = (uint16_t)new_msk;
  int cleared = (((og & (uint16_t)~ng) != 0u) || ((om & (uint16_t)~nm) != 0u)) ? 1 : 0;
  int added   = (((ng & (uint16_t)~og) != 0u) || ((nm & (uint16_t)~om) != 0u)) ? 1 : 0;
  if (out_bits_cleared) *out_bits_cleared = cleared;
  if (out_bits_added)   *out_bits_added = added;
  return (cleared || added) ? 1 : 0;
}

/* Stack-based SSE2 btDbvt::collideTV matching 0x3905d0..0x390839 (btDbvtNode:
   +0x00=min[4], +0x10=max[4], +0x28=childs[0]/data, +0x30=childs[1]). */
SJ_SRV_API int sj_srv_bt_dbvt_collide_tv_sse2(const uint8_t *root,
                                              const uint8_t *self_proxy,
                                              const uint8_t *self_leaf,
                                              const float q_min[4],
                                              const float q_max[4],
                                              int32_t prev_gid,
                                              int check_filter,
                                              void **out_other_proxies,
                                              int max_out)
{
  const uint8_t *stack[256];
  int sp = 0;
  int cnt = 0;
  uint16_t s_grp, s_msk;
  int32_t self_uid;
  __m128 qmin, qmax;

  if (!root || !self_proxy || !q_min || !q_max)
    return 0;

  s_grp = *(const uint16_t *)(self_proxy + 0x08);
  s_msk = *(const uint16_t *)(self_proxy + 0x0a);
  self_uid = *(const int32_t *)(self_proxy + 0x18);
  qmin = _mm_loadu_ps(q_min);
  qmax = _mm_loadu_ps(q_max);

  stack[sp++] = root;
  while (sp > 0) {
    const uint8_t *nd = stack[--sp];
    __m128 nmin = _mm_loadu_ps((const float *)(nd + 0x00));
    __m128 nmax = _mm_loadu_ps((const float *)(nd + 0x10));
    __m128 sep = _mm_or_ps(_mm_cmpnge_ps(qmax, nmin),
                           _mm_cmpnge_ps(nmax, qmin));
    if ((_mm_movemask_ps(sep) & 0x7) != 0)
      continue;

    if (*(const void *const *)(nd + 0x30) != NULL) {
      if (sp + 2 > 256)
        return -1;
      stack[sp++] = *(const uint8_t *const *)(nd + 0x28);
      stack[sp++] = *(const uint8_t *const *)(nd + 0x30);
    } else if (nd != self_leaf) {
      uint8_t *other = *(uint8_t *const *)(nd + 0x28);
      if (!other || other == self_proxy)
        continue;
      {
        int32_t other_uid = *(const int32_t *)(other + 0x18);
        if (other_uid > prev_gid && self_uid <= other_uid)
          continue;
      }
      if (check_filter) {
        uint16_t o_grp = *(const uint16_t *)(other + 0x08);
        uint16_t o_msk = *(const uint16_t *)(other + 0x0a);
        if ((s_grp & o_msk) == 0u || (o_grp & s_msk) == 0u)
          continue;
      }
      if (cnt >= max_out)
        return -1;
      out_other_proxies[cnt++] = other;
    }
  }
  return cnt;
}

typedef void *(*sj_srv_add_pair_fn)(void *pc, void *p0, void *p1);

static void sj_srv_bt_dbvt_collide_fallback(const uint8_t *root,
                                            uint8_t *self_proxy,
                                            const uint8_t *self_leaf,
                                            int16_t old_grp, int16_t old_msk,
                                            void *pc, sj_srv_add_pair_fn add_fn)
{
  const uint8_t *stack_buf[512];
  const uint8_t **stack = stack_buf;
  int sp = 0, cap = 512, heap = 0;
  __m128 qmin = _mm_loadu_ps((const float *)(self_leaf + 0x00));
  __m128 qmax = _mm_loadu_ps((const float *)(self_leaf + 0x10));

  stack[sp++] = root;
  while (sp > 0) {
    const uint8_t *nd = stack[--sp];
    __m128 nmin = _mm_loadu_ps((const float *)(nd + 0x00));
    __m128 nmax = _mm_loadu_ps((const float *)(nd + 0x10));
    __m128 sep = _mm_or_ps(_mm_cmpnge_ps(qmax, nmin),
                           _mm_cmpnge_ps(nmax, qmin));
    if ((_mm_movemask_ps(sep) & 0x7) != 0)
      continue;
    if (*(const void *const *)(nd + 0x30) != NULL) {
      if (sp + 2 > cap) {
        int ncap = cap * 2;
        const uint8_t **ns = heap
            ? (const uint8_t **)realloc(stack, (size_t)ncap * sizeof(void *))
            : (const uint8_t **)malloc((size_t)ncap * sizeof(void *));
        if (!ns)
          break;
        if (!heap)
          memcpy(ns, stack_buf, (size_t)sp * sizeof(void *));
        stack = ns;
        cap = ncap;
        heap = 1;
      }
      stack[sp++] = *(const uint8_t *const *)(nd + 0x28);
      stack[sp++] = *(const uint8_t *const *)(nd + 0x30);
    } else if (nd != self_leaf) {
      uint8_t *other = *(uint8_t *const *)(nd + 0x28);
      if (other && other != self_proxy) {
        int16_t o_grp = *(const int16_t *)(other + 0x08);
        int16_t o_msk = *(const int16_t *)(other + 0x0a);
        if (!sj_srv_phys_mask_pair_matches(old_grp, old_msk, o_grp, o_msk))
          (void)add_fn(pc, self_proxy, other);
      }
    }
  }
  if (heap)
    free(stack);
}

static int sj_srv_phys_update_proxy_inplace(uint8_t *comp, uint8_t *body,
                                            uint8_t *proxy, int stays_in_world)
{
  uint8_t *pw, *dw, *bp, *pc;
  void *disp;
  const uint8_t *leaf;
  int16_t old_grp, old_msk, new_grp, new_msk;
  int bits_cleared = 0, bits_added = 0;

  if (!stays_in_world || !g_srv_orig_bt_add || !g_srv_orig_bt_rm)
    return 0;
  if (*(void *const *)(comp + 0x90) != NULL)
    return 0; /* mConstraint present -> stock path */
  if ((*(const int32_t *)(body + 0xe8) & 1) != 0)
    return 0; /* CF_STATIC_OBJECT (+0xe8 on MSVC!) -> stock path */

  pw = *(uint8_t **)(comp + 0x40);
  if (!pw) return 0;
  dw = *(uint8_t **)(pw + 0x30);
  if (!dw) return 0;
  bp = *(uint8_t **)(dw + 0x60);
  if (!bp || *(void **)bp != (void *)(g_srv_base + g_srv_rvas->bullet.dbvt_bp_vtbl))
    return 0;
  pc = *(uint8_t **)(bp + 0xe0);
  if (!pc || *(void **)pc != (void *)(g_srv_base + g_srv_rvas->bullet.cache_vtable))
    return 0;
  if (*(void *const *)(pc + 0x28) != NULL)
    return 0; /* custom m_overlapFilterCallback -> stock path */
  disp = *(void **)(dw + 0x28);
  if (!disp) return 0;
  leaf = *(const uint8_t *const *)(proxy + 0x40);
  if (!leaf) return 0;

  old_grp = *(const int16_t *)(proxy + 0x08);
  old_msk = *(const int16_t *)(proxy + 0x0a);
  new_grp = *(const int16_t *)(comp + 0xb0);
  new_msk = (int16_t)((uint16_t)(*(const int16_t *)(comp + 0xac)) &
                      (uint16_t)(*(const int16_t *)(comp + 0xae)));

  *(int16_t *)(proxy + 0x08) = new_grp;
  *(int16_t *)(proxy + 0x0a) = new_msk;

  if (!sj_srv_phys_mask_inplace_plan(old_grp, old_msk, new_grp, new_msk,
                                     &bits_cleared, &bits_added))
    return 1;

  if (bits_cleared) {
    SjSrvBtHashedCache *cache = (SjSrvBtHashedCache *)pc;
    if (cache->m_size > 0) {
      SjSrvBtAdj *adj = sj_srv_bt_get_sidecar(pc, 1);
      if (!adj) {
        *(int16_t *)(proxy + 0x08) = old_grp;
        *(int16_t *)(proxy + 0x0a) = old_msk;
        return 0;
      }
      if (!adj->valid || adj->tracked_size != cache->m_size) {
        if (!sj_srv_bt_rebuild_sidecar(adj, cache)) {
          *(int16_t *)(proxy + 0x08) = old_grp;
          *(int16_t *)(proxy + 0x0a) = old_msk;
          return 0;
        }
      }
      {
        int32_t uid = sj_srv_bt_proxy_uid(proxy);
        int32_t node = sj_srv_adj_head(adj, uid);
        void *rem_stack[256];
        void **rem_list = rem_stack;
        size_t rem_cnt = 0u, rem_cap = 256u, ri;
        int rem_heap = 0;

        while (node != -1) {
          int32_t next = adj->links[node].next;
          int32_t idx = node >> 1;
          if (idx < 0 || idx >= cache->m_size) {
            adj->valid = 0;
            if (rem_heap) free(rem_list);
            *(int16_t *)(proxy + 0x08) = old_grp;
            *(int16_t *)(proxy + 0x0a) = old_msk;
            return 0;
          }
          {
            void *p0 = cache->m_data[idx].p0;
            void *p1 = cache->m_data[idx].p1;
            uint8_t *other = (uint8_t *)((p0 == proxy) ? p1 : p0);
            if (other) {
              int16_t o_grp = *(const int16_t *)(other + 0x08);
              int16_t o_msk = *(const int16_t *)(other + 0x0a);
              if (!sj_srv_phys_mask_pair_matches(new_grp, new_msk, o_grp, o_msk)) {
                if (rem_cnt == rem_cap) {
                  size_t ncap = rem_cap * 2u;
                  void **nl = rem_heap
                      ? (void **)realloc(rem_list, ncap * sizeof(void *))
                      : (void **)malloc(ncap * sizeof(void *));
                  if (!nl) {
                    if (rem_heap) free(rem_list);
                    *(int16_t *)(proxy + 0x08) = old_grp;
                    *(int16_t *)(proxy + 0x0a) = old_msk;
                    return 0;
                  }
                  if (!rem_heap)
                    memcpy(nl, rem_stack, rem_cnt * sizeof(void *));
                  rem_list = nl;
                  rem_cap = ncap;
                  rem_heap = 1;
                }
                rem_list[rem_cnt++] = other;
              }
            }
          }
          node = next;
        }
        if (rem_cnt > 0u) {
          int32_t *g_overlap = (int32_t *)(g_srv_base + g_srv_rvas->bullet.g_overlapping);
          for (ri = 0u; ri < rem_cnt; ri++) {
            int32_t prev_sz = cache->m_size;
            (void)sj_srv_bt_rm_hook(pc, proxy, rem_list[ri], disp);
            if (cache->m_size < prev_sz)
              *g_overlap -= 1;
          }
        }
        if (rem_heap)
          free(rem_list);
      }
    }
  }

  if (bits_added) {
    int32_t stage = *(const int32_t *)(proxy + 0x58);
    int defer = (bp[0x11d] != 0u) ? 1 : 0;
    if (!defer || stage >= 2) {
      const uint8_t *roots[2];
      void *cand[512];
      int t_start = defer ? 1 : 0;
      int t;
      /* MSVC vtable slot 1 (+0x08) = btHashedOverlappingPairCache::addOverlappingPair */
      sj_srv_add_pair_fn add_fn =
          (sj_srv_add_pair_fn)(*(void *const *const *)pc)[0x08 / sizeof(void *)];
      roots[0] = *(const uint8_t *const *)(bp + 0x08);
      roots[1] = *(const uint8_t *const *)(bp + 0x68);
      for (t = t_start; t < 2; t++) {
        int r, k;
        if (!roots[t]) continue;
        r = sj_srv_bt_dbvt_collide_tv_sse2(
            roots[t], proxy, leaf,
            (const float *)(leaf + 0x00), (const float *)(leaf + 0x10),
            INT32_MAX, 1, cand, 512);
        if (r >= 0) {
          for (k = 0; k < r; k++) {
            uint8_t *other = (uint8_t *)cand[k];
            int16_t o_grp = *(const int16_t *)(other + 0x08);
            int16_t o_msk = *(const int16_t *)(other + 0x0a);
            if (!sj_srv_phys_mask_pair_matches(old_grp, old_msk, o_grp, o_msk))
              (void)add_fn(pc, proxy, other);
          }
        } else {
          sj_srv_bt_dbvt_collide_fallback(roots[t], proxy, leaf,
                                          old_grp, old_msk, pc, add_fn);
        }
      }
    }
  }
  return 1;
}

static inline void sj_srv_phys_apply_filter_change(uint8_t *comp)
{
  typedef void (*phys_world_fn)(void *comp);
  uint8_t *body = *(uint8_t **)(comp + 0x78);
  uint8_t *proxy;
  uint8_t *ent;
  int stays;

  if (!body) return;
  proxy = *(uint8_t **)(body + 0xc8);
  if (!proxy) return;
  ent = *(uint8_t **)(comp + 0x18);
  /* Exact MSVC stays_in_world check verified @ 0x099f09..0x099f35:
     (comp+0xa6 != 0 || ent[0x1c4] == 0 || comp[0xa5] != 0) && ent->parent (+0xa0) == NULL */
  stays = (ent &&
           (*(const uint16_t *)(comp + 0xa6) != 0u ||
            ent[0x1c4] == 0u ||
            comp[0xa5] != 0u) &&
           *(void *const *)(ent + 0xa0) == NULL) ? 1 : 0;

  if (sj_srv_phys_update_proxy_inplace(comp, body, proxy, stays))
    return;

  ((phys_world_fn)(g_srv_base + g_srv_rvas->bullet.phys_rem_from_world))(comp);
  if (stays)
    ((phys_world_fn)(g_srv_base + g_srv_rvas->bullet.phys_add_to_world))(comp);
}

static void sj_srv_phys_cpp_set_cmask_hook(void *comp_ptr, uint16_t mask)
{
  uint8_t *comp = (uint8_t *)comp_ptr;
  if (*(const uint16_t *)(comp + 0xac) == mask)
    return;
  *(uint16_t *)(comp + 0xb4) |= 4u;
  *(uint16_t *)(comp + 0xac) = mask;
  sj_srv_phys_apply_filter_change(comp);
}

static void sj_srv_phys_cpp_set_collides_hook(void *comp_ptr, uint16_t mask)
{
  uint8_t *comp = (uint8_t *)comp_ptr;
  if (*(const uint16_t *)(comp + 0xae) == mask)
    return;
  *(uint16_t *)(comp + 0xae) = mask;
  sj_srv_phys_apply_filter_change(comp);
}

static void sj_srv_phys_cpp_set_cgroup_hook(void *comp_ptr, uint16_t grp)
{
  uint8_t *comp = (uint8_t *)comp_ptr;
  if (*(const uint16_t *)(comp + 0xb0) == grp)
    return;
  *(uint16_t *)(comp + 0xb4) |= 8u;
  *(uint16_t *)(comp + 0xb0) = grp;
  sj_srv_phys_apply_filter_change(comp);
}

static int sj_srv_install_opt21_phys_mask_inplace(void)
{
  static const uint8_t sig_cm_srv[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9, 0x66,0x39,0x91,0xac,0x00,0x00,0x00
  };
  static const uint8_t sig_cm_cli[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x20, 0x0f,0xb7,0xfa, 0x48,0x8b,0xd9
  };
  static const uint8_t sig_co[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9, 0x66,0x39,0x91,0xae,0x00,0x00,0x00
  };
  static const uint8_t sig_cg_srv[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9, 0x66,0x39,0x91,0xb0,0x00,0x00,0x00
  };
  static const uint8_t sig_cg_cli[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x20, 0x0f,0xb7,0xfa, 0x48,0x8b,0xd9
  };
  static const uint8_t sig_add[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0x51,0x78, 0x48,0x8b,0xd9, 0x48,0x85,0xd2
  };
  static const uint8_t sig_rem[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0x41,0x78, 0x48,0x8b,0xd9, 0x48,0x85,0xc0
  };
  const uint8_t *sig_cm = g_srv_rvas->is_client ? sig_cm_cli : sig_cm_srv;
  const uint8_t *sig_cg = g_srv_rvas->is_client ? sig_cg_cli : sig_cg_srv;
  size_t len_cm = g_srv_rvas->is_client ? 10u : 9u;
  size_t len_cg = g_srv_rvas->is_client ? 10u : 9u;
  uintptr_t o1 = 0, o2 = 0, o3 = 0;
  int n = 0;

  if (!sj_srv_verify_bytes(g_srv_rvas->bullet.phys_add_to_world, sig_add, sizeof(sig_add), "cPhys::AddToWorld") ||
      !sj_srv_verify_bytes(g_srv_rvas->bullet.phys_rem_from_world, sig_rem, sizeof(sig_rem), "cPhys::RemoveFromWorld"))
    return 0;

  if (sj_srv_install_detour(g_srv_rvas->bullet.phys_set_cmask_cpp, sig_cm, 16, len_cm,
                            (uintptr_t)sj_srv_phys_cpp_set_cmask_hook, &o1,
                            "cPhys::SetCollisionMask"))
    n++;
  if (sj_srv_install_detour(g_srv_rvas->bullet.phys_set_collides_cpp, sig_co, sizeof(sig_co), 9,
                            (uintptr_t)sj_srv_phys_cpp_set_collides_hook, &o2,
                            "cPhys::SetCollidesMask"))
    n++;
  if (sj_srv_install_detour(g_srv_rvas->bullet.phys_set_cgroup_cpp, sig_cg, 16, len_cg,
                            (uintptr_t)sj_srv_phys_cpp_set_cgroup_hook, &o3,
                            "cPhys::SetCollisionGroup"))
    n++;
  return n;
}

/* =========================================================================
** Opt 22: Bullet SynchronizeMotionStates Fast (bt-sync-motion-fast,
**         R29B Opt 72A-4) — stationary-body skip + inline translation-only
**         4x4 affine local/world/inverse matrix update for root rigid bodies.
** ========================================================================= */

SJ_SRV_API int sj_srv_bt_sync_motion_can_skip_pos(float px, float py, float pz,
                                                  const float tr_lpos[3],
                                                  const float tr_wpos[3],
                                                  uint16_t dirty_flags,
                                                  const void *parent,
                                                  const void *plat_beg,
                                                  const void *plat_end)
{
  uint32_t ux, uy, uz, lx, ly, lz, wx, wy, wz;
  if (!tr_lpos || !tr_wpos || dirty_flags != 0u || parent != NULL || plat_beg != plat_end)
    return 0;
  memcpy(&ux, &px, 4); memcpy(&uy, &py, 4); memcpy(&uz, &pz, 4);
  memcpy(&lx, &tr_lpos[0], 4); memcpy(&ly, &tr_lpos[1], 4); memcpy(&lz, &tr_lpos[2], 4);
  memcpy(&wx, &tr_wpos[0], 4); memcpy(&wy, &tr_wpos[1], 4); memcpy(&wz, &tr_wpos[2], 4);
  return (ux == lx && uy == ly && uz == lz &&
          ux == wx && uy == wy && uz == wz) ? 1 : 0;
}

SJ_SRV_API int sj_srv_bt_transform_translate_only(uint8_t *tr, const float pos[3],
                                                  float out_old_wpos[3])
{
  float px, py, pz;
  float *lmat, *imat, *wmat, *iwmat;
  uint16_t flags;
  float ix, iy, iz;

  if (!tr || !pos || !out_old_wpos)
    return 0;
  px = pos[0]; py = pos[1]; pz = pos[2];
  if (!isfinite(px) || !isfinite(py) || !isfinite(pz))
    return 0;

  lmat  = (float *)(tr + 0x90);
  imat  = (float *)(tr + 0xd0);
  wmat  = (float *)(tr + 0x110);
  iwmat = (float *)(tr + 0x150);

  if (lmat[12] != 0.0f || lmat[13] != 0.0f || lmat[14] != 0.0f || lmat[15] != 1.0f ||
      imat[12] != 0.0f || imat[13] != 0.0f || imat[14] != 0.0f || imat[15] != 1.0f)
    return 0;

  /* Exact match to cTransformComponent::SetPosition_inner (0x0896b0..0x089722). */
  flags = *(const uint16_t *)(tr + 0x1ba);
  if (px != *(const float *)(tr + 0x38)) flags |= 0x02u;
  if (py != *(const float *)(tr + 0x3c)) flags |= 0x04u;
  if (pz != *(const float *)(tr + 0x40)) flags |= 0x08u;
  if ((flags & 0x0eu) != 0u) flags |= 0x01u;
  *(uint16_t *)(tr + 0x1ba) = flags;

  out_old_wpos[0] = *(const float *)(tr + 0x50);
  out_old_wpos[1] = *(const float *)(tr + 0x54);
  out_old_wpos[2] = *(const float *)(tr + 0x58);

  *(float *)(tr + 0x38) = px;
  *(float *)(tr + 0x3c) = py;
  *(float *)(tr + 0x40) = pz;
  *(float *)(tr + 0x50) = px;
  *(float *)(tr + 0x54) = py;
  *(float *)(tr + 0x58) = pz;

  /* Row-major M_local (+0x90): translation stored at [3, 7, 11] (verified @ 0x088eda). */
  lmat[3]  = px;
  lmat[7]  = py;
  lmat[11] = pz;
  memcpy(wmat, lmat, 64u);

  /* M_inv_local (+0xd0): -A^-1 * pos stored at [3, 7, 11], copied to M_inv_world (+0x150). */
  ix = -(imat[0] * px + imat[1] * py + imat[2]  * pz);
  iy = -(imat[4] * px + imat[5] * py + imat[6]  * pz);
  iz = -(imat[8] * px + imat[9] * py + imat[10] * pz);
  imat[3]  = ix;
  imat[7]  = iy;
  imat[11] = iz;
  memcpy(iwmat, imat, 64u);
  return 1;
}

static inline void sj_srv_bt_sync_setpos_fast(uint8_t *tr, uint8_t *ent,
                                              const float pos[3],
                                              void (*set_pos)(void *, const float[3]))
{
  typedef void (*tr_listener_fn)(void *listener, const float *mat);
  typedef void (*em_upd_pos_fn)(void *em, void *ent, const float *old_pos, const float *new_pos);

  if (ent &&
      *(void *const *)(ent + 0xa0) == NULL && /* no parent */
      (*(void *const *)(ent + 0x88) == *(void *const *)(ent + 0x90) ||
       sj_srv_ent_children_all_classified(ent)) && /* Opt 25: classified-child passthrough */
      *(void *const *)(ent + 0xb0) == *(void *const *)(ent + 0xb8) && /* no platform children */
      *(void *const *)(ent + 0xd8) == *(void *const *)(ent + 0xe0) && /* no followers */
      *(void *const *)(ent + 0x1f0) == (void *)(tr + 0x20)) { /* standard pos provider */
    uint8_t *sim = *(uint8_t **)(ent + 0xf0);
    uint8_t *em = sim ? *(uint8_t **)(sim + 0x78) : NULL;
    float old_wpos[3];
    if (em && sj_srv_bt_transform_translate_only(tr, pos, old_wpos)) {
      void *listener = *(void **)(ent + 0x118);
      /* Exact match to 0x0ffcd0 (UpdateCachedPos) + 0x10c400 (MarkSleepDirty). */
      *(float *)(ent + 0x200) = pos[0];
      *(float *)(ent + 0x204) = pos[1];
      *(float *)(ent + 0x208) = pos[2];
      sj_srv_fe_on_pos_change(old_wpos[0], old_wpos[2], pos[0], pos[2],
                              g_srv_fe_last_cell_sz);
      em[0x269] = 1u;
      if (listener)
        ((tr_listener_fn)(g_srv_base + g_srv_rvas->bullet.tr_set_listener))(listener, (const float *)(tr + 0x90));
      ((em_upd_pos_fn)(g_srv_base + g_srv_rvas->spatial.em_upd_ent_pos))(em, ent, old_wpos, (const float *)(tr + 0x50));
      return;
    }
  }
  set_pos(tr, pos);
}

static void sj_srv_bt_sync_motion_states_hook(void *world)
{
  typedef void (*sync_single_fn)(void *world, void *body);
  typedef void (*tr_setpos_fn)(void *tr, const float pos[3]);
  uint8_t *w = (uint8_t *)world;
  void *motion_vtbl = (void *)(g_srv_base + g_srv_rvas->bullet.phys_motion_vtbl);
  uint8_t threaded = *(const uint8_t *)(g_srv_base + g_srv_rvas->bullet.phys_threaded_flag);
  sync_single_fn sync_single = (sync_single_fn)(g_srv_base + g_srv_rvas->bullet.sync_single_motion);
  tr_setpos_fn set_pos = (tr_setpos_fn)(g_srv_base + g_srv_rvas->bullet.tr_setpos_inner);
  float local_time = *(const float *)(w + 0x170);
  int lat_comp = (w[0x1a4] != 0u);
  float fts = *(const float *)(w + 0x174);
  int use_base_dt = (lat_comp && fts != 0.0f);
  float base_dt = use_base_dt ? (local_time - fts) : local_time;

  if (w[0x17a] != 0u) {
    int n = *(const int32_t *)(w + 0x0c);
    int i;
    for (i = 0; i < n; i++) {
      uint8_t **arr = *(uint8_t ***)(w + 0x18);
      uint8_t *body = arr[i];
      uint8_t *ms;
      if (i + 2 < n)
        __builtin_prefetch(arr[i + 2], 0, 1);
      if ((body[0x108] & 0x02u) == 0u) continue;
      ms = *(uint8_t **)(body + 0x218);
      if (!ms || (body[0xe8] & 0x03u) != 0u) continue;
      if (!threaded && *(void **)ms == motion_vtbl) {
        uint8_t *tr = *(uint8_t **)(ms + 0x08);
        if (tr) {
          float dt = use_base_dt ? base_dt : (local_time * *(const float *)(body + 0x118));
          float pos[3];
          uint8_t *ent = *(uint8_t **)(tr + 0x18);
          /* Win64 MSVC btRigidBody: interpOrigin=+0x80, interpLinVel=+0x90 (verified @ 0x37618b). */
          pos[0] = *(const float *)(body + 0x80) + dt * *(const float *)(body + 0x90);
          pos[1] = *(const float *)(body + 0x84) + dt * *(const float *)(body + 0x94);
          pos[2] = *(const float *)(body + 0x88) + dt * *(const float *)(body + 0x98);
          if (ent && sj_srv_bt_sync_motion_can_skip_pos(
                  pos[0], pos[1], pos[2],
                  (const float *)(tr + 0x38), (const float *)(tr + 0x50),
                  *(const uint16_t *)(tr + 0x1ba),
                  *(void *const *)(ent + 0xa0),
                  *(void *const *)(ent + 0xb0),
                  *(void *const *)(ent + 0xb8)))
            continue;
          sj_srv_bt_sync_setpos_fast(tr, ent, pos, set_pos);
        }
      } else {
        sync_single(world, body);
      }
      n = *(const int32_t *)(w + 0x0c);
    }
  } else {
    int n = *(const int32_t *)(w + 0x144);
    int i;
    for (i = 0; i < n; i++) {
      uint8_t **arr = *(uint8_t ***)(w + 0x150);
      uint8_t *body = arr[i];
      int32_t act = *(const int32_t *)(body + 0xf4);
      uint8_t *ms;
      if (i + 2 < n)
        __builtin_prefetch(arr[i + 2], 0, 1);
      if (act == 2 || act == 5) continue;
      ms = *(uint8_t **)(body + 0x218);
      if (!ms || (body[0xe8] & 0x03u) != 0u) continue;
      if (!threaded && *(void **)ms == motion_vtbl) {
        uint8_t *tr = *(uint8_t **)(ms + 0x08);
        if (tr) {
          float dt = use_base_dt ? base_dt : (local_time * *(const float *)(body + 0x118));
          float pos[3];
          uint8_t *ent = *(uint8_t **)(tr + 0x18);
          pos[0] = *(const float *)(body + 0x80) + dt * *(const float *)(body + 0x90);
          pos[1] = *(const float *)(body + 0x84) + dt * *(const float *)(body + 0x94);
          pos[2] = *(const float *)(body + 0x88) + dt * *(const float *)(body + 0x98);
          if (ent && sj_srv_bt_sync_motion_can_skip_pos(
                  pos[0], pos[1], pos[2],
                  (const float *)(tr + 0x38), (const float *)(tr + 0x50),
                  *(const uint16_t *)(tr + 0x1ba),
                  *(void *const *)(ent + 0xa0),
                  *(void *const *)(ent + 0xb0),
                  *(void *const *)(ent + 0xb8)))
            continue;
          sj_srv_bt_sync_setpos_fast(tr, ent, pos, set_pos);
        }
      } else {
        sync_single(world, body);
      }
      n = *(const int32_t *)(w + 0x144);
    }
  }
}

static int sj_srv_install_opt22_bt_sync_motion(void)
{
  static const uint8_t sig_sms[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x74,0x24,0x10,
    0x57, 0x48,0x83,0xec,0x20, 0x33
  };
  static const uint8_t sig_ssm[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x70, 0x48,0x83,0xba,0x18,0x02,0x00,0x00,0x00, 0x48,0x8b
  };
  static const uint8_t sig_pos[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x30,
    0xf3,0x0f,0x10,0x41,0x38, 0x33
  };
  static const uint8_t sig_lst[12] = {
    0x8b,0x02, 0x89,0x41,0x0c, 0x8b,0x42,0x04, 0x89,0x41,0x10, 0x8b
  };
  uintptr_t orig = 0;

  if (!sj_srv_verify_vtable_slot(g_srv_rvas->bullet.ddw_vtable, 7, g_srv_rvas->bullet.sync_motion_states, "btDDW::syncMotionStates_vt") ||
      !sj_srv_verify_bytes(g_srv_rvas->bullet.sync_single_motion, sig_ssm, sizeof(sig_ssm), "btDDW::syncSingleMotion") ||
      !sj_srv_verify_bytes(g_srv_rvas->bullet.tr_setpos_inner, sig_pos, sizeof(sig_pos), "cTransform::SetPos_inner") ||
      !sj_srv_verify_bytes(g_srv_rvas->bullet.tr_set_listener, sig_lst, sizeof(sig_lst), "cTransform::SetListener"))
    return 0;

  return sj_srv_install_detour(g_srv_rvas->bullet.sync_motion_states, sig_sms, sizeof(sig_sms), 15,
                               (uintptr_t)sj_srv_bt_sync_motion_states_hook, &orig,
                               "btDDW::synchronizeMotionStates");
}

/* =========================================================================
** Opt 23: ReplicaManager3::SetVisibilityMask Fast (rm3-vismask-fast,
**         R29B Opt 72B-2) — ctzll bit iteration + empty OrderedList elision.
** ========================================================================= */

SJ_SRV_API int sj_srv_rm3_vismask_plan(uint64_t new_mask, uint64_t changed_bits,
                                       const uint32_t slot_sizes[64],
                                       int *out_removes, int *out_inserts,
                                       int *out_skipped_empty)
{
  uint64_t rem = changed_bits;
  int removes = 0, inserts = 0, skipped = 0;
  while (rem != 0ULL) {
    int b = __builtin_ctzll(rem);
    uint64_t bit = 1ULL << b;
    rem &= rem - 1ULL;
    if ((new_mask & bit) != 0ULL) {
      if (slot_sizes && slot_sizes[b] == 0u)
        skipped++;
      else
        removes++;
    } else {
      inserts++;
    }
  }
  if (out_removes)       *out_removes = removes;
  if (out_inserts)       *out_inserts = inserts;
  if (out_skipped_empty) *out_skipped_empty = skipped;
  return removes + inserts;
}

typedef void (*srv_rm3_set_vismask_fn)(void *rm_ptr, void *replica,
                                       uint64_t new_mask, uint64_t changed_bits);
typedef void (*srv_rm3_remove_all_maps_fn)(void *rm_ptr, void *replica);
static srv_rm3_set_vismask_fn     g_srv_orig_rm3_set_vismask = NULL;
static srv_rm3_remove_all_maps_fn g_srv_orig_rm3_remove_all_maps = NULL;

static void sj_srv_rm3_set_vismask_hook(void *rm_ptr, void *replica,
                                        uint64_t new_mask, uint64_t changed_bits)
{
  typedef uint8_t (*vis_rem_fn)(void *list, void **rep_ptr);
  typedef void (*vis_ins_fn)(void *list, void **rep_ptr, void **rep_ptr2);
  uint8_t *rm = (uint8_t *)rm_ptr;
  uint8_t *rep = (uint8_t *)replica;
  vis_rem_fn rem_fn;
  vis_ins_fn ins_fn;
  uint64_t rem;
  void *rep_local;

  /* Unified Client Opt 2 / Server Opt 23 dispatch:
     On pure client (when ClientVis is enabled), short-circuit dead OrderedList
     writes unless draining stale host entries after a host -> client transition. */
  if (g_srv_rvas->is_client) {
    if (g_srv_client_vis_opt_enabled && sj_srv_is_pure_client()) {
      if (g_srv_opt2_host_dirty) {
        if (sj_srv_opt2_rm_has_any_entries(rm_ptr)) {
          g_srv_orig_rm3_set_vismask(rm_ptr, replica, new_mask, changed_bits);
          return;
        }
        g_srv_opt2_host_dirty = 0;
      }
      *(uint64_t *)(rep + 0x190) = new_mask;
      return;
    }
    g_srv_opt2_host_dirty = 1;
    if (!g_srv_rm3_vismask_opt_enabled) {
      g_srv_orig_rm3_set_vismask(rm_ptr, replica, new_mask, changed_bits);
      return;
    }
  }

  rem_fn = (vis_rem_fn)(g_srv_base + g_srv_rvas->rm3.vis_remove);
  ins_fn = (vis_ins_fn)(g_srv_base + g_srv_rvas->rm3.vis_insert);
  rem = changed_bits;
  rep_local = replica;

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

static void sj_srv_rm3_remove_all_maps_hook(void *rm_ptr, void *replica)
{
  if (g_srv_client_vis_opt_enabled && sj_srv_is_pure_client()) {
    if (g_srv_opt2_host_dirty) {
      if (sj_srv_opt2_rm_has_any_entries(rm_ptr)) {
        g_srv_orig_rm3_remove_all_maps(rm_ptr, replica);
        return;
      }
      g_srv_opt2_host_dirty = 0;
    }
    return;
  }
  g_srv_opt2_host_dirty = 1;
  g_srv_orig_rm3_remove_all_maps(rm_ptr, replica);
}

static int sj_srv_install_opt23_rm3_vismask(int want_rm3_vismask,
                                            int want_client_vis,
                                            int *out_vismask,
                                            int *out_clivis)
{
  static const uint8_t sig_vm[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x6c,0x24,0x18,
    0x48,0x89,0x74,0x24,0x20, 0x57
  };
  static const uint8_t sig_rm_maps[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x54,0x24,0x10,
    0x57, 0x48,0x83,0xec,0x20, 0x48
  };
  static const uint8_t sig_rem[12] = {
    0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x74,0x24,0x10, 0x48,0x89
  };
  static const uint8_t sig_ins[12] = {
    0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x6c,0x24,0x10, 0x48,0x89
  };
  uintptr_t orig_vm = 0, orig_rm = 0;
  int vis_ready = 0, clivis_ready = 0;
  int vm_ok = 0, rm_ok = 0;

  if (want_rm3_vismask &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.vis_remove, sig_rem, sizeof(sig_rem), "RM3::VisRemove") &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.vis_insert, sig_ins, sizeof(sig_ins), "RM3::VisInsert")) {
    vis_ready = 1;
  }
  if (want_client_vis && g_srv_rvas->is_client && g_srv_rvas->rm3.remove_all_maps &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.remove_all_maps, sig_rm_maps, sizeof(sig_rm_maps),
                          "RemoveReplicaFromAllMaps")) {
    clivis_ready = 1;
  }

  if (vis_ready || clivis_ready) {
    if (sj_srv_install_detour(g_srv_rvas->rm3.set_vismask, sig_vm, sizeof(sig_vm), 15,
                              (uintptr_t)sj_srv_rm3_set_vismask_hook, &orig_vm,
                              "RM3::SetVisibilityMask")) {
      g_srv_orig_rm3_set_vismask = (srv_rm3_set_vismask_fn)orig_vm;
      vm_ok = 1;
    }
  }
  if (vm_ok && clivis_ready) {
    if (sj_srv_install_detour(g_srv_rvas->rm3.remove_all_maps, sig_rm_maps, sizeof(sig_rm_maps), 10,
                              (uintptr_t)sj_srv_rm3_remove_all_maps_hook, &orig_rm,
                              "RemoveReplicaFromAllMaps")) {
      g_srv_orig_rm3_remove_all_maps = (srv_rm3_remove_all_maps_fn)orig_rm;
      rm_ok = 1;
    }
  }

  g_srv_rm3_vismask_opt_enabled = (vm_ok && vis_ready) ? 1 : 0;
  g_srv_client_vis_opt_enabled  = (vm_ok && rm_ok) ? 1 : 0;
  if (out_vismask) *out_vismask = g_srv_rm3_vismask_opt_enabled;
  if (out_clivis)  *out_clivis  = g_srv_client_vis_opt_enabled;
  return (g_srv_rm3_vismask_opt_enabled || g_srv_client_vis_opt_enabled);
}

