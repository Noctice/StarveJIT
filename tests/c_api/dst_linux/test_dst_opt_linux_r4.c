/*
** Standalone C unit tests for StarveJIT Linux Server C++ Engine Optimizations
** (Round 4: Opts 14-19 + regression coverage for Opts 2, 5, 7, 10).
**
** Compile & run:
**   gcc -O2 -Wall -Wextra -Werror -DSTARVEJIT_OPT_UNIT_TEST \
**       -Idst dst/sj_dst_opt_linux.c tests/c_api/test_dst_opt_linux_r4.c \
**       -lm -o /tmp/test_dst_opt_r4 && /tmp/test_dst_opt_r4
*/

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sj_dst_opt_linux.h"

#define TEST_ASSERT(cond) do { \
  if (!(cond)) { \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    exit(1); \
  } \
} while (0)

static uint64_t g_rng = 0x9e3779b97f4a7c15ULL;
static uint32_t next_u32(void)
{
  uint64_t x = g_rng;
  x ^= x >> 12;
  x ^= x << 25;
  x ^= x >> 27;
  g_rng = x;
  return (uint32_t)((x * 2685821657736338717ULL) >> 32);
}

/* =========================================================================
** Opt 14: cSimulation::FixedUpdate Backlog Pacing Tests
** ========================================================================= */

static void test_opt14_fixed_update_pacing(void)
{
  const float TICK_DT = 0.03333333507180214f;
  const float MAX_IN  = 0.13333334028720856f;
  SjFixedUpdatePacer pacer = { NULL, 0.0f };
  int sim_a = 1, sim_b = 2;

  /* 1. Steady-state 60Hz passthrough (no spike -> zero backlog, exact dt). */
  {
    float dt60 = 1.0f / 60.0f;
    float out = sj_fixed_update_pace(&pacer, &sim_a, dt60, 1.0f, 0.01f, 0.01f, 0);
    TEST_ASSERT(fabsf(out - dt60) < 1e-7f);
    TEST_ASSERT(pacer.backlog == 0.0f);
  }

  /* 2. Stall dt=0.145f (clamped to 4/30=0.13333334f): must yield <= 1 sim tick
        AND <= 1 physics step per 60Hz frame, draining cleanly with 0 dropped ticks. */
  {
    SjFixedUpdatePacer p = { NULL, 0.0f };
    float sim_acc = 0.0f, static_acc = 0.0f;
    double total_in = 0.0, total_out = 0.0;
    int total_ticks = 0;
    int frame;

    for (frame = 0; frame < 16; frame++) {
      float in_dt = (frame == 0) ? 0.145f : (1.0f / 60.0f);
      float clamped_in = (in_dt > MAX_IN) ? MAX_IN : in_dt;
      float step = sj_fixed_update_pace(&p, &sim_a, in_dt, 1.0f,
                                        sim_acc, static_acc, 0);
      total_in += (double)clamped_in;
      total_out += (double)step;

      /* Verify UpdatePhysics runs AT MOST ONCE (step * time_scale <= TICK_DT). */
      TEST_ASSERT(step <= TICK_DT);

      sim_acc += step;
      static_acc += step;
      int ticks_this_frame = 0;
      while (sim_acc >= TICK_DT) {
        sim_acc -= TICK_DT;
        ticks_this_frame++;
      }
      int static_this_frame = 0;
      while (static_acc >= TICK_DT) {
        static_acc -= TICK_DT;
        static_this_frame++;
      }
      TEST_ASSERT(ticks_this_frame <= 1);
      TEST_ASSERT(static_this_frame <= 1);
      total_ticks += ticks_this_frame;
    }
    /* After 16 60Hz frames, backlog from 0.1333s stall is completely drained! */
    TEST_ASSERT(p.backlog == 0.0f);
    TEST_ASSERT(fabs(total_in - total_out) < 1e-5);
    TEST_ASSERT(total_ticks == (int)floor(total_in / (double)TICK_DT + 1e-6));
  }

  /* 3. Non-unit time_scale:
        - time_scale > 1.01f (e.g. TheSim:SetTimeScale(2)) clears backlog and
          passes dt directly so accelerated simulation is NEVER throttled!
        - time_scale <= 1.01f (e.g. 0.5x slow motion) respects scaled budget. */
  {
    SjFixedUpdatePacer p = { NULL, 0.0f };
    /* Prime non-zero backlog at 1.0x, then switch to 2.0x -> clears backlog & passes dt directly */
    (void)sj_fixed_update_pace(&p, &sim_a, 0.12f, 1.0f, 0.0f, 0.0f, 0);
    TEST_ASSERT(p.backlog > 0.05f);
    float step = sj_fixed_update_pace(&p, &sim_a, 0.033333335f, 2.0f, 0.0f, 0.0f, 0);
    TEST_ASSERT(fabsf(step - 0.033333335f) < 1e-7f);
    TEST_ASSERT(p.backlog == 0.0f);

    /* Large dt at time_scale = 2.0f passes through untouched (never throttled) */
    float step_hi = sj_fixed_update_pace(&p, &sim_a, 0.10f, 2.0f, 0.0f, 0.0f, 0);
    TEST_ASSERT(fabsf(step_hi - 0.10f) < 1e-7f);
    TEST_ASSERT(p.backlog == 0.0f);

    /* Boundary check: 1.01f still paces; 1.02f passes through */
    float step_b1 = sj_fixed_update_pace(&p, &sim_a, 0.10f, 1.01f, 0.0f, 0.0f, 0);
    TEST_ASSERT(step_b1 * 1.01f <= TICK_DT);
    TEST_ASSERT(p.backlog > 0.05f);
    float step_b2 = sj_fixed_update_pace(&p, &sim_a, 0.10f, 1.02f, 0.0f, 0.0f, 0);
    TEST_ASSERT(fabsf(step_b2 - 0.10f) < 1e-7f);
    TEST_ASSERT(p.backlog == 0.0f);

    /* time_scale = 0.5x: 0.05s raw -> 0.025s scaled < max_scaled -> full passthrough */
    SjFixedUpdatePacer p2 = { NULL, 0.0f };
    float step2 = sj_fixed_update_pace(&p2, &sim_a, 0.05f, 0.5f, 0.0f, 0.0f, 0);
    TEST_ASSERT(fabsf(step2 - 0.05f) < 1e-6f);
    TEST_ASSERT(p2.backlog == 0.0f);

    /* time_scale = 0.5x: 0.10s raw -> 0.05s scaled > max_scaled -> paced with zero drift */
    float step3 = sj_fixed_update_pace(&p2, &sim_a, 0.10f, 0.5f, 0.0f, 0.0f, 0);
    TEST_ASSERT(step3 * 0.5f <= TICK_DT);
    TEST_ASSERT(fabsf((step3 + p2.backlog) - 0.10f) < 1e-6f);
  }

  /* 4. Pause/reset and sim switch clear backlog; time_scale <= 0 passes through. */
  {
    SjFixedUpdatePacer p = { NULL, 0.0f };
    (void)sj_fixed_update_pace(&p, &sim_a, 0.12f, 1.0f, 0.0f, 0.0f, 0);
    TEST_ASSERT(p.backlog > 0.05f);

    float out_p = sj_fixed_update_pace(&p, &sim_a, 0.05f, 1.0f, 0.0f, 0.0f, 1);
    TEST_ASSERT(p.backlog == 0.0f);
    TEST_ASSERT(fabsf(out_p - 0.05f) < 1e-6f);

    (void)sj_fixed_update_pace(&p, &sim_a, 0.12f, 1.0f, 0.0f, 0.0f, 0);
    TEST_ASSERT(p.backlog > 0.05f);
    /* Switch sim pointer -> resets backlog */
    float out_b = sj_fixed_update_pace(&p, &sim_b, 0.016f, 1.0f, 0.0f, 0.0f, 0);
    TEST_ASSERT(fabsf(out_b - 0.016f) < 1e-6f);
    TEST_ASSERT(p.backlog == 0.0f);

    /* Negative / zero time_scale and NaN dt */
    float out_z = sj_fixed_update_pace(&p, &sim_b, 0.05f, 0.0f, 0.0f, 0.0f, 0);
    TEST_ASSERT(fabsf(out_z - 0.05f) < 1e-6f);
    float nan_v = NAN;
    float out_nan = sj_fixed_update_pace(&p, &sim_b, nan_v, 1.0f, 0.0f, 0.0f, 0);
    TEST_ASSERT(isnan(out_nan));
    TEST_ASSERT(p.backlog == 0.0f);
  }

  /* 5. Backlog cap prevents runaway buffering during extreme consecutive stalls. */
  {
    SjFixedUpdatePacer p = { NULL, 0.0f };
    int i;
    for (i = 0; i < 20; i++) {
      float step = sj_fixed_update_pace(&p, &sim_a, 0.50f, 1.0f, 0.0f, 0.0f, 0);
      TEST_ASSERT(step <= TICK_DT);
      TEST_ASSERT(p.backlog <= 0.2666667f);
    }
  }

  /* 6. 1000-tick zero-drift test with periodic 100ms stalls. */
  {
    SjFixedUpdatePacer p = { NULL, 0.0f };
    float p_sim_acc = 0.0f, p_sta_acc = 0.0f;
    float s_sim_acc = 0.0f;
    int paced_ticks = 0, stock_ticks = 0;
    int f;
    for (f = 0; f < 2200; f++) {
      /* Periodic 100ms stall every 50 frames (except last 100 frames to drain). */
      float in_dt = (f < 2100 && (f % 50) == 25) ? 0.100f : (1.0f / 60.0f);
      float step = sj_fixed_update_pace(&p, &sim_a, in_dt, 1.0f,
                                        p_sim_acc, p_sta_acc, 0);
      TEST_ASSERT(step <= TICK_DT);
      p_sim_acc += step;
      p_sta_acc += step;
      int n = 0;
      while (p_sim_acc >= TICK_DT) { p_sim_acc -= TICK_DT; n++; }
      while (p_sta_acc >= TICK_DT) { p_sta_acc -= TICK_DT; }
      TEST_ASSERT(n <= 1);
      paced_ticks += n;

      s_sim_acc += in_dt;
      while (s_sim_acc >= TICK_DT) { s_sim_acc -= TICK_DT; stock_ticks++; }
    }
    TEST_ASSERT(p.backlog == 0.0f);
    TEST_ASSERT(paced_ticks > 1000);
    TEST_ASSERT(paced_ticks == stock_ticks);
    TEST_ASSERT(fabsf(p_sim_acc - s_sim_acc) < 1e-3f);
  }

  printf("[PASS] Opt 14: FixedUpdate backlog pacing (6 subtests, >1000 ticks 0-drift)\n");
}

/* =========================================================================
** Opt 16: mAwakeEntities O(1) Hash-Index Tests
** ========================================================================= */

static void test_opt16_awake_index(void)
{
  const size_t N = 2000;
  uint8_t *pool = (uint8_t *)calloc(N, 16);
  void **vec = (void **)calloc(N, sizeof(void *));
  void **vec_end = vec;
  SjAwakeIndex ai;
  int mgr_dummy = 42;
  size_t i;

  TEST_ASSERT(pool && vec);
  sj_awake_idx_init(&ai, &mgr_dummy);

  /* 1. Add N entities and verify contains + absence */
  for (i = 0; i < N; i++) {
    void *e = pool + i * 16;
    TEST_ASSERT(!sj_awake_idx_contains(&ai, (void *const *)vec, (size_t)(vec_end - vec), e));
    *vec_end++ = e;
    sj_awake_idx_record_add(&ai, e, (uint32_t)i);
    TEST_ASSERT(sj_awake_idx_contains(&ai, (void *const *)vec, (size_t)(vec_end - vec), e));
  }
  TEST_ASSERT((size_t)(vec_end - vec) == N);

  /* 2. Remove first, middle, last, and duplicate remove */
  void *e0 = pool + 0 * 16;
  void *em = pool + (N / 2) * 16;
  void *el = pool + (N - 1) * 16;
  TEST_ASSERT(sj_awake_idx_remove(&ai, vec, &vec_end, e0) == 1);
  TEST_ASSERT(sj_awake_idx_remove(&ai, vec, &vec_end, e0) == 0);
  TEST_ASSERT(sj_awake_idx_remove(&ai, vec, &vec_end, em) == 1);
  TEST_ASSERT(sj_awake_idx_remove(&ai, vec, &vec_end, el) == 1);
  TEST_ASSERT((size_t)(vec_end - vec) == N - 3);

  /* Verify every remaining vector element is indexed at its exact slot */
  size_t cur_len = (size_t)(vec_end - vec);
  for (i = 0; i < cur_len; i++) {
    TEST_ASSERT(sj_awake_idx_contains(&ai, (void *const *)vec, cur_len, vec[i]) == 1);
  }
  TEST_ASSERT(sj_awake_idx_contains(&ai, (void *const *)vec, cur_len, e0) == 0);
  TEST_ASSERT(sj_awake_idx_contains(&ai, (void *const *)vec, cur_len, em) == 0);
  TEST_ASSERT(sj_awake_idx_contains(&ai, (void *const *)vec, cur_len, el) == 0);

  /* 3. Simulate external mutation desync -> automatic self-healing rebuild */
  vec_end -= 10; /* externally dropped last 10 entries without notifying ai */
  void *target = vec[5];
  TEST_ASSERT(sj_awake_idx_remove(&ai, vec, &vec_end, target) == 1);
  TEST_ASSERT(ai.tracked_count == (size_t)(vec_end - vec));
  TEST_ASSERT(sj_awake_idx_contains(&ai, (void *const *)vec, (size_t)(vec_end - vec), target) == 0);

  /* 4. Randomized drain to empty */
  while (vec_end > vec) {
    size_t len = (size_t)(vec_end - vec);
    size_t pick = next_u32() % len;
    void *ent = vec[pick];
    TEST_ASSERT(sj_awake_idx_remove(&ai, vec, &vec_end, ent) == 1);
    TEST_ASSERT(sj_awake_idx_remove(&ai, vec, &vec_end, ent) == 0);
  }
  TEST_ASSERT(ai.tracked_count == 0);
  TEST_ASSERT(ai.size == 0);

  sj_awake_idx_free(&ai);
  free(vec);
  free(pool);
  printf("[PASS] Opt 16: mAwakeEntities O(1) index (add, swap-pop, self-heal, random drain)\n");
}

/* =========================================================================
** Opt 17: SpatialHash Zero-Copy Cell Binary Search Tests
** ========================================================================= */

static void test_opt17_spatial_hash(void)
{
  SjSpatialCell cells[100];
  int dummy_ents[100];
  void *ptrs[100];
  size_t n = 0;
  int x, z;

  /* Empty lookup */
  memset(cells, 0, sizeof(cells));
  TEST_ASSERT(sj_spatial_find_cell(cells, cells, 0, 0) == NULL);

  /* Build sorted grid (-4..4, -4..4) with gaps (skip x+z == 0) */
  for (x = -4; x <= 4; x++) {
    for (z = -4; z <= 4; z++) {
      if ((x + z) == 0) continue;
      ptrs[n] = &dummy_ents[n];
      cells[n].cx = x;
      cells[n].cz = z;
      cells[n].begin = &ptrs[n];
      cells[n].end = &ptrs[n] + 1;
      cells[n].cap = &ptrs[n] + 1;
      n++;
    }
  }

  for (x = -6; x <= 6; x++) {
    for (z = -6; z <= 6; z++) {
      const SjSpatialCell *c = sj_spatial_find_cell(cells, cells + n, x, z);
      int expect = (x >= -4 && x <= 4 && z >= -4 && z <= 4 && (x + z) != 0);
      if (expect) {
        TEST_ASSERT(c != NULL);
        TEST_ASSERT(c->cx == x && c->cz == z);
        TEST_ASSERT(c->end - c->begin == 1);
      } else {
        TEST_ASSERT(c == NULL);
      }
    }
  }

  printf("[PASS] Opt 17: SpatialHash zero-copy cell binary search (exact hit/miss grid)\n");
}

/* =========================================================================
** Opt 18: Deferred cPhysicsComponent Broadphase Queue & Active-State Tests
** ========================================================================= */

static void test_opt18_phys_defer(void)
{
  const size_t N = 512;
  uint8_t *pool = (uint8_t *)calloc(N, 32);
  uint8_t present[512];
  SjPhysDeferQueue q;
  size_t i, expected_cnt = 0;

  TEST_ASSERT(pool != NULL);
  memset(present, 0, sizeof(present));
  sj_phys_defer_init(&q);

  /* 1. Interleaved randomized add / duplicate add / remove / pop (5000 ops) */
  for (i = 0; i < 5000; i++) {
    uint32_t op = next_u32() % 10;
    size_t idx = next_u32() % N;
    void *p = pool + idx * 32;

    if (op < 5) {
      /* add */
      TEST_ASSERT(sj_phys_defer_add(&q, p) == 1);
      if (!present[idx]) {
        present[idx] = 1;
        expected_cnt++;
      }
      TEST_ASSERT(sj_phys_defer_contains(&q, p) == 1);
    } else if (op < 8) {
      /* remove */
      int r = sj_phys_defer_remove(&q, p);
      TEST_ASSERT(r == (int)present[idx]);
      if (present[idx]) {
        present[idx] = 0;
        expected_cnt--;
      }
      TEST_ASSERT(sj_phys_defer_contains(&q, p) == 0);
    } else {
      /* pop */
      void *popped = sj_phys_defer_pop(&q);
      if (expected_cnt == 0) {
        TEST_ASSERT(popped == NULL);
      } else {
        TEST_ASSERT(popped != NULL);
        size_t pidx = (size_t)((uint8_t *)popped - pool) / 32;
        TEST_ASSERT(pidx < N && present[pidx] == 1);
        present[pidx] = 0;
        expected_cnt--;
        TEST_ASSERT(sj_phys_defer_contains(&q, popped) == 0);
      }
    }
    TEST_ASSERT(q.cnt == expected_cnt);
  }

  /* Verify exact membership against reference bitmask */
  for (i = 0; i < N; i++) {
    TEST_ASSERT(sj_phys_defer_contains(&q, pool + i * 32) == (int)present[i]);
  }
  while (sj_phys_defer_pop(&q) != NULL) {
    expected_cnt--;
  }
  TEST_ASSERT(expected_cnt == 0 && q.cnt == 0);
  sj_phys_defer_free(&q);
  free(pool);

  /* 2. Linux Build 765779 active-state / in-world predicates */
  {
    uint8_t phys[0xc0];
    uint8_t body[0x100];
    uint8_t ent[0x200];
    int dummy_handle = 1, dummy_parent = 2;

    memset(phys, 0, sizeof(phys));
    memset(body, 0, sizeof(body));
    memset(ent, 0, sizeof(ent));

    /* Missing body/ent/active -> false */
    TEST_ASSERT(sj_phys_should_be_active(phys) == 0);
    TEST_ASSERT(sj_phys_should_be_in_world(phys) == 0);

    *(void **)(phys + 0x18) = ent;
    *(void **)(phys + 0x78) = body;
    phys[0xa4] = 1; /* active = true */
    TEST_ASSERT(sj_phys_should_be_active(phys) == 1);
    TEST_ASSERT(sj_phys_should_be_in_world(phys) == 1);

    /* Already has m_broadphaseHandle at body+0xc0 -> should_be_in_world == 0 */
    *(void **)(body + 0xc0) = &dummy_handle;
    TEST_ASSERT(sj_phys_should_be_active(phys) == 1);
    TEST_ASSERT(sj_phys_should_be_in_world(phys) == 0);
    *(void **)(body + 0xc0) = NULL;

    /* Sleeping entity (ent+0x1ac = 1) -> inactive unless forceActive or dontRemoveOnSleep */
    ent[0x1ac] = 1;
    TEST_ASSERT(sj_phys_should_be_active(phys) == 0);
    phys[0xa5] = 1; /* dontRemoveOnSleep */
    TEST_ASSERT(sj_phys_should_be_active(phys) == 1);
    phys[0xa5] = 0;
    *(uint16_t *)(phys + 0xa6) = 1; /* forceActive */
    TEST_ASSERT(sj_phys_should_be_active(phys) == 1);

    /* Attached to parent (ent+0x88 != NULL) -> always inactive */
    *(void **)(ent + 0x88) = &dummy_parent;
    TEST_ASSERT(sj_phys_should_be_active(phys) == 0);
    TEST_ASSERT(sj_phys_should_be_in_world(phys) == 0);
  }

  printf("[PASS] Opt 18: Deferred physics queue (5000 ops + exact active-state truth table)\n");
}

/* =========================================================================
** Opt 19 RAM Shrink + Existing Opts 2, 5, 7, 10 Regression Tests
** ========================================================================= */

typedef struct MockRbNode {
  int32_t color;
  int32_t pad;
  struct MockRbNode *parent;
  struct MockRbNode *left;
  struct MockRbNode *right;
  uint32_t hash;
  uint32_t pad2;
  uint8_t *val;
} MockRbNode;

static void test_opt19_and_regressions(void)
{
  /* Opt 19 RAM shrink verification */
  TEST_ASSERT(SJ_NV_MAX_VARS == 256u);
  TEST_ASSERT(SJ_NV_MASK_WORDS == 4u);
  TEST_ASSERT(sizeof(SjEntNetCache) <= 200u);

  /* Opt 2: sj_mat4_mul aliasing-safe SSE2 */
  {
    float a[16], b[16], out[16], ref[16];
    int i, j, k;
    for (i = 0; i < 16; i++) {
      a[i] = (float)(i + 1) * 0.5f;
      b[i] = (float)(16 - i) * 0.25f;
    }
    for (i = 0; i < 4; i++) {
      for (j = 0; j < 4; j++) {
        float s = 0.0f;
        for (k = 0; k < 4; k++) s += a[i * 4 + k] * b[k * 4 + j];
        ref[i * 4 + j] = s;
      }
    }
    sj_mat4_mul(out, a, b);
    for (i = 0; i < 16; i++) TEST_ASSERT(fabsf(out[i] - ref[i]) < 1e-5f);
    /* In-place aliasing out == a */
    float a_copy[16];
    memcpy(a_copy, a, sizeof(a));
    sj_mat4_mul(a_copy, a_copy, b);
    for (i = 0; i < 16; i++) TEST_ASSERT(fabsf(a_copy[i] - ref[i]) < 1e-5f);
  }

  /* Opt 5: Bullet pair adjacency index */
  {
    SjBtAdjIndex adj;
    int p0 = 0, p1 = 1, p2 = 2, cache = 9;
    sj_bt_adj_init(&adj, &cache);
    sj_bt_adj_on_add(&adj, 0, &p0, &p1);
    sj_bt_adj_on_add(&adj, 1, &p1, &p2);
    TEST_ASSERT(sj_bt_adj_head(&adj, &p0) == 0);
    TEST_ASSERT(sj_bt_adj_head(&adj, &p1) == 1);
    TEST_ASSERT(sj_bt_adj_next(&adj, 1, &p1) == 0);
    sj_bt_adj_on_remove(&adj, 0, 1); /* swap idx 1 -> 0 */
    TEST_ASSERT(sj_bt_adj_head(&adj, &p0) == -1);
    TEST_ASSERT(sj_bt_adj_head(&adj, &p1) == 0);
    TEST_ASSERT(sj_bt_adj_head(&adj, &p2) == 0);
    sj_bt_adj_free(&adj);
  }

  /* Opt 7: GetEntityByGUID safeguarded interpolation search */
  {
    uint8_t ents[64][16];
    uint8_t *ptrs[64];
    int i;
    for (i = 0; i < 64; i++) {
      memset(ents[i], 0, sizeof(ents[i]));
      *(uint32_t *)(ents[i] + 0x8) = (uint32_t)(100000 + i * 7);
      ptrs[i] = ents[i];
    }
    for (i = 0; i < 64; i++) {
      TEST_ASSERT(sj_search_entity_vec(ptrs, ptrs + 64, (uint32_t)(100000 + i * 7)) == ents[i]);
      TEST_ASSERT(sj_search_entity_vec(ptrs, ptrs + 64, (uint32_t)(100000 + i * 7 + 1)) == NULL);
    }
    TEST_ASSERT(sj_search_entity_vec(ptrs, ptrs + 64, 99999u) == NULL);
  }

  /* Opt 10: NetVar bitset + zero-bits raw + >256 fallback */
  {
    uint8_t buf[16];
    memset(buf, 0xff, sizeof(buf));
    uint32_t bits_used = 3;
    sj_bs_write_zero_bits_raw(&bits_used, buf, 13); /* bits 3..15 -> byte 1 zeroed */
    TEST_ASSERT(bits_used == 16);
    TEST_ASSERT(buf[0] == 0xff);
    TEST_ASSERT(buf[1] == 0x00);

    uint8_t ent[0x1c0];
    uint8_t nv0[0x40], nv1[0x40];
    MockRbNode n0, n1;
    SjEntNetCache c;
    memset(ent, 0, sizeof(ent));
    memset(nv0, 0, sizeof(nv0));
    memset(nv1, 0, sizeof(nv1));
    memset(&n0, 0, sizeof(n0));
    memset(&n1, 0, sizeof(n1));
    memset(&c, 0, sizeof(c));

    MockRbNode *hdr = (MockRbNode *)(ent + 0x180);
    n0.parent = hdr; n0.right = &n1; n0.val = nv0;
    n1.parent = &n0; n1.val = nv1;
    *(MockRbNode **)(ent + 0x190) = &n0;
    *(uint64_t *)(ent + 0x1a0) = 2;

    nv0[0x08] = 0x03; /* dirty + event */
    nv1[0x08] = 0x00;
    TEST_ASSERT(sj_ent_cache_rebuild(ent, &c) == 1);
    TEST_ASSERT(c.count == 2 && c.mask_words == 1);
    TEST_ASSERT(c.dirty_mask[0] == 1ULL);
    TEST_ASSERT(c.event_mask[0] == 1ULL);

    sj_ent_cache_on_set(&c, nv1);
    nv1[0x08] = 0x03;
    TEST_ASSERT(c.dirty_mask[0] == 3ULL);

    uint8_t ent_dirty = 0x02, ent_ever = 0x00;
    sj_ent_cache_on_post_serialize_fast(&c, &ent_dirty, &ent_ever);
    TEST_ASSERT(ent_dirty == 0x00 && ent_ever == 0x02);
    TEST_ASSERT((nv0[0x08] & 0x02) == 0 && (nv1[0x08] & 0x02) == 0);

    sj_ent_cache_on_set_pristine(&c);
    TEST_ASSERT(c.dirty_mask[0] == 0 && c.nondefault_mask[0] == 0);

    /* >256 netvars cleanly returns 0 (fallback to original) */
    *(uint64_t *)(ent + 0x1a0) = 257;
    TEST_ASSERT(sj_ent_cache_rebuild(ent, &c) == 0);

    sj_ent_cache_free_vars(&c);
  }

  printf("[PASS] Opt 19 RAM shrink + Opts 2, 5, 7, 10 regressions\n");
}

int main(void)
{
  test_opt14_fixed_update_pacing();
  test_opt16_awake_index();
  test_opt17_spatial_hash();
  test_opt18_phys_defer();
  test_opt19_and_regressions();
  printf("ALL TRACK 4B LINUX SERVER OPT UNIT TESTS PASSED!\n");
  return 0;
}
