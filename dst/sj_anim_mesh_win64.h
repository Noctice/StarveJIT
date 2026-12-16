/*
** Build 765779, Win64 client only. Included by sj_dst_opt_win64.c.
** Bake the ordinary DrawAnimFrame loop in object space. All renderer calls
** use DST's own resource manager and state stacks, including on cache hits.
*/
#ifndef SJ_ANIM_MESH_WIN64_H
#define SJ_ANIM_MESH_WIN64_H

#include <math.h>

typedef struct { float x, y, u, v; } SjMeshVertex;
typedef struct {
  uint8_t (*can_upload)(void);
  void *(*resource)(void *, uint32_t);
  const uint32_t *(*symbol)(void *, const void *, uint32_t);
  void (*matrix)(void *, const uint8_t *, void *, void *, const void *);
  uint32_t (*create)(void *, uint32_t, uint32_t, uint32_t, const void *, int);
  void (*release)(void *, uint32_t);
  void (*push)(void *, uint32_t, uint32_t, const void *);
  void *(*colour)(void *);
  void (*push_matrix)(void *, uint32_t, const void *);
  void (*textures)(void *, void *, uint32_t, uint32_t);
  void (*draw)(void *, const void *, uint32_t, uint32_t, uint32_t);
  void (*pop)(void *, uint32_t);
  const uint32_t *shader, *tick;
  uint32_t *draws;
  void (*bind_texture)(void *, uint32_t, uint32_t);
  void (*filter)(void *, uint32_t, uint32_t, uint32_t, uint32_t);
} SjMeshRenderer;

#define SJ_MESH_SETS 128u
#define SJ_MESH_WAYS 4u
#define SJ_MESH_ELEMENTS 512u
#define SJ_MESH_VERTICES 8190u
#define SJ_MESH_SNOW 0x1d298b03u
#define SJ_MESH_OVERRIDES 32u
#define SJ_MESH_IDLE_SECONDS 60

typedef struct {
  uintptr_t build;
  uint32_t from, to;
} SjMeshOverride;

typedef struct {
  uintptr_t frame, build, elements;
  uint32_t source, count;
  LONG generation;
  uint32_t changes, variant;
  SjMeshOverride change[SJ_MESH_OVERRIDES];
} SjMeshKey;

typedef struct {
  SjMeshKey key;
  uint32_t vbo, vertices;
  uint32_t drawn;
  uint64_t age;
  int64_t last_use;
  uintptr_t atlas[2];
} SjMeshEntry;

typedef struct {
  void *renderer, *manager;
  uint64_t age, hits, uploads, rejected, deferred, saved;
  uint32_t largest_count, largest_input, largest_output;
  uint32_t tick;
  int64_t spent;
  int64_t now;
  uint32_t sweep;
  uint64_t expired, dual, over_limit;
  SjMeshEntry sets[SJ_MESH_SETS][SJ_MESH_WAYS];
  SjMeshVertex scratch[SJ_MESH_VERTICES];
} SjMeshCache;

static SjMeshRenderer g_mesh_api;
static SjMeshCache g_mesh;
static volatile LONG g_mesh_generation;
static int g_mesh_enabled;
static void (*g_mesh_upload)(void *, void *, int, const float *);
static void *(*g_mesh_fast)(void *, void *, void *);
static void (*g_mesh_unload)(void *, void *);
static void (*g_mesh_shutdown)(void *);

static uint32_t sj_mesh_u32(const void *p, size_t offset)
{
  uint32_t value;
  memcpy(&value, (const uint8_t *)p + offset, sizeof(value));
  return value;
}

static uintptr_t sj_mesh_ptr(const void *p, size_t offset)
{
  uintptr_t value;
  memcpy(&value, (const uint8_t *)p + offset, sizeof(value));
  return value;
}

/* In-order snapshot of the symbol map read by 0xf3625. Never key on
** the map address: a wardrobe change may edit an existing node in place.
** Only ordinary replacements (bit 4) have no per-symbol render state. */
static int sj_mesh_overrides(SjMeshKey *key, const void *map)
{
  const uint8_t *stack[SJ_MESH_OVERRIDES], *head, *node;
  uintptr_t count = sj_mesh_ptr(map, 16);
  unsigned depth = 0;
  key->changes = key->variant = 0;
  if (!count) return 1;
  if (count > SJ_MESH_OVERRIDES) return 0;
  head = (const uint8_t *)sj_mesh_ptr(map, 8);
  if (!head) return 0;
  node = (const uint8_t *)sj_mesh_ptr(head, 8);
  while (node != head || depth) {
    SjMeshOverride *item;
    while (node != head) {
      if (!node || depth + key->changes >= count) return 0;
      stack[depth++] = node;
      node = (const uint8_t *)sj_mesh_ptr(node, 0);
    }
    node = stack[--depth];
    if (node[0x28] != 0x10) return 0;
    item = &key->change[key->changes++];
    item->from = sj_mesh_u32(node, 0x18);
    item->build = sj_mesh_ptr(node, 0x80);
    item->to = sj_mesh_u32(node, 0x98);
    if (!item->build) return 0;
    key->variant = sj_uc_mix32(key->variant ^ item->from ^ sj_uc_mix32(item->to)
                               ^ (uint32_t)(item->build >> 3));
    node = (const uint8_t *)sj_mesh_ptr(node, 16);
  }
  return key->changes == count;
}

/* Loader threads own the Build uploads. Keep an immutable packed copy,
** pinned during baking only. No renderer or engine calls under this lock. */
#define SJ_SOURCE_LIMIT (64u * 1024u * 1024u)
#define SJ_SOURCE_BUCKETS 1024u
typedef struct SjMeshSource {
  struct SjMeshSource *next;
  uintptr_t build, manager;
  uint32_t id, count, refs, compact;
  SjMeshVertex vertices[];
} SjMeshSource;

static SRWLOCK g_source_lock = SRWLOCK_INIT;
static SjMeshSource *g_sources[SJ_SOURCE_BUCKETS];
static size_t g_source_bytes, g_source_peak;
static uint32_t g_source_skipped;

static SjMeshSource **sj_source_find(uintptr_t build)
{
  unsigned h = sj_uc_mix32((uint32_t)(build >> 3)) & (SJ_SOURCE_BUCKETS - 1);
  SjMeshSource **p = &g_sources[h];
  while (*p && (*p)->build != build) p = &(*p)->next;
  return p;
}

static void sj_source_drop(SjMeshSource *s)
{
  if (--s->refs == 0) {
    g_source_bytes -= sizeof(*s) + (s->compact ? s->count/3 : s->count) * sizeof(SjMeshVertex);
    free(s);
  }
}

static void sj_source_remove(SjMeshSource **p)
{
  SjMeshSource *s = *p;
  *p = s->next;
  sj_source_drop(s);
}

static SjMeshVertex sj_mesh_pack(const float *v)
{
  return (SjMeshVertex){v[0], v[1], v[3] + 2.f*v[5], v[4]};
}

/* Standard Build quads are two triangles ABC, BDC. Only store A and D
** when all six packed vertices can be recovered exactly, including UV. */
static void sj_mesh_expand(SjMeshVertex *q, SjMeshVertex a, SjMeshVertex d)
{
  q[0] = a;
  q[1] = q[3] = (SjMeshVertex){d.x, a.y, d.u, a.v};
  q[2] = q[5] = (SjMeshVertex){a.x, d.y, a.u, d.v};
  q[4] = d;
}

static int sj_mesh_quads(const float *raw, int count)
{
  if (count % 6) return 0;
  for (; count; count -= 6, raw += 36) {
    SjMeshVertex q[6];
    int j;
    sj_mesh_expand(q, sj_mesh_pack(raw), sj_mesh_pack(raw + 24));
    for (j = 1; j < 6; ++j) {
      SjMeshVertex v = sj_mesh_pack(raw + j*6);
      if (memcmp(&v, &q[j], sizeof(v))) return 0;
    }
  }
  return 1;
}

/* Both Build loaders pass x,y,z,u,v,atlas to 0x176660. Its input stays
** live through the following secondary-stream upload. Mirror its POS2D_UV
** conversion without requesting or accessing the native FastAnim shadow. */
static void sj_mesh_upload_hook(void *build, void *renderer, int count, const float *raw)
{
  SjMeshSource **p, *s = NULL;
  uintptr_t manager;
  uint32_t id;
  size_t bytes;
  int i, compact;
  g_mesh_upload(build, renderer, count, raw);
  if (!g_mesh_enabled) return;
  manager = sj_mesh_ptr(renderer, 0x1a8);
  id = sj_mesh_u32(build, 0x80);
  compact = raw && count > 0 && (size_t)count <= SJ_SOURCE_LIMIT / sizeof(SjMeshVertex) &&
            sj_mesh_quads(raw, count);
  AcquireSRWLockExclusive(&g_source_lock);
  p = sj_source_find((uintptr_t)build);
  if (*p) {
    sj_source_remove(p);
    InterlockedIncrement(&g_mesh_generation); /* Even if the ID is reused. */
  }
  /* Ignore known multi-atlas Builds. Some loaders finish the texture
  ** vector later, so an empty vector is rechecked at draw time. */
  if (manager && id != UINT32_MAX && raw && count > 0 &&
      sj_mesh_ptr(build, 0x60) - sj_mesh_ptr(build, 0x58) <= 4) {
    bytes = sizeof(*s) + (size_t)(compact ? count/3 : count) * sizeof(SjMeshVertex);
    if (bytes <= SJ_SOURCE_LIMIT - g_source_bytes) s = malloc(bytes);
    if (s) {
      s->build = (uintptr_t)build;
      s->manager = manager;
      s->id = id;
      s->count = (uint32_t)count;
      s->refs = 1;
      s->compact = compact;
      if (compact) {
        for (i = 0; i < count/3; i += 2, raw += 36) {
          s->vertices[i] = sj_mesh_pack(raw);
          s->vertices[i+1] = sj_mesh_pack(raw + 24);
        }
      } else {
        for (i = 0; i < count; ++i, raw += 6)
          s->vertices[i] = sj_mesh_pack(raw);
      }
      s->next = NULL;
      *p = s;
      g_source_bytes += bytes;
      if (g_source_bytes > g_source_peak) g_source_peak = g_source_bytes;
    } else {
      ++g_source_skipped;
    }
  }
  ReleaseSRWLockExclusive(&g_source_lock);
}

/* NULL selects the stock per-element loop for every unsupported draw.
** Stay transparent if installation of DrawAnimFrame did not finish. */
static void *sj_mesh_fast_hook(void *build, void *anim, void *renderer)
{
  return g_mesh_enabled ? NULL : g_mesh_fast(build, anim, renderer);
}

/* Invalidate frame pointers even for animation-only assets. Only the
** owner releases the Build. GPU resources stay on the renderer thread. */
static void sj_mesh_unload_hook(void *manager, void *asset)
{
  if (g_mesh_enabled) {
    uintptr_t build = asset ? sj_mesh_ptr(asset, 0x50) : 0;
    AcquireSRWLockExclusive(&g_source_lock);
    if (build && sj_mesh_ptr((void *)build, 0) == (uintptr_t)asset) {
      SjMeshSource **p = sj_source_find(build);
      if (*p) sj_source_remove(p);
    }
    InterlockedIncrement(&g_mesh_generation);
    ReleaseSRWLockExclusive(&g_source_lock);
  }
  g_mesh_unload(manager, asset);
}

static void sj_mesh_discard(SjMeshEntry *e)
{
  if (e->vertices) {
    if (sj_mesh_u32(g_mesh.renderer, 0x10) == e->vbo)
      *(uint32_t *)((uint8_t *)g_mesh.renderer + 0x10) = UINT32_MAX;
    g_mesh_api.release(g_mesh.manager, e->vbo);
    e->vertices = 0;
  }
  e->age = 0;
}

/* Sweep eight sets per animation tick, including on unsupported draws.
** Only the owning renderer can delete buffers. The age counter is still
** used for immediate eviction when all four ways are occupied. */
static void sj_mesh_maintain(void *renderer)
{
  unsigned i, j;
  if (!g_mesh.renderer || renderer != g_mesh.renderer || g_mesh.tick == *g_mesh_api.tick ||
      !g_mesh_api.can_upload() || (void *)sj_mesh_ptr(renderer, 0x1a8) != g_mesh.manager)
    return;
  g_mesh.tick = *g_mesh_api.tick;
  g_mesh.spent = 0;
  g_mesh.now = sj_qpc_now();
  for (i = 0; i < 8; ++i) {
    SjMeshEntry *set = g_mesh.sets[g_mesh.sweep++ % SJ_MESH_SETS];
    for (j = 0; j < SJ_MESH_WAYS; ++j) {
      SjMeshEntry *e = &set[j];
      if (e->age && g_mesh.now - e->last_use >= SJ_MESH_IDLE_SECONDS*g_qpc_freq) {
        if (e->vertices) ++g_mesh.expired;
        sj_mesh_discard(e);
      }
    }
  }
}

static void sj_mesh_shutdown_hook(void *renderer)
{
  if (g_mesh_enabled) {
    unsigned i;
    size_t peak;
    uint32_t skipped;
    AcquireSRWLockExclusive(&g_source_lock);
    for (i = 0; i < SJ_SOURCE_BUCKETS; ++i)
      while (g_sources[i]) sj_source_remove(&g_sources[i]);
    InterlockedIncrement(&g_mesh_generation);
    peak = g_source_peak;
    skipped = g_source_skipped;
    g_source_peak = g_source_bytes;
    g_source_skipped = 0;
    ReleaseSRWLockExclusive(&g_source_lock);
    if (g_opt_log)
      g_opt_log("AnimMeshCache source_peak_bytes=%llu skipped=%u",
                (unsigned long long)peak, (unsigned)skipped);
  }
  if (renderer == g_mesh.renderer) {
    unsigned i, j;
    for (i = 0; i < SJ_MESH_SETS; ++i)
      for (j = 0; j < SJ_MESH_WAYS; ++j)
        sj_mesh_discard(&g_mesh.sets[i][j]);
    if (g_opt_log)
      g_opt_log("AnimMeshCache dual_draws=%llu over_limit=%llu expired_buffers=%llu",
                (unsigned long long)g_mesh.dual, (unsigned long long)g_mesh.over_limit,
                (unsigned long long)g_mesh.expired);
    if (g_opt_log)
      g_opt_log("AnimMeshCache largest frame: elements=%u input_vertices=%u output_vertices=%u",
                g_mesh.largest_count, g_mesh.largest_input, g_mesh.largest_output);
    if (g_opt_log)
      g_opt_log("AnimMeshCache uploads=%llu hits=%llu rejected=%llu deferred=%llu saved_draws=%llu",
                (unsigned long long)g_mesh.uploads, (unsigned long long)g_mesh.hits,
                (unsigned long long)g_mesh.rejected, (unsigned long long)g_mesh.deferred,
                (unsigned long long)g_mesh.saved);
    memset(&g_mesh, 0, sizeof(g_mesh));
  }
  g_mesh_shutdown(renderer);
}

/* Fill trimmed transparent corners only inside a single symbol frame.
** Klei's strips overlap slightly in local space (about .003 units).
** Require a common affine UV mapping and no other atlas allocation
** inside the resulting rectangle. Bound the scan work per bake. */
static int sj_mesh_rectangle(const SjMeshSource *src, uint32_t first, uint32_t n,
                             uint32_t *budget, SjMeshVertex box[2])
{
  const SjMeshVertex *p = src->vertices;
  uint32_t i, start = first/3, end = (first+n)/3;
  SjMeshVertex a = p[start], d = p[start+1];
  double sx, sy;
  if (src->count/6 > *budget) return 0;
  *budget -= src->count/6;
  for (i = start; i < end; i += 2) {
    SjMeshVertex l = p[i], r = p[i+1];
    if (!(l.x < r.x && l.y < r.y && 0 <= l.u && l.u < r.u && r.u <= 1 &&
          0 <= r.v && r.v < l.v && l.v <= 1)) return 0;
    if (l.x < a.x) { a.x = l.x; a.u = l.u; }
    if (l.y < a.y) { a.y = l.y; a.v = l.v; }
    if (r.x > d.x) { d.x = r.x; d.u = r.u; }
    if (r.y > d.y) { d.y = r.y; d.v = r.v; }
  }
  if (!(a.u < d.u && d.v < a.v)) return 0;
  sx = ((double)d.x-a.x) / ((double)d.u-a.u);
  sy = ((double)d.y-a.y) / ((double)d.v-a.v);
  for (i = start; i < end; ++i) {
    if (!(fabs((double)p[i].x-a.x - sx*((double)p[i].u-a.u)) <= .005 &&
          fabs((double)p[i].y-a.y - sy*((double)p[i].v-a.v)) <= .005)) return 0;
  }
  for (i = 0; i < src->count/3; i += 2) {
    if (i >= start && i < end) continue;
    if (!((p[i].u <= a.u && p[i+1].u <= a.u) || (p[i].u >= d.u && p[i+1].u >= d.u) ||
          (p[i].v <= d.v && p[i+1].v <= d.v) || (p[i].v >= a.v && p[i+1].v >= a.v)))
      return 0;
  }
  box[0] = a;
  box[1] = d;
  return 1;
}

static int sj_mesh_transform(SjMeshVertex *v, const SjMeshVertex *s, const float *m)
{
  v->x = m[0]*s->x + m[1]*s->y + m[3];
  v->y = m[4]*s->x + m[5]*s->y + m[7];
  v->u = s->u;
  v->v = s->v;
  return isfinite(v->x) && isfinite(v->y) && v->u >= 0 && v->u < 2 && isfinite(v->v);
}

typedef struct {
  SjMeshSource *pinned[2];
  uintptr_t atlas[2];
  uint32_t drawn;
} SjMeshBake;

/* Assign samplers in first-use order. A third Build cancels the whole
** bake before any GPU upload or draw. Pin only the sources actually used. */
static int sj_mesh_sampler(SjMeshBake *bake, uintptr_t build)
{
  const void *b = (void *)build, *buffer;
  SjMeshSource *s;
  int slot;
  for (slot = 0; slot < 2; ++slot) {
    if (bake->atlas[slot] == build) return slot;
    if (!bake->atlas[slot]) break;
  }
  if (slot == 2) {
    ++g_mesh.over_limit;
    return -1;
  }
  if (sj_mesh_ptr(b, 0x60) - sj_mesh_ptr(b, 0x58) != 4) return -1;
  AcquireSRWLockExclusive(&g_source_lock);
  s = *sj_source_find(build);
  if (s && s->manager == (uintptr_t)g_mesh.manager && s->id == sj_mesh_u32(b, 0x80)) {
    ++s->refs;
    bake->pinned[slot] = s;
  }
  ReleaseSRWLockExclusive(&g_source_lock);
  if (!bake->pinned[slot]) return -1;
  buffer = g_mesh_api.resource(g_mesh.manager, s->id);
  if (!buffer || sj_mesh_u32(buffer, 12) != sizeof(SjMeshVertex) ||
      sj_mesh_u32(buffer, 20) != 9 || sj_mesh_u32(buffer, 8) != s->count) return -1;
  bake->atlas[slot] = build;
  return slot;
}

/* The +0x84 secondary stream uses a different layout. */
static uint32_t sj_mesh_bake(const SjMeshKey *key, SjMeshBake *bake)
{
  uint32_t i, size, used = 0, input = 0, budget = 65536;
  static const float zero[2] = {0, 0};

  /* Match 0xf3500 traversal. No sorting, including within a single atlas. */
  for (i = key->count; i > 0; --i) {
    const uint8_t *el = (const uint8_t *)key->elements + (i - 1) * 48;
    const uint32_t *range;
    uintptr_t build = key->build;
    uint32_t symbol = sj_mesh_u32(el, 16), before = used;
    const SjMeshSource *source;
    const SjMeshVertex *src;
    int sampler;
    uint32_t first, n, j;
    float m[16];
    /* The default hidden layer can be SNOW. Also exclude the special
    ** offset symbol handled by 0xf2ca5, even when its offset is zero. */
    if (sj_mesh_u32(el, 0) == SJ_MESH_SNOW || sj_mesh_u32(el, 16) == 0x64c0fbaf)
      return 0;
    for (j = 0; j < key->changes; ++j) {
      if (key->change[j].from == symbol) {
        build = key->change[j].build;
        symbol = key->change[j].to;
        break;
      }
    }
    range = g_mesh_api.symbol((void *)build, &symbol, sj_mesh_u32(el, 32));
    /* Replacement symbols may have holes in their frame ranges. The
    ** stock loop skips these without incrementing the drawn count. */
    if (!range) continue;
    if (sj_mesh_u32((const void *)build, 0x84) != UINT32_MAX && range[5]) return 0;
    sampler = sj_mesh_sampler(bake, build);
    if (sampler < 0) return 0;
    source = bake->pinned[sampler];
    src = source->vertices;
    size = source->count;
    first = range[2];
    n = range[3];
    if (!n || n % 3 || first > size || n > size - first || n > SJ_MESH_VERTICES - input)
      return 0;
    input += n;
    ++bake->drawn;

    /* Use the engine's half-float decode and matrix convention. */
    g_mesh_api.matrix(m, el, NULL, NULL, zero);
    if (source->compact) {
      SjMeshVertex box[2];
      const SjMeshVertex *p = src + first/3;
      if (first % 6 || n % 6) return 0;
      if (n > 6 && sj_mesh_rectangle(source, first, n, &budget, box)) {
        p = box;
        n = 6;
      }
      for (j = 0; j < n; j += 6, p += 2) {
        SjMeshVertex q[6], *out = g_mesh.scratch + used;
        sj_mesh_expand(q, p[0], p[1]);
        if (!sj_mesh_transform(out, q, m) || !sj_mesh_transform(out+1, q+1, m) ||
            !sj_mesh_transform(out+2, q+2, m) || !sj_mesh_transform(out+4, q+4, m))
          return 0;
        out[3] = out[1];
        out[5] = out[2];
        used += 6;
      }
    } else {
      for (j = 0; j < n; ++j)
        if (!sj_mesh_transform(&g_mesh.scratch[used++], src+first+j, m)) return 0;
    }
    /* anim.ksh decodes floor(POS2D_UV.z / 2) in the vertex shader. */
    if (sampler)
      for (j = before; j < used; ++j) g_mesh.scratch[j].u += 2.f;
  }
  if (bake->drawn < 2) return 0;
  if (key->count > g_mesh.largest_count) {
    g_mesh.largest_count = key->count;
    g_mesh.largest_input = input;
    g_mesh.largest_output = used;
  }
  return used;
}

static SjMeshEntry *sj_mesh_get(const SjMeshKey *key)
{
  uint32_t hash = sj_uc_mix32((uint32_t)(key->frame >> 3) ^
                              sj_uc_mix32((uint32_t)(key->build >> 3)) ^ key->variant);
  SjMeshEntry *set = g_mesh.sets[hash & (SJ_MESH_SETS - 1)], *slot = set;
  SjMeshBake bake = {0};
  uint32_t i, vertices, vbo;
  int64_t start;
  for (i = 0; i < SJ_MESH_WAYS; ++i) {
    SjMeshEntry *e = &set[i];
    if (e->age && e->key.generation == key->generation &&
        e->key.frame == key->frame && e->key.build == key->build &&
        e->key.elements == key->elements && e->key.source == key->source &&
        e->key.count == key->count && e->key.changes == key->changes &&
        !memcmp(e->key.change, key->change, key->changes*sizeof(SjMeshOverride))) {
      e->age = ++g_mesh.age;
      e->last_use = g_mesh.now;
      if (!e->vertices) return NULL;  /* Cached unsupported geometry. */
      ++g_mesh.hits;
      return e;
    }
    if (e->age < slot->age) slot = e;
  }

  /* Soft 0.5 ms per native FastAnim tick. A single bake is bounded by
  ** SJ_MESH_ELEMENTS and SJ_MESH_VERTICES. Never stall waiting for budget. */
  if (g_mesh.spent >= g_qpc_freq / 2000) {
    ++g_mesh.deferred;
    return NULL;
  }
  start = sj_qpc_now();
  vertices = sj_mesh_bake(key, &bake);
  AcquireSRWLockExclusive(&g_source_lock);
  for (i = 0; i < 2; ++i)
    if (bake.pinned[i]) sj_source_drop(bake.pinned[i]);
  ReleaseSRWLockExclusive(&g_source_lock);
  if (!bake.atlas[0]) {
    g_mesh.spent += sj_qpc_now() - start;
    return NULL;
  }
  if (key->generation != InterlockedCompareExchange(&g_mesh_generation, 0, 0)) return NULL;
  sj_mesh_discard(slot);
  memcpy(&slot->key, key, offsetof(SjMeshKey, change) + key->changes*sizeof(SjMeshOverride));
  slot->age = ++g_mesh.age;
  slot->last_use = g_mesh.now;
  slot->drawn = bake.drawn;
  memcpy(slot->atlas, bake.atlas, sizeof(slot->atlas));
  if (vertices) {
    vbo = g_mesh_api.create(g_mesh.renderer, 9, vertices, sizeof(SjMeshVertex),
                            g_mesh.scratch, 0);
    /* Upload can change GL_ARRAY_BUFFER and recycle a released handle.
    ** Force the native renderer to rebind before the next submission. */
    *(uint32_t *)((uint8_t *)g_mesh.renderer + 0x10) = UINT32_MAX;
    if (vbo != UINT32_MAX) {
      slot->vbo = vbo;
      slot->vertices = vertices;
      ++g_mesh.uploads;
      if (g_mesh.uploads == 1 && g_opt_log)
        g_opt_log("AnimMeshCache first upload: %u elements, %u vertices",
                  (unsigned)key->count, (unsigned)vertices);
    } else {
      slot->age = 0;
    }
  } else {
    ++g_mesh.rejected;
  }
  g_mesh.spent += sj_qpc_now() - start;
  return slot->vertices ? slot : NULL;
}

/* Only the outer call at 0xf5126 supplies a non-null frames base (a26).
** Its layer list is AnimState+0x140. All per-instance state is checked
** again on hits. No cache key includes entity position, colour or scale. */
static int sj_mesh_draw(void *renderer, const uint8_t *frame, const void *params,
                        const uint32_t *order, const uint8_t *layers,
                        const void *overrides, const void *children, void *build,
                        void **bound, const void *world, void *colour,
                        int unfiltered, uint32_t *drawn)
{
  SjMeshKey key;
  SjMeshEntry *entry;
  uintptr_t begin, end;
  void *manager, *first, *second;
  uint32_t filter = unfiltered ? 0 : 1, mip = unfiltered ? 0 : 2;
  uint32_t i;
  if (!frame || !renderer || !order || !layers || !overrides || !children ||
      !build || !bound || !world || !params || !colour || !drawn ||
      *g_mesh_api.shader == UINT32_MAX ||
      sj_mesh_u32(renderer, 0x2c) != *g_mesh_api.shader)
    return 0;
  key.count = sj_mesh_u32(frame, 0x20);
  if (key.count < 2 || key.count > SJ_MESH_ELEMENTS) return 0;
  for (i = 0; i < 8; ++i)
    if (order[i] != UINT32_MAX) return 0;
  if (sj_mesh_ptr(children, 16) ||
      sj_mesh_u32(layers - 0xb8, 0) || /* AnimState+0x88, FLOAT_PARAMS.z */
      sj_mesh_ptr(build, 0x60) - sj_mesh_ptr(build, 0x58) != 4 ||
      !sj_mesh_overrides(&key, overrides)) return 0;
  begin = sj_mesh_ptr(layers, 8);
  end = sj_mesh_ptr(layers, 16);
  if (begin != end && (!begin || end - begin != 16 ||
                        sj_mesh_u32((void *)begin, 0) != SJ_MESH_SNOW)) return 0;
  key.frame = (uintptr_t)frame;
  key.build = (uintptr_t)build;
  key.elements = sj_mesh_ptr(frame, 0x18);
  key.source = sj_mesh_u32(build, 0x80);
  key.generation = InterlockedCompareExchange(&g_mesh_generation, 0, 0);
  manager = (void *)sj_mesh_ptr(renderer, 0x1a8);
  /* Match the synchronous branch of CreateVertexBuffer at 0x380809.
  ** A queued upload is not usable by the draw immediately below. */
  if (!manager || !key.elements || key.source == UINT32_MAX || !g_mesh_api.can_upload() ||
      (g_mesh.renderer && (g_mesh.renderer != renderer || g_mesh.manager != manager)))
    return 0;
  if (!g_mesh.renderer) {
    g_mesh.now = sj_qpc_now();
    g_mesh.tick = *g_mesh_api.tick;
  }
  g_mesh.renderer = renderer;
  g_mesh.manager = manager;
  entry = sj_mesh_get(&key);
  if (!entry) return 0;
  first = (void *)entry->atlas[0];
  second = (void *)entry->atlas[1];
  if (second) {
    /* Let the stock helper finish lazy texture loading before reading
    ** the handle. It binds slot 0, so invalidate the caller's shortcut. */
    uintptr_t texture;
    if (!*((uint8_t *)second + 0xa8)) {
      g_mesh_api.textures(second, renderer, filter, mip);
      *bound = NULL;
    }
    texture = sj_mesh_ptr(second, 0x58);
    if (!texture || sj_mesh_ptr(second, 0x60) - texture != 4 ||
        sj_mesh_u32((void *)texture, 0) == UINT32_MAX) return 0;
    g_mesh_api.bind_texture(renderer, 1, sj_mesh_u32((void *)texture, 0));
    g_mesh_api.filter(renderer, 1, filter, filter, mip);
    ++g_mesh.dual;
  }

  /* Mirror 0xf3100, 0xf3725 and 0xf39d7. Commit only after the entire
  ** frame has passed validation. Never fall back after drawing. */
  g_mesh_api.push(renderer, 11, 3, params);
  g_mesh_api.push_matrix(renderer, 0, g_mesh_api.colour(colour));
  if (*bound != first) {
    *bound = first;
    g_mesh_api.textures(first, renderer, filter, mip);
  }
  *(uint32_t *)((uint8_t *)renderer + 0x14) = entry->vbo;
  ++*g_mesh_api.draws;
  g_mesh_api.draw(renderer, world, 0, entry->vertices, 6);
  *(uint32_t *)((uint8_t *)renderer + 0x14) = sj_mesh_u32(first, 0x80);
  *drawn += entry->drawn;
  g_mesh.saved += entry->drawn - 1;
  g_mesh_api.pop(renderer, 0);
  g_mesh_api.pop(renderer, 11);
  return 1;
}

static int sj_mesh_install(void)
{
  static const struct {
    const char *name;
    uintptr_t rva;
    uint8_t sig[16];
  } checks[] = {
    { "UnloadAnim", 0x171d60, { 0x48, 0x89, 0x5c, 0x24, 0x20, 0x55, 0x56, 0x57,
                             0x41, 0x54, 0x41, 0x55, 0x48, 0x83, 0xec, 0x30 } },
    { "ShutdownFastAnim", 0x16d6f0, { 0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x8b, 0x15,
                             0x34, 0x5d, 0x44, 0x00, 0x48, 0x8b, 0xd9, 0x48 } },
    { "UploadBuild", 0x176660, { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
                             0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57 } },
    { "LookupFastAnim", 0x16e6c0, { 0x48, 0x83, 0xec, 0x28, 0x4c, 0x8b, 0x91, 0xb0,
                             0x00, 0x00, 0x00, 0x4d, 0x8b, 0x4a, 0x08, 0x49 } },
    { "FastAnim caller", 0x0f4f38, { 0xe8, 0x83, 0x97, 0x07, 0x00, 0x4c, 0x8b, 0xe8,
                             0x41, 0x8b, 0xf7, 0x85, 0xed, 0x0f, 0x84, 0xe8 } },
    { "Build primary VBO", 0x1769fc, { 0xe8, 0x9f, 0x9d, 0x20, 0x00, 0x48, 0x8b, 0xcf,
                             0x89, 0x85, 0x80, 0x00, 0x00, 0x00, 0x4c, 0x8d } },
    { "Build owner", 0x171ff6, { 0x49, 0x8b, 0x74, 0x24, 0x50, 0x48, 0x85, 0xf6,
                             0x0f, 0x84, 0xab, 0x01, 0x00, 0x00, 0x4c, 0x39 } },
    { "DrawAnimFrame caller", 0x0f5115, { 0x48, 0x89, 0x44, 0x24, 0x28, 0x48, 0x8d, 0x83,
                             0x40, 0x01, 0x00, 0x00, 0x48, 0x89, 0x44, 0x24 } },
    { "DrawAnimFrame draw", 0x0f39ca, { 0xc7, 0x44, 0x24, 0x20, 0x06, 0x00, 0x00, 0x00,
                             0xe8, 0x39, 0x64, 0x28, 0x00, 0x48, 0x8b, 0x84 } },
    { "FastAnim tick", 0x16d7c4, { 0x8b, 0x05, 0x5e, 0x5c, 0x44, 0x00, 0xff, 0x05,
                             0xf8, 0x12, 0x51, 0x00, 0x39, 0x05, 0xf6, 0x12 } },
    { "Unloading Build", 0x172102, { 0x48, 0x8b, 0x8d, 0xb0, 0x00, 0x00, 0x00, 0x8b,
                             0x96, 0x80, 0x00, 0x00, 0x00, 0x48, 0x8b, 0x89 } },
    { "Bind VBO", 0x378fc0, { 0x89, 0x51, 0x14, 0xc3, 0xcc, 0xcc, 0xcc, 0xcc,
                             0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc } },
    { "Current shader", 0x37c410, { 0x8b, 0x41, 0x2c, 0xc3, 0xcc, 0xcc, 0xcc, 0xcc,
                             0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc } },
    { "can_upload", 0x002150, { 0x48, 0x83, 0xec, 0x28, 0x80, 0x3d, 0xc5, 0x86,
                             0x5f, 0x00, 0x00, 0x74, 0x20, 0x48, 0x89, 0x5c } },
    { "resource", 0x042270, { 0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74,
                             0x24, 0x18, 0x57, 0x48, 0x83, 0xec, 0x20, 0x33 } },
    { "symbol", 0x176b10, { 0x48, 0x83, 0xec, 0x08, 0x48, 0x89, 0x74, 0x24,
                             0x18, 0x48, 0x89, 0x3c, 0x24, 0x8b, 0xb9, 0xa0 } },
    { "matrix", 0x0f2be0, { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
                             0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57 } },
    { "create", 0x3807a0, { 0x40, 0x53, 0x55, 0x56, 0x57, 0x41, 0x56, 0x48,
                             0x83, 0xec, 0x20, 0x4c, 0x89, 0x6c, 0x24, 0x58 } },
    { "release", 0x01cc90, { 0x83, 0xfa, 0xff, 0x0f, 0x84, 0x22, 0x01, 0x00,
                             0x00, 0x56, 0x57, 0x48, 0x83, 0xec, 0x38, 0x48 } },
    { "push", 0x37d0c0, { 0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x8b, 0xc2,
                             0x48, 0x8b, 0xd9, 0x48, 0x8b, 0x89, 0x88, 0x01 } },
    { "colour", 0x3d4aa0, { 0x40, 0x53, 0x48, 0x81, 0xec, 0xb0, 0x00, 0x00,
                             0x00, 0x80, 0x79, 0x0e, 0x00, 0x48, 0x8b, 0xd9 } },
    { "push_matrix", 0x37d110, { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83,
                             0xec, 0x70, 0x48, 0x8b, 0xf9, 0x8b, 0xda, 0x48 } },
    { "textures", 0x176a30, { 0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x74,
                             0x24, 0x20, 0x57, 0x41, 0x55, 0x41, 0x56, 0x48 } },
    { "Symbol map", 0x0f3625, { 0x48, 0x8b, 0xfa, 0x49, 0x83, 0x78, 0x10, 0x00,
                             0x74, 0x7f, 0x49, 0x8b, 0x48, 0x08, 0x48, 0x8b } },
    { "OverrideSymbol", 0x0f36bf, { 0xf6, 0x07, 0x10, 0x74, 0x3c, 0x48, 0x8b, 0x5f,
                             0x58, 0x48, 0x85, 0xdb, 0x74, 0x2b, 0x8b, 0x47 } },
    { "Bind texture", 0x379b10, { 0x41, 0x83, 0xf8, 0xff, 0x74, 0x74, 0x48, 0x89,
                             0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18 } },
    { "Texture filtering", 0x3796f0, { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
                             0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48 } },
    { "draw", 0x379e10, { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
                             0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57 } },
    { "pop", 0x37d440, { 0x48, 0x8b, 0x89, 0x88, 0x01, 0x00, 0x00, 0x8b,
                             0xc2, 0x48, 0x8d, 0x14, 0xc0, 0x48, 0xc1, 0xe2 } },
  };
  size_t i;
  uintptr_t orig = 0;
  for (i = 0; i < sizeof(checks)/sizeof(checks[0]); ++i)
    if (!sj_opt_verify_bytes(checks[i].rva, checks[i].sig, 16, checks[i].name))
      return 0;

  /* Asset removal (first instruction, 5 bytes) and renderer teardown
  ** (push rbx + sub rsp, 6 bytes). Neither relocated span is PC-relative. */
  if (!sj_opt_install_detour(checks[0].rva, checks[0].sig, 16, 5,
                             (uintptr_t)sj_mesh_unload_hook, &orig, checks[0].name))
    return 0;
  g_mesh_unload = (void (*)(void *, void *))orig;
  if (!sj_opt_install_detour(checks[1].rva, checks[1].sig, 16, 6,
                             (uintptr_t)sj_mesh_shutdown_hook, &orig, checks[1].name))
    return 0;
  g_mesh_shutdown = (void (*)(void *))orig;
  /* Upload saves rbx (5 bytes). Lookup reserves stack space and loads
  ** [rcx+0xb0] (4+7 bytes). Neither span requires relocation. */
  if (!sj_opt_install_detour(checks[2].rva, checks[2].sig, 16, 5,
                             (uintptr_t)sj_mesh_upload_hook, &orig, checks[2].name))
    return 0;
  g_mesh_upload = (void (*)(void *, void *, int, const float *))orig;
  if (!sj_opt_install_detour(checks[3].rva, checks[3].sig, 16, 11,
                             (uintptr_t)sj_mesh_fast_hook, &orig, checks[3].name))
    return 0;
  g_mesh_fast = (void *(*)(void *, void *, void *))orig;
  g_mesh_api.can_upload = (void *)(g_opt_exe_base + 0x002150);
  g_mesh_api.resource = (void *)(g_opt_exe_base + 0x042270);
  g_mesh_api.symbol = (void *)(g_opt_exe_base + 0x176b10);
  g_mesh_api.matrix = (void *)(g_opt_exe_base + 0x0f2be0);
  g_mesh_api.create = (void *)(g_opt_exe_base + 0x3807a0);
  g_mesh_api.release = (void *)(g_opt_exe_base + 0x01cc90);
  g_mesh_api.push = (void *)(g_opt_exe_base + 0x37d0c0);
  g_mesh_api.colour = (void *)(g_opt_exe_base + 0x3d4aa0);
  g_mesh_api.push_matrix = (void *)(g_opt_exe_base + 0x37d110);
  g_mesh_api.textures = (void *)(g_opt_exe_base + 0x176a30);
  g_mesh_api.bind_texture = (void *)(g_opt_exe_base + 0x379b10);
  g_mesh_api.filter = (void *)(g_opt_exe_base + 0x3796f0);
  g_mesh_api.draw = (void *)(g_opt_exe_base + 0x379e10);
  g_mesh_api.pop = (void *)(g_opt_exe_base + 0x37d440);
  g_mesh_api.shader = (const uint32_t *)(g_opt_exe_base + 0x5b3430);
  g_mesh_api.tick = (const uint32_t *)(g_opt_exe_base + 0x67eac8);
  g_mesh_api.draws = (uint32_t *)(g_opt_exe_base + 0x6233b8);
  return 1;
}

#endif
