/* Opt 42D: Deterministic Parallel Island Solver (0x3829b0). */
static inline int sj_bt_manifold_island_id(const void *m)
{
  const uint8_t *b0 = *(const uint8_t *const *)((const uint8_t *)m + 0x308);
  int id = *(const int *)(b0 + 0xe4);
  if (id >= 0) return id;
  {
    const uint8_t *b1 = *(const uint8_t *const *)((const uint8_t *)m + 0x310);
    return *(const int *)(b1 + 0xe4);
  }
}

static int sj_bt_manifold_id_cmp(const void *pa, const void *pb)
{
  int ia = sj_bt_manifold_island_id(*(const void *const *)pa);
  int ib = sj_bt_manifold_island_id(*(const void *const *)pb);
  return (ia < ib) ? -1 : ((ia > ib) ? 1 : 0);
}

typedef struct SjBtIslandJob {
  void **bodies_flat;
  void **manifolds;
  const SjBtIslandDesc *descs;
  const int *par_indices;
  const int *worker_of_par;
  int n_par;
  const void *solver_info;
  void *debug_drawer;
  void *dispatcher;
} SjBtIslandJob;

static void sj_bt_island_worker_fn(int tid, int nthreads, void *ctx)
{
  typedef float (*solve_group_fn)(void *solver, void **bodies, int numBodies,
                                  void **manifolds, int numManifolds,
                                  void **constraints, int numConstraints,
                                  const void *solverInfo, void *debugDrawer,
                                  void *dispatcher);
  typedef void (*solver_ctor_fn)(void *solver);
  const SjBtIslandJob *job = (const SjBtIslandJob *)ctx;
  void *solver = g_bt_worker_solvers[tid];
  solve_group_fn solve_group =
      (solve_group_fn)(g_opt_pie + DST_OFF_BT_SOLVER_SOLVE_GROUP);
  int p;
  (void)nthreads;

  if (!solver) {
    if (posix_memalign(&solver, 16, 0x140u) != 0 || !solver)
      return;
    memset(solver, 0, 0x140u);
    ((solver_ctor_fn)(g_opt_pie + DST_OFF_BT_SOLVER_CTOR))(solver);
    g_bt_worker_solvers[tid] = solver;
  }

  for (p = 0; p < job->n_par; p++) {
    const SjBtIslandDesc *d;
    void **bptr, **mptr;
    if (job->worker_of_par[p] != tid)
      continue;
    d = &job->descs[job->par_indices[p]];
    bptr = (d->body_cnt > 0) ? (job->bodies_flat + d->body_off) : NULL;
    mptr = (d->man_cnt > 0)  ? (job->manifolds + d->man_off) : NULL;
    solve_group(solver, bptr, d->body_cnt, mptr, d->man_cnt,
                NULL, 0, job->solver_info, job->debug_drawer, job->dispatcher);
  }
}

SJ_OPT_API int sj_bt_should_parallel_islands(int n_par, int total_par_mans)
{
  return (n_par >= 2 && total_par_mans >= 24) ? 1 : 0;
}

/* Opt 55D: Giant-island graph-colored parallel Bullet constraint solver. */
SJ_OPT_API int sj_bt_should_parallel_giant_island(int man_cnt, int has_kinematic,
                                                  int num_threads)
{
  return (!has_kinematic && man_cnt >= 96 && num_threads >= 2) ? 1 : 0;
}

/* Opt 59C-3: Only engage giant-island colored barrier solver when a single
   island truly dominates >50% of all parallel manifolds (>= 512 manifolds).
   Otherwise, 4-thread LPT solves ALL islands (including setup + finish!) in
   parallel with zero barrier overhead! */
SJ_OPT_API int sj_bt_should_parallel_giant_island_v2(int man_cnt,
                                                     int has_kinematic,
                                                     int num_threads,
                                                     int total_par_mans)
{
  if (has_kinematic || num_threads < 2)
    return 0;
  if (man_cnt < 512)
    return 0;
  return (man_cnt * 2 > total_par_mans) ? 1 : 0;
}

/* Opt 59C-2: O(M + R) stable counting sort of manifolds by islandId ascending
   (eliminates 200-460us/frame qsort comparator + pointer-chase overhead).
   Returns 1 on success, 0 if range exceeds counts_cap (caller falls back to qsort). */
SJ_OPT_API int sj_bt_counting_sort_manifolds(void **mans, int n,
                                             const int32_t *ids,
                                             void **tmp, uint32_t *counts,
                                             size_t counts_cap)
{
  int32_t mn, mx;
  size_t range, r;
  uint32_t sum;
  int i;

  if (!mans || !ids || !tmp || !counts || n <= 1)
    return 1;

  mn = ids[0];
  mx = ids[0];
  for (i = 1; i < n; i++) {
    int32_t v = ids[i];
    if (v < mn) mn = v;
    if (v > mx) mx = v;
  }
  if (mn == mx)
    return 1;
  if (mx < mn)
    return 0;
  range = (size_t)((int64_t)mx - (int64_t)mn + 1);
  if (range > counts_cap)
    return 0;

  memset(counts, 0, range * sizeof(uint32_t));
  for (i = 0; i < n; i++)
    counts[(size_t)((int64_t)ids[i] - (int64_t)mn)]++;

  sum = 0;
  for (r = 0; r < range; r++) {
    uint32_t c = counts[r];
    counts[r] = sum;
    sum += c;
  }

  for (i = 0; i < n; i++) {
    size_t b = (size_t)((int64_t)ids[i] - (int64_t)mn);
    tmp[counts[b]++] = mans[i];
  }
  memcpy(mans, tmp, (size_t)n * sizeof(void *));
  return 1;
}

SJ_OPT_API int sj_bt_color_constraints(int32_t n_bodies, const uint8_t *body_is_dyn,
                                       int32_t n_contacts, const int32_t *c_body_a,
                                       const int32_t *c_body_b,
                                       int32_t n_frics, const int32_t *f_contact_idx,
                                       int32_t *out_contact_order,
                                       int32_t *out_c_fric0,
                                       int32_t *out_c_fric1,
                                       int32_t *out_fric_overflow,
                                       SjBtColorPlan *out_plan)
{
  uint64_t stack_masks[512];
  uint8_t  stack_ccol[2048];
  uint64_t *used_masks = stack_masks;
  uint8_t  *c_color = stack_ccol;
  int heap_masks = 0, heap_ccol = 0;
  int32_t c_counts[SJ_BT_SOLVER_MAX_COLORS + 1u];
  int32_t c_cursor[SJ_BT_SOLVER_MAX_COLORS + 1u];
  int32_t n_colors = 0;
  int32_t fric_ovf_cnt = 0;
  int32_t i, c, off;

  if (!body_is_dyn || !c_body_a || !c_body_b || !out_contact_order || !out_plan ||
      n_bodies <= 0 || n_contacts <= 0 || n_frics < 0)
    return 0;
  if (n_frics > 0 && (!f_contact_idx || !out_c_fric0 || !out_c_fric1 || !out_fric_overflow))
    return 0;

  if ((size_t)n_bodies > 512u) {
    used_masks = (uint64_t *)calloc((size_t)n_bodies, sizeof(uint64_t));
    if (!used_masks)
      return 0;
    heap_masks = 1;
  } else {
    memset(used_masks, 0, (size_t)n_bodies * sizeof(uint64_t));
  }

  if ((size_t)n_contacts > 2048u) {
    c_color = (uint8_t *)malloc((size_t)n_contacts * sizeof(uint8_t));
    if (!c_color) {
      if (heap_masks) free(used_masks);
      return 0;
    }
    heap_ccol = 1;
  }

  memset(c_counts, 0, sizeof(c_counts));

  for (i = 0; i < n_contacts; i++) {
    int32_t idA = c_body_a[i];
    int32_t idB = c_body_b[i];
    uint64_t conflict = 0ULL;
    uint8_t dynA, dynB;
    int32_t col;

    if (idA < 0 || idA >= n_bodies || idB < 0 || idB >= n_bodies) {
      if (heap_masks) free(used_masks);
      if (heap_ccol) free(c_color);
      return 0;
    }
    dynA = body_is_dyn[idA];
    dynB = body_is_dyn[idB];
    if (dynA) conflict |= used_masks[idA];
    if (dynB) conflict |= used_masks[idB];

    if (~conflict != 0ULL) {
      col = (int32_t)__builtin_ctzll(~conflict);
      if (dynA) used_masks[idA] |= (1ULL << col);
      if (dynB) used_masks[idB] |= (1ULL << col);
      if (col + 1 > n_colors) n_colors = col + 1;
    } else {
      col = (int32_t)SJ_BT_SOLVER_MAX_COLORS; /* overflow */
    }
    c_color[i] = (uint8_t)col;
    c_counts[col]++;
  }

  if (out_c_fric0 && out_c_fric1) {
    for (i = 0; i < n_contacts; i++) {
      out_c_fric0[i] = -1;
      out_c_fric1[i] = -1;
    }
  }

  /* Bind each friction constraint (up to 2 directions per contact) directly to
     its parent contact so BOTH friction directions of contact ci run on the
     SAME thread — guaranteeing ZERO data races across threads! */
  for (i = 0; i < n_frics; i++) {
    int32_t ci = f_contact_idx[i];
    if (ci >= 0 && ci < n_contacts && c_color[ci] < SJ_BT_SOLVER_MAX_COLORS) {
      if (out_c_fric0[ci] < 0)
        out_c_fric0[ci] = i;
      else if (out_c_fric1[ci] < 0)
        out_c_fric1[ci] = i;
      else
        out_fric_overflow[fric_ovf_cnt++] = i;
    } else {
      out_fric_overflow[fric_ovf_cnt++] = i;
    }
  }

  memset(out_plan, 0, sizeof(*out_plan));
  out_plan->n_colors = n_colors;

  off = 0;
  for (c = 0; c < n_colors; c++) {
    out_plan->color_off[c] = off;
    c_cursor[c] = off;
    off += c_counts[c];
  }
  out_plan->color_off[n_colors] = off;
  out_plan->overflow_off = off;
  out_plan->overflow_cnt = c_counts[SJ_BT_SOLVER_MAX_COLORS];
  out_plan->fric_overflow_cnt = fric_ovf_cnt;
  c_cursor[SJ_BT_SOLVER_MAX_COLORS] = off;

  for (i = 0; i < n_contacts; i++) {
    uint8_t col = c_color[i];
    out_contact_order[c_cursor[col]++] = i;
  }

  if (heap_masks) free(used_masks);
  if (heap_ccol) free(c_color);
  return 1;
}

/* Opt 71C-2: 128-color giant-island constraint solver colorer using 128-bit
   per-body color masks (eliminating serial overflow on dense Snowball clusters!). */
typedef struct SjBtColorMask128 {
  uint64_t lo;
  uint64_t hi;
} SjBtColorMask128;

SJ_OPT_API int sj_bt_color_constraints_128_min_r30(int32_t n_bodies,
                                                   const uint8_t *body_is_dyn,
                                                   int32_t n_contacts,
                                                   const int32_t *c_body_a,
                                                   const int32_t *c_body_b,
                                                   int32_t n_frics,
                                                   const int32_t *f_contact_idx,
                                                   int32_t min_color_cnt,
                                                   int32_t *out_contact_order,
                                                   int32_t *out_c_fric0,
                                                   int32_t *out_c_fric1,
                                                   int32_t *out_fric_overflow,
                                                   SjBtColorPlan128 *out_plan)
{
  SjBtColorMask128 stack_masks[512];
  uint8_t          stack_ccol[2048];
  SjBtColorMask128 *used_masks = stack_masks;
  uint8_t          *c_color = stack_ccol;
  int heap_masks = 0, heap_ccol = 0;
  int32_t c_counts[SJ_BT_SOLVER_MAX_COLORS_128 + 1u];
  int32_t c_cursor[SJ_BT_SOLVER_MAX_COLORS_128 + 1u];
  int32_t n_colors = 0;
  int32_t fric_ovf_cnt = 0;
  int32_t i, c, off;

  if (!body_is_dyn || !c_body_a || !c_body_b || !out_contact_order || !out_plan ||
      n_bodies <= 0 || n_contacts <= 0 || n_frics < 0)
    return 0;
  if (n_frics > 0 && (!f_contact_idx || !out_c_fric0 || !out_c_fric1 || !out_fric_overflow))
    return 0;

  if ((size_t)n_bodies > 512u) {
    used_masks = (SjBtColorMask128 *)calloc((size_t)n_bodies, sizeof(SjBtColorMask128));
    if (!used_masks) return 0;
    heap_masks = 1;
  } else {
    memset(used_masks, 0, (size_t)n_bodies * sizeof(SjBtColorMask128));
  }

  if ((size_t)n_contacts > 2048u) {
    c_color = (uint8_t *)malloc((size_t)n_contacts * sizeof(uint8_t));
    if (!c_color) {
      if (heap_masks) free(used_masks);
      return 0;
    }
    heap_ccol = 1;
  }

  memset(c_counts, 0, sizeof(c_counts));
  for (i = 0; i < n_contacts; i++) {
    int32_t a = c_body_a[i];
    int32_t b = c_body_b[i];
    int da = (a >= 0 && a < n_bodies && body_is_dyn[a] != 0u);
    int db = (b >= 0 && b < n_bodies && body_is_dyn[b] != 0u);
    uint64_t ulo = 0ULL, uhi = 0ULL;
    uint64_t avail_lo, avail_hi;
    int32_t col;

    if (da) { ulo |= used_masks[a].lo; uhi |= used_masks[a].hi; }
    if (db) { ulo |= used_masks[b].lo; uhi |= used_masks[b].hi; }
    avail_lo = ~ulo;
    avail_hi = ~uhi;

    if (avail_lo != 0ULL) {
      col = (int32_t)__builtin_ctzll(avail_lo);
      {
        uint64_t bit = 1ULL << (unsigned)col;
        if (da) used_masks[a].lo |= bit;
        if (db) used_masks[b].lo |= bit;
      }
      if (col + 1 > n_colors) n_colors = col + 1;
    } else if (avail_hi != 0ULL) {
      int32_t hbit = (int32_t)__builtin_ctzll(avail_hi);
      col = 64 + hbit;
      {
        uint64_t bit = 1ULL << (unsigned)hbit;
        if (da) used_masks[a].hi |= bit;
        if (db) used_masks[b].hi |= bit;
      }
      if (col + 1 > n_colors) n_colors = col + 1;
    } else {
      col = (int32_t)SJ_BT_SOLVER_MAX_COLORS_128; /* overflow */
    }
    c_color[i] = (uint8_t)col;
    c_counts[col]++;
    if (out_c_fric0) out_c_fric0[i] = -1;
    if (out_c_fric1) out_c_fric1[i] = -1;
  }

  /* Opt 73D-2: Coalesce small tail colors (cnt < min_color_cnt) into overflow
     so tiny buckets don't burn per-color spin barriers across 4 threads. */
  if (min_color_cnt > 1 && n_colors > 0) {
    uint8_t remap[SJ_BT_SOLVER_MAX_COLORS_128 + 1u];
    int32_t new_counts[SJ_BT_SOLVER_MAX_COLORS_128 + 1u];
    int32_t kept = 0;
    int any_demoted = 0;
    memset(new_counts, 0, sizeof(new_counts));
    for (c = 0; c < n_colors; c++) {
      if (c_counts[c] >= min_color_cnt) {
        remap[c] = (uint8_t)kept;
        new_counts[kept] = c_counts[c];
        kept++;
      } else {
        remap[c] = (uint8_t)SJ_BT_SOLVER_MAX_COLORS_128;
        new_counts[SJ_BT_SOLVER_MAX_COLORS_128] += c_counts[c];
        if (c_counts[c] > 0) any_demoted = 1;
      }
    }
    remap[SJ_BT_SOLVER_MAX_COLORS_128] = (uint8_t)SJ_BT_SOLVER_MAX_COLORS_128;
    new_counts[SJ_BT_SOLVER_MAX_COLORS_128] += c_counts[SJ_BT_SOLVER_MAX_COLORS_128];
    if (any_demoted) {
      for (i = 0; i < n_contacts; i++)
        c_color[i] = remap[c_color[i]];
      memcpy(c_counts, new_counts, sizeof(c_counts));
      n_colors = kept;
    }
  }

  for (i = 0; i < n_frics; i++) {
    int32_t ci = f_contact_idx[i];
    if (ci >= 0 && ci < n_contacts && c_color[ci] < SJ_BT_SOLVER_MAX_COLORS_128) {
      if (out_c_fric0[ci] < 0)
        out_c_fric0[ci] = i;
      else if (out_c_fric1[ci] < 0)
        out_c_fric1[ci] = i;
      else
        out_fric_overflow[fric_ovf_cnt++] = i;
    } else {
      out_fric_overflow[fric_ovf_cnt++] = i;
    }
  }

  memset(out_plan, 0, sizeof(*out_plan));
  out_plan->n_colors = n_colors;
  off = 0;
  for (c = 0; c < n_colors; c++) {
    out_plan->color_off[c] = off;
    c_cursor[c] = off;
    off += c_counts[c];
  }
  out_plan->color_off[n_colors] = off;
  out_plan->overflow_off = off;
  out_plan->overflow_cnt = c_counts[SJ_BT_SOLVER_MAX_COLORS_128];
  out_plan->fric_overflow_cnt = fric_ovf_cnt;
  c_cursor[SJ_BT_SOLVER_MAX_COLORS_128] = off;

  for (i = 0; i < n_contacts; i++) {
    uint8_t col = c_color[i];
    out_contact_order[c_cursor[col]++] = i;
  }

  if (heap_masks) free(used_masks);
  if (heap_ccol) free(c_color);
  return 1;
}

#ifdef STARVEJIT_OPT_UNIT_TEST
SJ_OPT_API int sj_bt_color_constraints_128_r28(int32_t n_bodies,
                                               const uint8_t *body_is_dyn,
                                               int32_t n_contacts,
                                               const int32_t *c_body_a,
                                               const int32_t *c_body_b,
                                               int32_t n_frics,
                                               const int32_t *f_contact_idx,
                                               int32_t *out_contact_order,
                                               int32_t *out_c_fric0,
                                               int32_t *out_c_fric1,
                                               int32_t *out_fric_overflow,
                                               SjBtColorPlan128 *out_plan)
{
  return sj_bt_color_constraints_128_min_r30(
      n_bodies, body_is_dyn, n_contacts, c_body_a, c_body_b,
      n_frics, f_contact_idx, 0,
      out_contact_order, out_c_fric0, out_c_fric1, out_fric_overflow,
      out_plan);
}
#endif

typedef struct SjBtSpinBarrier {
  _Atomic uint32_t arrived;
  _Atomic uint32_t sense;
} SjBtSpinBarrier;

static inline void sj_bt_spin_barrier_wait(SjBtSpinBarrier *bar, int nthreads,
                                           uint32_t *io_sense)
{
  uint32_t target = (*io_sense) ^ 1u;
  *io_sense = target;
  if (atomic_fetch_add_explicit(&bar->arrived, 1u, memory_order_acq_rel) + 1u ==
      (uint32_t)nthreads) {
    atomic_store_explicit(&bar->arrived, 0u, memory_order_relaxed);
    atomic_store_explicit(&bar->sense, target, memory_order_release);
  } else {
    uint32_t spins = 0u;
    while (atomic_load_explicit(&bar->sense, memory_order_acquire) != target) {
      __asm__ volatile("pause" ::: "memory");
      if (g_opt_bt_barrier_r30) {
        spins++;
        if (spins >= 2048u && ((spins - 2048u) & 255u) == 0u)
          sched_yield();
      }
    }
  }
}

typedef void (*bt_resolve_row_fn)(void *solver, void *bodyA, void *bodyB, void *c);

typedef struct SjBtGiantSolverJob {
  void *solver;
  uint8_t *bodies_arr;
  uint8_t *contacts_arr;
  uint8_t *frics_arr;
  uint8_t *rolls_arr;
  int32_t n_rolls;
  int32_t num_iters;
  int32_t split_impulse;
  int32_t interleave_fric;
  const int32_t *c_order;
  const int32_t *c_fric0;
  const int32_t *c_fric1;
  const int32_t *f_ovf;
  const SjBtColorPlan128 *plan;
  bt_resolve_row_fn resolve_lower;
  bt_resolve_row_fn resolve_generic;
  bt_resolve_row_fn resolve_split;
  SjBtSpinBarrier barrier;
} SjBtGiantSolverJob;

static inline void sj_bt_resolve_one_fric(void *solver, uint8_t *bodies,
                                          uint8_t *contacts, uint8_t *frics,
                                          int32_t fi,
                                          bt_resolve_row_fn resolve_generic)
{
  uint8_t *fc = frics + (size_t)fi * 0xa0u;
  int32_t ci = *(const int32_t *)(fc + 0x94);
  float applied = *(const float *)(contacts + (size_t)ci * 0xa0u + 0x64u);
  if (applied > 0.0f) {
    float lim = applied * (*(const float *)(fc + 0x68));
    int32_t idA = *(const int32_t *)(fc + 0x98);
    int32_t idB = *(const int32_t *)(fc + 0x9c);
    *(float *)(fc + 0x7c) = lim;
    *(float *)(fc + 0x78) = -lim;
    resolve_generic(solver, bodies + (size_t)idA * 0xf8u,
                    bodies + (size_t)idB * 0xf8u, fc);
  }
}

static void sj_bt_giant_solver_body(int tid, int nthreads,
                                    SjBtGiantSolverJob *job,
                                    SjBtSpinBarrier *bar,
                                    uint32_t *io_sense)
{
  void *solver = job->solver;
  uint8_t *bodies = job->bodies_arr;
  uint8_t *contacts = job->contacts_arr;
  uint8_t *frics = job->frics_arr;
  const int32_t *c_ord = job->c_order;
  const int32_t *c_f0 = job->c_fric0;
  const int32_t *c_f1 = job->c_fric1;
  const int32_t *f_ovf = job->f_ovf;
  const SjBtColorPlan128 *plan = job->plan;
  int32_t n_colors = plan->n_colors;
  int32_t iter, col, num_iters = job->num_iters;

  /* Phase 1: Split impulse penetration iterations (if enabled). */
  if (job->split_impulse != 0) {
    bt_resolve_row_fn resolve_split = job->resolve_split;
    for (iter = 0; iter < num_iters; iter++) {
      for (col = 0; col < n_colors; col++) {
        int32_t base = plan->color_off[col];
        int32_t cnt  = plan->color_off[col + 1] - base;
        int32_t s = (int32_t)(((int64_t)cnt * tid) / nthreads);
        int32_t e = (int32_t)(((int64_t)cnt * (tid + 1)) / nthreads);
        int32_t k;
        for (k = s; k < e; k++) {
          uint8_t *c = contacts + (size_t)c_ord[base + k] * 0xa0u;
          int32_t idA = *(const int32_t *)(c + 0x98);
          int32_t idB = *(const int32_t *)(c + 0x9c);
          resolve_split(solver, bodies + (size_t)idA * 0xf8u,
                        bodies + (size_t)idB * 0xf8u, c);
        }
        sj_bt_spin_barrier_wait(bar, nthreads, io_sense);
      }
      if (plan->overflow_cnt > 0) {
        if (tid == 0) {
          int32_t k, base = plan->overflow_off, cnt = plan->overflow_cnt;
          for (k = 0; k < cnt; k++) {
            uint8_t *c = contacts + (size_t)c_ord[base + k] * 0xa0u;
            int32_t idA = *(const int32_t *)(c + 0x98);
            int32_t idB = *(const int32_t *)(c + 0x9c);
            resolve_split(solver, bodies + (size_t)idA * 0xf8u,
                          bodies + (size_t)idB * 0xf8u, c);
          }
        }
        sj_bt_spin_barrier_wait(bar, nthreads, io_sense);
      }
    }
  }

  /* Phase 2: Velocity constraint iterations (interleaved or separate friction). */
  {
    bt_resolve_row_fn resolve_lower = job->resolve_lower;
    bt_resolve_row_fn resolve_generic = job->resolve_generic;
    int interleave = (job->interleave_fric != 0 && frics != NULL);
    for (iter = 0; iter < num_iters; iter++) {
      for (col = 0; col < n_colors; col++) {
        int32_t base = plan->color_off[col];
        int32_t cnt  = plan->color_off[col + 1] - base;
        int32_t s = (int32_t)(((int64_t)cnt * tid) / nthreads);
        int32_t e = (int32_t)(((int64_t)cnt * (tid + 1)) / nthreads);
        int32_t k;
        for (k = s; k < e; k++) {
          int32_t ci = c_ord[base + k];
          uint8_t *c = contacts + (size_t)ci * 0xa0u;
          int32_t idA = *(const int32_t *)(c + 0x98);
          int32_t idB = *(const int32_t *)(c + 0x9c);
          resolve_lower(solver, bodies + (size_t)idA * 0xf8u,
                        bodies + (size_t)idB * 0xf8u, c);
          if (interleave) {
            if (c_f0[ci] >= 0)
              sj_bt_resolve_one_fric(solver, bodies, contacts, frics,
                                     c_f0[ci], resolve_generic);
            if (c_f1[ci] >= 0)
              sj_bt_resolve_one_fric(solver, bodies, contacts, frics,
                                     c_f1[ci], resolve_generic);
          }
        }
        sj_bt_spin_barrier_wait(bar, nthreads, io_sense);
      }
      if (plan->overflow_cnt > 0) {
        if (tid == 0) {
          int32_t k, base = plan->overflow_off, cnt = plan->overflow_cnt;
          for (k = 0; k < cnt; k++) {
            uint8_t *c = contacts + (size_t)c_ord[base + k] * 0xa0u;
            int32_t idA = *(const int32_t *)(c + 0x98);
            int32_t idB = *(const int32_t *)(c + 0x9c);
            resolve_lower(solver, bodies + (size_t)idA * 0xf8u,
                          bodies + (size_t)idB * 0xf8u, c);
          }
        }
        sj_bt_spin_barrier_wait(bar, nthreads, io_sense);
      }

      if (frics && !interleave) {
        for (col = 0; col < n_colors; col++) {
          int32_t base = plan->color_off[col];
          int32_t cnt  = plan->color_off[col + 1] - base;
          int32_t s = (int32_t)(((int64_t)cnt * tid) / nthreads);
          int32_t e = (int32_t)(((int64_t)cnt * (tid + 1)) / nthreads);
          int32_t k;
          for (k = s; k < e; k++) {
            int32_t ci = c_ord[base + k];
            if (c_f0[ci] >= 0)
              sj_bt_resolve_one_fric(solver, bodies, contacts, frics,
                                     c_f0[ci], resolve_generic);
            if (c_f1[ci] >= 0)
              sj_bt_resolve_one_fric(solver, bodies, contacts, frics,
                                     c_f1[ci], resolve_generic);
          }
          sj_bt_spin_barrier_wait(bar, nthreads, io_sense);
        }
      }

      if (frics && plan->fric_overflow_cnt > 0) {
        if (tid == 0) {
          int32_t k;
          for (k = 0; k < plan->fric_overflow_cnt; k++) {
            sj_bt_resolve_one_fric(solver, bodies, contacts, frics,
                                   f_ovf[k], resolve_generic);
          }
        }
        sj_bt_spin_barrier_wait(bar, nthreads, io_sense);
      }

      if (job->n_rolls > 0 && job->rolls_arr) {
        if (tid == 0) {
          int32_t k;
          for (k = 0; k < job->n_rolls; k++) {
            uint8_t *rc = job->rolls_arr + (size_t)k * 0xa0u;
            int32_t ci = *(const int32_t *)(rc + 0x94);
            float applied = *(const float *)(contacts + (size_t)ci * 0xa0u + 0x64u);
            if (applied > 0.0f) {
              float fr = *(const float *)(rc + 0x68);
              float lim = applied * fr;
              int32_t idA = *(const int32_t *)(rc + 0x98);
              int32_t idB = *(const int32_t *)(rc + 0x9c);
              if (fr < lim) lim = fr;
              *(float *)(rc + 0x7c) = lim;
              *(float *)(rc + 0x78) = -lim;
              resolve_generic(solver, bodies + (size_t)idA * 0xf8u,
                              bodies + (size_t)idB * 0xf8u, rc);
            }
          }
        }
        sj_bt_spin_barrier_wait(bar, nthreads, io_sense);
      }
    }
  }
}

static void sj_bt_giant_solver_worker_fn(int tid, int nthreads, void *ctx)
{
  SjBtGiantSolverJob *job = (SjBtGiantSolverJob *)ctx;
  uint32_t sense = 0u;
  sj_bt_giant_solver_body(tid, nthreads, job, &job->barrier, &sense);
}

/* Opt 72A-5: Parallel giant-island convertContacts worker.
   Each worker runs stock btSequentialImpulseConstraintSolver::convertContacts
   (0x37bf10) on its disjoint manifold slice using a private copy of
   m_tmpSolverBodyPool (read-only btRigidBody since all m_companionId >= 0!). */
typedef struct SjBtGiantSetupJobR29 {
  void **manifolds;
  int numManifolds;
  const void *solver_info;
  const uint8_t *main_bodies;
  int32_t n_bodies;
  int32_t fixed_body_id;
  uint64_t seed2;
  int32_t out_n_c[SJ_BT_POOL_MAX_THREADS];
  int32_t out_n_f[SJ_BT_POOL_MAX_THREADS];
  int32_t out_n_r[SJ_BT_POOL_MAX_THREADS];
  int32_t out_max_ov[SJ_BT_POOL_MAX_THREADS];
  const uint8_t *out_bodies[SJ_BT_POOL_MAX_THREADS];
  const uint8_t *out_contacts[SJ_BT_POOL_MAX_THREADS];
  const uint8_t *out_frics[SJ_BT_POOL_MAX_THREADS];
  const uint8_t *out_rolls[SJ_BT_POOL_MAX_THREADS];
  int ok[SJ_BT_POOL_MAX_THREADS];
} SjBtGiantSetupJobR29;

static void sj_bt_giant_setup_worker_r29(int tid, int nthreads, void *ctx)
{
  typedef void (*solver_ctor_fn)(void *solver);
  typedef void (*convert_contacts_fn)(void *solver, void **manifolds, int numManifolds,
                                      const void *solverInfo);
  SjBtGiantSetupJobR29 *job = (SjBtGiantSetupJobR29 *)ctx;
  uint8_t *ws = (uint8_t *)g_bt_r29_setup_solvers[tid];
  int ms = (int)(((size_t)job->numManifolds * (size_t)tid) / (size_t)nthreads);
  int me = (int)(((size_t)job->numManifolds * (size_t)(tid + 1)) / (size_t)nthreads);
  size_t bbytes = (size_t)job->n_bodies * 0xf8u;
  int32_t orig_sz, orig_cap, orig_fixed, i;
  uint8_t *orig_data;
  uint8_t orig_owns;

  job->ok[tid] = 0;
  job->out_n_c[tid] = 0;
  job->out_n_f[tid] = 0;
  job->out_n_r[tid] = 0;
  job->out_max_ov[tid] = 0;
  job->out_bodies[tid] = NULL;
  job->out_contacts[tid] = NULL;
  job->out_frics[tid] = NULL;
  job->out_rolls[tid] = NULL;

  if (!ws) {
    if (posix_memalign((void **)&ws, 16, 0x140u) != 0 || !ws)
      return;
    memset(ws, 0, 0x140u);
    ((solver_ctor_fn)(g_opt_pie + DST_OFF_BT_SOLVER_CTOR))(ws);
    g_bt_r29_setup_solvers[tid] = ws;
  }
  if ((size_t)job->n_bodies > g_bt_r29_wbodies_cap[tid]) {
    size_t ncap = (size_t)job->n_bodies + 128u;
    uint8_t *nb = (uint8_t *)realloc(g_bt_r29_wbodies[tid], ncap * 0xf8u);
    if (!nb) return;
    g_bt_r29_wbodies[tid] = nb;
    g_bt_r29_wbodies_cap[tid] = ncap;
  }

  /* Copy solver bodies and zero warm-start delta accumulators so workers only
     record their own slice's warm-start deltas for exact main-thread summation. */
  memcpy(g_bt_r29_wbodies[tid], job->main_bodies, bbytes);
  for (i = 0; i < job->n_bodies; i++) {
    uint8_t *b = g_bt_r29_wbodies[tid] + (size_t)i * 0xf8u;
    memset(b + 0x40, 0, 32u); /* deltaLinearVelocity (+0x40) + deltaAngularVelocity (+0x50) */
    memset(b + 0x90, 0, 32u); /* pushVelocity (+0x90) + turnVelocity (+0xa0) */
  }

  /* Temporarily bind private body pool (m_ownsMemory = 0) & reset constraint pools. */
  orig_sz    = *(const int32_t *)(ws + 0x0c);
  orig_cap   = *(const int32_t *)(ws + 0x10);
  orig_data  = *(uint8_t *const *)(ws + 0x18);
  orig_owns  = ws[0x20];
  orig_fixed = *(const int32_t *)(ws + 0x12c);

  *(int32_t *)(ws + 0x0c) = job->n_bodies;
  *(int32_t *)(ws + 0x10) = job->n_bodies;
  *(uint8_t **)(ws + 0x18) = g_bt_r29_wbodies[tid];
  ws[0x20] = 0u;

  *(int32_t *)(ws + 0x2c) = 0; /* contacts size */
  *(int32_t *)(ws + 0x4c) = 0; /* non-contact size */
  *(int32_t *)(ws + 0x6c) = 0; /* frictions size */
  *(int32_t *)(ws + 0x8c) = 0; /* rolls size */
  *(int32_t *)(ws + 0x128) = 0; /* m_maxOverrideNumSolverIterations */
  *(int32_t *)(ws + 0x12c) = job->fixed_body_id;
  *(uint64_t *)(ws + 0x130) = job->seed2;

  if (me > ms) {
    ((convert_contacts_fn)(g_opt_pie + DST_OFF_BT_SOLVER_CONVERT_CONT))(
        ws, job->manifolds + ms, me - ms, job->solver_info);
  }

  /* Verify no unexpected body pool resize occurred (all m_companionId were >= 0). */
  if (*(uint8_t *const *)(ws + 0x18) == g_bt_r29_wbodies[tid]) {
    job->out_n_c[tid]     = *(const int32_t *)(ws + 0x2c);
    job->out_n_f[tid]     = *(const int32_t *)(ws + 0x6c);
    job->out_n_r[tid]     = *(const int32_t *)(ws + 0x8c);
    job->out_max_ov[tid]  = *(const int32_t *)(ws + 0x128);
    job->out_bodies[tid]  = g_bt_r29_wbodies[tid];
    job->out_contacts[tid] = *(const uint8_t *const *)(ws + 0x38);
    job->out_frics[tid]   = *(const uint8_t *const *)(ws + 0x78);
    job->out_rolls[tid]   = *(const uint8_t *const *)(ws + 0x98);
    job->ok[tid] = 1;
  }

  /* Restore worker solver's original body pool metadata before returning. */
  *(int32_t *)(ws + 0x0c) = orig_sz;
  *(int32_t *)(ws + 0x10) = orig_cap;
  *(uint8_t **)(ws + 0x18) = orig_data;
  ws[0x20] = orig_owns;
  *(int32_t *)(ws + 0x12c) = orig_fixed;
}

/* Opt 73D-4: Single-wake fused giant-island worker (convertContacts -> barrier ->
   tid 0 merge+color -> barrier -> parallel colored solver iterations). */
typedef struct SjBtGiantFusedJobR30 {
  SjBtGiantSetupJobR29 sjob;
  void *solver_ptr;
  uint8_t *s;
  const uint8_t *info;
  int32_t n_bodies;
  uint8_t *bodies_arr;
  int32_t n_c, n_f, n_r;
  uint8_t *contacts_arr;
  uint8_t *frics_arr;
  uint8_t *rolls_arr;
  int used_par_setup;
  int run_solver;
  int prof_active;
  uint64_t t_setup_done;
  uint64_t t_color_done;
  SjBtColorPlan128 plan;
  SjBtGiantSolverJob solver_job;
  SjBtSpinBarrier barrier;
} SjBtGiantFusedJobR30;

static void sj_bt_giant_fused_worker_r30(int tid, int nthreads, void *ctx)
{
  SjBtGiantFusedJobR30 *fj = (SjBtGiantFusedJobR30 *)ctx;
  uint32_t sense = 0u;

  sj_bt_giant_setup_worker_r29(tid, nthreads, &fj->sjob);
  sj_bt_spin_barrier_wait(&fj->barrier, nthreads, &sense);

  if (tid == 0) {
    int nw = nthreads;
    int w, all_ok = 1;
    int32_t tot_c = 0, tot_f = 0, tot_r = 0;
    int32_t max_o = *(const int32_t *)(fj->s + 0x128);
    if (nw > SJ_BT_POOL_MAX_THREADS) nw = SJ_BT_POOL_MAX_THREADS;
    for (w = 0; w < nw; w++) {
      if (!fj->sjob.ok[w]) { all_ok = 0; break; }
      tot_c += fj->sjob.out_n_c[w];
      tot_f += fj->sjob.out_n_f[w];
      tot_r += fj->sjob.out_n_r[w];
      if (fj->sjob.out_max_ov[w] > max_o) max_o = fj->sjob.out_max_ov[w];
    }
    if (all_ok) {
      if ((size_t)tot_c > g_bt_r29_contacts_cap) {
        size_t ncap = (size_t)tot_c + 256u;
        uint8_t *nc = (uint8_t *)realloc(g_bt_r29_contacts, ncap * 0xa0u);
        if (nc) { g_bt_r29_contacts = nc; g_bt_r29_contacts_cap = ncap; }
        else all_ok = 0;
      }
      if (all_ok && (size_t)tot_f > g_bt_r29_frics_cap) {
        size_t ncap = (size_t)tot_f + 256u;
        uint8_t *nf = (uint8_t *)realloc(g_bt_r29_frics, ncap * 0xa0u);
        if (nf) { g_bt_r29_frics = nf; g_bt_r29_frics_cap = ncap; }
        else all_ok = 0;
      }
      if (all_ok && (size_t)tot_r > g_bt_r29_rolls_cap) {
        size_t ncap = (size_t)tot_r + 64u;
        uint8_t *nr = (uint8_t *)realloc(g_bt_r29_rolls, ncap * 0xa0u);
        if (nr) { g_bt_r29_rolls = nr; g_bt_r29_rolls_cap = ncap; }
        else all_ok = 0;
      }
    }
    if (all_ok) {
      int32_t c_off = 0, f_off = 0, r_off = 0;
      int32_t n_iters, i;
      sj_bt_merge_worker_deltas_r29(fj->bodies_arr, fj->sjob.out_bodies, nw, fj->n_bodies);
      for (w = 0; w < nw; w++) {
        if (fj->sjob.out_n_c[w] > 0)
          memcpy(g_bt_r29_contacts + (size_t)c_off * 0xa0u,
                 fj->sjob.out_contacts[w], (size_t)fj->sjob.out_n_c[w] * 0xa0u);
        if (fj->sjob.out_n_f[w] > 0)
          sj_bt_merge_worker_frics_r29(g_bt_r29_frics + (size_t)f_off * 0xa0u,
                                       fj->sjob.out_frics[w], fj->sjob.out_n_f[w], c_off);
        if (fj->sjob.out_n_r[w] > 0)
          sj_bt_merge_worker_frics_r29(g_bt_r29_rolls + (size_t)r_off * 0xa0u,
                                       fj->sjob.out_rolls[w], fj->sjob.out_n_r[w], c_off);
        c_off += fj->sjob.out_n_c[w];
        f_off += fj->sjob.out_n_f[w];
        r_off += fj->sjob.out_n_r[w];
      }
      *(int32_t *)(fj->s + 0x128) = max_o;
      fj->n_c = tot_c; fj->n_f = tot_f; fj->n_r = tot_r;
      fj->contacts_arr = g_bt_r29_contacts;
      fj->frics_arr    = g_bt_r29_frics;
      fj->rolls_arr    = g_bt_r29_rolls;
      fj->used_par_setup = 1;
      if (fj->prof_active) fj->t_setup_done = sj_prof_now_ns();

      n_iters = *(const int32_t *)(fj->info + 0x14);
      if (max_o > n_iters) n_iters = max_o;
      if (tot_c >= 96 && fj->n_bodies > 1 && n_iters > 0 && fj->contacts_arr) {
        int buf_ok = 1;
        if ((size_t)fj->n_bodies > g_bt_col_dyn_cap) {
          size_t ncap = (size_t)fj->n_bodies + 128u;
          uint8_t *nd = (uint8_t *)realloc(g_bt_col_dyn, ncap);
          if (nd) { g_bt_col_dyn = nd; g_bt_col_dyn_cap = ncap; }
          else buf_ok = 0;
        }
        if (buf_ok && (size_t)tot_c > g_bt_col_c_cap) {
          size_t ncap = (size_t)tot_c + 256u;
          int32_t *na  = (int32_t *)realloc(g_bt_col_a, ncap * sizeof(int32_t));
          int32_t *nb  = (int32_t *)realloc(g_bt_col_b, ncap * sizeof(int32_t));
          int32_t *no  = (int32_t *)realloc(g_bt_col_c_ord, ncap * sizeof(int32_t));
          int32_t *nf0 = (int32_t *)realloc(g_bt_col_c_f0, ncap * sizeof(int32_t));
          int32_t *nf1 = (int32_t *)realloc(g_bt_col_c_f1, ncap * sizeof(int32_t));
          if (na)  g_bt_col_a = na;
          if (nb)  g_bt_col_b = nb;
          if (no)  g_bt_col_c_ord = no;
          if (nf0) g_bt_col_c_f0 = nf0;
          if (nf1) g_bt_col_c_f1 = nf1;
          if (!na || !nb || !no || !nf0 || !nf1) buf_ok = 0;
          else g_bt_col_c_cap = ncap;
        }
        if (buf_ok && tot_f > 0 && (size_t)tot_f > g_bt_col_f_cap) {
          size_t ncap = (size_t)tot_f + 256u;
          int32_t *nc = (int32_t *)realloc(g_bt_col_f_ci, ncap * sizeof(int32_t));
          int32_t *no = (int32_t *)realloc(g_bt_col_f_ovf, ncap * sizeof(int32_t));
          if (nc) g_bt_col_f_ci = nc;
          if (no) g_bt_col_f_ovf = no;
          if (!nc || !no) buf_ok = 0;
          else g_bt_col_f_cap = ncap;
        }
        if (buf_ok) {
          for (i = 0; i < fj->n_bodies; i++) {
            g_bt_col_dyn[i] =
                (*(void *const *)(fj->bodies_arr + (size_t)i * 0xf8u + 0xf0u) != NULL) ? 1u : 0u;
          }
          for (i = 0; i < tot_c; i++) {
            const uint8_t *c = fj->contacts_arr + (size_t)i * 0xa0u;
            g_bt_col_a[i] = *(const int32_t *)(c + 0x98);
            g_bt_col_b[i] = *(const int32_t *)(c + 0x9c);
          }
          for (i = 0; i < tot_f; i++) {
            const uint8_t *fc = fj->frics_arr + (size_t)i * 0xa0u;
            int32_t ci = *(const int32_t *)(fc + 0x94);
            if (ci >= 0 && ci < tot_c &&
                *(const int32_t *)(fc + 0x98) == g_bt_col_a[ci] &&
                *(const int32_t *)(fc + 0x9c) == g_bt_col_b[ci]) {
              g_bt_col_f_ci[i] = ci;
            } else {
              g_bt_col_f_ci[i] = -1;
            }
          }
          if (sj_bt_color_constraints_128_min_r30(
                  fj->n_bodies, g_bt_col_dyn, tot_c, g_bt_col_a, g_bt_col_b,
                  tot_f, g_bt_col_f_ci, 8, g_bt_col_c_ord,
                  g_bt_col_c_f0, g_bt_col_c_f1, g_bt_col_f_ovf,
                  &fj->plan)) {
            fj->solver_job.solver = fj->solver_ptr;
            fj->solver_job.bodies_arr = fj->bodies_arr;
            fj->solver_job.contacts_arr = fj->contacts_arr;
            fj->solver_job.frics_arr = (tot_f > 0) ? fj->frics_arr : NULL;
            fj->solver_job.rolls_arr = (tot_r > 0) ? fj->rolls_arr : NULL;
            fj->solver_job.n_rolls = tot_r;
            fj->solver_job.num_iters = n_iters;
            fj->solver_job.split_impulse = *(const int32_t *)(fj->info + 0x2c);
            fj->solver_job.interleave_fric = ((*(const int32_t *)(fj->info + 0x40) & 0x200) != 0) ? 1 : 0;
            fj->solver_job.c_order = g_bt_col_c_ord;
            fj->solver_job.c_fric0 = g_bt_col_c_f0;
            fj->solver_job.c_fric1 = g_bt_col_c_f1;
            fj->solver_job.f_ovf   = g_bt_col_f_ovf;
            fj->solver_job.plan    = &fj->plan;
            fj->solver_job.resolve_lower   = (bt_resolve_row_fn)(g_opt_pie + DST_OFF_BT_SOLVER_ROW_LOWER);
            fj->solver_job.resolve_generic = (bt_resolve_row_fn)(g_opt_pie + DST_OFF_BT_SOLVER_ROW_GENERIC);
            fj->solver_job.resolve_split   = (bt_resolve_row_fn)(g_opt_pie + DST_OFF_BT_SOLVER_SPLIT_IMPULSE);
            fj->run_solver = 1;
            if (fj->prof_active) fj->t_color_done = sj_prof_now_ns();
          }
        }
      }
    }
  }

  sj_bt_spin_barrier_wait(&fj->barrier, nthreads, &sense);
  if (fj->run_solver) {
    sj_bt_giant_solver_body(tid, nthreads, &fj->solver_job, &fj->barrier, &sense);
  }
}

static int sj_bt_solve_giant_island_mt(void *solver_ptr,
                                       void **bodies, int numBodies,
                                       void **manifolds, int numManifolds,
                                       const void *solver_info,
                                       void *debug_drawer)
{
  typedef float (*bt_solver_setup_fn)(void *, void **, int, void **, int,
                                      void **, int, const void *, void *);
  typedef float (*bt_solver_finish_fn)(void *, void **, int, const void *);
  typedef int (*bt_get_or_init_body_fn)(void *, void *, float);
  uint8_t *s = (uint8_t *)solver_ptr;
  const uint8_t *info = (const uint8_t *)solver_info;
  int32_t n_bodies, n_c, n_nc, n_f, n_r, n_iters, max_ov;
  uint8_t *bodies_arr, *contacts_arr, *frics_arr, *rolls_arr;
  SjBtColorPlan128 plan;
  int32_t i;
  int used_par_setup = 0;

  if (!g_opt_bullet_solver_mt || !g_bt_solver_mt_ok || !g_bt_mt_pool ||
      g_bt_mt_pool->num_threads < 2 || !s || !info ||
      *(void **)s != (void *)(g_opt_pie + DST_OFF_BT_SOLVER_VTBL))
    return 0;

  /* 1. Opt 72A-5 + Opt 73D-4: Parallel giant-island convertContacts (0x37bf10)
     fused with parallel colored solver iterations in a SINGLE pool wake when
     numManifolds >= 3072, else stock setup (0x376fb0). */
  uint64_t gt0 = __builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0) ? sj_prof_now_ns() : 0;
  if (g_opt_bt_phys_r29 && g_bt_solver_convert_ok && numManifolds >= 3072 && manifolds) {
    int nw = g_bt_mt_pool->num_threads;
    if (nw > SJ_BT_POOL_MAX_THREADS) nw = SJ_BT_POOL_MAX_THREADS;
    ((bt_solver_setup_fn)(g_opt_pie + DST_OFF_BT_SOLVER_SETUP))(
        solver_ptr, bodies, numBodies, NULL, 0,
        NULL, 0, solver_info, debug_drawer);
    {
      /* Ensure every manifold body has m_companionId >= 0 before parallel convertContacts! */
      bt_get_or_init_body_fn get_or_init =
          (bt_get_or_init_body_fn)(g_opt_pie + DST_OFF_BT_SOLVER_GET_OR_INIT);
      float dt_step = *(const float *)(info + 0x0c);
      int mi;
      for (mi = 0; mi < numManifolds; mi++) {
        const uint8_t *m = (const uint8_t *)manifolds[mi];
        uint8_t *b0 = *(uint8_t *const *)(m + 0x308);
        uint8_t *b1 = *(uint8_t *const *)(m + 0x310);
        if (b0 && *(const int32_t *)(b0 + 0xe8) < 0)
          (void)get_or_init(solver_ptr, b0, dt_step);
        if (b1 && *(const int32_t *)(b1 + 0xe8) < 0)
          (void)get_or_init(solver_ptr, b1, dt_step);
      }
    }
    n_bodies   = *(const int32_t *)(s + 0x0c);
    bodies_arr = *(uint8_t **)(s + 0x18);
    if (n_bodies > 0 && bodies_arr && g_opt_bt_barrier_r30 && g_opt_bt_bulk_r28) {
      SjBtGiantFusedJobR30 fjob;
      memset(&fjob, 0, sizeof(fjob));
      fjob.sjob.manifolds = manifolds;
      fjob.sjob.numManifolds = numManifolds;
      fjob.sjob.solver_info = solver_info;
      fjob.sjob.main_bodies = bodies_arr;
      fjob.sjob.n_bodies = n_bodies;
      fjob.sjob.fixed_body_id = *(const int32_t *)(s + 0x12c);
      fjob.sjob.seed2 = *(const uint64_t *)(s + 0x130);
      fjob.solver_ptr = solver_ptr;
      fjob.s = s;
      fjob.info = info;
      fjob.n_bodies = n_bodies;
      fjob.bodies_arr = bodies_arr;
      fjob.prof_active = (gt0 != 0) ? 1 : 0;
      atomic_init(&fjob.barrier.arrived, 0u);
      atomic_init(&fjob.barrier.sense, 0u);
      sj_bt_pool_run(g_bt_mt_pool, sj_bt_giant_fused_worker_r30, &fjob);
      if (fjob.run_solver) {
        uint64_t gt3 = __builtin_expect(gt0 != 0, 0) ? sj_prof_now_ns() : 0;
        ((bt_solver_finish_fn)(g_opt_pie + DST_OFF_BT_SOLVER_FINISH))(
            solver_ptr, bodies, numBodies, solver_info);
        if (__builtin_expect(gt0 != 0, 0)) {
          uint64_t gt4 = sj_prof_now_ns();
          g_prof_phys.bpi_giant_fired++;
          g_prof_phys.bpi_giant_nc += (uint32_t)fjob.n_c;
          if (fjob.t_setup_done >= gt0)
            g_prof_phys.ns_giant_setup += fjob.t_setup_done - gt0;
          if (fjob.t_color_done >= fjob.t_setup_done)
            g_prof_phys.ns_giant_color += fjob.t_color_done - fjob.t_setup_done;
          if (gt3 >= fjob.t_color_done)
            g_prof_phys.ns_giant_iters += gt3 - fjob.t_color_done;
          g_prof_phys.ns_giant_finish += gt4 - gt3;
        }
        return 1;
      }
      used_par_setup = fjob.used_par_setup;
      goto serial_fallback;
    }
    if (n_bodies > 0 && bodies_arr) {
      SjBtGiantSetupJobR29 sjob;
      int w, all_ok = 1;
      int32_t tot_c = 0, tot_f = 0, tot_r = 0, max_o = *(const int32_t *)(s + 0x128);
      sjob.manifolds = manifolds;
      sjob.numManifolds = numManifolds;
      sjob.solver_info = solver_info;
      sjob.main_bodies = bodies_arr;
      sjob.n_bodies = n_bodies;
      sjob.fixed_body_id = *(const int32_t *)(s + 0x12c);
      sjob.seed2 = *(const uint64_t *)(s + 0x130);
      sj_bt_pool_run(g_bt_mt_pool, sj_bt_giant_setup_worker_r29, &sjob);
      for (w = 0; w < nw; w++) {
        if (!sjob.ok[w]) { all_ok = 0; break; }
        tot_c += sjob.out_n_c[w];
        tot_f += sjob.out_n_f[w];
        tot_r += sjob.out_n_r[w];
        if (sjob.out_max_ov[w] > max_o) max_o = sjob.out_max_ov[w];
      }
      if (all_ok) {
        if ((size_t)tot_c > g_bt_r29_contacts_cap) {
          size_t ncap = (size_t)tot_c + 256u;
          uint8_t *nc = (uint8_t *)realloc(g_bt_r29_contacts, ncap * 0xa0u);
          if (nc) { g_bt_r29_contacts = nc; g_bt_r29_contacts_cap = ncap; }
          else all_ok = 0;
        }
        if (all_ok && (size_t)tot_f > g_bt_r29_frics_cap) {
          size_t ncap = (size_t)tot_f + 256u;
          uint8_t *nf = (uint8_t *)realloc(g_bt_r29_frics, ncap * 0xa0u);
          if (nf) { g_bt_r29_frics = nf; g_bt_r29_frics_cap = ncap; }
          else all_ok = 0;
        }
        if (all_ok && (size_t)tot_r > g_bt_r29_rolls_cap) {
          size_t ncap = (size_t)tot_r + 64u;
          uint8_t *nr = (uint8_t *)realloc(g_bt_r29_rolls, ncap * 0xa0u);
          if (nr) { g_bt_r29_rolls = nr; g_bt_r29_rolls_cap = ncap; }
          else all_ok = 0;
        }
      }
      if (all_ok) {
        int32_t c_off = 0, f_off = 0, r_off = 0;
        sj_bt_merge_worker_deltas_r29(bodies_arr, sjob.out_bodies, nw, n_bodies);
        for (w = 0; w < nw; w++) {
          if (sjob.out_n_c[w] > 0)
            memcpy(g_bt_r29_contacts + (size_t)c_off * 0xa0u,
                   sjob.out_contacts[w], (size_t)sjob.out_n_c[w] * 0xa0u);
          if (sjob.out_n_f[w] > 0)
            sj_bt_merge_worker_frics_r29(g_bt_r29_frics + (size_t)f_off * 0xa0u,
                                         sjob.out_frics[w], sjob.out_n_f[w], c_off);
          if (sjob.out_n_r[w] > 0)
            sj_bt_merge_worker_frics_r29(g_bt_r29_rolls + (size_t)r_off * 0xa0u,
                                         sjob.out_rolls[w], sjob.out_n_r[w], c_off);
          c_off += sjob.out_n_c[w];
          f_off += sjob.out_n_f[w];
          r_off += sjob.out_n_r[w];
        }
        *(int32_t *)(s + 0x128) = max_o;
        n_c = tot_c; n_nc = 0; n_f = tot_f; n_r = tot_r;
        contacts_arr = g_bt_r29_contacts;
        frics_arr    = g_bt_r29_frics;
        rolls_arr    = g_bt_r29_rolls;
        used_par_setup = 1;
      }
    }
  }
  if (!used_par_setup) {
    ((bt_solver_setup_fn)(g_opt_pie + DST_OFF_BT_SOLVER_SETUP))(
        solver_ptr, bodies, numBodies, manifolds, numManifolds,
        NULL, 0, solver_info, debug_drawer);
    n_bodies     = *(const int32_t *)(s + 0x0c);
    n_c          = *(const int32_t *)(s + 0x2c);
    n_nc         = *(const int32_t *)(s + 0x4c);
    n_f          = *(const int32_t *)(s + 0x6c);
    n_r          = *(const int32_t *)(s + 0x8c);
    bodies_arr   = *(uint8_t **)(s + 0x18);
    contacts_arr = *(uint8_t **)(s + 0x38);
    frics_arr    = *(uint8_t **)(s + 0x78);
    rolls_arr    = *(uint8_t **)(s + 0x98);
  }
  uint64_t gt1 = __builtin_expect(gt0 != 0, 0) ? sj_prof_now_ns() : 0;
  if (__builtin_expect(gt0 != 0, 0))
    g_prof_phys.ns_giant_setup += gt1 - gt0;

  n_iters  = *(const int32_t *)(info + 0x14);
  max_ov   = *(const int32_t *)(s + 0x128);
  if (max_ov > n_iters) n_iters = max_ov;

  if (n_nc > 0 || n_c < 96 || n_bodies <= 1 || n_iters <= 0 ||
      !bodies_arr || !contacts_arr) {
    /* Safe fallback to stock iterations + finish. */
    uint64_t f0 = __builtin_expect(gt0 != 0, 0) ? sj_prof_now_ns() : 0;
    if (__builtin_expect(gt0 != 0, 0)) {
      g_prof_phys.bpi_giant_fallback++;
      g_prof_phys.bpi_giant_nc += (uint32_t)n_c;
    }
    if (used_par_setup) {
      ((bt_solver_setup_fn)(g_opt_pie + DST_OFF_BT_SOLVER_SETUP))(
          solver_ptr, bodies, numBodies, manifolds, numManifolds,
          NULL, 0, solver_info, debug_drawer);
    }
    ((bt_solver_setup_fn)(g_opt_pie + DST_OFF_BT_SOLVER_ITERS))(
        solver_ptr, bodies, numBodies, manifolds, numManifolds,
        NULL, 0, solver_info, debug_drawer);
    uint64_t f1 = __builtin_expect(f0 != 0, 0) ? sj_prof_now_ns() : 0;
    ((bt_solver_finish_fn)(g_opt_pie + DST_OFF_BT_SOLVER_FINISH))(
        solver_ptr, bodies, numBodies, solver_info);
    if (__builtin_expect(f0 != 0, 0)) {
      uint64_t f2 = sj_prof_now_ns();
      g_prof_phys.ns_giant_iters += f1 - f0;
      g_prof_phys.ns_giant_finish += f2 - f1;
    }
    return 1;
  }

  /* Ensure scratch buffers. */
  if ((size_t)n_bodies > g_bt_col_dyn_cap) {
    size_t ncap = (size_t)n_bodies + 128u;
    uint8_t *nd = (uint8_t *)realloc(g_bt_col_dyn, ncap);
    if (!nd) goto serial_fallback;
    g_bt_col_dyn = nd;
    g_bt_col_dyn_cap = ncap;
  }
  if ((size_t)n_c > g_bt_col_c_cap) {
    size_t ncap = (size_t)n_c + 256u;
    int32_t *na  = (int32_t *)realloc(g_bt_col_a, ncap * sizeof(int32_t));
    int32_t *nb  = (int32_t *)realloc(g_bt_col_b, ncap * sizeof(int32_t));
    int32_t *no  = (int32_t *)realloc(g_bt_col_c_ord, ncap * sizeof(int32_t));
    int32_t *nf0 = (int32_t *)realloc(g_bt_col_c_f0, ncap * sizeof(int32_t));
    int32_t *nf1 = (int32_t *)realloc(g_bt_col_c_f1, ncap * sizeof(int32_t));
    if (na)  g_bt_col_a = na;
    if (nb)  g_bt_col_b = nb;
    if (no)  g_bt_col_c_ord = no;
    if (nf0) g_bt_col_c_f0 = nf0;
    if (nf1) g_bt_col_c_f1 = nf1;
    if (!na || !nb || !no || !nf0 || !nf1) goto serial_fallback;
    g_bt_col_c_cap = ncap;
  }
  if (n_f > 0 && (size_t)n_f > g_bt_col_f_cap) {
    size_t ncap = (size_t)n_f + 256u;
    int32_t *nc = (int32_t *)realloc(g_bt_col_f_ci, ncap * sizeof(int32_t));
    int32_t *no = (int32_t *)realloc(g_bt_col_f_ovf, ncap * sizeof(int32_t));
    if (nc) g_bt_col_f_ci = nc;
    if (no) g_bt_col_f_ovf = no;
    if (!nc || !no) goto serial_fallback;
    g_bt_col_f_cap = ncap;
  }

  for (i = 0; i < n_bodies; i++) {
    g_bt_col_dyn[i] =
        (*(void *const *)(bodies_arr + (size_t)i * 0xf8u + 0xf0u) != NULL) ? 1u : 0u;
  }
  for (i = 0; i < n_c; i++) {
    const uint8_t *c = contacts_arr + (size_t)i * 0xa0u;
    g_bt_col_a[i] = *(const int32_t *)(c + 0x98);
    g_bt_col_b[i] = *(const int32_t *)(c + 0x9c);
  }
  for (i = 0; i < n_f; i++) {
    const uint8_t *fc = frics_arr + (size_t)i * 0xa0u;
    int32_t ci = *(const int32_t *)(fc + 0x94);
    if (ci >= 0 && ci < n_c &&
        *(const int32_t *)(fc + 0x98) == g_bt_col_a[ci] &&
        *(const int32_t *)(fc + 0x9c) == g_bt_col_b[ci]) {
      g_bt_col_f_ci[i] = ci;
    } else {
      g_bt_col_f_ci[i] = -1; /* force serial friction overflow for 100% safety */
    }
  }

  if (g_opt_bt_bulk_r28) {
    if (!sj_bt_color_constraints_128_min_r30(n_bodies, g_bt_col_dyn, n_c, g_bt_col_a, g_bt_col_b,
                                             n_f, g_bt_col_f_ci,
                                             g_opt_bt_barrier_r30 ? 8 : 0,
                                             g_bt_col_c_ord,
                                             g_bt_col_c_f0, g_bt_col_c_f1, g_bt_col_f_ovf,
                                             &plan)) {
      goto serial_fallback;
    }
  } else {
    SjBtColorPlan plan64;
    if (!sj_bt_color_constraints(n_bodies, g_bt_col_dyn, n_c, g_bt_col_a, g_bt_col_b,
                                 n_f, g_bt_col_f_ci, g_bt_col_c_ord,
                                 g_bt_col_c_f0, g_bt_col_c_f1, g_bt_col_f_ovf,
                                 &plan64)) {
      goto serial_fallback;
    }
    memset(&plan, 0, sizeof(plan));
    plan.n_colors = plan64.n_colors;
    memcpy(plan.color_off, plan64.color_off,
           (size_t)(plan64.n_colors + 1) * sizeof(int32_t));
    plan.overflow_off = plan64.overflow_off;
    plan.overflow_cnt = plan64.overflow_cnt;
    plan.fric_overflow_cnt = plan64.fric_overflow_cnt;
  }
  uint64_t gt2 = __builtin_expect(gt0 != 0, 0) ? sj_prof_now_ns() : 0;
  if (__builtin_expect(gt0 != 0, 0)) {
    g_prof_phys.bpi_giant_fired++;
    g_prof_phys.bpi_giant_nc += (uint32_t)n_c;
    g_prof_phys.ns_giant_color += gt2 - gt1;
  }

  /* 2. Single-dispatch parallel colored iterations across all threads. */
  {
    SjBtGiantSolverJob job;
    job.solver = solver_ptr;
    job.bodies_arr = bodies_arr;
    job.contacts_arr = contacts_arr;
    job.frics_arr = (n_f > 0) ? frics_arr : NULL;
    job.rolls_arr = (n_r > 0) ? rolls_arr : NULL;
    job.n_rolls = n_r;
    job.num_iters = n_iters;
    job.split_impulse = *(const int32_t *)(info + 0x2c);
    job.interleave_fric = ((*(const int32_t *)(info + 0x40) & 0x200) != 0) ? 1 : 0;
    job.c_order = g_bt_col_c_ord;
    job.c_fric0 = g_bt_col_c_f0;
    job.c_fric1 = g_bt_col_c_f1;
    job.f_ovf   = g_bt_col_f_ovf;
    job.plan = &plan;
    job.resolve_lower   = (bt_resolve_row_fn)(g_opt_pie + DST_OFF_BT_SOLVER_ROW_LOWER);
    job.resolve_generic = (bt_resolve_row_fn)(g_opt_pie + DST_OFF_BT_SOLVER_ROW_GENERIC);
    job.resolve_split   = (bt_resolve_row_fn)(g_opt_pie + DST_OFF_BT_SOLVER_SPLIT_IMPULSE);
    atomic_init(&job.barrier.arrived, 0u);
    atomic_init(&job.barrier.sense, 0u);
    sj_bt_pool_run(g_bt_mt_pool, sj_bt_giant_solver_worker_fn, &job);
  }
  uint64_t gt3 = __builtin_expect(gt0 != 0, 0) ? sj_prof_now_ns() : 0;

  /* 3. Stock finish (0x3735c0) writes velocities back to btRigidBodies. */
  ((bt_solver_finish_fn)(g_opt_pie + DST_OFF_BT_SOLVER_FINISH))(
      solver_ptr, bodies, numBodies, solver_info);
  if (__builtin_expect(gt0 != 0, 0)) {
    uint64_t gt4 = sj_prof_now_ns();
    g_prof_phys.ns_giant_iters += gt3 - gt2;
    g_prof_phys.ns_giant_finish += gt4 - gt3;
  }
  return 1;

serial_fallback:
  if (used_par_setup) {
    ((bt_solver_setup_fn)(g_opt_pie + DST_OFF_BT_SOLVER_SETUP))(
        solver_ptr, bodies, numBodies, manifolds, numManifolds,
        NULL, 0, solver_info, debug_drawer);
  }
  ((bt_solver_setup_fn)(g_opt_pie + DST_OFF_BT_SOLVER_ITERS))(
      solver_ptr, bodies, numBodies, manifolds, numManifolds,
      NULL, 0, solver_info, debug_drawer);
  ((bt_solver_finish_fn)(g_opt_pie + DST_OFF_BT_SOLVER_FINISH))(
      solver_ptr, bodies, numBodies, solver_info);
  return 1;
}

static void sj_bt_build_and_process_islands_hook(void *mgr_ptr, void *dispatcher,
                                                 void *colWorld_ptr,
                                                 void *callback_ptr)
{
  typedef void (*build_islands_fn)(void *mgr, void *disp, void *colWorld);
  typedef void (*process_island_vfn)(void *cb, void **bodies, int numBodies,
                                     void **manifolds, int numManifolds,
                                     int islandId);
  uint8_t *mgr = (uint8_t *)mgr_ptr;
  uint8_t *cb = (uint8_t *)callback_ptr;
  uint8_t *cw = (uint8_t *)colWorld_ptr;
  int num_elems, num_mans;
  const int32_t *elems;
  void **col_objs;
  void **mans;
  int e_idx = 0, m_idx = 0;
  size_t total_bodies = 0, n_islands = 0;
  int n_par = 0, total_par_mans = 0;

  int n_cons = 0;
  int32_t cons_island_ids[64];

  if (!g_bt_mt_island_on || !g_bt_mt_pool || g_bt_mt_pool->num_threads < 2 ||
      !mgr || !cb || !cw || mgr[0x68] == 0 ||
      *(void **)cb != (void *)(g_opt_pie + DST_OFF_BT_INPLACE_ISLAND_VTBL) ||
      *(void **)(cb + 0x08) == NULL ||
      *(void **)(cb + 0x10) == NULL) {
    g_orig_bt_build_process_islands(mgr_ptr, dispatcher, colWorld_ptr, callback_ptr);
    return;
  }

  /* Opt 72A-2: Per-island constraint isolation! Only bail globally when
     n_cons > 64 or Opt 72A is disabled; otherwise solve constraint-free islands
     in full parallel and route only islands owning a btTypedConstraint serially. */
  n_cons = *(const int *)(cb + 0x20);
  if (n_cons != 0) {
    if (!g_opt_bt_phys_r29 || n_cons < 0 || n_cons > 64 ||
        *(void *const *)(cb + 0x18) == NULL) {
      g_orig_bt_build_process_islands(mgr_ptr, dispatcher, colWorld_ptr, callback_ptr);
      return;
    }
  }

  /* 1. Build Union-Find islands and collect active manifolds (stock 0x382390). */
  uint64_t bpi_t0 = __builtin_expect(g_opt_profile_cpp && g_prof_phys.active, 0) ? sj_prof_now_ns() : 0;
  ((build_islands_fn)(g_opt_pie + DST_OFF_BT_BUILD_ISLANDS))(
      mgr_ptr, dispatcher, colWorld_ptr);
  uint64_t bpi_t1 = __builtin_expect(bpi_t0 != 0, 0) ? sj_prof_now_ns() : 0;
  if (__builtin_expect(bpi_t0 != 0, 0)) {
    g_prof_phys.bpi_calls++;
    g_prof_phys.ns_bpi_build += bpi_t1 - bpi_t0;
  }

  num_elems = *(const int *)(mgr + 0x0c);
  num_mans  = *(const int *)(mgr + 0x2c);
  if (num_elems <= 0) {
    if (__builtin_expect(bpi_t0 != 0, 0))
      g_prof_phys.ns_bpi_total += sj_prof_now_ns() - bpi_t0;
    return;
  }

  elems = *(const int32_t *const *)(mgr + 0x18);
  mans  = *(void ***)(mgr + 0x38);
  col_objs = *(void ***)(cw + 0x18);

  /* 2. Sort manifolds by islandId ascending (matches 0x382bdc..0x382f0c).
     Opt 59C-2: O(M) stable counting sort (200-460us qsort -> ~12us!). */
  if (num_mans > 1 && mans) {
    int sorted = 0;
    if (g_opt_bullet_v4) {
      if ((size_t)num_mans > g_bt_man_sort_cap) {
        size_t ncap = (size_t)num_mans + 256u;
        int32_t *ni = (int32_t *)realloc(g_bt_man_ids, ncap * sizeof(int32_t));
        void **nt = (void **)realloc(g_bt_man_tmp, ncap * sizeof(void *));
        if (ni) g_bt_man_ids = ni;
        if (nt) g_bt_man_tmp = nt;
        if (ni && nt) g_bt_man_sort_cap = ncap;
      }
      if (!g_bt_man_counts) {
        g_bt_man_counts = (uint32_t *)malloc(65536u * sizeof(uint32_t));
        if (g_bt_man_counts) g_bt_man_counts_cap = 65536u;
      }
      if ((size_t)num_mans <= g_bt_man_sort_cap && g_bt_man_counts) {
        int mi;
        for (mi = 0; mi < num_mans; mi++)
          g_bt_man_ids[mi] = sj_bt_manifold_island_id(mans[mi]);
        sorted = sj_bt_counting_sort_manifolds(mans, num_mans, g_bt_man_ids,
                                               g_bt_man_tmp, g_bt_man_counts,
                                               g_bt_man_counts_cap);
      }
    }
    if (!sorted)
      qsort(mans, (size_t)num_mans, sizeof(void *), sj_bt_manifold_id_cmp);
  }
  if (__builtin_expect(bpi_t0 != 0, 0))
    g_prof_phys.ns_bpi_sort += sj_prof_now_ns() - bpi_t1;

  /* Ensure scratch capacity. */
  if ((size_t)num_elems > g_bt_isl_bodies_cap) {
    size_t ncap = (size_t)num_elems + 128u;
    void **nb = (void **)realloc(g_bt_isl_bodies, ncap * sizeof(void *));
    if (!nb) {
      g_orig_bt_build_process_islands(mgr_ptr, dispatcher, colWorld_ptr, callback_ptr);
      return;
    }
    g_bt_isl_bodies = nb;
    g_bt_isl_bodies_cap = ncap;
  }

  /* 3. Walk islands in lockstep (exact match to 0x382ab0..0x382ee8). */
  while (e_idx < num_elems) {
    int island_id = elems[e_idx * 2];
    int b_start = (int)total_bodies;
    int all_sleeping = 1;
    int m_start = m_idx, m_cnt = 0;

    while (e_idx < num_elems && elems[e_idx * 2] == island_id) {
      int obj_idx = elems[e_idx * 2 + 1];
      uint8_t *co = (uint8_t *)col_objs[obj_idx];
      int act = *(const int *)(co + 0xec);
      g_bt_isl_bodies[total_bodies++] = co;
      if (act != 2 && act != 5)
        all_sleeping = 0;
      e_idx++;
    }

    if (m_idx < num_mans && sj_bt_manifold_island_id(mans[m_idx]) == island_id) {
      int m_end = m_idx + 1;
      while (m_end < num_mans && sj_bt_manifold_island_id(mans[m_end]) == island_id)
        m_end++;
      m_cnt = m_end - m_idx;
      m_idx = m_end;
    }

    if (!all_sleeping) {
      int has_kin = 0;
      int k;
      for (k = 0; k < m_cnt; k++) {
        const uint8_t *mm = (const uint8_t *)mans[m_start + k];
        const uint8_t *b0 = *(const uint8_t *const *)(mm + 0x308);
        const uint8_t *b1 = *(const uint8_t *const *)(mm + 0x310);
        if (((*(const uint32_t *)(b0 + 0xe0) | *(const uint32_t *)(b1 + 0xe0)) & 0x2u) != 0) {
          has_kin = 1;
          break;
        }
      }

      if (n_islands == g_bt_isl_descs_cap) {
        size_t ncap = (g_bt_isl_descs_cap > 0) ? (g_bt_isl_descs_cap * 2u) : 128u;
        SjBtIslandDesc *nd = (SjBtIslandDesc *)realloc(
            g_bt_isl_descs, ncap * sizeof(SjBtIslandDesc));
        if (!nd) break;
        g_bt_isl_descs = nd;
        g_bt_isl_descs_cap = ncap;
      }
      {
        SjBtIslandDesc *d = &g_bt_isl_descs[n_islands++];
        d->body_off = b_start;
        d->body_cnt = (int)total_bodies - b_start;
        d->man_off = m_start;
        d->man_cnt = m_cnt;
        d->island_id = island_id;
        d->has_kinematic = has_kin;
        if (__builtin_expect(bpi_t0 != 0, 0)) {
          g_prof_phys.bpi_n_isl++;
          g_prof_phys.bpi_total_mans += (uint32_t)m_cnt;
          if ((uint32_t)m_cnt > g_prof_phys.bpi_max_mans)
            g_prof_phys.bpi_max_mans = (uint32_t)m_cnt;
        }
        if (!has_kin) {
          n_par++;
          total_par_mans += m_cnt;
        }
      }
    }
  }

  /* Opt 72A-2: Extract btTypedConstraint island IDs (matching 0x365819..0x36583a)
     and mark ONLY islands owning a constraint as serial (has_kinematic = 1). */
  if (n_cons > 0 && n_islands > 0u) {
    void *const *cons = *(void *const *const *)(cb + 0x18);
    int ci;
    size_t ii;
    for (ci = 0; ci < n_cons; ci++) {
      const uint8_t *con = (const uint8_t *)cons[ci];
      const uint8_t *rbA = *(const uint8_t *const *)(con + 0x28);
      const uint8_t *rbB = *(const uint8_t *const *)(con + 0x30);
      int32_t cid = *(const int32_t *)(rbA + 0xe4);
      if (cid < 0)
        cid = *(const int32_t *)(rbB + 0xe4);
      cons_island_ids[ci] = cid;
    }
    for (ii = 0u; ii < n_islands; ii++) {
      SjBtIslandDesc *d = &g_bt_isl_descs[ii];
      int32_t iid = d->island_id;
      uint8_t hk = (uint8_t)d->has_kinematic;
      if (sj_bt_mark_constraint_islands_r29(cons_island_ids, n_cons, &iid, &hk, 1u) > 0) {
        d->has_kinematic = 1;
        n_par--;
        total_par_mans -= d->man_cnt;
      }
    }
  }

  /* 4. Opt 55D + Opt 48A:
     - Solve any giant non-kinematic island (man_cnt >= 96) with ALL threads via
       graph-colored parallel constraint solver (fixes 3-idle-threads bottleneck!).
     - Dispatch remaining non-kinematic islands in parallel via LPT if >= 2 islands
       and >= 24 manifolds, else serially. */
  {
    void *const *cb_vtbl = *(void *const *const *)cb;
    process_island_vfn proc_isl =
        (process_island_vfn)cb_vtbl[0x10 / sizeof(void *)];
    void *main_solver = *(void **)(cb + 0x10);
    const void *solver_info = *(const void *const *)(cb + 0x08);
    void *debug_drawer = *(void **)(cb + 0x28);
    int nw = g_bt_mt_pool->num_threads;
    int n_small_par = 0, total_small_mans = 0;
    size_t i;

    if (g_opt_bullet_solver_mt && g_bt_solver_mt_ok) {
      for (i = 0; i < n_islands; i++) {
        SjBtIslandDesc *d = &g_bt_isl_descs[i];
        int use_giant = g_opt_bullet_v4
            ? sj_bt_should_parallel_giant_island_v2(d->man_cnt, d->has_kinematic,
                                                    nw, total_par_mans)
            : sj_bt_should_parallel_giant_island(d->man_cnt, d->has_kinematic, nw);
        if (use_giant) {
          if (sj_bt_solve_giant_island_mt(
                  main_solver,
                  (d->body_cnt > 0) ? (g_bt_isl_bodies + d->body_off) : NULL,
                  d->body_cnt,
                  (d->man_cnt > 0) ? (mans + d->man_off) : NULL,
                  d->man_cnt, solver_info, debug_drawer)) {
            d->has_kinematic = 2; /* mark solved */
            continue;
          }
        }
        if (d->has_kinematic == 0) {
          n_small_par++;
          total_small_mans += d->man_cnt;
        }
      }
    } else {
      n_small_par = n_par;
      total_small_mans = total_par_mans;
    }

    if (sj_bt_should_parallel_islands(n_small_par, total_small_mans)) {
      int p = 0;
      if ((size_t)n_small_par > g_bt_isl_par_cap) {
        size_t ncap = (size_t)n_small_par + 64u;
        int *mc = (int *)realloc(g_bt_isl_man_cnts, ncap * sizeof(int));
        int *wk = (int *)realloc(g_bt_isl_workers, ncap * sizeof(int));
        int *pi = (int *)realloc(g_bt_isl_par_idx, ncap * sizeof(int));
        if (mc) g_bt_isl_man_cnts = mc;
        if (wk) g_bt_isl_workers = wk;
        if (pi) g_bt_isl_par_idx = pi;
        if (mc && wk && pi) g_bt_isl_par_cap = ncap;
      }

      if ((size_t)n_small_par <= g_bt_isl_par_cap) {
        SjBtIslandJob ijob;
        for (i = 0; i < n_islands; i++) {
          if (g_bt_isl_descs[i].has_kinematic == 0) {
            g_bt_isl_par_idx[p] = (int)i;
            g_bt_isl_man_cnts[p] = g_bt_isl_descs[i].man_cnt;
            p++;
          }
        }
        sj_bt_partition_islands_lpt(g_bt_isl_man_cnts, n_small_par,
                                    nw, g_bt_isl_workers);
        ijob.bodies_flat = g_bt_isl_bodies;
        ijob.manifolds = mans;
        ijob.descs = g_bt_isl_descs;
        ijob.par_indices = g_bt_isl_par_idx;
        ijob.worker_of_par = g_bt_isl_workers;
        ijob.n_par = n_small_par;
        ijob.solver_info = solver_info;
        ijob.debug_drawer = debug_drawer;
        ijob.dispatcher = *(void **)(cb + 0x30);
        {
          uint64_t sm0 = __builtin_expect(bpi_t0 != 0, 0) ? sj_prof_now_ns() : 0;
          sj_bt_pool_run(g_bt_mt_pool, sj_bt_island_worker_fn, &ijob);
          if (__builtin_expect(sm0 != 0, 0)) {
            g_prof_phys.bpi_small_mt++;
            g_prof_phys.ns_small_isl += sj_prof_now_ns() - sm0;
          }
        }

        /* Solve any kinematic islands serially on main thread. */
        {
          uint64_t km0 = __builtin_expect(bpi_t0 != 0, 0) ? sj_prof_now_ns() : 0;
          for (i = 0; i < n_islands; i++) {
            const SjBtIslandDesc *d = &g_bt_isl_descs[i];
            if (d->has_kinematic == 1) {
              if (__builtin_expect(km0 != 0, 0)) g_prof_phys.bpi_kin_isl++;
              proc_isl(cb, g_bt_isl_bodies + d->body_off, d->body_cnt,
                       (d->man_cnt > 0) ? (mans + d->man_off) : NULL,
                       d->man_cnt, d->island_id);
            }
          }
          if (__builtin_expect(km0 != 0, 0))
            g_prof_phys.ns_kin_isl += sj_prof_now_ns() - km0;
        }
        if (__builtin_expect(bpi_t0 != 0, 0))
          g_prof_phys.ns_bpi_total += sj_prof_now_ns() - bpi_t0;
        return;
      }
    }

    /* Serial fallback for remaining unsolved islands. */
    for (i = 0; i < n_islands; i++) {
      const SjBtIslandDesc *d = &g_bt_isl_descs[i];
      if (d->has_kinematic != 2) {
        uint64_t st0 = __builtin_expect(bpi_t0 != 0, 0) ? sj_prof_now_ns() : 0;
        proc_isl(cb, g_bt_isl_bodies + d->body_off, d->body_cnt,
                 (d->man_cnt > 0) ? (mans + d->man_off) : NULL,
                 d->man_cnt, d->island_id);
        if (__builtin_expect(st0 != 0, 0)) {
          uint64_t sd = sj_prof_now_ns() - st0;
          if (d->has_kinematic == 1) {
            g_prof_phys.bpi_kin_isl++;
            g_prof_phys.ns_kin_isl += sd;
          } else {
            g_prof_phys.ns_small_isl += sd;
          }
        }
      }
    }
    if (__builtin_expect(bpi_t0 != 0, 0))
      g_prof_phys.ns_bpi_total += sj_prof_now_ns() - bpi_t0;
  }
}

