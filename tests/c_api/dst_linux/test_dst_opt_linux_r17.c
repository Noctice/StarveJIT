/*
** Standalone ASan/UBSan unit tests for Track 17B (Round 17, Opts 60A-60E)
** Linux Server C++ engine precision optimizations in dst/sj_dst_opt_linux.c.
*/

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STARVEJIT_OPT_UNIT_TEST 1
#include "sj_dst_opt_linux.h"

#define CLASSIFIED_HASH 0x321a0c13U

/* ------------------------------------------------------------------------- */
/* 1. Opt 60A: FindEntities tag-set helpers, CLASSIFIED rule, sort, cell scan */
/* ------------------------------------------------------------------------- */
static void test_find_ent_tags_and_classified(void)
{
  uint32_t tags[4];
  uint32_t cnt = 0;

  assert(sj_find_ent_add_tag_unique(tags, &cnt, 4, 0x111u) == 1);
  assert(cnt == 1 && tags[0] == 0x111u);
  /* Duplicate ignored without increasing cnt */
  assert(sj_find_ent_add_tag_unique(tags, &cnt, 4, 0x111u) == 1);
  assert(cnt == 1);
  assert(sj_find_ent_add_tag_unique(tags, &cnt, 4, 0x222u) == 1);
  assert(sj_find_ent_add_tag_unique(tags, &cnt, 4, 0x333u) == 1);
  assert(sj_find_ent_add_tag_unique(tags, &cnt, 4, 0x444u) == 1);
  assert(cnt == 4);
  /* Duplicate still succeeds at capacity; new unique tag fails cleanly */
  assert(sj_find_ent_add_tag_unique(tags, &cnt, 4, 0x333u) == 1);
  assert(sj_find_ent_add_tag_unique(tags, &cnt, 4, 0x555u) == 0);
  assert(cnt == 4);

  /* CLASSIFIED rule: added to cant when absent from must & oneof */
  {
    uint32_t must[2] = { 0x10u, 0x20u };
    uint32_t cant[4] = { 0x30u };
    uint32_t oneof[2] = { 0x40u };
    uint32_t n_cant = 1;
    sj_find_ent_apply_classified_rule(must, 2, cant, &n_cant, 4, oneof, 1);
    assert(n_cant == 2 && cant[1] == CLASSIFIED_HASH);
    /* Re-applying does not duplicate CLASSIFIED */
    sj_find_ent_apply_classified_rule(must, 2, cant, &n_cant, 4, oneof, 1);
    assert(n_cant == 2);
  }
  /* CLASSIFIED in must -> NOT added to cant */
  {
    uint32_t must[2] = { 0x10u, CLASSIFIED_HASH };
    uint32_t cant[4] = { 0x30u };
    uint32_t n_cant = 1;
    sj_find_ent_apply_classified_rule(must, 2, cant, &n_cant, 4, NULL, 0);
    assert(n_cant == 1);
  }
  /* CLASSIFIED in oneof -> NOT added to cant */
  {
    uint32_t oneof[2] = { 0x40u, CLASSIFIED_HASH };
    uint32_t cant[4] = { 0x30u };
    uint32_t n_cant = 1;
    sj_find_ent_apply_classified_rule(NULL, 0, cant, &n_cant, 4, oneof, 2);
    assert(n_cant == 1);
  }

  /* Match tags: empty, oneof, must, cant, combined, and >16 tags (SSE2 + scalar tail) */
  {
    uint32_t etags[21];
    uint32_t i;
    for (i = 0; i < 21; i++) etags[i] = 1000u + i * 7u;

    assert(sj_find_ent_match_tags_u32(NULL, 0, NULL, 0, NULL, 0, NULL, 0) == 1);
    {
      uint32_t m1[1] = { 1000u };
      uint32_t o1[1] = { 1000u };
      uint32_t c1[1] = { 1000u };
      assert(sj_find_ent_match_tags_u32(NULL, 0, m1, 1, NULL, 0, NULL, 0) == 0);
      assert(sj_find_ent_match_tags_u32(NULL, 0, NULL, 0, NULL, 0, o1, 1) == 0);
      assert(sj_find_ent_match_tags_u32(NULL, 0, NULL, 0, c1, 1, NULL, 0) == 1);
    }
    {
      /* Test tags at head (idx 0), middle (idx 11), and SSE2 tail (idx 20) */
      uint32_t must[3] = { etags[0], etags[11], etags[20] };
      uint32_t cant_ok[2] = { 9999u, 8888u };
      uint32_t cant_hit[2] = { 9999u, etags[20] };
      uint32_t oneof_ok[2] = { 7777u, etags[19] };
      uint32_t oneof_miss[2] = { 7777u, 6666u };
      assert(sj_find_ent_match_tags_u32(etags, 21, must, 3, cant_ok, 2, oneof_ok, 2) == 1);
      assert(sj_find_ent_match_tags_u32(etags, 21, must, 3, cant_hit, 2, oneof_ok, 2) == 0);
      assert(sj_find_ent_match_tags_u32(etags, 21, must, 3, cant_ok, 2, oneof_miss, 2) == 0);
      /* Missing one must tag fails */
      must[2] = 5555u;
      assert(sj_find_ent_match_tags_u32(etags, 21, must, 3, cant_ok, 2, oneof_ok, 2) == 0);
    }
  }
}

static void test_find_ent_sort_items(void)
{
  static const size_t sizes[] = { 0, 1, 2, 3, 17, 24, 25, 64, 512 };
  size_t si;
  uint32_t rng = 0xdeadbeefu;

  sj_find_ent_sort_items(NULL, 0);
  sj_find_ent_sort_items(NULL, 10);

  for (si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
    size_t n = sizes[si];
    SjFindEntItem *arr = n ? (SjFindEntItem *)malloc(n * sizeof(SjFindEntItem)) : NULL;
    size_t i;

    /* Random + ties */
    for (i = 0; i < n; i++) {
      rng = rng * 1664525u + 1013904223u;
      arr[i].dist2 = (float)(rng % 37u) * 0.25f;
      arr[i].guid = (uint32_t)(i + 1u);
    }
    sj_find_ent_sort_items(arr, n);
    for (i = 1; i < n; i++)
      assert(arr[i - 1].dist2 <= arr[i].dist2);

    /* Reverse sorted */
    for (i = 0; i < n; i++) {
      arr[i].dist2 = (float)(n - i);
      arr[i].guid = (uint32_t)(i + 100u);
    }
    sj_find_ent_sort_items(arr, n);
    for (i = 1; i < n; i++)
      assert(arr[i - 1].dist2 <= arr[i].dist2);

    /* All identical (degenerate pivot test) */
    for (i = 0; i < n; i++) {
      arr[i].dist2 = 42.0f;
      arr[i].guid = (uint32_t)(i + 1u);
    }
    sj_find_ent_sort_items(arr, n);
    for (i = 0; i < n; i++)
      assert(arr[i].dist2 == 42.0f);

    free(arr);
  }
}

typedef struct FakeEnt512 {
  uint8_t raw[0x200];
} FakeEnt512;

static void init_fake_ent(FakeEnt512 *e, uint32_t guid, float x, float y, float z,
                          uint8_t pending_remove, const uint32_t *tags, uint32_t ntags)
{
  memset(e, 0, sizeof(*e));
  *(uint32_t *)(e->raw + 0x08) = guid;
  *(const uint32_t **)(e->raw + 0x150) = tags;
  *(uint32_t *)(e->raw + 0x160) = ntags;
  *(float *)(e->raw + 0x1e8) = x;
  *(float *)(e->raw + 0x1ec) = y;
  *(float *)(e->raw + 0x1f0) = z;
  e->raw[0x1f4] = pending_remove;
}

static void test_find_ent_scan_cells_raw(void)
{
  const uint32_t TAG_FIRE = sj_string_hash_fast("fire");
  const uint32_t TAG_FX   = sj_string_hash_fast("FX");
  const uint32_t TAG_CLS  = sj_string_hash_fast("CLASSIFIED");
  assert(TAG_CLS == CLASSIFIED_HASH);

  uint32_t t_fire[1] = { TAG_FIRE };
  uint32_t t_fire_fx[2] = { TAG_FIRE, TAG_FX };
  uint32_t t_fire_cls[2] = { TAG_FIRE, TAG_CLS };

  FakeEnt512 ents[6];
  /* Cell (0,0): ent0 inside radius, ent1 pending_remove, ent2 has FX (excluded) */
  init_fake_ent(&ents[0], 101,  1.0f, 0.0f,  1.0f, 0, t_fire, 1);
  init_fake_ent(&ents[1], 102,  0.5f, 0.0f,  0.5f, 1, t_fire, 1);
  init_fake_ent(&ents[2], 103,  0.2f, 0.0f,  0.2f, 0, t_fire_fx, 2);
  /* Cell (2,0): ent3 exactly at radius 8.0 (included), ent4 CLASSIFIED (excluded) */
  init_fake_ent(&ents[3], 104,  8.0f, 0.0f,  0.0f, 0, t_fire, 1);
  init_fake_ent(&ents[4], 105,  6.0f, 0.0f,  0.0f, 0, t_fire_cls, 2);
  /* Corner cell (2,2): cell box [8..12]x[8..12] is distance sqrt(128)>8 from (0,0) -> circle culled! */
  init_fake_ent(&ents[5], 106,  9.0f, 0.0f,  9.0f, 0, t_fire, 1);

  void *c0_ptrs[3] = { &ents[0], &ents[1], &ents[2] };
  void *c1_ptrs[2] = { &ents[3], &ents[4] };
  void *c2_ptrs[1] = { &ents[5] };

  /* Sorted by (cx, cz), leaving column cx=1 empty to test column-skip jump! */
  SjSpatialCell cells[3];
  cells[0].cx = 0; cells[0].cz = 0; cells[0].begin = c0_ptrs; cells[0].end = c0_ptrs + 3; cells[0].cap = c0_ptrs + 3;
  cells[1].cx = 2; cells[1].cz = 0; cells[1].begin = c1_ptrs; cells[1].end = c1_ptrs + 2; cells[1].cap = c1_ptrs + 2;
  cells[2].cx = 2; cells[2].cz = 2; cells[2].begin = c2_ptrs; cells[2].end = c2_ptrs + 1; cells[2].cap = c2_ptrs + 1;

  uint32_t must[1] = { TAG_FIRE };
  uint32_t cant[2] = { TAG_FX };
  uint32_t n_cant = 1;
  sj_find_ent_apply_classified_rule(must, 1, cant, &n_cant, 2, NULL, 0);
  assert(n_cant == 2);

  SjFindEntItem out[8];
  size_t cnt = sj_find_ent_scan_cells_raw(
      cells, cells + 3, 4.0f, 0.0f, 0.0f, 0.0f, 8.0f,
      must, 1, cant, n_cant, NULL, 0, out, 8);
  assert(cnt == 2);
  sj_find_ent_sort_items(out, cnt);
  assert(out[0].guid == 101 && fabsf(out[0].dist2 - 2.0f) < 1e-5f);
  assert(out[1].guid == 104 && fabsf(out[1].dist2 - 64.0f) < 1e-5f);

  /* Overflow count test: max_items=1 must still return total=2 and write only 1 item */
  SjFindEntItem tiny[1];
  tiny[0].guid = 0;
  cnt = sj_find_ent_scan_cells_raw(
      cells, cells + 3, 4.0f, 0.0f, 0.0f, 0.0f, 8.0f,
      must, 1, cant, n_cant, NULL, 0, tiny, 1);
  assert(cnt == 2);
  assert(tiny[0].guid == 101);

  /* Invalid inputs return 0 cleanly */
  assert(sj_find_ent_scan_cells_raw(NULL, NULL, 4.0f, 0, 0, 0, 8.0f,
                                    NULL, 0, NULL, 0, NULL, 0, out, 8) == 0);
  assert(sj_find_ent_scan_cells_raw(cells, cells + 3, 0.0f, 0, 0, 0, 8.0f,
                                    NULL, 0, NULL, 0, NULL, 0, out, 8) == 0);
  assert(sj_find_ent_scan_cells_raw(cells, cells + 3, 4.0f, 0, 0, 0, -1.0f,
                                    NULL, 0, NULL, 0, NULL, 0, out, 8) == 0);
}

/* Reuse one cell across changing tag constraints, removals, retirement,
** movement and a positional refill. Distances collide intentionally. */
static void test_sparse_candidates(void)
{
  enum { N = 128 };
  FakeEnt512 ents[N];
  void *ptrs[N];
  uint32_t first[] = { 11u }, second[] = { 22u };
  uint32_t pair[] = { 11u, 22u }, both[] = { 11u, 22u, 33u };
  SjFindEntItem out[N];
  SjSpatialCell cell;
  unsigned i;
  memset(&cell, 0, sizeof(cell));
  for (i = 0; i < N; ++i) {
    ptrs[i] = &ents[i];
    init_fake_ent(&ents[i], 2000u + i, 1, 0, 0, 0, both+2, 1);
  }
  cell.begin = ptrs;
  cell.end = cell.cap = ptrs + N;
  sj_fe_test_snapshots(1);
#define SCAN(qx, r, m, nm, c, nc, o, no) \
  sj_find_ent_scan_cells_raw(&cell, &cell+1, 32, qx, 0, 0, r, \
                             m, nm, c, nc, o, no, out, N)
  for (i = 0; i < 3; ++i)
    assert(SCAN(0, 2, NULL, 0, NULL, 0, pair, 2) == 0);
  assert(sj_fe_test_index_calls() == 2);
  /* The first addition invalidates the empty pair result immediately. */
  init_fake_ent(&ents[83], 2083, 1, 0, 0, 0, second, 1);
  sj_fe_test_add_tag(22u);
  assert(SCAN(0, 2, NULL, 0, NULL, 0, pair, 2) == 1 && out[0].guid == 2083u);
  init_fake_ent(&ents[2], 2002, 1, 0, 0, 0, first, 1);
  sj_fe_test_add_tag(11u);
  assert(SCAN(0, 2, NULL, 0, NULL, 0, pair, 2) == 2);
  assert(out[0].guid == 2002u && out[1].guid == 2083u);
  sj_fe_test_snapshots(1);
  for (i = 0; i < 3; ++i)
    assert(SCAN(0, 2, NULL, 0, NULL, 0, pair, 2) == 2);
  assert(out[0].guid == 2002u && out[1].guid == 2083u);
  assert(SCAN(4, 1, NULL, 0, NULL, 0, pair, 2) == 0);
  assert(SCAN(1, 0, NULL, 0, first, 1, pair, 2) == 1 && out[0].guid == 2083u);
  assert(SCAN(1, 0, first, 1, NULL, 0, NULL, 0) == 1 && out[0].guid == 2002u);
  assert(SCAN(0, 2, first, 1, NULL, 0, second, 1) == 0);
  ents[83].raw[0x1f4] = 1;
  assert(SCAN(0, 2, NULL, 0, NULL, 0, pair, 2) == 1 && out[0].guid == 2002u);
  *(uint32_t *)(ents[2].raw + 0x160) = 0;
  assert(SCAN(0, 2, NULL, 0, NULL, 0, pair, 2) == 0);
  /* Simulate a cell refill with the same backing array and a new member
  ** at a different index. Stale positions must never survive the refill. */
  init_fake_ent(&ents[7], 2007, 3, 0, 0, 0, first, 1);
  sj_fe_test_move_cell(cell.cx, cell.cz);
  for (i = 0; i < 3; i++) {
    assert(SCAN(0, 3, NULL, 0, NULL, 0, pair, 2) == 1 && out[0].guid == 2007u);
    assert(SCAN(0, 2, NULL, 0, NULL, 0, pair, 2) == 0);
    assert(SCAN(0, 5, both+2, 1, NULL, 0, NULL, 0) == N - 3);
  }
  for (i = 0; i < 12; ++i) {
    uint32_t more[] = { 131u+i, 11u };
    assert(SCAN(0, 4, NULL, 0, NULL, 0, more, 2) == 1 && out[0].guid == 2007u);
  }
#undef SCAN
  sj_fe_test_snapshots(0);
}

/* Compare the capped API with first overflow, repeated growth and reuse.
** Distances intentionally collide. Preserve the original encounter order
** before sorting as well as the final sorted GUID sequence. */
static void test_growing_find_ent_scan(void)
{
  enum { N = 1504 };
  FakeEnt512 *ents = calloc(N, sizeof(*ents));
  void *ptrs[N];
  SjSpatialCell cell = {0};
  SjFindEntItem expected[N], local[1024];
  SjFindEntBuffer buf = { NULL, 0 };
  size_t i, n;
  assert(ents);
  for (i = 0; i < N; i++) {
    ptrs[i] = &ents[i];
    init_fake_ent(&ents[i], 0x81000000u + (uint32_t)i * 4711u,
                  (float)(i % 7), 0, 0, 0, NULL, 0);
  }
  cell.begin = ptrs;
  cell.end = cell.cap = ptrs + N;
  n = sj_find_ent_scan_cells_raw(&cell, &cell+1, 16, 0, 0, 0, 8,
                                  NULL, 0, NULL, 0, NULL, 0, expected, N);
  assert(n == N);
  cell.end = ptrs + 1024;
  n = sj_find_ent_scan_cells_grow(&cell, &cell+1, 16, 0, 0, 0, 8,
                                   NULL, 0, NULL, 0, NULL, 0, local, 1024, &buf);
  assert(n == 1024 && buf.items == NULL);
  cell.end = ptrs + N;
  for (i = 0; i < 2; i++) {
    size_t initial = i ? 1 : 1024;
    SjFindEntItem *saved;
    n = sj_find_ent_scan_cells_grow(&cell, &cell+1, 16, 0, 0, 0, 8,
                                     NULL, 0, NULL, 0, NULL, 0, local, initial, &buf);
    assert(n == N && buf.capacity >= N && buf.items != NULL);
    assert(!memcmp(expected, buf.items, sizeof(expected)));
    saved = buf.items;
    n = sj_find_ent_scan_cells_grow(&cell, &cell+1, 16, 0, 0, 0, 8,
                                     NULL, 0, NULL, 0, NULL, 0, local, initial, &buf);
    assert(n == N && buf.items == saved);
    assert(!memcmp(expected, buf.items, sizeof(expected)));
    if (!i) {
      free(buf.items);
      buf.items = NULL;
      buf.capacity = 0;
    }
  }
  sj_find_ent_sort_items(expected, N);
  sj_find_ent_sort_items(buf.items, N);
  assert(!memcmp(expected, buf.items, sizeof(expected)));
  free(buf.items);
  free(ents);
}

/* ------------------------------------------------------------------------- */
/* 2. Opt 60B: Fat-margin AABB inflation & batch PhysDefer drain             */
/* ------------------------------------------------------------------------- */
static void test_bullet_v5_kernels(void)
{
  const float in_min[4] = { -1.25f, 0.0f, 10.5f, 99.0f };
  const float in_max[4] = {  1.25f, 2.0f, 12.5f, -7.0f };
  float out_min[4], out_max[4];

  sj_bt_inflate_aabb_margin(in_min, in_max, 0.05f, out_min, out_max);
  assert(fabsf(out_min[0] - (-1.30f)) < 1e-6f);
  assert(fabsf(out_min[1] - (-0.05f)) < 1e-6f);
  assert(fabsf(out_min[2] - (10.45f)) < 1e-6f);
  assert(out_min[3] == 99.0f); /* w-lane preserved */
  assert(fabsf(out_max[0] - ( 1.30f)) < 1e-6f);
  assert(fabsf(out_max[1] - ( 2.05f)) < 1e-6f);
  assert(fabsf(out_max[2] - (12.55f)) < 1e-6f);
  assert(out_max[3] == -7.0f);

  /* Batch PhysDefer drain: full drain + re-add + partial drain */
  SjPhysDeferQueue q;
  void *items[300];
  void *drained[300];
  size_t i, n;

  sj_phys_defer_init(&q);
  for (i = 0; i < 300; i++) {
    items[i] = (void *)(uintptr_t)(0x10000u + i * 0x40u);
    assert(sj_phys_defer_add(&q, items[i]) == 1);
  }
  assert(q.cnt == 300);

  /* Partial drain (max_items = 100) drains items[0..99], leaves items[100..299] */
  n = sj_phys_defer_drain_all(&q, drained, 100);
  assert(n == 100);
  assert(q.cnt == 200);
  for (i = 0; i < 100; i++) {
    assert(drained[i] == items[i]);
    assert(!sj_phys_defer_contains(&q, drained[i]));
  }
  for (i = 100; i < 300; i++)
    assert(sj_phys_defer_contains(&q, items[i]));

  /* Full drain of remaining 200 */
  n = sj_phys_defer_drain_all(&q, drained, 300);
  assert(n == 200);
  assert(q.cnt == 0);
  for (i = 0; i < q.map_cap; i++)
    assert(q.map[i].ptr == NULL);
  for (i = 0; i < 300; i++)
    assert(!sj_phys_defer_contains(&q, items[i]));

  /* Re-add after bulk drain works cleanly */
  for (i = 0; i < 50; i++)
    assert(sj_phys_defer_add(&q, items[i]) == 1);
  assert(q.cnt == 50);
  for (i = 0; i < 50; i++)
    assert(sj_phys_defer_contains(&q, items[i]));

  sj_phys_defer_free(&q);
}

/* ------------------------------------------------------------------------- */
/* 3. Opt 60C: 4-slot MRU SpatialHash cell cache & single-pass RB-tree find  */
/* ------------------------------------------------------------------------- */
static void test_sh_cell_mru(void)
{
  SjSpatialCell cells[6];
  SjSpatialCell cells_realloc[6];
  SjShCellMru mru;
  int i;
  const void *sh1 = (const void *)0x111100;
  const void *sh2 = (const void *)0x222200;

  memset(&mru, 0, sizeof(mru));
  memset(cells, 0, sizeof(cells));
  for (i = 0; i < 6; i++) {
    cells[i].cx = i - 2;
    cells[i].cz = i * 3;
  }
  memcpy(cells_realloc, cells, sizeof(cells));

  /* Empty range returns NULL */
  assert(sj_sh_cell_mru_find(&mru, sh1, cells, cells, 0, 0) == NULL);

  /* Populate all 4 MRU slots and verify hits */
  for (i = 0; i < 4; i++) {
    const SjSpatialCell *c = sj_sh_cell_mru_find(&mru, sh1, cells, cells + 6,
                                                 cells[i].cx, cells[i].cz);
    assert(c == &cells[i]);
  }
  for (i = 0; i < 4; i++) {
    const SjSpatialCell *c = sj_sh_cell_mru_find(&mru, sh1, cells, cells + 6,
                                                 cells[i].cx, cells[i].cz);
    assert(c == &cells[i]);
  }
  /* 5th distinct cell evicts slot 0 and still finds all cells accurately */
  assert(sj_sh_cell_mru_find(&mru, sh1, cells, cells + 6,
                             cells[4].cx, cells[4].cz) == &cells[4]);
  assert(sj_sh_cell_mru_find(&mru, sh1, cells, cells + 6,
                             cells[0].cx, cells[0].cz) == &cells[0]);
  /* Missing cell returns NULL */
  assert(sj_sh_cell_mru_find(&mru, sh1, cells, cells + 6, 99, 99) == NULL);
  /* Different cells_beg (simulated vector realloc) must NOT return stale pointer */
  assert(sj_sh_cell_mru_find(&mru, sh1, cells_realloc, cells_realloc + 6,
                             cells[4].cx, cells[4].cz) == &cells_realloc[4]);
  /* Different SpatialHash pointer must NOT collide */
  assert(sj_sh_cell_mru_find(&mru, sh2, cells, cells + 6,
                             cells[5].cx, cells[5].cz) == &cells[5]);
}

typedef struct TestRbNode {
  uint32_t color;
  uint32_t pad;
  struct TestRbNode *parent;
  struct TestRbNode *left;
  struct TestRbNode *right;
  void    *key;
  int32_t  cx;
  int32_t  cz;
} TestRbNode;

static int verify_rb_subtree(const TestRbNode *n, const TestRbNode *parent,
                             uintptr_t lo, uintptr_t hi, size_t *out_cnt)
{
  int lh, rh;
  uintptr_t kv;
  if (!n) return 1; /* black height of NULL leaf = 1 */
  assert(n->parent == parent);
  kv = (uintptr_t)n->key;
  assert(kv > lo && kv < hi);
  if (n->color == 0) {
    /* Red node cannot have red children */
    assert(!n->left || n->left->color == 1);
    assert(!n->right || n->right->color == 1);
  }
  (*out_cnt)++;
  lh = verify_rb_subtree(n->left, n, lo, kv, out_cnt);
  rh = verify_rb_subtree(n->right, n, kv, hi, out_cnt);
  assert(lh == rh);
  return lh + (n->color == 1 ? 1 : 0);
}

static void test_sh_rbtree_find_ptr(void)
{
  TestRbNode hdr;
  TestRbNode nodes[512];
  uint32_t rng = 0xabcdef01u;
  size_t i, cnt = 0;

  memset(&hdr, 0, sizeof(hdr));
  hdr.color = 0;
  hdr.parent = NULL;
  hdr.left = &hdr;
  hdr.right = &hdr;

  for (i = 0; i < 512; i++) {
    int ins_left = 0, found = 0;
    void *key;
    void *parent;
    /* Pseudo-random distinct non-zero pointer keys */
    rng = rng * 1664525u + 1013904223u;
    key = (void *)(uintptr_t)((((uintptr_t)(rng ^ (uint32_t)(i * 2654435761u))) << 4) | 0x100000ULL);
    parent = sj_sh_rbtree_find_ptr(&hdr, key, &ins_left, &found);
    if (found) {
      /* Duplicate key: verify returned node matches */
      assert(((TestRbNode *)parent)->key == key);
      continue;
    }
    memset(&nodes[i], 0, sizeof(nodes[i]));
    nodes[i].key = key;
    nodes[i].cx = (int32_t)i;
    nodes[i].cz = -(int32_t)i;
    sj_rbtree_insert_and_rebalance(ins_left, &nodes[i], parent, &hdr);
  }

  /* Verify RB-tree root is black and all RB + BST invariants hold */
  assert(hdr.parent != NULL && hdr.parent->color == 1);
  (void)verify_rb_subtree(hdr.parent, &hdr, 0, UINTPTR_MAX, &cnt);
  assert(cnt > 400);

  /* Verify every inserted node is found with found==1 */
  for (i = 0; i < 512; i++) {
    if (!nodes[i].key) continue;
    int ins_left = -1, found = 0;
    void *p = sj_sh_rbtree_find_ptr(&hdr, nodes[i].key, &ins_left, &found);
    assert(found == 1 && p == &nodes[i]);
  }
}

/* ------------------------------------------------------------------------- */
/* 4. Opt 60E: Zero-alloc libzip FNV-1a HT lookup & safe relative path check */
/* ------------------------------------------------------------------------- */
typedef struct FakeZipHtNode {
  struct FakeZipHtNode *next;  /* +0x00 */
  const char           *name;  /* +0x08 */
  size_t                len;   /* +0x10 */
  uint64_t              pad18; /* +0x18 */
  uint64_t              pad20; /* +0x20 */
  int32_t               index; /* +0x28 */
  int32_t               pad2c;
} FakeZipHtNode;

typedef struct FakeZipHt {
  uint64_t        pad00;
  FakeZipHtNode **beg; /* +0x08 */
  FakeZipHtNode **end; /* +0x10 */
} FakeZipHt;

static uint32_t ref_fnv1a(const char *s)
{
  uint32_t h = 0x811c9dc5u;
  for (; *s; s++) {
    h ^= (uint32_t)(unsigned char)(*s);
    h *= 0x01000193u;
  }
  return h;
}

static void test_zip_ht_lookup_and_safe_rel_path(void)
{
  static const char *const names[] = {
    "scripts/main.lua",
    "scripts/prefabs/hound.lua",
    "scripts/components/wateryprotection.lua",
    "scripts/stategraphs/SGhound.lua",
    "scripts/brains/houndbrain.lua",
    "a",
    ""
  };
  FakeZipHtNode *buckets[5]; /* small prime bucket count to force hash collisions! */
  FakeZipHtNode nodes[7];
  FakeZipHt ht;
  size_t i;

  memset(buckets, 0, sizeof(buckets));
  ht.pad00 = 0;
  ht.beg = buckets;
  ht.end = buckets + 5;

  for (i = 0; i < 7; i++) {
    uint32_t h = ref_fnv1a(names[i]);
    uint64_t b = (uint64_t)h % 5ULL;
    nodes[i].name = names[i];
    nodes[i].len = strlen(names[i]);
    nodes[i].index = (int32_t)(100 + i);
    nodes[i].next = buckets[b];
    buckets[b] = &nodes[i];
  }

  for (i = 0; i < 7; i++)
    assert(sj_zip_ht_lookup_raw(&ht, names[i]) == (int32_t)(100 + i));

  assert(sj_zip_ht_lookup_raw(&ht, "scripts/prefabs/nonexistent.lua") == -1);
  assert(sj_zip_ht_lookup_raw(&ht, "scripts/main.lu") == -1);
  assert(sj_zip_ht_lookup_raw(NULL, "scripts/main.lua") == -1);
  assert(sj_zip_ht_lookup_raw(&ht, NULL) == -1);

  /* Empty bucket table */
  {
    FakeZipHt empty_ht = { 0, buckets, buckets };
    assert(sj_zip_ht_lookup_raw(&empty_ht, "scripts/main.lua") == -1);
  }

  /* Safe relative path validator */
  {
    size_t len = 0;
    assert(sj_path_is_simple_safe_rel("scripts/prefabs/hound.lua", &len) == 1);
    assert(len == 25u);
    assert(sj_path_is_simple_safe_rel("scripts/main.lua", NULL) == 1);
    assert(sj_path_is_simple_safe_rel("a.lua", &len) == 1 && len == 5u);

    /* Reject invalid/unsafe/complex paths so stock handler processes them */
    assert(sj_path_is_simple_safe_rel(NULL, NULL) == 0);
    assert(sj_path_is_simple_safe_rel("", NULL) == 0);
    assert(sj_path_is_simple_safe_rel("/etc/passwd", NULL) == 0);
    assert(sj_path_is_simple_safe_rel("../data/scripts/main.lua", NULL) == 0);
    assert(sj_path_is_simple_safe_rel("scripts/../main.lua", NULL) == 0);
    assert(sj_path_is_simple_safe_rel("scripts/./main.lua", NULL) == 0);
    assert(sj_path_is_simple_safe_rel(".", NULL) == 0);
    assert(sj_path_is_simple_safe_rel("scripts//main.lua", NULL) == 0);
    assert(sj_path_is_simple_safe_rel("scripts\\main.lua", NULL) == 0);
    assert(sj_path_is_simple_safe_rel("C:scripts/main.lua", NULL) == 0);
    assert(sj_path_is_simple_safe_rel("scripts/\tmain.lua", NULL) == 0);

    /* Reject >= 255 char path */
    {
      char long_path[260];
      memset(long_path, 'a', 256);
      long_path[256] = '\0';
      assert(sj_path_is_simple_safe_rel(long_path, NULL) == 0);
    }
  }
}

int main(void)
{
  test_find_ent_tags_and_classified();
  test_find_ent_sort_items();
  test_find_ent_scan_cells_raw();
  test_growing_find_ent_scan();
  test_sparse_candidates();
  test_bullet_v5_kernels();
  test_sh_cell_mru();
  test_sh_rbtree_find_ptr();
  test_zip_ht_lookup_and_safe_rel_path();
  printf("ALL ROUND 17 (TRACK 17B OPTS 60A-60E) UNIT TESTS PASSED!\n");
  return 0;
}
