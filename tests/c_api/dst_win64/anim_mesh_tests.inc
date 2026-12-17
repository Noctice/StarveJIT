/* Win64 client mesh cache, fade passes and framebuffer integration. */
/* A fixed, single-atlas frame. Use the real DrawAnimFrame detour so that
** both cache hits and rejected frames exercise the argument mapping. */
static struct {
  uint8_t renderer[0x940], buffer[32], build[0xc0], frame[40], state[0x220];
  uint32_t elements[SJ_MESH_ELEMENTS][12], order[8], range[6], vertices_per_element;
  uint8_t owner[0x58], alias[0x58];
  uint8_t replacement[0xc0], third[0xc0];
  uint32_t secondary_texture, bindings, hidden, slots[8];
  float raw[258][6];
  float expected_u;
  uint32_t shader, bloom_shader, tick, draws, drawn, lookups, releases, submissions, depth;
  uint32_t uploads, fallback, invalid_upload, passes, queued;
  uint32_t segmented, phase, group_size, invalidate_pages;
  void *bound;
  float world[16], last_x;
  uint32_t effects, effect_step, bloom;
  float params[3], tint[16], sent[6][3], matrices[6][16];
  uint32_t starts[6], counts[6];
} mesh;

static uint8_t mesh_can_upload(void) { return !mesh.queued; }

static void *mesh_resource(void *manager, uint32_t id)
{
  if (manager == mesh.renderer) {
    CHECK(id == mesh.shader);
    return mesh.renderer + 0x200;
  }
  CHECK(manager == mesh.buffer && id == 13);
  return mesh.buffer;
}

static const uint32_t *mesh_symbol(void *build, const void *symbol, uint32_t index)
{
  ++mesh.lookups;
  CHECK(index == 0);
  if (build == mesh.third)
    CHECK(sj_mesh_u32(symbol, 0) == 57);
  else if (build == mesh.replacement)
    CHECK(sj_mesh_u32(symbol, 0) == 55 || sj_mesh_u32(symbol, 0) == 56);
  else
    CHECK(build == mesh.build && (sj_mesh_u32(symbol, 0) == 42 ||
          (mesh.segmented && sj_mesh_u32(symbol, 0) == 43) ||
          (mesh.effects && (sj_mesh_u32(symbol, 0) == 43 || sj_mesh_u32(symbol, 0) == 44))));
  return mesh.range;
}

static void mesh_matrix(void *out, const uint8_t *el, void *a, void *b, const void *offset)
{
  float *m = out;
  CHECK(!a && !b && offset);
  m[0] = 0; m[1] = -2; m[3] = (float)sj_mesh_u32(el, 0);
  m[4] = 3; m[5] = 0; m[7] = -1;
}

static uint32_t mesh_create(void *r, uint32_t fmt, uint32_t n, uint32_t stride,
                            const void *data, int shadow)
{
  const SjMeshVertex *v = data;
  if (mesh.group_size) {
    CHECK(n == mesh.group_size*3 && stride == 16 && !shadow);
    CHECK(n >= 6 && v[0].x == -4 && v[3].x == 1);
    if (n >= 9) CHECK(v[6].x == 6);
    if (mesh.invalid_upload) return UINT32_MAX;
    return 100 + ++mesh.uploads;
  }
  CHECK(r == mesh.renderer && fmt == 9 && stride == 16 && !shadow);
  CHECK(n == mesh.vertices_per_element*(mesh.frame[32]-mesh.hidden));
  CHECK(v[0].x == mesh.frame[32]-5 && v[0].y == 2 && v[n-mesh.vertices_per_element].x == -4);
  CHECK(v[0].u == mesh.expected_u && v[0].v == 0.75f);
  if (mesh.secondary_texture) CHECK(v[3].u == mesh.expected_u + 2.f);
  if (mesh.invalid_upload) return UINT32_MAX;
  return 100 + ++mesh.uploads;
}

static void mesh_release(void *manager, uint32_t id)
{
  CHECK(manager == mesh.buffer && id > 100);
  ++mesh.releases;
}

static void mesh_push(void *r, uint32_t slot, uint32_t n, const void *data)
{
  CHECK(r == mesh.renderer && slot == 11 && n == 3 && data && !mesh.depth);
  if (mesh.effects && mesh.effect_step < 6)
    memcpy(mesh.sent[mesh.effect_step], data, 3*sizeof(float));
  ++mesh.depth;
}

static void *mesh_colour(void *v) { return v; }
static void mesh_push_matrix(void *r, uint32_t slot, const void *data)
{
  CHECK(r == mesh.renderer && slot == 0 && data && mesh.depth == 1);
  if (mesh.effects && mesh.effect_step < 6)
    memcpy(mesh.matrices[mesh.effect_step], data, 16*sizeof(float));
  ++mesh.depth;
}

static void mesh_textures(void *build, void *r, uint32_t a, uint32_t b)
{
  CHECK(build == mesh.build && r == mesh.renderer && a == 1 && b == 2);
}

static void mesh_bind_texture(void *r, uint32_t slot, uint32_t texture)
{
  CHECK(r == mesh.renderer && slot < 8);
  if (slot < 8) mesh.slots[slot] = texture;
  if (mesh.secondary_texture) CHECK(slot == 1 && texture == mesh.secondary_texture);
  ++mesh.bindings;
}

static void mesh_filter(void *r, uint32_t slot, uint32_t min, uint32_t mag, uint32_t mip)
{
  CHECK(r == mesh.renderer && (slot == 1 || (slot >= 5 && slot <= 7)) && min == 1 && mag == 1 && mip == 2);
}

static void mesh_submit(void *r, const void *world, uint32_t first, uint32_t n, uint32_t mode)
{
  if (mesh.effects) {
    CHECK(mesh.depth == 2 && mesh.effect_step < 6 && mode == 6);
    if (mesh.effect_step < 6) {
      mesh.starts[mesh.effect_step] = first;
      mesh.counts[mesh.effect_step++] = n;
    }
  } else if (mesh.group_size) {
    CHECK(n == mesh.group_size*3 && mode == 6 && first == 0);
  } else if (mesh.segmented) {
    CHECK(mesh.depth == 2 && mode == 6);
    if (mesh.phase == 0) CHECK(first == 0 && n == 6);
    else CHECK(mesh.phase == 2 && first == 9 && n == 6);
    ++mesh.phase;
  } else CHECK(mesh.depth == 2 && !first && mode == 6 &&
               n == mesh.vertices_per_element*(mesh.frame[32]-mesh.hidden));
  CHECK(sj_mesh_u32(r, 0x14) == 100 + mesh.uploads);
  mesh.last_x = ((const float *)world)[3];
  ++mesh.submissions;
}

static void mesh_pop(void *r, uint32_t slot)
{
  CHECK(r == mesh.renderer && slot == (mesh.depth == 2 ? 0 : 11));
  --mesh.depth;
}

static void mesh_shutdown(void *r) { CHECK(r == mesh.renderer); }
static void mesh_unload(void *m, void *a) { CHECK(!m && (!a || a == mesh.owner || a == mesh.alias)); }
static void mesh_upload(void *build, void *r, int count, const float *raw)
{
  CHECK((build == mesh.build || build == mesh.replacement) &&
        r == mesh.renderer && count > 0 && raw == mesh.raw[0]);
  ((uint8_t *)build)[0x80] = 13;
}
static void *mesh_lookup(void *build, void *anim, void *r)
{
  CHECK(build == mesh.build && anim == mesh.frame && r == mesh.renderer);
  return anim;
}

static void mesh_capture(void)
{
  sj_mesh_upload_hook(mesh.build, mesh.renderer, 3, mesh.raw[0]);
}

static void mesh_original(void *r, const uint8_t *f,
  uintptr_t a3, uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7,
  uintptr_t a8, uintptr_t a9, uintptr_t a10, uintptr_t a11, uintptr_t a12,
  uintptr_t a13, uintptr_t a14, uintptr_t a15, uintptr_t a16, uintptr_t a17,
  uintptr_t a18, uintptr_t a19, uintptr_t a20, uintptr_t a21, uintptr_t a22,
  uintptr_t a23, uintptr_t a24, uintptr_t a25, uintptr_t a26)
{
  if (!a26 && mesh.group_size) {
    CHECK(!mesh.depth && f[32] == 1 && a13 && a14 && a15);
    ++mesh.fallback;
    ++*(uint32_t *)a23;
    return;
  }
  if (mesh.segmented) {
    CHECK(a3 == (uintptr_t)mesh.params && a16 == (uintptr_t)mesh.tint);
    CHECK(a18 == mesh.bloom && !mesh.depth);
    if (mesh.invalidate_pages && mesh.phase == 2) {
      CHECK(f != mesh.frame && f[32] == 2 && !mesh.bound);
      CHECK(sj_mesh_ptr(f, 24) == (uintptr_t)mesh.elements);
      CHECK(*(uint32_t *)a23 == 3 && g_mesh.newest->pins == 1);
      *(uint32_t *)a23 += 2;
      mesh.bound = mesh.build;
      ++mesh.phase;
      return;
    }
    CHECK(f != mesh.frame && f[32] == 1 && mesh.phase == 1);
    CHECK(sj_mesh_ptr(f, 24) == (uintptr_t)&mesh.elements[2]);
    CHECK(g_mesh.newest->pins == 1 && g_mesh_family && !mesh.depth);
    CHECK(*(uint32_t *)a23 == 2);
    if (mesh.invalidate_pages) {
      uintptr_t end = (uintptr_t)mesh.state + 8;
      memcpy(mesh.build+0x60, &end, sizeof(end));
    }
    ++mesh.phase;
    ++*(uint32_t *)a23;
    return;
  }
  CHECK(r == mesh.renderer && f == mesh.frame && !mesh.depth);
  CHECK(a3 && a4 && a5 && a6 && a7 && a8 && a9 && a10 && a16 && a22 && a23 && a26);
  if (a22 == 2 && (a21 == 6 || a21 == 7)) {
    ++mesh.fallback;
    return;
  }
  CHECK(!(a11 | a12 | a13 | a14 | a15 | a17 | a18 | a19 | a20 | a21 | a24 | a25));
  ++mesh.fallback;
}

/* Model the native child iterator. Its normal stride follows the extra
** distance returned by the hook, even when the native draw was used. */
static uint32_t mesh_walk_children(uint8_t *frame, const float *world, const float *parent,
                                   uintptr_t begin, uintptr_t end, uint32_t *drawn)
{
  uint32_t prepared = 0;
  uintptr_t c = begin;
  *drawn = 0;
  while (c < end) {
    uintptr_t extra = sj_draw_anim_frame_hook(mesh.renderer, frame, (uintptr_t)mesh.state,
        (uintptr_t)mesh.order, c+0x70, c+0x90, c+0xa8, (uintptr_t)mesh.build,
        (uintptr_t)&mesh.bound, (uintptr_t)world, 0, 0, (uintptr_t)parent,
        c+0x100, c+0x10c, c+0x1c, 0, 0, 0, 0, 8, 1, (uintptr_t)drawn, 0, UINT32_MAX, 0);
    ++prepared;
    CHECK(extra % 0x120 == 0 && extra <= 31*0x120 && extra <= end-c-0x120);
    c += 0x120 + extra;
  }
  CHECK(c == end);
  return prepared;
}

static void mesh_render(int expected)
{
  uint32_t submissions = mesh.submissions, fallback = mesh.fallback;
  mesh.bound = NULL;
  mesh.drawn = 0;
  mesh.effect_step = 0;
  sj_draw_anim_frame_hook(mesh.renderer, mesh.frame,
      (uintptr_t)mesh.params, (uintptr_t)mesh.order, (uintptr_t)mesh.state + 0x140,
      (uintptr_t)mesh.state + 0x160, (uintptr_t)mesh.state + 0x1e8,
      (uintptr_t)mesh.build, (uintptr_t)&mesh.bound, (uintptr_t)mesh.world,
      0, 0, 0, 0, 0, (uintptr_t)mesh.tint, 0, mesh.bloom, 0, 0, 0, mesh.passes,
      (uintptr_t)&mesh.drawn, 0, 0, (uintptr_t)mesh.frame);
  CHECK_EQ(mesh.submissions, submissions + expected + (mesh.segmented && !mesh.invalidate_pages));
  CHECK_EQ(mesh.draws, mesh.submissions);
  CHECK_EQ(mesh.fallback, fallback + !expected);
  CHECK_EQ(mesh.drawn, expected ? mesh.frame[32]-mesh.hidden : 0);
  CHECK_EQ(mesh.depth, 0);
  CHECK(mesh.bound == (expected ? mesh.build : NULL));
  if (expected) CHECK_EQ(sj_mesh_u32(mesh.renderer, 0x14), 13);
}

static void test_mesh_rectangles(void)
{
  SjMeshSource *src = calloc(1, sizeof(*src) + 6*sizeof(SjMeshVertex));
  SjMeshVertex box[2], q[6];
  float raw[36] = {0};
  uint32_t budget = 64;
  unsigned i;
  CHECK(src != NULL);
  if (!src) return;
  src->count = 18;
  src->vertices[0] = (SjMeshVertex){0, 0, 0, 1};
  src->vertices[1] = (SjMeshVertex){2.0015f, 4, .25f, .5f};
  src->vertices[2] = (SjMeshVertex){1.9985f, 1, .25f, .875f};
  src->vertices[3] = (SjMeshVertex){4, 3, .5f, .625f};
  src->vertices[4] = (SjMeshVertex){0, 0, .75f, 1};
  src->vertices[5] = (SjMeshVertex){1, 1, 1, .875f};
  CHECK(sj_mesh_rectangle(src, 0, 12, &budget, box));
  CHECK(box[0].x == 0 && box[0].y == 0 && box[0].u == 0 && box[0].v == 1);
  CHECK(box[1].x == 4 && box[1].y == 4 && box[1].u == .5f && box[1].v == .5f);
  sj_mesh_expand(q, box[0], box[1]);
  for (i = 0; i < 6; ++i) {
    raw[i*6] = q[i].x;
    raw[i*6+1] = q[i].y;
    raw[i*6+3] = q[i].u;
    raw[i*6+4] = q[i].v;
  }
  CHECK(sj_mesh_quads(raw, 6));
  raw[9] = .1f;
  CHECK(!sj_mesh_quads(raw, 6));
  src->vertices[2].u = .3f; /* Discontinuous mapping. */
  CHECK(!sj_mesh_rectangle(src, 0, 12, &budget, box));
  src->vertices[2].u = .25f;
  src->vertices[4].u = .375f; /* Another sprite inside the trimmed corner. */
  CHECK(!sj_mesh_rectangle(src, 0, 12, &budget, box));
  src->vertices[4].u = .75f;
  budget = 2;
  CHECK(!sj_mesh_rectangle(src, 0, 12, &budget, box));
  free(src);
}

static void mesh_pass(unsigned test, int skip)
{
  uint32_t fallback = mesh.fallback, draws = mesh.draws, drawn = 0;
  uint64_t skipped = g_mesh.skipped_colour_passes;
  void *bound = mesh.build;
  sj_draw_anim_frame_hook(mesh.renderer, mesh.frame, (uintptr_t)mesh.params,
      (uintptr_t)mesh.order, (uintptr_t)mesh.state + 0x140, (uintptr_t)mesh.state + 0x160,
      (uintptr_t)mesh.state + 0x1e8, (uintptr_t)mesh.build, (uintptr_t)&bound,
      (uintptr_t)mesh.world, 0, 0, 0, 0, 0, (uintptr_t)mesh.tint, 0, mesh.bloom,
      0, 0, test, 2, (uintptr_t)&drawn, 0, 0, (uintptr_t)mesh.frame);
  CHECK_EQ(mesh.draws, draws);
  CHECK_EQ(mesh.fallback, fallback + !skip);
  CHECK_EQ(g_mesh.skipped_colour_passes, skipped + skip);
  CHECK(!drawn && bound == mesh.build && !mesh.depth);
}

static void mesh_stencil_plan(void)
{
  SjMeshEntry e = {0};
  uint32_t lookups = mesh.lookups;
  e.key.count = 64;
  e.key.elements = (uintptr_t)mesh.elements;
  e.key.build = e.atlas[0] = (uintptr_t)mesh.build;
  e.span[0] = e.pages = 1;
  e.drawn = 63;
  CHECK(!sj_mesh_stencil_plan(&e)); /* hidden/missing range */
  e.drawn = 64;
  e.pages = e.span[0] = 3;
  CHECK(!sj_mesh_stencil_plan(&e));
  e.pages = e.span[0] = 1;
  g_mesh.stencil_bytes = SJ_STENCIL_PLAN_LIMIT;
  CHECK(!sj_mesh_stencil_plan(&e));
  g_mesh.stencil_bytes = 0;
  CHECK(sj_mesh_stencil_plan(&e));
  CHECK(sj_mesh_stencil_plan(&e)); /* hit */
  CHECK_EQ(mesh.lookups, lookups + 64);
  CHECK_EQ(g_mesh.stencil_bytes, 64*sizeof(SjStencilElement));
  if (e.stencil) {
    CHECK(e.stencil[0].m[3] == 63.f && e.stencil[63].m[3] == 0.f);
    CHECK(e.stencil[0].slot == 0 && e.stencil[0].first == 0 && e.stencil[0].n == 3);
  }
  sj_mesh_discard(&e);
  CHECK(!e.stencil && !g_mesh.stencil_bytes);
  {
    uint16_t ends[9] = {0, 3, 3, 3, 6, 9, 9, 12, 12};
    e.ends = ends;
    e.key.count = 9;
    e.drawn = 4;
    CHECK(sj_mesh_stencil_plan(&e));
    if (e.stencil) {
      CHECK(e.stencil[0].m[3] == 7.f && e.stencil[1].m[3] == 4.f);
      CHECK(e.stencil[2].m[3] == 3.f && e.stencil[3].m[3] == 1.f);
    }
    e.ends = NULL;
    sj_mesh_discard(&e);
    e.ends = ends;
    e.drawn = 3;
    CHECK(!sj_mesh_stencil_plan(&e));
    e.drawn = 5;
    CHECK(!sj_mesh_stencil_plan(&e));
    CHECK(!e.stencil && !g_mesh.stencil_bytes);
    memset(ends, 0, sizeof(ends));
    ends[8] = 3;
    e.drawn = 1;
    CHECK(sj_mesh_stencil_plan(&e));
    if (e.stencil) CHECK(e.stencil[0].m[3] == 0.f);
    e.ends = NULL;
    sj_mesh_discard(&e);
  }
  e.key.count = e.drawn = SJ_MESH_ELEMENTS;
  CHECK(sj_mesh_stencil_plan(&e));
  CHECK_EQ(g_mesh.stencil_bytes, SJ_MESH_ELEMENTS*sizeof(SjStencilElement));
  sj_mesh_discard(&e);
  CHECK(!g_mesh.stencil_bytes);
  mesh.lookups = lookups;
}

static void mesh_stencil_bounds(void)
{
  int box[] = {10,20,200,100}, clip[] = {110,70,60,40};
  unsigned i;
  g_stencil.drawn = 1;
  for (i = 0; i < 16; i += 5)
    g_stencil.projection[i] = g_stencil.view[i] = g_stencil.world[0][i] = 1;
  g_stencil.bounds[0][0] = g_stencil.bounds[0][1] = -.5f;
  g_stencil.bounds[0][2] = g_stencil.bounds[0][3] = .5f;
  g_stencil.floating = 1;
  CHECK(sj_stencil_bounds(box) && box[2] == 200 && box[3] == 100);
  g_stencil.floating = 0;
  g_stencil.world[0][15] = -1;
  CHECK(sj_stencil_bounds(box) && box[2] == 200 && box[3] == 100);
  g_stencil.world[0][15] = 1;
  CHECK(sj_stencil_bounds(box));
  CHECK(box[0] == 56 && box[1] == 41 && box[2] == 109 && box[3] == 59);
  CHECK(sj_stencil_intersect(box, clip));
  CHECK(box[0] == 110 && box[1] == 70 && box[2] == 55 && box[3] == 30);
  clip[0] = 165;
  CHECK(!sj_stencil_intersect(box, clip));
  memset(&g_stencil, 0, sizeof(g_stencil));
}

/* Eight hidden layers leave only the first visible element. The total
** count controls whether a mesh can be shared with the fade passes. */
static void mesh_sparse_fade(void)
{
  SjMeshKey key = g_mesh.newest->key;
  uint32_t lookups = mesh.lookups;
  for (unsigned i = 0; i < 8; ++i) key.hidden[i] = i + 1;
  for (unsigned mode = 0; mode < 4; ++mode) {
    g_mesh_stencil = mode & 1;
    g_mesh_composite = (mode >> 1) & 1;
    for (key.count = 8; key.count <= 9; ++key.count) {
      SjMeshBake bake = {0};
      key.hidden_count = key.count - 1;
      CHECK_EQ(sj_mesh_bake(&key, &bake), mode && key.count == 9 ? 3 : 0);
      CHECK_EQ(bake.drawn, 1);
      CHECK_EQ(bake.ends[key.count-2], 0);
      CHECK_EQ(bake.ends[key.count-1], 3);
      CHECK(bake.pinned[0] != NULL);
      if (bake.pinned[0]) sj_source_drop(bake.pinned[0]);
    }
  }
  g_mesh_stencil = g_mesh_composite = 0;
  mesh.lookups = lookups;
}

static void mesh_stencil_passes(void)
{
  static const unsigned fields[] = {0x2c, 0x11c, 0x11d, 0x13d, 0x140, 0x16c, 0x170, 0x174, 0x938};
  uint8_t *r = mesh.renderer, *children = mesh.state + 0x1e8;
  float params[] = {1.f, .5f, 0.f};
  unsigned i;
  r[0x11d] = 1;
  r[0x140] = 8;
  r[0x174] = 2;
  /* The frame count selects the pass. Visible IDs saturate at 255. */
  CHECK(!sj_mesh_stencil_pass(r, params, children, 0, 8));
  CHECK(sj_mesh_stencil_pass(r, params, children, 0, 9));
  CHECK(sj_mesh_stencil_pass(r, params, children, 0, 64));
  CHECK(sj_mesh_stencil_pass(r, params, children, 0, 254));
  CHECK(sj_mesh_stencil_pass(r, params, children, 0, 255));
  CHECK(sj_mesh_stencil_pass(r, params, children, 0, 512));
  CHECK(!sj_mesh_stencil_pass(r, params, children, 0, 513));
  CHECK_EQ(sj_stencil_ref(2), 2);
  CHECK_EQ(sj_stencil_ref(254), 254);
  CHECK_EQ(sj_stencil_ref(255), 255);
  CHECK_EQ(sj_stencil_ref(256), 255);
  CHECK_EQ(sj_stencil_ref(513), 255);
  CHECK(!sj_mesh_stencil_pass(r, params, children, 1, 64));
  CHECK(!sj_mesh_stencil_pass(NULL, params, children, 0, 64));
  CHECK(!sj_mesh_stencil_pass(r, NULL, children, 0, 64));
  CHECK(!sj_mesh_stencil_pass(r, params, NULL, 0, 64));
  for (i = 0; i < sizeof(fields)/sizeof(fields[0]); ++i) {
    r[fields[i]] ^= 1;
    CHECK(!sj_mesh_stencil_pass(r, params, children, 0, 64));
    r[fields[i]] ^= 1;
  }
  params[0] = .5f;
  CHECK(!sj_mesh_stencil_pass(r, params, children, 0, 64));
  params[0] = params[2] = 1.f;
  CHECK(!sj_mesh_stencil_pass(r, params, children, 0, 64));
  params[2] = 0.f;
  children[16] = 1;
  CHECK(!sj_mesh_stencil_pass(r, params, children, 0, 64));
  children[16] = 0;
  g_mesh.renderer = NULL;
  CHECK(!sj_mesh_stencil_pass(r, params, children, 0, 64));
  g_mesh.renderer = r;
  g_mesh.stock_world = 0;
  CHECK(!sj_mesh_stencil_pass(r, params, children, 0, 64));
  g_mesh.stock_world = 1;
  r[0x11d] = r[0x140] = r[0x174] = 0;
}

static void mesh_composite_passes(void)
{
  static const unsigned fields[] = {0x2c, 0x11c, 0x11d, 0x120, 0x13d, 0x140, 0x16c, 0x170, 0x174, 0x938};
  uint8_t *r = mesh.renderer, *children = mesh.state + 0x1e8;
  float params[] = {0.f, .5f, 0.f};
  unsigned i;
  r[0x11c] = 1;
  r[0x140] = 8;
  CHECK(!sj_mesh_composite_pass(r, params, children, 0, 8));
  CHECK(sj_mesh_composite_pass(r, params, children, 0, 9));
  CHECK(sj_mesh_composite_pass(r, params, children, 0, 512));
  CHECK(!sj_mesh_composite_pass(r, params, children, 0, 513));
  CHECK(!sj_mesh_composite_pass(r, params, children, 1, 9));
  CHECK(!sj_mesh_composite_pass(NULL, params, children, 0, 9));
  CHECK(!sj_mesh_composite_pass(r, NULL, children, 0, 9));
  CHECK(!sj_mesh_composite_pass(r, params, NULL, 0, 9));
  for (i = 0; i < sizeof(fields)/sizeof(fields[0]); ++i) {
    r[fields[i]] ^= 1;
    CHECK(!sj_mesh_composite_pass(r, params, children, 0, 9));
    r[fields[i]] ^= 1;
  }
  for (i = 0; i <= 2; i += 2) {
    params[i] = 1.f;
    CHECK(!sj_mesh_composite_pass(r, params, children, 0, 9));
    params[i] = 0.f;
  }
  children[16] = 1;
  CHECK(!sj_mesh_composite_pass(r, params, children, 0, 9));
  children[16] = 0;
  g_stencil.first_error = 0x502;
  CHECK(!sj_mesh_composite_pass(r, params, children, 0, 9));
  g_stencil.first_error = 0;
  g_mesh.renderer = NULL;
  CHECK(!sj_mesh_composite_pass(r, params, children, 0, 9));
  g_mesh.renderer = r;
  g_mesh.stock_world = 0;
  CHECK(!sj_mesh_composite_pass(r, params, children, 0, 9));
  g_mesh.stock_world = 1;
  r[0x11c] = r[0x140] = 0;
}

static void mesh_colour_passes(void)
{
  static const unsigned fields[] = {0x2c, 0x120, 0x13d, 0x16c, 0x170, 0x174, 0x938};
  unsigned i;
  uintptr_t manager = (uintptr_t)mesh.renderer;
  memcpy(mesh.renderer + 0x1b8, &manager, sizeof(manager));
  mesh.renderer[0x938] = 2;
  mesh.renderer[0x120] = 3;
  mesh.renderer[0x200 + 0xec] = 5;
  g_mesh.checked_program = 5;
  g_mesh.checked_generation = g_mesh_generation;
  g_mesh.stock_world = 1;
  mesh_stencil_passes();
  mesh_composite_passes();
  {
    uint8_t tint[80], copy[80];
    memset(tint, 0x5a, sizeof(tint));
    tint[7] = 102;
    tint[14] = 0;
    sj_mesh_full_colour(copy, tint);
    CHECK(copy[7] == 255 && copy[14] == 1);
    CHECK(tint[7] == 102 && !tint[14]);
    CHECK(!memcmp(copy, tint, 7) && !memcmp(copy+8, tint+8, 6));
  }
  mesh_stencil_plan();
  mesh_stencil_bounds();
  mesh_sparse_fade();
  g_mesh_skip_transparent = 0;
  mesh_pass(6, 0);
  g_mesh_skip_transparent = 1;
  mesh_pass(7, 0); /* Never skip the stencil writer. */
  mesh_pass(6, 1);
  for (i = 0; i < sizeof(fields)/sizeof(fields[0]); ++i) {
    mesh.renderer[fields[i]] ^= 1;
    mesh_pass(6, 0);
    mesh.renderer[fields[i]] ^= 1;
  }
  mesh.tint[0] = 1;
  mesh_pass(6, 0);
  mesh.tint[0] = 0;
  mesh.params[0] = 1;
  mesh_pass(6, 0);
  mesh.params[0] = 0;
  mesh.params[2] = 1;
  mesh_pass(6, 0);
  mesh.params[2] = 0;
  mesh.bloom = 1;
  mesh_pass(6, 0);
  mesh.bloom = 0;
  mesh.state[0x1f8] = 1; /* A child may be visible. */
  mesh_pass(6, 0);
  mesh.state[0x1f8] = 0;
  mesh.state[0x170] = 33;
  mesh_pass(6, 0);
  mesh.state[0x170] = 0;
  g_mesh.stock_world = 0;
  mesh_pass(6, 0);
  memset(mesh.renderer + 0x1b8, 0, sizeof(manager));
  g_mesh_skip_transparent = 0;
}

static void mesh_vertex_limits(void)
{
  static const unsigned dx[6] = {0,1,0,1,1,0}, dy[6] = {0,0,1,0,1,1};
  uint32_t i, uploads = mesh.uploads;
  uint64_t rejected = g_mesh.rejected;
  /* 254 copies of 43 adjacent strips exactly fill the input budget. */
  mesh.range[3] = 258;
  memcpy(mesh.buffer + 8, &mesh.range[3], sizeof(uint32_t));
  mesh.vertices_per_element = 6;
  mesh.expected_u = .25f;
  for (i = 0; i < mesh.range[3]; ++i) {
    unsigned x = i/6 + dx[i%6], y = dy[i%6];
    mesh.raw[i][0] = 1.f + x;
    mesh.raw[i][1] = 2.f + y;
    mesh.raw[i][3] = .25f + x/128.f;
    mesh.raw[i][4] = .75f - y/128.f;
    mesh.raw[i][5] = 0;
  }
  mesh.frame[32] = 254;
  CHECK_EQ(mesh.frame[32]*mesh.range[3], SJ_MESH_INPUT_VERTICES);
  sj_mesh_upload_hook(mesh.build, mesh.renderer, mesh.range[3], mesh.raw[0]);
  mesh_render(1); mesh_render(1);
  CHECK_EQ(mesh.uploads, uploads + 1);
  CHECK_EQ(g_mesh.newest->vertices, 254*6);
  mesh.frame[32] = 255;
  mesh_render(0); /* Input overflow even though the simplified output fits. */
  mesh.frame[32] = 32;
  CHECK(mesh.frame[32]*mesh.range[3] > SJ_MESH_VERTICES);
  mesh.raw[6][0] = mesh.raw[8][0] = mesh.raw[11][0] = 2.5f;
  sj_mesh_upload_hook(mesh.build, mesh.renderer, mesh.range[3], mesh.raw[0]);
  mesh_render(0); /* Compact strips with inconsistent UV mapping. */
  mesh.raw[8][0] = 2.f;
  sj_mesh_upload_hook(mesh.build, mesh.renderer, mesh.range[3], mesh.raw[0]);
  mesh_render(0); /* Unpacked triangle stream. */
  CHECK_EQ(g_mesh.rejected, rejected + 3);
  CHECK_EQ(mesh.uploads, uploads + 1);
}

static void test_anim_mesh_cache(void)
{
  unsigned i;
  g_sj_test_qpc_override = 1;
  g_qpc_freq = MOCK_QPC_FREQ;
  g_mesh_api = (SjMeshRenderer){mesh_can_upload, mesh_resource, mesh_symbol, mesh_matrix, mesh_create,
      mesh_release, mesh_push, mesh_colour, mesh_push_matrix, mesh_textures,
      mesh_submit, mesh_pop, &mesh.shader, &mesh.tick, &mesh.draws, mesh_bind_texture, mesh_filter,
      &mesh.bloom_shader};
  g_mesh_fast = mesh_lookup;
  g_mesh_upload = mesh_upload;
  g_mesh_shutdown = mesh_shutdown;
  g_mesh_unload = mesh_unload;
  g_orig_draw_anim_frame = mesh_original;
  mesh.shader = 3;
  mesh.passes = 1;
  memset(mesh.order, 0xff, sizeof(mesh.order));
  for (i = 0; i < SJ_MESH_ELEMENTS; ++i) {
    mesh.elements[i][0] = i;
    mesh.elements[i][4] = 42;
  }
  mesh.vertices_per_element = mesh.range[3] = 3;
  mesh.raw[0][0] = 1;
  mesh.raw[0][1] = 2;
  mesh.raw[0][2] = 99; /* z is not part of POS2D_UV */
  mesh.raw[0][3] = mesh.expected_u = 0.25f;
  mesh.raw[0][4] = 0.75f;
#define PUT_PTR(base, off, val) do { uintptr_t p_ = (uintptr_t)(val); \
  memcpy((base) + (off), &p_, sizeof(p_)); } while (0)
  PUT_PTR(mesh.frame, 24, mesh.elements);
  PUT_PTR(mesh.renderer, 0x1a8, mesh.buffer);
  PUT_PTR(mesh.build, 0x58, mesh.state);
  PUT_PTR(mesh.build, 0x60, mesh.state + 4);
  PUT_PTR(mesh.owner, 0x50, mesh.build);
  PUT_PTR(mesh.alias, 0x50, mesh.build);
  PUT_PTR(mesh.build, 0, mesh.owner);
#undef PUT_PTR
  mesh.buffer[8] = 3;
  mesh.buffer[12] = 16;
  mesh.buffer[20] = 9;
  mesh.renderer[0x2c] = 3;
  mesh.frame[32] = 33;
  CHECK(sj_mesh_fast_hook(mesh.build, mesh.frame, mesh.renderer) == mesh.frame);
  mesh_capture();
  CHECK(!g_source_bytes);
  g_mesh_enabled = 1;
  CHECK(!sj_mesh_fast_hook(mesh.build, mesh.frame, mesh.renderer));
  mesh_render(0); /* Missing upload, no native CPU shadow. */
  mesh.lookups = 0;
  mesh_capture();
  CHECK(g_source_bytes == sizeof(SjMeshSource) + 3*sizeof(SjMeshVertex));
  mesh.raw[0][3] = 0.5f; /* The input can be reused immediately. */
  mesh.frame[32] = 1;
  mesh_render(0);
  mesh.frame[32] = 33;
  mesh_render(1);
  mesh.world[3] = 75;
  mesh_render(1);
  CHECK(mesh.last_x == 75 && mesh.uploads == 1 && mesh.lookups == 33);
  CHECK(g_mesh.hits == 1 && g_mesh.saved == 64);
  mesh_colour_passes();
  mesh.bloom_shader = 16;
  mesh.renderer[0x2c] = 16;
  mesh_render(1);
  CHECK(mesh.uploads == 1 && g_mesh.hits == 2 && mesh.renderer[0x2c] == 16);
  mesh.renderer[0x2c] = 3;

  /* Re-check mutable state even when the exact same key is warm. */
  mesh.passes = 2; mesh_render(0); mesh.passes = 1;
  mesh.order[0] = 1; mesh_render(0); mesh.order[0] = UINT32_MAX;
  mesh.state[0x170] = 1; mesh_render(0); mesh.state[0x170] = 0;
  mesh.state[0x1f8] = 1; mesh_render(0); mesh.state[0x1f8] = 0;
  mesh.state[0x88] = 1; mesh_render(0); mesh.state[0x88] = 0;
  mesh.shader = 4; mesh_render(0); mesh.shader = 3;
  mesh.queued = 1; mesh_render(0); mesh.queued = 0;
  mesh_render(1);
  CHECK_EQ(mesh.uploads, 1);

  sj_mesh_unload_hook(NULL, NULL);
  g_mesh.spent = g_qpc_freq;
  mesh_render(0);
  ++mesh.tick;
  mesh_render(1);
  CHECK_EQ(mesh.uploads, 2);
  sj_mesh_unload_hook(NULL, NULL);
  mesh.range[2] = UINT32_MAX;
  mesh_render(0);
  mesh_render(0);
  CHECK_EQ(g_mesh.rejected, 1);
  mesh.range[2] = 0;
  sj_mesh_unload_hook(NULL, NULL);
  mesh.range[5] = 3; mesh_render(0); mesh.range[5] = 0;
  sj_mesh_unload_hook(NULL, NULL);
  mesh.invalid_upload = 1; mesh_render(0); mesh.invalid_upload = 0;
  mesh_render(1);
  for (i = 0; i < SJ_MESH_WAYS; ++i) {
    sj_mesh_unload_hook(NULL, NULL);
    mesh_render(1);
  }
  CHECK(mesh.releases > 0);
  mesh.expected_u = 0.5f;
  mesh_capture(); /* Same Build, frame, VBO ID and vertex count, new UV. */
  mesh_render(1);
  mesh.frame[32] = 32; mesh_render(1);
  mesh.frame[32] = 2; mesh_render(1);
  sj_mesh_unload_hook(NULL, mesh.alias);
  CHECK(g_source_bytes > 0);
  mesh_render(1);
  sj_mesh_unload_hook(NULL, mesh.owner);
  CHECK(!g_source_bytes);
  mesh_render(0);
  mesh.raw[0][5] = 1; /* Atlas index changes packed U. */
  mesh_capture(); mesh_render(0);
  mesh.raw[0][5] = 0;
  mesh.buffer[8] = 4;
  mesh_capture(); mesh_render(0);
  mesh.buffer[8] = 3;
  sj_mesh_upload_hook(mesh.build, mesh.renderer, INT_MAX, mesh.raw[0]);
  CHECK(!g_source_bytes && g_source_skipped == 1);
  mesh_render(0);
  mesh_capture(); mesh_render(1);
  CHECK_EQ(g_mesh.gpu_bytes, g_mesh.live * 6u * sizeof(SjMeshVertex));
  {
    uint8_t head[0xb0] = {0}, one[0xb0] = {0}, two[0xb0] = {0};
    uint32_t uploads = mesh.uploads;
#define STORE_PTR(base, off, val) do { uintptr_t p_ = (uintptr_t)(val); \
  memcpy((base) + (off), &p_, sizeof(p_)); } while (0)
    mesh.secondary_texture = 71;
    memcpy(mesh.replacement, mesh.build, sizeof(mesh.build));
    STORE_PTR(mesh.replacement, 0x58, &mesh.secondary_texture);
    STORE_PTR(mesh.replacement, 0x60, &mesh.secondary_texture + 1);
    mesh.replacement[0xa8] = 1;
    sj_mesh_upload_hook(mesh.replacement, mesh.renderer, 3, mesh.raw[0]);
    STORE_PTR(mesh.state, 0x168, head);
    STORE_PTR(head, 8, one);
    STORE_PTR(one, 0, head);
    STORE_PTR(one, 16, head);
    STORE_PTR(one, 0x80, mesh.replacement);
    one[0x18] = 43;
    one[0x98] = 55;
    one[0x28] = 0x10;
    mesh.state[0x170] = 1;
    mesh.elements[0][4] = 43;
    mesh_render(1); mesh_render(1);
    CHECK(mesh.uploads == uploads + 1 && mesh.bindings == 2 && g_mesh.dual == 2);
    one[0x98] = 56;
    mesh_render(1);
    CHECK_EQ(mesh.uploads, uploads + 2);
    g_mesh_symbol_effects = 0;
    one[0x28] |= 8; mesh_render(0); one[0x28] = 0x10;
    g_mesh_symbol_effects = 1;
    STORE_PTR(one, 16, two);
    STORE_PTR(two, 0, head);
    STORE_PTR(two, 16, head);
    STORE_PTR(two, 0x80, mesh.third);
    two[0x18] = 44;
    two[0x98] = 57;
    two[0x28] = 0x10;
    mesh.state[0x170] = 2;
    mesh.frame[32] = 3;
    mesh.elements[1][4] = 43;
    mesh.elements[0][4] = 44;
    mesh_render(0); mesh_render(0);
    CHECK(g_mesh.over_limit == 1 && mesh.uploads == uploads+2 && mesh.bindings == 3);
    mesh.state[0x170] = 0;
    mesh.elements[0][4] = mesh.elements[1][4] = 42;
    mesh.frame[32] = 2;
    mesh.secondary_texture = 0;
    mesh_capture();
    mesh_render(1);
    uploads = mesh.uploads;
    g_sj_test_qpc_now += 59*g_qpc_freq;
    ++mesh.tick;
    mesh_render(1);
    CHECK_EQ(mesh.uploads, uploads);
    mesh.shader = 4;
    g_sj_test_qpc_now += 2*g_qpc_freq;
    for (i = 0; i < 16; ++i) { ++mesh.tick; mesh_render(0); }
    CHECK(g_mesh.expired && mesh.uploads == mesh.releases+1);
    g_sj_test_qpc_now += 60*g_qpc_freq;
    for (i = 0; i < 16; ++i) { ++mesh.tick; mesh_render(0); }
    CHECK_EQ(mesh.uploads, mesh.releases);
    mesh.shader = 3;
    mesh_render(1);
    CHECK_EQ(mesh.uploads, uploads+1);
    {
      uint32_t layers[3][4] = {{2}, {0x1d298b03}, {0}};
      mesh.frame[32] = 4;
      mesh.elements[1][0] = 0x1d298b03; /* SNOW */
      mesh_capture();
      STORE_PTR(mesh.state, 0x148, layers);
      STORE_PTR(mesh.state, 0x150, layers+2);
      uploads = mesh.uploads;
      mesh.hidden = 2;
      mesh_render(1); mesh_render(1);
      CHECK_EQ(mesh.uploads, uploads + 1);
      layers[1][0]++; /* Same vector, SNOW now visible. */
      mesh.hidden = 1;
      mesh_render(1);
      CHECK_EQ(mesh.uploads, uploads + 2);
      layers[0][0] = 5;
      mesh.hidden = 0;
      mesh_render(1);
      CHECK_EQ(mesh.uploads, uploads + 3);
      layers[1][0] = 1; /* Unsorted. */
      mesh_render(0);
      layers[0][0] = 0;
      layers[1][0] = 2;
      layers[2][0] = 3;
      STORE_PTR(mesh.state, 0x150, layers+3);
      mesh_render(0); /* Single visible element. */
      STORE_PTR(mesh.state, 0x150, layers);
      STORE_PTR(one, 16, head);
      mesh.state[0x170] = 1;
      mesh.elements[1][4] = 43;
      one[0x28] = 0x19; /* Hidden even with other effect bits. */
      mesh_capture();
      mesh.hidden = 1;
      mesh_render(1); mesh_render(1);
      one[0x28] = 0x18; /* Independent tint on a replacement Build. */
      mesh.effects = 1;
      mesh.tint[0] = mesh.tint[5] = mesh.tint[10] = mesh.tint[15] = 1;
      mesh.tint[3] = 3;
      {
        const float local[16] = {2,0,0,1, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        memcpy(one+0x2c, local, sizeof(local));
      }
      mesh.hidden = 0;
      mesh_render(3);
      CHECK(mesh.starts[0] == 0 && mesh.counts[0] == 6);
      CHECK(mesh.starts[1] == 6 && mesh.counts[1] == 3 && mesh.starts[2] == 9);
      CHECK(mesh.matrices[0][3] == 3 && mesh.matrices[1][3] == 7 && mesh.matrices[2][3] == 3);
      uploads = mesh.uploads;
      {
        float scale = 4;
        memcpy(one+0x2c, &scale, sizeof(scale));
        mesh_render(3);
        CHECK(mesh.matrices[1][3] == 13 && mesh.uploads == uploads);
        scale = 2;
        memcpy(one+0x2c, &scale, sizeof(scale));
      }
      one[0x28] = 0x1e;
      one[0x29] = 192;
      mesh.params[0] = 7.f;
      mesh.params[1] = .25f;
      mesh.params[2] = 1.f;
      mesh.bloom = 1;
      mesh.renderer[0x2c] = 16;
      mesh_render(3);
      CHECK(mesh.sent[1][0] == 7 && mesh.sent[1][1] == 192.f/255.f && mesh.sent[1][2] == 0);
      CHECK(mesh.sent[2][1] == .25f && mesh.sent[2][2] == 1 && mesh.matrices[1][3] == 7);
      mesh.bloom = 0;
      mesh.renderer[0x2c] = 3;
      one[0x28] = 0x16;
      one[0x29] = 1; /* Below the base light. No redundant split. */
      mesh_render(1);
      CHECK(mesh.sent[0][1] == .25f && mesh.sent[0][2] == 1);
      one[0x29] = 255;
      mesh_render(3);
      CHECK(mesh.sent[1][1] == 1 && mesh.sent[1][2] == 1 && mesh.matrices[1][3] == 3);
      CHECK_EQ(mesh.uploads, uploads);
      mesh.effects = 0;
      one[0x28] = 0x10;
      mesh_render(1);
      CHECK_EQ(mesh.uploads, uploads);
      one[0x28] = 0x20;
      mesh_render(0); /* Unknown flag. */
      mesh.effects = 1;
      STORE_PTR(one, 16, two);
      STORE_PTR(two, 16, head);
      mesh.state[0x170] = 2;
      mesh.elements[2][4] = 44;
      one[0x28] = two[0x28] = 4;
      one[0x29] = two[0x29] = 128;
      mesh_capture();
      mesh_render(3);
      CHECK(mesh.starts[1] == 3 && mesh.counts[1] == 6 && mesh.sent[1][1] == 128.f/255.f);
      uploads = mesh.uploads;
      two[0x29] = 200;
      mesh_render(4);
      CHECK(mesh.sent[1][1] == 200.f/255.f && mesh.sent[2][1] == 128.f/255.f);
      mesh.params[1] = 1;
      mesh_render(1);
      CHECK_EQ(mesh.uploads, uploads);
      memset(mesh.params, 0, sizeof(mesh.params));
      mesh.effects = 0;
      mesh.elements[2][4] = 42;
      STORE_PTR(one, 16, head);
      mesh.state[0x170] = 0;
      mesh.elements[1][4] = 42;
      STORE_PTR(mesh.state, 0x148, NULL);
      STORE_PTR(mesh.state, 0x150, NULL);
    }
    {
      uint8_t node[0x50] = {0}, parent[0x50] = {0}, siblings[34][0x120] = {{0}};
      SjMeshFamily family = {mesh.state+0x1e8, 0, 0};
      unsigned before;
      STORE_PTR(mesh.state, 0x1f0, parent);
      STORE_PTR(parent, 8, node);
      STORE_PTR(node, 0, parent);
      STORE_PTR(node, 16, parent);
      STORE_PTR(node, 0x30, siblings);
      STORE_PTR(node, 0x38, siblings+3);
      node[0x18] = 43;
      mesh.state[0x1f8] = 1;
      mesh.elements[2][4] = 43;
      mesh.frame[32] = 5;
      mesh.segmented = 1;
      mesh_capture();
      mesh_render(1);
      CHECK_EQ(mesh.phase, 3);
      CHECK(!g_mesh.newest->pins && !g_mesh_family && !g_mesh_depth);
      before = mesh.uploads;
      mesh.phase = mesh.segmented = 0;
      node[0x18] = 46;
      mesh_render(1); /* Changing the attachment reuses the same VBO. */
      CHECK_EQ(mesh.uploads, before);
      node[0x18] = 43;
      mesh.segmented = 1;
      mesh_render(1);
      CHECK(mesh.phase == 3 && mesh.uploads == before);
      mesh.phase = 0;
      /* An illuminated, tinted anchor stays in the native loop. Its child
      ** receives the original params and tint, even on a failed rebind. */
      mesh.state[0x170] = 1;
      one[0x28] = 0x0e;
      one[0x29] = 255;
      mesh.params[1] = .25f;
      mesh.params[2] = 1.f;
      mesh.bloom = 1;
      mesh_render(1);
      CHECK(mesh.phase == 3 && mesh.uploads == before);
      CHECK(mesh.params[1] == .25f && mesh.params[2] == 1.f && mesh.tint[3] == 3);
      mesh.phase = 0;
      mesh.invalidate_pages = 1;
      mesh_render(1); /* Child changed the atlas. Only the suffix returns to DST. */
      CHECK(mesh.phase == 3 && mesh.uploads == before);
      CHECK(!g_mesh.newest->pins && !g_mesh_family && !g_mesh_depth);
      mesh.state[0x170] = 0;
      mesh.bloom = 0;
      memset(mesh.params, 0, sizeof(mesh.params));
      STORE_PTR(mesh.build, 0x60, mesh.state+4);
      mesh.invalidate_pages = 0;
      mesh.segmented = 0;
      for (i = 0; i < 34; ++i) {
        unsigned j;
        for (j = 0xc0; j <= 0xf0; j += 16) memset(siblings[i]+j, 0xff, 4);
        siblings[i][0x100] = (uint8_t)i;
      }
      g_mesh_family = &family;
      CHECK_EQ(sj_mesh_siblings(siblings[0]), 3);
      CHECK_EQ(sj_mesh_siblings(siblings[1]), 2);
      CHECK_EQ(sj_mesh_siblings(siblings[2]), 0);
      {
        float world[16] = {1,0,0,8, 0,1,0,10, 0,0,1,0, 0,0,0,1};
        float parent_m[16] = {1,0,0,1, 0,1,0,2, 0,0,1,0, 0,0,0,1};
        uint8_t child_frame[40];
        uint32_t pass, child_drawn;
        memcpy(child_frame, mesh.frame, sizeof(child_frame));
        child_frame[32] = 1;
        mesh.group_size = 3;
        for (i = 0; i < 34; ++i) {
          float x = (float)i*5;
          memcpy(siblings[i]+0x100, &x, sizeof(x));
          STORE_PTR(siblings[i], 8, mesh.build);
        }
        before = mesh.uploads;
        g_mesh_depth = 1;
        for (pass = 0; pass < 2; ++pass) {
          uint32_t submissions = mesh.submissions;
          g_mesh_child_advance = pass;
          CHECK_EQ(mesh_walk_children(child_frame, world, parent_m, (uintptr_t)siblings,
                                      (uintptr_t)(siblings+3), &child_drawn), pass ? 1 : 3);
          CHECK_EQ(mesh.submissions, submissions+1);
          CHECK(child_drawn == 3 && !family.skip && g_mesh_depth == 1);
          CHECK(mesh.last_x == 9+pass && g_mesh_family == &family);
          ++world[3];
        }
        CHECK_EQ(mesh.uploads, before+1);
        CHECK(g_mesh.sibling_groups == 2 && g_mesh.siblings == 6);
        CHECK_EQ(g_mesh.skipped_preparations, 2);
        {
          /* Two adjacent groups on one anchor, plus one dissimilar tail. */
          uint32_t fallback = mesh.fallback, submissions = mesh.submissions;
          uint64_t skipped = g_mesh.skipped_preparations;
          for (i = 15; i < 30; ++i) {
            siblings[i][0x18] = 1;
            memcpy(siblings[i]+0x100, siblings[i-15]+0x100, 8);
          }
          STORE_PTR(node, 0x38, siblings+31);
          mesh.group_size = 15;
          CHECK_EQ(mesh_walk_children(child_frame, world, parent_m, (uintptr_t)siblings,
                                      (uintptr_t)(siblings+31), &child_drawn), 3);
          CHECK_EQ(child_drawn, 31);
          CHECK_EQ(mesh.submissions, submissions+2);
          CHECK_EQ(mesh.fallback, fallback+1);
          CHECK_EQ(g_mesh.skipped_preparations, skipped+28);
          CHECK(!family.skip && g_mesh_depth == 1 && g_mesh_family == &family);
          for (i = 15; i < 30; ++i) siblings[i][0x18] = 0;
          mesh.group_size = 32;
          STORE_PTR(node, 0x38, siblings+33);
          CHECK_EQ(mesh_walk_children(child_frame, world, parent_m, (uintptr_t)siblings,
                                      (uintptr_t)(siblings+33), &child_drawn), 2);
          CHECK_EQ(child_drawn, 33);
          CHECK_EQ(mesh.fallback, fallback+2);
          CHECK_EQ(g_mesh.skipped_preparations, skipped+59);
          STORE_PTR(node, 0x38, siblings+34);
          CHECK_EQ(sj_mesh_siblings(siblings[0]), 32);
          CHECK_EQ(sj_mesh_siblings(siblings[32]), 2);
          /* An unconfirmed group cannot advance even by a single record. */
          STORE_PTR(node, 0x38, siblings+2);
          mesh.group_size = 2;
          g_mesh.spent = g_qpc_freq;
          CHECK_EQ(mesh_walk_children(child_frame, world, parent_m, (uintptr_t)siblings,
                                      (uintptr_t)(siblings+2), &child_drawn), 2);
          g_mesh.spent = 0;
          mesh.invalid_upload = 1;
          CHECK_EQ(mesh_walk_children(child_frame, world, parent_m, (uintptr_t)siblings,
                                      (uintptr_t)(siblings+2), &child_drawn), 2);
          mesh.invalid_upload = 0;
          CHECK_EQ(mesh.fallback, fallback+6);
          CHECK_EQ(g_mesh.skipped_preparations, skipped+59);
          CHECK_EQ(mesh_walk_children(child_frame, world, parent_m, (uintptr_t)siblings,
                                      (uintptr_t)(siblings+2), &child_drawn), 1);
          CHECK_EQ(child_drawn, 2);
          CHECK_EQ(g_mesh.skipped_preparations, skipped+60);
          CHECK(!family.skip && g_mesh_depth == 1 && g_mesh_family == &family);
          STORE_PTR(node, 0x38, siblings+3);
        }
        g_mesh_child_advance = 0;
        mesh.group_size = 0;
        g_mesh_depth = 0;
        {
          /* Differences in time, colour, nested state, depth, filtering,
          ** lighting, mirroring or frame limits must end a run. */
          static const unsigned field[] = {0x14,0x1c,0xa0,0xb8,0x108,0x114,0x115,
                                           0x117,0x118,0x119,0x11b};
          for (i = 0; i < sizeof(field)/sizeof(field[0]); ++i) {
            siblings[1][field[i]] ^= 1;
            CHECK_EQ(sj_mesh_siblings(siblings[0]), 0);
            siblings[1][field[i]] ^= 1;
          }
          CHECK_EQ(sj_mesh_siblings(siblings[0]), 3);
          STORE_PTR(node, 0x38, siblings[3]+1);
          CHECK_EQ(sj_mesh_siblings(siblings[0]), 0);
          STORE_PTR(node, 0x38, siblings+3);
        }
      }
      siblings[2][0x11b] = 1;
      CHECK_EQ(sj_mesh_siblings(siblings[0]), 2);
      siblings[1][0x18] = 1;
      CHECK_EQ(sj_mesh_siblings(siblings[0]), 0);
      CHECK_EQ(sj_mesh_sibling_count(family.map, (uintptr_t)siblings+1), 0);
      g_mesh_family = NULL;
      mesh.state[0x1f8] = 0;
      STORE_PTR(mesh.state, 0x1f0, NULL);
      mesh.elements[2][4] = 42;
      mesh.frame[32] = 4;
    }
    {
      uint32_t textures[] = {60,61,62,63,64,65};
      SjMeshEntry e = {0};
      SjMeshBake bake = {0};
      STORE_PTR(mesh.build, 0x58, textures);
      STORE_PTR(mesh.build, 0x60, textures+2);
      mesh.raw[0][5] = 1;
      mesh_capture(); mesh_render(0); /* A triangle cannot span pages. */
      mesh.raw[1][5] = mesh.raw[2][5] = 1;
      mesh.expected_u = 2.5f;
      mesh_capture(); mesh_render(1); mesh_render(1);
      STORE_PTR(mesh.build, 0x60, textures+1);
      mesh_render(0); /* Recheck page count on a hit. */
      STORE_PTR(mesh.build, 0x60, textures+6);
      mesh_render(0);
      STORE_PTR(mesh.build, 0x60, textures+2);
      STORE_PTR(mesh.replacement, 0x58, textures+2);
      STORE_PTR(mesh.replacement, 0x60, textures+5);
      CHECK_EQ(sj_mesh_sampler(&bake, (uintptr_t)mesh.build), 0);
      CHECK_EQ(sj_mesh_sampler(&bake, (uintptr_t)mesh.replacement), 2);
      CHECK_EQ(sj_mesh_sampler(&bake, (uintptr_t)mesh.replacement), 2);
      CHECK_EQ(bake.pages, 5);
      STORE_PTR(mesh.third, 0x58, textures+5);
      STORE_PTR(mesh.third, 0x60, textures+6);
      CHECK(sj_mesh_sampler(&bake, (uintptr_t)mesh.third) < 0);
      memcpy(e.atlas, bake.atlas, sizeof(e.atlas));
      memcpy(e.span, bake.span, sizeof(e.span));
      e.pages = bake.pages;
      CHECK(sj_mesh_bind_pages(&e, mesh.renderer, &mesh.bound, 1, 2));
      CHECK(mesh.slots[5] == 62 && mesh.slots[6] == 63 && mesh.slots[7] == 64);
      CHECK(!mesh.slots[2] && !mesh.slots[3] && !mesh.slots[4]);
      textures[4] = UINT32_MAX;
      CHECK(!sj_mesh_bind_pages(&e, mesh.renderer, &mesh.bound, 1, 2));
      sj_source_drop(bake.pinned[0]);
      sj_source_drop(bake.pinned[2]);
      STORE_PTR(mesh.build, 0x60, textures+4);
      mesh_capture();
      mesh_render(0); /* Shader unavailable, no partial submission. */
      CHECK_EQ(g_mesh.wide_fallback, 1);
      STORE_PTR(mesh.build, 0x60, textures+1);
      mesh_vertex_limits();
    }
#undef STORE_PTR
  }
  sj_mesh_shutdown_hook(mesh.renderer);
  CHECK(!g_source_bytes);
  CHECK(!g_mesh.sets && !g_mesh.oldest && !g_mesh.newest && !g_mesh.gpu_bytes);
  CHECK_EQ(mesh.releases, mesh.uploads);
  CHECK(!g_mesh.renderer);
  g_mesh_enabled = 0;
  g_orig_draw_anim_frame = NULL;
}

/* Simulate a plugin taking over after the loader has captured a Build.
** Either patch may have a new owner, in which case neither may be changed. */
static void test_mesh_plugin_handoff(void)
{
  static const uint8_t original[] = {0x4c,0x89,0x4c,0x24,0x20,0x4c,0x89,0x44,0x24,0x18};
  static const uint8_t jump[] = {0xe9,1,2,3,4};
  uintptr_t base = g_opt_exe_base, manager = (uintptr_t)mesh.buffer;
  draw_anim_frame_fn draw = g_orig_draw_anim_frame;
  void *(*fast)(void *, void *, void *) = g_mesh_fast;
  void (*upload)(void *, void *, int, const float *) = g_mesh_upload;
  int advance = g_mesh_child_advance;
  LONG enabled = g_mesh_enabled, generation = g_mesh_generation;
  uint8_t redirect[sizeof(g_draw_redirect)], step[sizeof(g_child_step)];
  uint8_t *image = VirtualAlloc(NULL, 0xf4000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
  uint8_t *site, *child;
  DWORD old;
  MEMORY_BASIC_INFORMATION info;
  CHECK(image != NULL);
  if (!image) return;
  memcpy(redirect, g_draw_redirect, sizeof(redirect));
  memcpy(step, g_child_step, sizeof(step));
  g_opt_exe_base = (uintptr_t)image;
  site = image + SJ_DRAW_ANIM_RVA;
  child = image + SJ_CHILD_LOOP_RVA;
  memcpy(site, original, sizeof(original));
  memcpy(site, jump, sizeof(jump));
  memcpy(g_draw_redirect, jump, sizeof(jump));
  memcpy(child, sj_child_loop, sizeof(sj_child_loop));
  g_mesh_child_advance = sj_install_child_advance();
  CHECK(g_mesh_child_advance);
  g_orig_draw_anim_frame = mesh_original;
  g_mesh_fast = mesh_lookup;
  g_mesh_upload = mesh_upload;
  g_mesh_enabled = 1;
  memset(mesh.build, 0, sizeof(mesh.build));
  memcpy(mesh.renderer + 0x1a8, &manager, sizeof(manager));
  mesh_capture();
  CHECK(g_source_bytes && !sj_mesh_fast_hook(mesh.build, mesh.frame, mesh.renderer));
  site[4] ^= 1;
  sj_dst_opt_win64_yield_draw_anim_frame();
  CHECK(site[4] != jump[4] && !memcmp(child, g_child_step, sizeof(g_child_step)));
  site[4] ^= 1;
  child[3] ^= 1;
  sj_dst_opt_win64_yield_draw_anim_frame();
  CHECK(child[3] != g_child_step[3] && !memcmp(site, jump, sizeof(jump)));
  CHECK(g_mesh_enabled && g_mesh_child_advance && g_source_bytes);
  child[3] ^= 1;
  CHECK(VirtualProtect(site, sizeof(jump), PAGE_EXECUTE_READ, &old));
  sj_dst_opt_win64_yield_draw_anim_frame();
  CHECK(VirtualQuery(site, &info, sizeof(info)) == sizeof(info));
  CHECK_EQ(info.Protect, PAGE_EXECUTE_READ);
  CHECK(!memcmp(site, original, sizeof(original)));
  CHECK(!memcmp(child, sj_child_loop, sizeof(sj_child_loop)));
  CHECK(!g_mesh_enabled && !g_mesh_child_advance && !g_source_bytes);
  CHECK(g_orig_draw_anim_frame == mesh_original);
  CHECK(sj_mesh_fast_hook(mesh.build, mesh.frame, mesh.renderer) == mesh.frame);
  mesh_capture();
  CHECK(!g_source_bytes);
  sj_dst_opt_win64_yield_draw_anim_frame();
  CHECK_EQ(g_mesh_generation, generation + 1);
  /* With only BoneTrim installed the child site is outside our ownership. */
  CHECK(VirtualProtect(site, sizeof(jump), PAGE_READWRITE, &old));
  memcpy(site, jump, sizeof(jump));
  memcpy(g_draw_redirect, jump, sizeof(jump));
  child[0] = 0xcc;
  sj_dst_opt_win64_yield_draw_anim_frame();
  CHECK(!memcmp(site, original, sizeof(original)) && child[0] == 0xcc);
  CHECK_EQ(g_mesh_generation, generation + 1);
  g_mesh_generation = generation;
  g_mesh_enabled = enabled;
  g_mesh_child_advance = advance;
  g_orig_draw_anim_frame = draw;
  g_mesh_fast = fast;
  g_mesh_upload = upload;
  g_opt_exe_base = base;
  memcpy(g_draw_redirect, redirect, sizeof(redirect));
  memcpy(g_child_step, step, sizeof(step));
  CHECK(VirtualFree(image, 0, MEM_RELEASE));
}

static void test_mesh_capacity(void)
{
  unsigned i;
  uint32_t vertices = SJ_MESH_VERTICES/2;
  uint32_t bytes = vertices * sizeof(SjMeshVertex);
  uint32_t count = SJ_MESH_GPU_LIMIT / bytes;
  SjMeshEntry *items = calloc(count, sizeof(*items));
  CHECK_EQ(sj_mesh_capacity(NULL), SJ_MESH_DEFAULT_ENTRIES);
  CHECK_EQ(sj_mesh_capacity("512"), 512);
  CHECK_EQ(sj_mesh_capacity("4096"), 4096);
  CHECK_EQ(sj_mesh_capacity("8192"), 8192);
  CHECK_EQ(sj_mesh_capacity("8192x"), SJ_MESH_DEFAULT_ENTRIES);
  CHECK_EQ(sj_mesh_capacity("0"), SJ_MESH_DEFAULT_ENTRIES);
  CHECK(items && count > 512);
  if (!items) return;
  g_mesh.renderer = mesh.renderer;
  g_mesh.manager = mesh.buffer;
  g_mesh_api.release = mesh_release;
  g_mesh.now = sj_qpc_now();
  g_qpc_freq = MOCK_QPC_FREQ;
  for (i = 0; i < count; ++i) {
    items[i].vbo = 101 + i;
    items[i].vertices = vertices;
    ++g_mesh.live;
    g_mesh.gpu_bytes += bytes;
    sj_mesh_touch(&items[i]);
  }
  sj_mesh_touch(&items[0]);
  CHECK(g_mesh.newest == items && g_mesh.oldest == items+1);
  items[1].pins = 1;
  CHECK(!sj_mesh_make_room(vertices, sj_qpc_now()));
  CHECK(items[1].vertices == vertices && g_mesh.live == count);
  items[1].pins = 0;
  CHECK(sj_mesh_make_room(vertices, sj_qpc_now()));
  CHECK_EQ(g_mesh.budget_evictions, 1);
  CHECK_EQ(g_mesh.gpu_bytes, (count-1)*bytes);
  CHECK(!items[1].age && !items[1].vertices && items[0].vertices);
  CHECK(g_mesh.oldest == items+2 && !items[2].older);
  CHECK(!sj_mesh_make_room(SJ_MESH_VERTICES+1, sj_qpc_now()));
  g_sj_test_qpc_now += (SJ_MESH_IDLE_SECONDS + 1)*g_qpc_freq;
  g_mesh.tick = mesh.tick - 1;
  sj_mesh_maintain(mesh.renderer);
  CHECK_EQ(g_mesh.expired, 32);
  CHECK_EQ(g_mesh.live, count-33);
  while (g_mesh.oldest) sj_mesh_discard(g_mesh.oldest);
  CHECK(!g_mesh.gpu_bytes && !g_mesh.live && !g_mesh.newest);
  free(items);
  memset(&g_mesh, 0, sizeof(g_mesh));
}

static void test_mesh_children(void)
{
  float world[] = {1,0,0,10, 0,1,0,20, 0,0,1,30, 0,0,0,1};
  float parent[] = {0,-2,0,1, 3,0,0,2, 0,0,1,3, 0,0,0,1};
  float shift[] = {4,5,6}, out[16];
  uint8_t group[3][0x120] = {{0}};
  SjMeshKey a = {0}, b = {0};
  sj_mesh_child_world(out, world, parent, shift);
  CHECK(out[3] == 1 && out[7] == 34 && out[11] == 39);
  CHECK(out[1] == -2 && out[4] == 3);
  memcpy(group[1]+0x100, shift, 8);
  sj_mesh_child_key(&a, group[0], 3);
  memcpy(group[1]+0x100, shift+1, 8);
  sj_mesh_child_key(&b, group[0], 3);
  CHECK(a.variant != b.variant && a.xy[1][0] == 4 && b.xy[1][0] == 5);
  g_mesh.scratch[0] = (SjMeshVertex){1,2,.5f,1};
  g_mesh.scratch[1] = (SjMeshVertex){3,4,.25f,1};
  CHECK_EQ(sj_mesh_expand_children(&a, 2), 6);
  CHECK(g_mesh.scratch[2].x == 5 && g_mesh.scratch[2].y == 7);
  CHECK(g_mesh.scratch[3].x == 7 && g_mesh.scratch[3].u == .25f);
  CHECK(g_mesh.scratch[5].x == 3 && g_mesh.scratch[5].y == 4);
  CHECK_EQ(sj_mesh_expand_children(&a, SJ_MESH_VERTICES), 0);
  CHECK_EQ(sj_mesh_page_limit("2"), 2);
  CHECK_EQ(sj_mesh_page_limit("4"), 4);
  CHECK_EQ(sj_mesh_page_limit("6"), 5);
  CHECK_EQ(sj_mesh_page_limit(NULL), 5);
}

/* Run the actual installer against an isolated image, including page protection.
** A signature failure in either half must leave the other half untouched. */
static void test_renderbuffer_release(void)
{
  const size_t len = sizeof(sj_primary_release);
  uint8_t expected[sizeof(sj_primary_release)];
  uintptr_t saved_base = g_opt_exe_base;
  uint8_t *image = VirtualAlloc(NULL, 0x540000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
  uint8_t *site;
  uintptr_t *retire;
  MEMORY_BASIC_INFORMATION info;
  DWORD old;
  size_t i;
  CHECK(image != NULL);
  if (!image) return;
  g_opt_exe_base = (uintptr_t)image;
  site = image + 0x3369;
  retire = (uintptr_t *)(image + 0x53e360);
  *retire = (uintptr_t)(image + 0x37f7d0);
  memcpy(site, sj_primary_release, len);
  for (i = 0; i < sizeof(sj_renderbuffer_checks)/sizeof(sj_renderbuffer_checks[0]); ++i)
    memcpy(image + sj_renderbuffer_checks[i].rva, sj_renderbuffer_checks[i].sig, 16);
  for (i = 0; i < len; ++i) {
    site[i] ^= 1;
    CHECK(!sj_install_renderbuffer_release());
    site[i] ^= 1;
    CHECK(!memcmp(site, sj_primary_release, len));
  }
  ++*retire;
  CHECK(!sj_install_renderbuffer_release());
  CHECK(!memcmp(site, sj_primary_release, len));
  --*retire;
  for (i = 0; i < sizeof(sj_renderbuffer_checks)/sizeof(sj_renderbuffer_checks[0]); ++i) {
    uint8_t *p = image + sj_renderbuffer_checks[i].rva;
    *p ^= 1;
    CHECK(!sj_install_renderbuffer_release());
    CHECK(!memcmp(site, sj_primary_release, len));
    *p ^= 1;
  }

  /* Only the direct deletes change. Manager calls, invalidations and the
  ** shared destructor must be identical, even after a second install. */
  CHECK_EQ(len, 102);
  memcpy(expected, site, len);
  memset(expected + (0x337b - 0x3369), 0x90, 5);
  memset(expected + (0x33ae - 0x3369), 0x90, 5);
  CHECK(VirtualProtect(site, len, PAGE_EXECUTE_READ, &old));
  CHECK(sj_install_renderbuffer_release());
  CHECK(VirtualQuery(site, &info, sizeof(info)) == sizeof(info));
  CHECK_EQ(info.Protect, PAGE_EXECUTE_READ);
  CHECK(!memcmp(site, expected, len));
  CHECK(!sj_install_renderbuffer_release());
  CHECK(!memcmp(site, expected, len));
  for (i = 0; i < sizeof(sj_renderbuffer_checks)/sizeof(sj_renderbuffer_checks[0]); ++i)
    CHECK(!memcmp(image + sj_renderbuffer_checks[i].rva, sj_renderbuffer_checks[i].sig, 16));
  g_opt_exe_base = saved_base;
  CHECK(VirtualFree(image, 0, MEM_RELEASE));
}
