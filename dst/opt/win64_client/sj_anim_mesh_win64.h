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
  const uint32_t *bloom_shader;
} SjMeshRenderer;

#define SJ_MESH_DEFAULT_ENTRIES 8192u
#define SJ_MESH_WAYS 4u
#define SJ_MESH_GPU_LIMIT (64u * 1024u * 1024u)
#define SJ_MESH_ELEMENTS 512u
#define SJ_MESH_INPUT_VERTICES 65532u
#define SJ_MESH_VERTICES 8190u
#define SJ_MESH_PAGES 5u
#define SJ_MESH_LAYERS 32u
#define SJ_MESH_OVERRIDES 32u
#define SJ_MESH_CHILD_BYTES 0x120u
#define SJ_MESH_IDLE_SECONDS 60

typedef struct {
  uintptr_t build;
  uint32_t from, to;
} SjMeshOverride;

typedef struct {
  uintptr_t frame, build, elements;
  uint32_t source, count;
  LONG generation;
  uint32_t changes, variant, hidden_count, siblings;
  uint32_t hidden[SJ_MESH_LAYERS];
  /* Only plain, one-element attachments can use the position list.
  ** They never have symbol overrides, so both keys share the storage. */
  union {
    SjMeshOverride change[SJ_MESH_OVERRIDES];
    float xy[SJ_MESH_OVERRIDES][2];
  };
} SjMeshKey;

typedef struct {
  float m[16];
  uint32_t first, n, slot;
} SjStencilElement;

typedef struct SjMeshEntry {
  SjStencilElement *stencil; /* Only materialised on a matching stencil pass. */
  SjMeshKey key;
  uint32_t vbo, vertices, pins;
  float bounds[4]; /* Local-space extent of the baked vertex stream. */
  uint16_t *ends; /* Cumulative vertex counts in draw order. */
  uint32_t drawn, pages;
  uint64_t age;
  int64_t last_use;
  uintptr_t atlas[SJ_MESH_PAGES];
  uint8_t span[SJ_MESH_PAGES];
  struct SjMeshEntry *older, *newer;
} SjMeshEntry;

typedef struct {
  void *renderer, *manager;
  uint64_t age, hits, uploads, rejected, deferred, saved;
  uint64_t siblings, sibling_groups, skipped_preparations;
  uint64_t parents, children, segments, anchors;
  uint64_t effect_frames, effect_ranges, effect_elements;
  uint64_t composite_passes, composite_fallback;
  uint64_t skipped_colour_passes, stencil_passes, stencil_fallback;
  int64_t stencil_saved, composite_saved;
  uint32_t stencil_bytes, peak_stencil_bytes;
  unsigned checked_program;
  LONG checked_generation;
  int stock_world;
  uint32_t end_bytes, peak_end_bytes;
  uint32_t largest_count, largest_input, largest_output;
  uint32_t tick;
  int64_t spent;
  int64_t now;
  uint32_t gpu_bytes, peak_bytes, live, peak_live;
  uint64_t replacements, budget_evictions;
  uint64_t expired, dual, over_limit, wide[3], wide_fallback;
  SjMeshEntry (*sets)[SJ_MESH_WAYS];
  SjMeshEntry *oldest, *newest;
  SjMeshVertex scratch[SJ_MESH_VERTICES];
} SjMeshCache;

static SjMeshRenderer g_mesh_api;
static SjMeshCache g_mesh;
static uint32_t g_mesh_sets = SJ_MESH_DEFAULT_ENTRIES / SJ_MESH_WAYS;
static uint32_t g_mesh_page_limit = SJ_MESH_PAGES;
static int g_mesh_children = 1, g_mesh_siblings = 1;
static int g_mesh_child_advance, g_mesh_symbol_effects = 1;
static int g_mesh_skip_transparent;
static void (*g_mesh_set_stencil)(void *, uint32_t, uint32_t, uint32_t);
static int g_mesh_stencil, g_mesh_composite;
enum { SJ_MESH_NORMAL, SJ_MESH_STENCIL, SJ_MESH_COMPOSITE };
#define SJ_STENCIL_PLAN_LIMIT (4u * 1024u * 1024u)

/* Use the frame's Element count before resolving visibility or overrides.
** Both passes must make the same decision even on a sparse animation. */
static int sj_mesh_fade_frame(uint32_t count)
{
  return count > 8 && count <= SJ_MESH_ELEMENTS;
}

static uint32_t sj_mesh_page_limit(const char *option)
{
  if (option && option[0] >= '2' && option[0] <= '5' && !option[1])
    return (uint32_t)(option[0] - '0');
  return SJ_MESH_PAGES;
}

static uint32_t sj_mesh_capacity(const char *option)
{
  if (option && !strcmp(option, "512")) return 512;
  if (option && !strcmp(option, "4096")) return 4096;
  return SJ_MESH_DEFAULT_ENTRIES;
}
static volatile LONG g_mesh_generation;
static volatile LONG g_mesh_enabled;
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

#include "sj_anim_mesh_gl_win64.h"

/* Keep the draw's lighting and colour out of the geometry key. A symbol
** can change these in place, with or without an OverrideSymbol. */
typedef struct {
  uint32_t symbol;
  float params[3];
  void *colour;
} SjMeshEffect;

typedef struct {
  uint32_t count;
  SjMeshEffect items[SJ_MESH_OVERRIDES];
} SjMeshEffects;

/* 0xf37cd..0xf3888 compares the final three floats bit for bit.
** The symbol light is a lower bound. The bloom bit tests a18. */
static void sj_mesh_effect(SjMeshEffects *fx, const uint8_t *node,
                           const void *params, uint8_t bloom)
{
  SjMeshEffect *item = &fx->items[fx->count];
  uint8_t flags = node[0x28];
  memcpy(item->params, params, sizeof(item->params));
  if (flags & 4) {
    float light = node[0x29] / 255.f;
    if (!(item->params[1] > light)) item->params[1] = light;
  }
  if ((flags & 2) && bloom) item->params[2] = 0.f;
  item->colour = flags & 8 ? (void *)(node+0x2c) : NULL;
  if (!item->colour && !memcmp(item->params, params, sizeof(item->params))) return;
  item->symbol = sj_mesh_u32(node, 0x18);
  ++fx->count;
}

/* In-order snapshot of the symbol map read by 0xf3625. Hidden symbols
** skip both geometry and children before any other flag takes effect. */
static int sj_mesh_overrides(SjMeshKey *key, const void *map, SjMeshEffects *fx,
                             const void *params, uint8_t bloom)
{
  const uint8_t *stack[SJ_MESH_OVERRIDES], *head, *node;
  uintptr_t count = sj_mesh_ptr(map, 16);
  unsigned depth = 0, visited = 0;
  fx->count = 0;
  key->changes = key->variant = 0;
  if (!count) return 1;
  if (count > SJ_MESH_OVERRIDES) return 0;
  head = (const uint8_t *)sj_mesh_ptr(map, 8);
  if (!head) return 0;
  node = (const uint8_t *)sj_mesh_ptr(head, 8);
  while (node != head || depth) {
    uint8_t flags;
    while (node != head) {
      if (!node || depth + visited >= count) return 0;
      stack[depth++] = node;
      node = (const uint8_t *)sj_mesh_ptr(node, 0);
    }
    node = stack[--depth];
    ++visited;
    flags = node[0x28];
    if (!(flags & 1)) {
      if ((flags & 0xe0) || (!g_mesh_symbol_effects && flags != 0x10)) return 0;
      if (flags & 0x0e) sj_mesh_effect(fx, node, params, bloom);
    }
    if (flags & 0x11) {
      SjMeshOverride *item = &key->change[key->changes++];
      item->from = sj_mesh_u32(node, 0x18);
      if (flags & 1) {
        item->build = 0;
        item->to = 0;
      } else {
        item->build = sj_mesh_ptr(node, 0x80);
        item->to = sj_mesh_u32(node, 0x98);
        if (!item->build) return 0;
      }
      key->variant = sj_uc_mix32(key->variant ^ item->from ^ sj_uc_mix32(item->to)
                                 ^ (uint32_t)(item->build >> 3));
    }
    node = (const uint8_t *)sj_mesh_ptr(node, 16);
  }
  return visited == count;
}

/* 0xf3583 searches a sorted vector of 16-byte layer identifiers, testing
** only the leading hash. Snapshot the values even for the default SNOW
** layer. The engine can change the vector contents without reallocating. */
static int sj_mesh_layers(SjMeshKey *key, const void *layers)
{
  uintptr_t begin = sj_mesh_ptr(layers, 8), end = sj_mesh_ptr(layers, 16);
  uint32_t i;
  if (end < begin || end - begin > SJ_MESH_LAYERS * 16 ||
      (end - begin) % 16 || (!begin && end)) return 0;
  key->hidden_count = (uint32_t)((end - begin) / 16);
  for (i = 0; i < key->hidden_count; ++i) {
    key->hidden[i] = sj_mesh_u32((const void *)begin, 16*i);
    if (i && key->hidden[i-1] >= key->hidden[i]) return 0;
    key->variant = sj_uc_mix32(key->variant ^ key->hidden[i]);
  }
  return 1;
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

#include "sj_anim_stencil_win64.h"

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
  /* A plugin may have taken over animation while the loader decoded the Build. */
  if (!g_mesh_enabled) {
    ReleaseSRWLockExclusive(&g_source_lock);
    return;
  }
  p = sj_source_find((uintptr_t)build);
  if (*p) {
    sj_source_remove(p);
    InterlockedIncrement(&g_mesh_generation); /* Even if the ID is reused. */
  }
  /* Ignore Builds exceeding the sampler budget. Some loaders finish the texture
  ** vector later, so an empty vector is rechecked at draw time. */
  if (manager && id != UINT32_MAX && raw && count > 0 &&
      sj_mesh_ptr(build, 0x60) - sj_mesh_ptr(build, 0x58) <= 4*SJ_MESH_PAGES) {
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

/* One global LRU orders both idle expiry and the independent byte limit.
** The four-way index still bounds the work on every draw. */
static void sj_mesh_unlink(SjMeshEntry *e)
{
  if (e->older) e->older->newer = e->newer;
  else g_mesh.oldest = e->newer;
  if (e->newer) e->newer->older = e->older;
  else g_mesh.newest = e->older;
  e->older = e->newer = NULL;
}

static void sj_mesh_touch(SjMeshEntry *e)
{
  if (g_mesh.newest != e) {
    if (e->age) sj_mesh_unlink(e);
    e->older = g_mesh.newest;
    if (e->older) e->older->newer = e;
    else g_mesh.oldest = e;
    g_mesh.newest = e;
  }
  e->age = ++g_mesh.age;
  e->last_use = g_mesh.now;
}

static void sj_mesh_discard(SjMeshEntry *e)
{
  if (e->age) sj_mesh_unlink(e);
  if (e->stencil) {
    g_mesh.stencil_bytes -= e->drawn * sizeof(*e->stencil);
    free(e->stencil);
    e->stencil = NULL;
  }
  if (e->ends) {
    g_mesh.end_bytes -= e->key.count * sizeof(*e->ends);
    free(e->ends);
    e->ends = NULL;
  }
  if (e->vertices) {
    if (sj_mesh_u32(g_mesh.renderer, 0x10) == e->vbo)
      *(uint32_t *)((uint8_t *)g_mesh.renderer + 0x10) = UINT32_MAX;
    g_mesh_api.release(g_mesh.manager, e->vbo);
    g_mesh.gpu_bytes -= e->vertices * sizeof(SjMeshVertex);
    --g_mesh.live;
    e->vertices = 0;
  }
  e->age = 0;
}

/* Bound cleanup even after a long pause. Only the owning renderer can
** delete buffers. Stop at the first recently used entry. */
static void sj_mesh_maintain(void *renderer)
{
  unsigned i;
  if (!g_mesh.renderer || renderer != g_mesh.renderer || g_mesh.tick == *g_mesh_api.tick ||
      !g_mesh_api.can_upload() || (void *)sj_mesh_ptr(renderer, 0x1a8) != g_mesh.manager)
    return;
  g_mesh.tick = *g_mesh_api.tick;
  g_mesh.spent = 0;
  g_mesh.now = sj_qpc_now();
  for (i = 0; i < 32 && g_mesh.oldest; ++i) {
    SjMeshEntry *e = g_mesh.oldest;
    if (e->pins || g_mesh.now - e->last_use < SJ_MESH_IDLE_SECONDS*g_qpc_freq) break;
    if (e->vertices) ++g_mesh.expired;
    sj_mesh_discard(e);
  }
}

/* The loader can release CPU copies at plugin handoff. Only the renderer
** shutdown hook may release VBOs, framebuffers and shader programs. */
static void sj_mesh_clear_sources(void)
{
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

static void sj_mesh_shutdown_hook(void *renderer)
{
  if (g_mesh_enabled) sj_mesh_clear_sources();
  if (renderer == g_mesh.renderer) {
    if (g_opt_log)
      g_opt_log("AnimMeshCache skip_transparent=%d skipped_colour_passes=%llu",
                g_mesh_skip_transparent, (unsigned long long)g_mesh.skipped_colour_passes);
    if (g_opt_log)
      g_opt_log("AnimMeshCache symbol_effects=%d effect_frames=%llu effect_ranges=%llu effect_elements=%llu",
                g_mesh_symbol_effects, (unsigned long long)g_mesh.effect_frames,
                (unsigned long long)g_mesh.effect_ranges, (unsigned long long)g_mesh.effect_elements);
    if (g_opt_log)
      g_opt_log("AnimMeshCache parents=%llu child_meshes=%llu ranges=%llu anchors=%llu peak_offsets=%u",
                (unsigned long long)g_mesh.parents, (unsigned long long)g_mesh.children,
                (unsigned long long)g_mesh.segments, (unsigned long long)g_mesh.anchors,
                g_mesh.peak_end_bytes);
    if (g_opt_log)
      g_opt_log("AnimMeshCache sibling_groups=%llu grouped_children=%llu skipped_preparations=%llu",
                (unsigned long long)g_mesh.sibling_groups, (unsigned long long)g_mesh.siblings,
                (unsigned long long)g_mesh.skipped_preparations);
    if (g_mesh_composite && g_opt_log)
      g_opt_log("AnimMeshCache composite_passes=%llu composite_saved=%lld composite_fallback=%llu",
                (unsigned long long)g_mesh.composite_passes, (long long)g_mesh.composite_saved,
                (unsigned long long)g_mesh.composite_fallback);
    if (g_mesh_stencil && g_opt_log)
      g_opt_log("AnimMeshCache stencil_passes=%llu stencil_saved=%lld stencil_fallback=%llu peak_stencil_plan_bytes=%u",
                (unsigned long long)g_mesh.stencil_passes, (long long)g_mesh.stencil_saved,
                (unsigned long long)g_mesh.stencil_fallback, g_mesh.peak_stencil_bytes);
    sj_stencil_reset();
    sj_mesh_program_reset(&g_mesh_programs[0]);
    sj_mesh_program_reset(&g_mesh_programs[1]);
    if (g_opt_log)
      g_opt_log("AnimMeshCache pages3=%llu pages4=%llu pages5=%llu shader_fallback=%llu",
                (unsigned long long)g_mesh.wide[0], (unsigned long long)g_mesh.wide[1],
                (unsigned long long)g_mesh.wide[2], (unsigned long long)g_mesh.wide_fallback);
    while (g_mesh.oldest) sj_mesh_discard(g_mesh.oldest);
    free(g_mesh.sets);
    if (g_opt_log)
      g_opt_log("AnimMeshCache capacity=%u peak_buffers=%u peak_vertex_bytes=%u replacements=%llu budget_evictions=%llu",
                g_mesh_sets * SJ_MESH_WAYS, g_mesh.peak_live, g_mesh.peak_bytes,
                (unsigned long long)g_mesh.replacements, (unsigned long long)g_mesh.budget_evictions);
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
  return isfinite(v->x) && isfinite(v->y) && v->u >= 0 && v->u < 2*SJ_MESH_PAGES && isfinite(v->v);
}

typedef struct {
  uint16_t ends[SJ_MESH_ELEMENTS];
  SjMeshSource *pinned[SJ_MESH_PAGES];
  uintptr_t atlas[SJ_MESH_PAGES];
  uint8_t span[SJ_MESH_PAGES];
  uint32_t drawn, pages;
} SjMeshBake;

static uint32_t sj_mesh_pages(const void *build)
{
  uintptr_t begin = sj_mesh_ptr(build, 0x58), bytes = sj_mesh_ptr(build, 0x60) - begin;
  return begin && bytes <= 4*SJ_MESH_PAGES && !(bytes % 4) ? (uint32_t)(bytes/4) : 0;
}

/* Assign each visible Build a contiguous range in first-use order.
** The slot is the first page, not the Build index. Never split a frame. */
static int sj_mesh_sampler(SjMeshBake *bake, uintptr_t build)
{
  const void *b = (void *)build, *buffer;
  SjMeshSource *s;
  uint32_t slot, pages;
  for (slot = 0; slot < bake->pages; slot += bake->span[slot])
    if (bake->atlas[slot] == build) return (int)slot;
  pages = sj_mesh_pages(b);
  if (!pages || pages > g_mesh_page_limit - slot) {
    ++g_mesh.over_limit;
    return -1;
  }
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
  bake->span[slot] = (uint8_t)pages;
  bake->pages += pages;
  return slot;
}

/* A single attachment vector can contain repeated instances of the same
** static child frame. Concatenate in vector order, translating in the
** anchor's local plane. Common Z and the parent matrix stay per draw. */
static uint32_t sj_mesh_expand_children(const SjMeshKey *key, uint32_t n)
{
  uint32_t i, j;
  if (!n || key->siblings < 2 || key->siblings > SJ_MESH_OVERRIDES ||
      n > SJ_MESH_VERTICES/key->siblings) return 0;
  for (i = key->siblings; i > 0; --i) {
    SjMeshVertex *out = g_mesh.scratch + (i-1)*n;
    for (j = 0; j < n; ++j) {
      SjMeshVertex v = g_mesh.scratch[j];
      v.x += key->xy[i-1][0];
      v.y += key->xy[i-1][1];
      if (!isfinite(v.x) || !isfinite(v.y)) return 0;
      out[j] = v;
    }
  }
  return key->siblings*n;
}

static uintptr_t sj_mesh_resolve(const SjMeshKey *key, uint32_t *symbol)
{
  for (uint32_t j = 0; j < key->changes; ++j) {
    if (key->change[j].from == *symbol) {
      *symbol = key->change[j].to;
      return key->change[j].build;
    }
  }
  return key->build;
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
    uintptr_t build;
    uint32_t symbol = sj_mesh_u32(el, 16), before = used;
    const SjMeshSource *source;
    const SjMeshVertex *src;
    int sampler;
    uint32_t first, n, j;
    float m[16];
    uint32_t layer = sj_mesh_u32(el, 0);
    bake->ends[key->count-i] = (uint16_t)used;
    for (j = 0; j < key->hidden_count && key->hidden[j] < layer; ++j) {}
    if (j < key->hidden_count && key->hidden[j] == layer) continue;
    build = sj_mesh_resolve(key, &symbol);
    if (!build) continue;
    /* The offset at 0xf2ca5 depends on the original symbol. */
    if (sj_mesh_u32(el, 16) == 0x64c0fbaf) return 0;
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
    /* Bound source traversal separately from the fixed output scratch space.
    ** A large symbol can still collapse to one quad. */
    if (!n || n % 3 || first > size || n > size - first || n > SJ_MESH_INPUT_VERTICES - input)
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
      if (n > SJ_MESH_VERTICES - used) return 0;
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
      if (n > SJ_MESH_VERTICES - used) return 0;
      for (j = 0; j < n; ++j)
        if (!sj_mesh_transform(&g_mesh.scratch[used++], src+first+j, m)) return 0;
    }
    bake->ends[key->count-i] = (uint16_t)used;
    /* anim.ksh decodes floor(POS2D_UV.z / 2) in the vertex shader. */
    for (j = before; j < used; j += 3) {
      SjMeshVertex *tri = g_mesh.scratch + j;
      unsigned page = (unsigned)(tri[0].u * .5f);
      if (page >= bake->span[sampler] || (unsigned)(tri[1].u * .5f) != page ||
          (unsigned)(tri[2].u * .5f) != page) return 0;
      if (sampler) {
        tri[0].u += 2.f*sampler;
        tri[1].u += 2.f*sampler;
        tri[2].u += 2.f*sampler;
      }
    }
  }
  if (key->siblings) {
    used = sj_mesh_expand_children(key, used);
    if (!used) return 0;
    bake->drawn = key->siblings;
  }
  /* An eligible fade can have just one visible element. Keep that mesh
  ** available even if Bloom asks for it before the world passes. */
  if (bake->drawn < 2 && !(bake->drawn && (g_mesh_stencil || g_mesh_composite) &&
                           sj_mesh_fade_frame(key->count))) return 0;
  if (key->count > g_mesh.largest_count) {
    g_mesh.largest_count = key->count;
    g_mesh.largest_input = input;
    g_mesh.largest_output = used;
  }
  return used;
}

/* Release before upload. Include driver time in the soft construction
** budget even when a new large mesh displaces many tiny meshes. */
static int sj_mesh_make_room(uint32_t vertices, int64_t start)
{
  if (vertices > SJ_MESH_VERTICES) return 0;
  while (g_mesh.gpu_bytes + vertices * sizeof(SjMeshVertex) > SJ_MESH_GPU_LIMIT) {
    if (!g_mesh.oldest || g_mesh.oldest->pins) return 0;
    if (g_mesh.oldest->vertices) ++g_mesh.budget_evictions;
    sj_mesh_discard(g_mesh.oldest);
    if (g_mesh.spent + sj_qpc_now() - start >= g_qpc_freq / 2000) {
      ++g_mesh.deferred;
      return 0;
    }
  }
  return 1;
}

static SjMeshEntry *sj_mesh_get(const SjMeshKey *key)
{
  uint32_t hash = sj_uc_mix32((uint32_t)(key->frame >> 3) ^
                              sj_uc_mix32((uint32_t)(key->build >> 3)) ^ key->variant);
  SjMeshEntry *set = g_mesh.sets[hash & (g_mesh_sets - 1)], *slot = NULL;
  size_t variant_bytes = key->siblings ? key->siblings*sizeof(key->xy[0]) :
                                          key->changes*sizeof(SjMeshOverride);
  SjMeshBake bake = {0};
  uint32_t i, vertices, vbo;
  int64_t start;
  for (i = 0; i < SJ_MESH_WAYS; ++i) {
    SjMeshEntry *e = &set[i];
    if (e->age && e->key.generation == key->generation &&
        e->key.frame == key->frame && e->key.build == key->build &&
        e->key.elements == key->elements && e->key.source == key->source &&
        e->key.count == key->count && e->key.changes == key->changes &&
        e->key.hidden_count == key->hidden_count && e->key.siblings == key->siblings &&
        !memcmp(e->key.hidden, key->hidden, key->hidden_count*sizeof(uint32_t)) &&
        !memcmp(e->key.change, key->change, variant_bytes)) {
      sj_mesh_touch(e);
      if (!e->vertices) return NULL;  /* Cached unsupported geometry. */
      ++g_mesh.hits;
      return e;
    }
    if (!e->pins && (!slot || e->age < slot->age)) slot = e;
  }

  /* Soft 0.5 ms per native FastAnim tick. A single bake is bounded by
  ** SJ_MESH_ELEMENTS and SJ_MESH_VERTICES. Never stall waiting for budget. */
  if (!slot || g_mesh.spent >= g_qpc_freq / 2000) {
    ++g_mesh.deferred;
    return NULL;
  }
  start = sj_qpc_now();
  vertices = sj_mesh_bake(key, &bake);
  AcquireSRWLockExclusive(&g_source_lock);
  for (i = 0; i < SJ_MESH_PAGES; ++i)
    if (bake.pinned[i]) sj_source_drop(bake.pinned[i]);
  ReleaseSRWLockExclusive(&g_source_lock);
  if (!bake.atlas[0]) {
    g_mesh.spent += sj_qpc_now() - start;
    return NULL;
  }
  if (key->generation != InterlockedCompareExchange(&g_mesh_generation, 0, 0)) return NULL;
  if (slot->vertices) ++g_mesh.replacements;
  sj_mesh_discard(slot);
  if (!sj_mesh_make_room(vertices, start)) {
    g_mesh.spent += sj_qpc_now() - start;
    return NULL;
  }
  memcpy(&slot->key, key, offsetof(SjMeshKey, hidden) + key->hidden_count*sizeof(uint32_t));
  memcpy(slot->key.change, key->change, variant_bytes);
  memcpy(slot->span, bake.span, sizeof(slot->span));
  slot->drawn = bake.drawn;
  slot->pages = bake.pages;
  memcpy(slot->atlas, bake.atlas, sizeof(slot->atlas));
  if (vertices) {
    vbo = g_mesh_api.create(g_mesh.renderer, 9, vertices, sizeof(SjMeshVertex),
                            g_mesh.scratch, 0);
    /* Upload can change GL_ARRAY_BUFFER and recycle a released handle.
    ** Force the native renderer to rebind before the next submission. */
    *(uint32_t *)((uint8_t *)g_mesh.renderer + 0x10) = UINT32_MAX;
    if (vbo != UINT32_MAX) {
      if ((g_mesh_children || g_mesh_symbol_effects || g_mesh_stencil) && key->count > 1) {
        size_t bytes = key->count * sizeof(*slot->ends);
        slot->ends = malloc(bytes);
        if (slot->ends) {
          memcpy(slot->ends, bake.ends, bytes);
          g_mesh.end_bytes += (uint32_t)bytes;
          if (g_mesh.end_bytes > g_mesh.peak_end_bytes) g_mesh.peak_end_bytes = g_mesh.end_bytes;
        }
      }
      if (g_mesh_composite && sj_mesh_fade_frame(key->count)) {
        float *b = slot->bounds;
        b[0] = b[2] = g_mesh.scratch[0].x;
        b[1] = b[3] = g_mesh.scratch[0].y;
        for (i = 1; i < vertices; ++i) {
          const SjMeshVertex *v = &g_mesh.scratch[i];
          if (v->x < b[0]) b[0] = v->x;
          if (v->x > b[2]) b[2] = v->x;
          if (v->y < b[1]) b[1] = v->y;
          if (v->y > b[3]) b[3] = v->y;
        }
      }
      slot->vbo = vbo;
      slot->vertices = vertices;
      g_mesh.gpu_bytes += vertices * sizeof(SjMeshVertex);
      if (g_mesh.gpu_bytes > g_mesh.peak_bytes) g_mesh.peak_bytes = g_mesh.gpu_bytes;
      if (++g_mesh.live > g_mesh.peak_live) g_mesh.peak_live = g_mesh.live;
      ++g_mesh.uploads;
      if (g_mesh.uploads == 1 && g_opt_log)
        g_opt_log("AnimMeshCache first upload: %u elements, %u vertices",
                  (unsigned)key->count, (unsigned)vertices);
    }
  } else {
    ++g_mesh.rejected;
  }
  if (!vertices || slot->vertices) sj_mesh_touch(slot);
  g_mesh.spent += sj_qpc_now() - start;
  return slot->vertices ? slot : NULL;
}

/* Finish lazy loads first. Each stock load can overwrite units 0, 1, 5.
** Bind all extra pages only after restoring the primary Build. */
static int sj_mesh_bind_pages(const SjMeshEntry *e, void *r, void **bound,
                              uint32_t filter, uint32_t mip)
{
  static const uint8_t units[SJ_MESH_PAGES] = {0, 1, 5, 6, 7};
  uint32_t handles[SJ_MESH_PAGES], i, j;
  void *first = (void *)e->atlas[0];
  if (sj_mesh_pages(first) != e->span[0]) return 0;
  for (i = e->span[0]; i < e->pages; i += e->span[i]) {
    void *b = (void *)e->atlas[i];
    if (sj_mesh_pages(b) != e->span[i]) return 0;
    if (!*((uint8_t *)b + 0xa8)) {
      g_mesh_api.textures(b, r, filter, mip);
      *bound = NULL;
    }
  }
  if (*bound != first) {
    g_mesh_api.textures(first, r, filter, mip);
    *bound = first;
  }
  if (e->pages <= 2 && e->span[0] == e->pages) return 1;
  for (i = 0; i < e->pages; i += e->span[i]) {
    const void *b = (void *)e->atlas[i];
    const void *textures = (void *)sj_mesh_ptr(b, 0x58);
    if (sj_mesh_pages(b) != e->span[i]) return 0;
    for (j = 0; j < e->span[i]; ++j) {
      handles[i+j] = sj_mesh_u32(textures, 4*j);
      if (handles[i+j] == UINT32_MAX) return 0;
    }
  }
  for (i = e->span[0] < 3 ? e->span[0] : 3; i < e->pages; ++i) {
    g_mesh_api.bind_texture(r, units[i], handles[i]);
    g_mesh_api.filter(r, units[i], filter, filter, mip);
  }
  return 1;
}

/* The original renderer issues each attachment immediately after its
** anchor, including anchors with a missing replacement frame. A hidden
** layer/symbol skips both. Hand each anchor back to the original loop
** as a one-element frame. It owns child visibility, mirroring, order,
** colour and offsets. Its recursive calls can still use the cache. */
typedef struct {
  uintptr_t a11, a12, a13, a14, a15, a18, a21, a25, a26;
  int pass;
} SjMeshArgs;

static _Thread_local unsigned g_mesh_depth;

static int sj_mesh_child_mask(const SjMeshKey *k, const void *children, uint8_t *anchor)
{
  const void *head = (const void *)sj_mesh_ptr(children, 8);
  uintptr_t count = sj_mesh_ptr(children, 16);
  uint32_t i, n = 0;
  if (!count) return 0;
  if (!head || count > SJ_MESH_ELEMENTS) return -1;
  for (i = 0; i < k->count; ++i) {
    const uint8_t *node = (const uint8_t *)sj_mesh_ptr(head, 8);
    const void *el = (const void *)(k->elements + 48*(k->count-1-i));
    uint32_t sym = sj_mesh_u32(el, 16);
    unsigned depth = 0;
    anchor[i] = 0;
    while (node != head) {
      uint32_t hash;
      if (!node || ++depth > 32 || node[0x49]) return -1;
      hash = sj_mesh_u32(node, 0x18);
      if (hash == sym) {
        if (sj_mesh_ptr(node, 0x30) != sj_mesh_ptr(node, 0x38)) {
          anchor[i] = 1;
          ++n;
        }
        break;
      }
      node = (const uint8_t *)sj_mesh_ptr(node, sym < hash ? 0 : 16);
    }
  }
  return (int)n;
}

/* Mirror 0xf2ceb..0xf2d2c and 0xf3916. The child translation is in
** parent element space. The special per-symbol offset is excluded at
** bake time. Each recursion receives its own absolute parent transform. */
static void sj_mesh_child_world(float out[16], const float *world,
                                const float *parent, const float *offset)
{
  float m[16];
  unsigned i;
  memcpy(m, parent, sizeof(m));
  for (i = 0; i < 16; i += 4)
    m[i+3] += parent[i]*offset[0] + parent[i+1]*offset[1] + parent[i+2]*offset[2];
  sj_mat4_mul_win64(out, world, m);
}

/* Scope the vector lookup to one native parent traversal. If the native
** loop cannot advance by a group, next/skip suppress the redundant draws
** one at a time at the recursive entry point. */
typedef struct {
  const void *map;
  uintptr_t next;
  uint32_t skip;
} SjMeshFamily;
static _Thread_local SjMeshFamily *g_mesh_family;

static unsigned sj_mesh_sibling_count(const void *map, uintptr_t child)
{
  const uint8_t *stack[SJ_MESH_OVERRIDES], *head, *node;
  unsigned depth = 0, visited = 0;
  uintptr_t count = sj_mesh_ptr(map, 16);
  if (!count || count > SJ_MESH_OVERRIDES) return 0;
  head = (const uint8_t *)sj_mesh_ptr(map, 8);
  if (!head) return 0;
  node = (const uint8_t *)sj_mesh_ptr(head, 8);
  while (node != head || depth) {
    uintptr_t begin, end;
    while (node != head) {
      if (!node || depth+visited >= count) return 0;
      stack[depth++] = node;
      node = (const uint8_t *)sj_mesh_ptr(node, 0);
    }
    node = stack[--depth];
    ++visited;
    begin = sj_mesh_ptr(node, 0x30);
    end = sj_mesh_ptr(node, 0x38);
    if (begin && child >= begin && child < end && (end-begin)%SJ_MESH_CHILD_BYTES == 0 &&
        (child-begin)%SJ_MESH_CHILD_BYTES == 0 && end-begin <= SJ_MESH_CHILD_BYTES*4096)
      return (unsigned)((end-child)/SJ_MESH_CHILD_BYTES);
    node = (const uint8_t *)sj_mesh_ptr(node, 16);
  }
  return 0;
}

static int sj_mesh_plain_child(const uint8_t *d)
{
  return !d[0x11b] && !sj_mesh_ptr(d, 0xa0) && !sj_mesh_ptr(d, 0xb8) &&
         sj_mesh_ptr(d, 0x78) == sj_mesh_ptr(d, 0x80) && !d[0x114] &&
         sj_mesh_u32(d, 0xc0) == UINT32_MAX && sj_mesh_u32(d, 0xd0) == UINT32_MAX &&
         sj_mesh_u32(d, 0xe0) == UINT32_MAX && sj_mesh_u32(d, 0xf0) == UINT32_MAX;
}

/* All inputs to the native frame lookup, colour, lighting, filtering,
** mirror and bloom decisions must agree. Only local X and Y may vary. */
static uint32_t sj_mesh_siblings(const uint8_t *first)
{
  uint32_t n, limit;
  if (!g_mesh_family) return 0;
  limit = sj_mesh_sibling_count(g_mesh_family->map, (uintptr_t)first);
  if (limit < 2 || !sj_mesh_plain_child(first)) return 0;
  for (n = 1; n < limit && n < SJ_MESH_OVERRIDES; ++n) {
    const uint8_t *d = first + SJ_MESH_CHILD_BYTES*n;
    if (!sj_mesh_plain_child(d) || memcmp(d, first, 0x19) ||
        memcmp(d+0x108, first+0x108, 18) ||
        memcmp(g_mesh_api.colour((void *)(first+0x1c)),
               g_mesh_api.colour((void *)(d+0x1c)), 64)) break;
  }
  return n > 1 ? n : 0;
}

static void sj_mesh_child_key(SjMeshKey *key, const uint8_t *first, uint32_t n)
{
  uint32_t i;
  key->siblings = n;
  key->variant = sj_uc_mix32(key->variant ^ n);
  for (i = 0; i < n; ++i) {
    const uint8_t *xy = first+i*SJ_MESH_CHILD_BYTES+0x100;
    memcpy(key->xy[i], xy, sizeof(key->xy[i]));
    key->variant = sj_uc_mix32(key->variant ^ sj_mesh_u32(xy, 0)) ^ sj_mesh_u32(xy, 4);
  }
}

/* Effects use the original hash even when the atlas comes from another
** Build. Resolve in native draw order, excluding invisible elements. */
static const SjMeshEffect *sj_mesh_effect_at(const SjMeshEffects *fx,
                                              const SjMeshKey *key, uint32_t i)
{
  const void *el = (const void *)(key->elements + 48*(key->count-1-i));
  uint32_t symbol = sj_mesh_u32(el, 16), j;
  for (j = 0; j < fx->count; ++j)
    if (fx->items[j].symbol == symbol) return &fx->items[j];
  return NULL;
}

static int sj_mesh_same_effect(const SjMeshEffect *a, const SjMeshEffect *b)
{
  return a == b || (a && b && a->colour == b->colour &&
                    !memcmp(a->params, b->params, sizeof(a->params)));
}

static void sj_mesh_submit(void *renderer, const SjMeshEntry *entry, const void *world,
                           const void *params, void *colour, const SjMeshEffect *effect,
                           void *shader, const SjMeshProgram *wide, uint32_t first, uint32_t n)
{
  float tinted[16];
  const float *matrix = g_mesh_api.colour(colour);
  if (effect) {
    params = effect->params;
    /* Same multiplication order as 0xf37af. Resolve the lazy symbol
    ** colour only for visible geometry, and pop it before any child. */
    if (effect->colour)
      matrix = sj_mat4_mul_win64(tinted, g_mesh_api.colour(effect->colour), matrix);
    ++g_mesh.effect_ranges;
  }
  g_mesh_api.push(renderer, 11, 3, params);
  g_mesh_api.push_matrix(renderer, 0, matrix);
  *(uint32_t *)((uint8_t *)renderer + 0x14) = entry->vbo;
  ++*g_mesh_api.draws;
  if (wide) {
    sj_mesh_draw_wide(renderer, world, n, shader, wide, first);
    ++g_mesh.wide[entry->pages - 3];
  } else {
    g_mesh_api.draw(renderer, world, first, n, 6);
    if (entry->pages == 2) ++g_mesh.dual;
  }
  *(uint32_t *)((uint8_t *)renderer + 0x14) = sj_mesh_u32((void *)entry->atlas[0], 0x80);
  g_mesh_api.pop(renderer, 0);
  g_mesh_api.pop(renderer, 11);
}

/* The world pass at 0xf4f6f changes only stencil. 0xf3984 sets the
** reference to 2 + the number of preceding visible elements. */
static int sj_mesh_stencil_pass(void *r, const float *params, const void *children,
                                uint32_t drawn, uint32_t count)
{
  const uint8_t *state = r;
  return r && r == g_mesh.renderer && !g_stencil.first_error && !drawn &&
         sj_mesh_fade_frame(count) && params && params[0] == 1.f && params[2] == 0.f &&
         children && !sj_mesh_ptr(children, 16) && sj_mesh_u32(r, 0x938) == 2 &&
         sj_mesh_u32(r, 0x2c) == *g_mesh_api.shader && !state[0x11c] && state[0x11d] &&
         !state[0x13d] && sj_mesh_u32(r, 0x140) == 8 && !sj_mesh_u32(r, 0x16c) &&
         !sj_mesh_u32(r, 0x170) && sj_mesh_u32(r, 0x174) == 2 && sj_mesh_stock_world(r);
}

static int sj_mesh_composite_pass(void *r, const float *params, const void *children,
                                  uint32_t drawn, uint32_t count)
{
  const uint8_t *state = r;
  return r && r == g_mesh.renderer && !g_stencil.first_error && !drawn &&
         sj_mesh_fade_frame(count) &&
         params && params[0] == 0.f && params[2] == 0.f &&
         children && !sj_mesh_ptr(children, 16) && sj_mesh_u32(r, 0x938) == 2 &&
         sj_mesh_u32(r, 0x2c) == *g_mesh_api.shader && state[0x11c] && !state[0x11d] &&
         sj_mesh_u32(r, 0x120) == 3 && !state[0x13d] && sj_mesh_u32(r, 0x140) == 8 &&
         !sj_mesh_u32(r, 0x16c) && !sj_mesh_u32(r, 0x170) && !sj_mesh_u32(r, 0x174) &&
         sj_mesh_stock_world(r);
}

/* 0x3d4780 updates the multiplier and marks the 80-byte transform dirty.
** Let 0x3d4aa0 regenerate the same tint and HSV with full group opacity. */
static void sj_mesh_full_colour(uint8_t copy[80], const void *colour)
{
  memcpy(copy, colour, 80);
  copy[7] = 255;
  copy[14] = 1;
}

static int sj_mesh_composite(void *r, const SjMeshEntry *e, const void *params,
                             const void *colour, const void *world, void **bound,
                             uint32_t filter, uint32_t mip, uint32_t *drawn)
{
  uint8_t alpha = ((const uint8_t *)colour)[7];
  uint8_t copy[80];
  void *shader = NULL;
  const SjMeshProgram *wide = NULL;
  int ok;
  if (!alpha || alpha == 255 || !g_mesh_bind_vertices) return 0;
  if (e->pages > 2) {
    wide = sj_mesh_prepare(r, &shader);
    if (!wide) return 0;
  } else {
    shader = g_mesh_api.resource((void *)sj_mesh_ptr(r, 0x1b8), *g_mesh_api.shader);
    if (!shader) return 0;
  }
  if (!sj_mesh_bind_pages(e, r, bound, filter, mip)) return 0;
  sj_mesh_full_colour(copy, colour);
  g_mesh_set_stencil(r, 6, e->drawn+1, UINT32_MAX);
  g_mesh_api.push(r, 11, 3, params);
  g_mesh_api.push_matrix(r, 0, g_mesh_api.colour(copy));
  *(uint32_t *)((uint8_t *)r + 0x14) = e->vbo;
  sj_mesh_begin(r, world, shader);
  ok = sj_composite_draw(e, wide, alpha / 255.f);
  g_mesh_api.pop(r, 7);
  *(uint32_t *)((uint8_t *)r + 0x14) = sj_mesh_u32((void *)e->atlas[0], 0x80);
  g_mesh_api.pop(r, 0);
  g_mesh_api.pop(r, 11);
  *bound = NULL;
  if (!ok) { ++g_mesh.composite_fallback; return 0; }
  *drawn = e->drawn;
  *g_mesh_api.draws += 2;
  ++g_mesh.composite_passes;
  g_mesh.composite_saved += (int64_t)e->drawn - 2;
  return 1;
}

/* Retain the original vertex ranges and matrix multiplication order. Even
** tiny differences in interpolated UVs change coverage at alpha == 1.
** Repeated vertex end offsets identify hidden elements and missing ranges.
** Only visible elements consume a stencil reference. */
static int sj_mesh_stencil_plan(SjMeshEntry *e)
{
  const SjMeshKey *key = &e->key;
  static const float zero[2] = {0, 0};
  size_t bytes = e->drawn * sizeof(*e->stencil);
  SjStencilElement *plan;
  uint32_t i, visible = 0;
  if (!e->pages || e->pages > SJ_MESH_PAGES || !sj_mesh_fade_frame(key->count) ||
      key->siblings || !e->drawn || e->drawn > key->count ||
      (e->drawn != key->count && !e->ends)) return 0;
  if (e->stencil) return 1;
  /* This exact anim.ksh lacks TRIPLE_ATLAS. Multiple Builds may use up
  ** to five units in total, but each stock draw can select only two. */
  for (i = 0; i < e->pages; i += e->span[i])
    if (!e->span[i] || e->span[i] > 2 || i + e->span[i] > e->pages) return 0;
  if (bytes > SJ_STENCIL_PLAN_LIMIT - g_mesh.stencil_bytes || !(plan = malloc(bytes))) return 0;
  for (i = 0; i < key->count; ++i) {
    if (e->ends && e->ends[i] == (i ? e->ends[i-1] : 0)) continue;
    if (visible >= e->drawn) goto fail;
    const uint8_t *el = (const uint8_t *)key->elements + (key->count-1-i)*48;
    uint32_t symbol = sj_mesh_u32(el, 16), slot;
    uintptr_t build = sj_mesh_resolve(key, &symbol);
    const uint32_t *range;
    for (slot = 0; slot < e->pages && e->atlas[slot] != build; slot += e->span[slot]) {}
    if (!build || slot >= e->pages) goto fail;
    range = g_mesh_api.symbol((void *)build, &symbol, sj_mesh_u32(el, 32));
    if (!range || (range[5] && sj_mesh_u32((void *)build, 0x84) != UINT32_MAX)) goto fail;
    plan[visible].first = range[2];
    plan[visible].n = range[3];
    plan[visible].slot = slot;
    g_mesh_api.matrix(plan[visible].m, el, NULL, NULL, zero);
    ++visible;
  }
  if (visible != e->drawn) goto fail;
  e->stencil = plan;
  g_mesh.stencil_bytes += (uint32_t)bytes;
  if (g_mesh.stencil_bytes > g_mesh.peak_stencil_bytes)
    g_mesh.peak_stencil_bytes = g_mesh.stencil_bytes;
  return 1;
fail:
  free(plan);
  return 0;
}

static int sj_mesh_write_stencil(void *r, SjMeshEntry *e, const void *params,
                                 void *colour, const void *world, void **bound,
                                 uint32_t filter, uint32_t mip, uint32_t *drawn)
{
  void *shader = g_mesh_api.resource((void *)sj_mesh_ptr(r, 0x1b8), *g_mesh_api.shader);
  unsigned n;
  if (!shader || !g_mesh_bind_vertices || !sj_mesh_stencil_plan(e) ||
      !sj_mesh_bind_pages(e, r, bound, filter, mip)) return 0;
  /* Keep DST's state cache at the final reference. The private passes
  ** restore that same GL state before returning to the colour pass. */
  g_mesh_set_stencil(r, 7, e->drawn+1, UINT32_MAX);
  g_mesh_api.push(r, 11, 3, params);
  g_mesh_api.push_matrix(r, 0, g_mesh_api.colour(colour));
  *(uint32_t *)((uint8_t *)r + 0x14) = e->vbo;
  sj_mesh_begin(r, world, shader);
  n = sj_stencil_ids(e, g_mesh.checked_program, world);
  g_mesh_api.pop(r, 7);
  *(uint32_t *)((uint8_t *)r + 0x14) = sj_mesh_u32((void *)e->atlas[0], 0x80);
  g_mesh_api.pop(r, 0);
  g_mesh_api.pop(r, 11);
  *bound = NULL; /* Force stock traversal to load the first Build again. */
  if (!n) { ++g_mesh.stencil_fallback; return 0; }
  *drawn = e->drawn;
  *g_mesh_api.draws += n;
  ++g_mesh.stencil_passes;
  g_mesh.stencil_saved += (int64_t)e->drawn - n;
  return 1;
}

/* The first pass writes per-element stencil references, even at alpha zero.
** Only the last world pass (GL_GEQUAL, KEEP/KEEP/KEEP) may be a no-op.
** 0xf5021 resets the drawn count for each pass. The caller consumes neither
** that count nor the last bound Build after the final iteration at 0xf512b. */
static int sj_mesh_empty_colour_pass(void *r, const float *params, void *colour,
                                     const void *overrides, const void *children)
{
  static const float zero[16] = {0};
  SjMeshKey key;
  SjMeshEffects fx;
  const float *matrix;
  if (!r || r != g_mesh.renderer || !params || !colour || !overrides || !children ||
      ((const uint8_t *)colour)[7] || params[0] != 0.f || params[2] != 0.f ||
      sj_mesh_ptr(children, 16) || sj_mesh_u32(r, 0x938) != 2 ||
      sj_mesh_u32(r, 0x2c) != *g_mesh_api.shader ||
      sj_mesh_u32(r, 0x120) != 3 || ((const uint8_t *)r)[0x13d] ||
      sj_mesh_u32(r, 0x16c) || sj_mesh_u32(r, 0x170) || sj_mesh_u32(r, 0x174))
    return 0;
  if (!sj_mesh_overrides(&key, overrides, &fx, params, 0) || fx.count) return 0;
  matrix = g_mesh_api.colour(colour);
  return matrix && !memcmp(matrix, zero, sizeof(zero)) && sj_mesh_stock_world(r);
}

/* Return zero for native fallback, otherwise the number of child records
** consumed by this call (one for a parent or an independent child). */
static uint32_t sj_mesh_draw(void *renderer, const uint8_t *frame, const void *params,
                             const uint32_t *order, const uint8_t *layers,
                             const void *overrides, const void *children, void *build,
                             void **bound, const void *world, void *colour,
                             int unfiltered, uint32_t *drawn, const SjMeshArgs *args)
{
  SjMeshKey key;
  SjMeshEffects fx;
  SjMeshEntry *entry;
  uint8_t anchor[SJ_MESH_ELEMENTS];
  int anchors;
  uint32_t siblings = 0;
  float child_world[16];
  const void *original_world = world;
  void *manager, *shader_obj = NULL;
  SjMeshProgram *wide = NULL;
  uint32_t filter = unfiltered ? 0 : 1, mip = unfiltered ? 0 : 2;
  uint32_t i;
  if (!frame || !renderer || !order || !layers || !overrides || !children ||
      !build || !bound || !world || !params || !colour || !drawn)
    return 0;
  /* 0x16d0c0 accepts the same two non-skinned programs. Both decode
  ** POS2D_UV and use MatrixW with the same sampler mapping. Keep the
  ** active pass and its shader, only share object-space geometry. */
  {
    uint32_t shader = sj_mesh_u32(renderer, 0x2c);
    if (shader == UINT32_MAX ||
        (shader != *g_mesh_api.shader && shader != *g_mesh_api.bloom_shader))
      return 0;
  }
  key.count = sj_mesh_u32(frame, 0x20);
  if (!key.count || key.count > SJ_MESH_ELEMENTS) return 0;
  if (args->pass == SJ_MESH_COMPOSITE &&
      !sj_mesh_composite_pass(renderer, params, children, *drawn, key.count)) return 0;
  if (args->pass == SJ_MESH_STENCIL &&
      !sj_mesh_stencil_pass(renderer, params, children, *drawn, key.count)) return 0;
  if (key.count == 1) {
    if (args->a26 || !g_mesh_siblings || !g_mesh_family) return 0;
    siblings = sj_mesh_siblings(layers-0x70);
    if (!siblings) return 0;
  }
  for (i = 0; i < 8; ++i)
    if (order[i] != UINT32_MAX) return 0;
  if ((!g_mesh_children && sj_mesh_ptr(children, 16)) ||
      !sj_mesh_pages(build) ||
      !sj_mesh_overrides(&key, overrides, &fx, params, (uint8_t)args->a18) ||
      !sj_mesh_layers(&key, layers)) return 0;
  if (args->pass != SJ_MESH_NORMAL && fx.count) return 0;
  key.siblings = 0;
  if (siblings) {
    if (key.changes || key.hidden_count || fx.count) return 0;
    sj_mesh_child_key(&key, layers-0x70, siblings);
  }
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
  anchors = sj_mesh_child_mask(&key, children, anchor);
  if (anchors < 0) return 0;
  if (!g_mesh.renderer) {
    g_mesh.sets = calloc(g_mesh_sets, sizeof(*g_mesh.sets));
    if (!g_mesh.sets) return 0;
    g_mesh.now = sj_qpc_now();
    g_mesh.tick = *g_mesh_api.tick;
  }
  g_mesh.renderer = renderer;
  g_mesh.manager = manager;
  entry = sj_mesh_get(&key);
  if (!entry || ((anchors || fx.count) && !entry->ends)) return 0;
  if (args->pass == SJ_MESH_COMPOSITE)
    return sj_mesh_composite(renderer, entry, params, colour, world, bound, filter, mip, drawn);
  if (args->pass == SJ_MESH_STENCIL)
    return sj_mesh_write_stencil(renderer, entry, params, colour, world, bound, filter, mip, drawn);
  if (entry->drawn < 2) return 0;
  if (!args->a26) {
    float offset[3];
    memcpy(offset, (const void *)args->a14, sizeof(offset));
    if (siblings) offset[0] = offset[1] = 0;
    sj_mesh_child_world(child_world, world, (const float *)args->a13, offset);
    world = child_world;
  }
  if (entry->pages > 2) {
    wide = sj_mesh_prepare(renderer, &shader_obj);
    if (!wide) { ++g_mesh.wide_fallback; return 0; }
  }
  /* A nested bake must not replace this entry while DST draws a child.
  ** Bind only at an actual range so a leading anchor sees the original
  ** Build and filter. DST also reuses the binding for consecutive draws
  ** of the same Build. */
  if (anchors || fx.count) {
    uint32_t start = 0, next = 0, visible = 0;
    int bound_range = 0;
    const SjMeshEffect *run = NULL;
    ++entry->pins;
    if (anchors) ++g_mesh.parents;
    if (fx.count) ++g_mesh.effect_frames;
    for (i = 0; i <= key.count; ++i) {
      uint32_t end = i ? entry->ends[i-1] : 0;
      const SjMeshEffect *state = NULL;
      int ordinary = i < key.count && !(anchors && anchor[i]);
      int failed;
      if (ordinary) {
        if (entry->ends[i] == end) continue;
        state = fx.count ? sj_mesh_effect_at(&fx, &key, i) : NULL;
        if (!visible) run = state;
        if (sj_mesh_same_effect(run, state)) {
          ++visible;
          continue;
        }
      }
      /* A parameter change alone keeps the page bindings. A recursive
      ** attachment draw may have replaced them, so bind again after it. */
      failed = visible && !bound_range && !sj_mesh_bind_pages(entry, renderer, bound, filter, mip);
      if (visible && !failed) {
        sj_mesh_submit(renderer, entry, world, params, colour, run, shader_obj, wide, start, end-start);
        *drawn += visible;
        g_mesh.saved += visible - 1;
        if (run) g_mesh.effect_elements += visible;
        if (anchors) ++g_mesh.segments;
        bound_range = 1;
      }
      if (!failed && ordinary) {
        run = state;
        visible = 1;
        start = end;
        continue;
      }
      if (failed || i < key.count) {
        /* Never replay a submitted prefix. The native loop walks backwards,
        ** so the unsubmitted suffix starts at the base of the element array. */
        uintptr_t el = failed ? key.elements : key.elements + (key.count-1-i)*48;
        uint32_t count = failed ? key.count-next : 1;
        uint64_t tmp[5];
        memcpy(tmp, frame, sizeof(tmp));
        memcpy((uint8_t *)tmp+24, &el, sizeof(el));
        memcpy((uint8_t *)tmp+32, &count, sizeof(count));
        if (failed) *bound = NULL;
        else ++g_mesh.anchors;
        SjMeshFamily family = {children, 0, 0}, *saved = g_mesh_family;
        g_mesh_family = &family;
        g_orig_draw_anim_frame(renderer, (const uint8_t *)tmp, (uintptr_t)params,
          (uintptr_t)order, (uintptr_t)layers, (uintptr_t)overrides, (uintptr_t)children,
          (uintptr_t)build, (uintptr_t)bound, (uintptr_t)original_world,
          args->a11, args->a12, args->a13, args->a14, args->a15, (uintptr_t)colour,
          unfiltered, args->a18, 0, 0, args->a21, 1, (uintptr_t)drawn, 0, args->a25, args->a26);
        g_mesh_family = saved;
        if (failed) break;
        next = i+1;
        start = entry->ends[i];
        visible = 0;
        bound_range = 0;
      }
    }
    --entry->pins;
  } else {
    if (!sj_mesh_bind_pages(entry, renderer, bound, filter, mip)) return 0;
    sj_mesh_submit(renderer, entry, world, params, colour, NULL, shader_obj, wide, 0, entry->vertices);
    *drawn += entry->drawn;
    g_mesh.saved += entry->drawn - 1;
  }
  if (!args->a26) ++g_mesh.children;
  if (siblings) {
    ++g_mesh.sibling_groups;
    g_mesh.siblings += siblings;
    /* Only commit a skip after a successful submission. sj_mesh_siblings
    ** bounded this run by both the current vector end and the group cap. */
    if (g_mesh_child_advance) {
      g_mesh.skipped_preparations += siblings-1;
      return siblings;
    }
    g_mesh_family->next = (uintptr_t)(layers-0x70) + SJ_MESH_CHILD_BYTES;
    g_mesh_family->skip = siblings-1;
  }
  return 1;
}

static int sj_mesh_install(void)
{
  static const struct {
    const char *name;
    uintptr_t rva;
    uint8_t sig[16];
  } pass_checks[] = {
    { "World stage", 0xf46bc, { 0x44, 0x8b, 0xa7, 0x38, 0x09, 0x00, 0x00, 0xf3,
                             0x44, 0x0f, 0x10, 0x05, 0x80, 0x89, 0x3c, 0x00 } },
    { "Colour pass", 0xf4faf, { 0x45, 0x33, 0xc9, 0x45, 0x33, 0xc0, 0x33, 0xd2,
                             0x48, 0x8b, 0xcf, 0xe8, 0x61, 0x72, 0x28, 0x00 } },
    { "Pass count and test", 0xf5065, { 0x89, 0xac, 0x24, 0xa8, 0, 0, 0, 0x44,
                             0x89, 0xa4, 0x24, 0xa0, 0, 0, 0, 0x88 } },
    { "Pass loop", 0xf5126, { 0xe8, 0xb5, 0xdf, 0xff, 0xff, 0x3b, 0xf5, 0x0f,
                             0x82, 0x2d, 0xfe, 0xff, 0xff, 0x80, 0xbc, 0x24 } },
    { "Blend mode", 0x37932a, { 0x8b, 0x81, 0x20, 0x01, 0, 0, 0x8b, 0xda,
                             0x48, 0x8b, 0xf9, 0x3b, 0xc2, 0x0f, 0x84, 0xbb } },
    { "Depth write", 0x379a40, { 0x80, 0xbb, 0x3d, 0x01, 0, 0, 0, 0x74,
                             0x0a, 0xb1, 0x01, 0xff, 0x15, 0x27, 0x1c, 0x14 } },
    { "Stencil operations", 0x3798d5, { 0x48, 0x63, 0x93, 0x74, 0x01, 0, 0, 0x48,
                             0x63, 0x8b, 0x70, 0x01, 0, 0, 0x48, 0x63 } },
  }, stencil_checks[] = {
    { "Stencil pass", 0xf4f6f, { 0x33, 0xd2, 0x48, 0x8b, 0xcf, 0xe8, 0xa7, 0x44,
                             0x28, 0x00, 0x33, 0xd2, 0x48, 0x8b, 0xcf, 0xe8 } },
    { "Stencil replace", 0xf4f8d, { 0x45, 0x8d, 0x4c, 0x24, 0xfa, 0x45, 0x33, 0xc0,
                             0x33, 0xd2, 0x48, 0x8b, 0xcf, 0xe8, 0x81, 0x72 } },
    { "Stencil ID", 0xf397a, { 0x41, 0x83, 0xc9, 0xff, 0x44, 0x8b, 0x00, 0x48,
                             0x8b, 0xcf, 0x41, 0x83, 0xc0, 0x02, 0xe8, 0x13 } },
    { "Set stencil test", 0x37c2a0, { 0x80, 0xb9, 0x85, 0x01, 0x00, 0x00, 0x00, 0x75,
                             0x0c, 0x39, 0x91, 0x68, 0x01, 0x00, 0x00, 0x75 } },
    { "Apply stencil test", 0x37995f, { 0xff, 0x15, 0xd3, 0x1d, 0x14, 0x00, 0xeb, 0x0b,
                             0xb9, 0x90, 0x0b, 0x00, 0x00, 0xff, 0x15, 0x0e } },
    { "Element transform", 0xf38ec, { 0x48, 0x8d, 0x8c, 0x24, 0x40, 0x01, 0x00, 0x00,
                             0x48, 0x89, 0x44, 0x24, 0x20, 0xe8, 0xe2, 0xf2 } },
    { "World transform", 0xf3906, { 0x4c, 0x8d, 0x84, 0x24, 0x40, 0x01, 0x00, 0x00,
                             0x48, 0x8d, 0x8c, 0x24, 0x00, 0x01, 0x00, 0x00 } },
  }, checks[] = {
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
    { "Anim shader pair", 0x16d0c0, { 0x3b, 0x0d, 0x6a, 0x63, 0x44, 0x00, 0x74, 0x0b,
                             0x3b, 0x0d, 0x6a, 0x63, 0x44, 0x00, 0x74, 0x03 } },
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
    { "Hidden layer", 0x0f3602, { 0x41, 0x39, 0x00, 0x0f, 0x84, 0xbe, 0x09, 0x00,
                             0x00, 0x4c, 0x8b, 0x94, 0x24, 0xc8, 0x06, 0x00 } },
    { "Hidden symbol", 0x0f369a, { 0xf6, 0x40, 0x28, 0x01, 0x48, 0x8d, 0x78, 0x28,
                             0x0f, 0x85, 0x17, 0x09, 0x00, 0x00, 0x33, 0xd2 } },
    { "OverrideSymbol", 0x0f36bf, { 0xf6, 0x07, 0x10, 0x74, 0x3c, 0x48, 0x8b, 0x5f,
                             0x58, 0x48, 0x85, 0xdb, 0x74, 0x2b, 0x8b, 0x47 } },
    { "Bind texture", 0x379b10, { 0x41, 0x83, 0xf8, 0xff, 0x74, 0x74, 0x48, 0x89,
                             0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18 } },
    { "Texture filtering", 0x3796f0, { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
                             0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48 } },
    { "draw", 0x379e10, { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
                             0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57 } },
    { "Bind vertices", 0x379c60, { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74,
                             0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x20, 0x8b } },
    { "Draw world", 0x379e33, { 0xff, 0x50, 0x10, 0x4c, 0x8b, 0xc3, 0xba, 0x07,
                             0x00, 0x00, 0x00, 0x48, 0x8b, 0xcf, 0xe8, 0xca } },
    { "Draw uniforms", 0x379e5d, { 0x48, 0x8b, 0x97, 0x88, 0x01, 0x00, 0x00, 0x4c,
                             0x8d, 0x47, 0x10, 0x4c, 0x8b, 0x08, 0x48, 0x8b } },
    { "Draw arrays", 0x379ec6, { 0xff, 0x15, 0x3c, 0x18, 0x14, 0x00, 0xba, 0x07,
                             0x00, 0x00, 0x00, 0x48, 0x8b, 0xcf, 0x48, 0x8b } },
    { "Shader program", 0x389305, { 0x4c, 0x8b, 0xe2, 0x8b, 0x51, 0x10, 0x48, 0x8b,
                             0xf1, 0x8b, 0x89, 0xec, 0x00, 0x00, 0x00, 0xff } },
    { "Texture slots", 0x176a6d, { 0x33, 0xff, 0xc7, 0x44, 0x24, 0x34, 0x01, 0x00,
                             0x00, 0x00, 0x48, 0x2b, 0x46, 0x58, 0x89, 0x7c } },
    { "Symbol colour", 0xf3783, { 0xf6, 0x07, 0x08, 0x74, 0x45, 0x48, 0x8b, 0x8c,
                             0x24, 0x38, 0x07, 0x00, 0x00, 0xe8, 0x0b, 0x13 } },
    { "Symbol colour multiply", 0xf37a1, { 0x48, 0x8d, 0x8c, 0x24, 0xb0, 0x01, 0x00, 0x00,
                             0x48, 0x8b, 0xd0, 0x4c, 0x8b, 0xc3, 0xe8, 0xec } },
    { "Symbol params", 0xf37cd, { 0x0f, 0xb6, 0x0f, 0xf6, 0xc1, 0x06, 0x0f, 0x84,
                             0xe1, 0x00, 0x00, 0x00, 0x48, 0x8b, 0x94, 0x24 } },
    { "Symbol light", 0xf3801, { 0x0f, 0xb6, 0x47, 0x01, 0xf3, 0x0f, 0x10, 0x84,
                             0x24, 0xe4, 0x00, 0x00, 0x00, 0x66, 0x0f, 0x6e } },
    { "Symbol light scale", 0xf3815, { 0xf3, 0x0f, 0x5e, 0x0d, 0x23, 0xcc, 0x3c, 0x00,
                             0x0f, 0x2f, 0xc1, 0xf3, 0x0f, 0x11, 0x8c, 0x24 } },
    { "Symbol bloom", 0xf384a, { 0x80, 0xbc, 0x24, 0x48, 0x07, 0x00, 0x00, 0x00,
                             0x74, 0x0e, 0xf6, 0xc1, 0x02, 0x74, 0x09, 0xf3 } },
    { "Symbol restore", 0xf3a42, { 0x40, 0x84, 0xed, 0x74, 0x0d, 0xba, 0x0b, 0x00,
                             0x00, 0x00, 0x48, 0x8b, 0xcf, 0xe8, 0xec, 0x99 } },
    { "Child lookup", 0xf3a74, { 0x4c, 0x8b, 0x8c, 0x24, 0xf0, 0x06, 0x00, 0x00,
                             0x49, 0x83, 0x79, 0x10, 0x00, 0x0f, 0x84, 0xea } },
    { "Child attachments", 0xf3b46, { 0x48, 0x8b, 0x5f, 0x30, 0x48, 0x3b, 0x5f, 0x38,
                             0x0f, 0x84, 0x51, 0x04, 0x00, 0x00, 0xf3, 0x44 } },
    { "Child draw", 0xf3f24, { 0xe8, 0xb7, 0xf1, 0xff, 0xff, 0x48, 0x8b, 0xb4,
                             0x24, 0xd0, 0x00, 0x00, 0x00, 0xeb, 0x08, 0x48 } },
    { "Attachment offset", 0xf2ceb, { 0x48, 0x85, 0xff, 0x74, 0x2c, 0xf3, 0x0f, 0x10,
                             0x43, 0x0c, 0xf3, 0x0f, 0x58, 0x07, 0xf3, 0x0f } },
    { "Attachment matrix", 0xf2d1c, { 0x48, 0x85, 0xed, 0x74, 0x79, 0x48, 0x8d, 0x4c,
                             0x24, 0x20, 0x4c, 0x8b, 0xc3, 0x48, 0x8b, 0xd5 } },
    { "Child call transform", 0xf3ec0, { 0x48, 0x8d, 0x84, 0x24, 0x00, 0x01, 0x00, 0x00,
                             0x48, 0x89, 0x44, 0x24, 0x60, 0x48, 0x8b, 0x84 } },
    { "Sibling frames", 0xf3bc0, { 0x0f, 0xb6, 0x93, 0x1b, 0x01, 0x00, 0x00, 0x84,
                             0xd2, 0x74, 0x1d, 0x8b, 0x4e, 0x20, 0x0f, 0xb6 } },
    { "Sibling params", 0xf3db2, { 0x0f, 0xb6, 0x43, 0x18, 0x66, 0x0f, 0x6e, 0xc0,
                             0x0f, 0x5b, 0xc0, 0xf3, 0x0f, 0x5e, 0x05, 0x7b } },
    { "Sibling stride", 0xf3f3b, { 0x48, 0x81, 0xc3, 0x20, 0x01, 0x00, 0x00, 0x48,
                             0x3b, 0x5f, 0x38, 0x0f, 0x85, 0x74, 0xfc, 0xff } },
    { "pop", 0x37d440, { 0x48, 0x8b, 0x89, 0x88, 0x01, 0x00, 0x00, 0x8b,
                             0xc2, 0x48, 0x8d, 0x14, 0xc0, 0x48, 0xc1, 0xe2 } },
  };
  size_t i;
  uintptr_t orig = 0;
  g_mesh_symbol_effects = !sj_opt_env_is_disabled("STARVEJIT_DST_ANIM_SYMBOL_EFFECTS");
  g_mesh_stencil = !sj_opt_env_is_disabled("STARVEJIT_DST_ANIM_STENCIL");
  g_mesh_composite = !sj_opt_env_is_disabled("STARVEJIT_DST_ANIM_COMPOSITE");
  int allow_stencil = g_mesh_stencil || g_mesh_composite;
  g_mesh_skip_transparent = !sj_opt_env_is_disabled("STARVEJIT_DST_ANIM_SKIP_TRANSPARENT");
  for (i = 0; (allow_stencil || g_mesh_skip_transparent) && i < sizeof(pass_checks)/sizeof(pass_checks[0]); ++i)
    if (!sj_opt_verify_bytes(pass_checks[i].rva, pass_checks[i].sig, 16, pass_checks[i].name))
      allow_stencil = g_mesh_skip_transparent = 0;
  for (i = 0; allow_stencil && i < sizeof(stencil_checks)/sizeof(stencil_checks[0]); ++i)
    allow_stencil = sj_opt_verify_bytes(stencil_checks[i].rva, stencil_checks[i].sig,
                                        16, stencil_checks[i].name);
  if (!allow_stencil) g_mesh_stencil = g_mesh_composite = 0;
  g_mesh_set_stencil = allow_stencil ? (void *)(g_opt_exe_base + 0x37c2a0) : NULL;
  g_mesh_children = !getenv("STARVEJIT_DST_ANIM_CHILDREN") ||
                    strcmp(getenv("STARVEJIT_DST_ANIM_CHILDREN"), "0") != 0;
  g_mesh_sets = sj_mesh_capacity(getenv("STARVEJIT_DST_ANIM_MESH_ENTRIES")) / SJ_MESH_WAYS;
  g_mesh_page_limit = sj_mesh_page_limit(getenv("STARVEJIT_DST_ANIM_MESH_PAGES"));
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
  g_mesh_bind_vertices = (void *)(g_opt_exe_base + 0x379c60);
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
  g_mesh_api.bloom_shader = (const uint32_t *)(g_opt_exe_base + 0x5b3438);
  g_mesh_api.tick = (const uint32_t *)(g_opt_exe_base + 0x67eac8);
  g_mesh_api.draws = (uint32_t *)(g_opt_exe_base + 0x6233b8);
  g_mesh_siblings = g_mesh_children && (!getenv("STARVEJIT_DST_ANIM_SIBLINGS") ||
      strcmp(getenv("STARVEJIT_DST_ANIM_SIBLINGS"), "0"));
  return 1;
}

#endif
