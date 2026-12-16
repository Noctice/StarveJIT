/*
** StarveJIT Win64 DST Client C++ Engine Optimizations (build 765779)
**
** Verified against dontstarve_steam_x64.exe (PE TimeDateStamp 0x6b0f537a,
** SizeOfImage 0x00773000, EntryPoint 0x004acb7c, ImageBase 0x140000000).
**
** Every target prologue, vtable slot, helper entrypoint, and byte-patch site
** is verified byte-for-byte before modifying a single byte. Any mismatch
** logs a warning and cleanly skips that optimization without crashing.
*/

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef SJ_BULLET_ADJ_UNIT_TEST
/* =========================================================================
** Pure-C Bullet Per-Proxy O(degree) Adjacency Index (unit-testable on host)
** ========================================================================= */

typedef struct SjAdjLink {
  int32_t prev;
  int32_t next;
} SjAdjLink;

typedef struct SjUidSlot {
  int32_t uid;
  int32_t head;
  uint8_t used;
} SjUidSlot;

typedef struct SjBulletAdj {
  SjAdjLink *links;       /* length = 2 * links_cap; node = (pairIdx << 1) | endBit */
  int32_t    links_cap;   /* pair capacity */
  SjUidSlot *map;         /* power-of-2 open-addressing hash map: uid -> head node */
  uint32_t   map_cap;
  uint32_t   map_mask;
  uint32_t   map_count;
  int32_t    tracked_size;
  int        valid;
} SjBulletAdj;

static inline uint32_t sj_uid_hash(int32_t uid)
{
  uint32_t x = (uint32_t)uid;
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return x;
}

static void sj_adj_init(SjBulletAdj *adj)
{
  memset(adj, 0, sizeof(*adj));
  adj->valid = 1;
}

static void sj_adj_free(SjBulletAdj *adj)
{
  free(adj->links);
  free(adj->map);
  memset(adj, 0, sizeof(*adj));
}

static void sj_adj_clear(SjBulletAdj *adj)
{
  if (adj->map && adj->map_cap > 0)
    memset(adj->map, 0, (size_t)adj->map_cap * sizeof(SjUidSlot));
  adj->map_count = 0;
  adj->tracked_size = 0;
  adj->valid = 1;
}

static int sj_adj_ensure_links(SjBulletAdj *adj, int32_t min_pair_cap)
{
  int32_t new_cap;
  SjAdjLink *new_links;

  if (min_pair_cap <= adj->links_cap)
    return 1;
  new_cap = adj->links_cap ? adj->links_cap : 256;
  while (new_cap < min_pair_cap) {
    if (new_cap > (INT32_MAX / 4))
      return 0;
    new_cap *= 2;
  }
  new_links = (SjAdjLink *)realloc(adj->links, (size_t)new_cap * 2 * sizeof(SjAdjLink));
  if (!new_links)
    return 0;
  adj->links = new_links;
  adj->links_cap = new_cap;
  return 1;
}

static int sj_adj_grow_map(SjBulletAdj *adj, uint32_t min_cap)
{
  uint32_t new_cap = adj->map_cap ? (adj->map_cap * 2) : 256U;
  uint32_t new_mask;
  SjUidSlot *new_map;
  uint32_t i;

  while (new_cap < min_cap) {
    if (new_cap > 0x40000000U)
      return 0;
    new_cap *= 2;
  }
  new_map = (SjUidSlot *)calloc(new_cap, sizeof(SjUidSlot));
  if (!new_map)
    return 0;
  new_mask = new_cap - 1;
  if (adj->map) {
    for (i = 0; i < adj->map_cap; i++) {
      if (adj->map[i].used) {
        uint32_t pos = sj_uid_hash(adj->map[i].uid) & new_mask;
        while (new_map[pos].used)
          pos = (pos + 1) & new_mask;
        new_map[pos] = adj->map[i];
      }
    }
    free(adj->map);
  }
  adj->map = new_map;
  adj->map_cap = new_cap;
  adj->map_mask = new_mask;
  return 1;
}

static SjUidSlot *sj_adj_map_find(const SjBulletAdj *adj, int32_t uid, uint32_t *out_pos)
{
  uint32_t mask, pos;

  if (!adj->map || adj->map_cap == 0)
    return NULL;
  mask = adj->map_mask;
  pos = sj_uid_hash(uid) & mask;
  while (adj->map[pos].used) {
    if (adj->map[pos].uid == uid) {
      if (out_pos) *out_pos = pos;
      return &adj->map[pos];
    }
    pos = (pos + 1) & mask;
  }
  return NULL;
}

static SjUidSlot *sj_adj_map_get_or_insert(SjBulletAdj *adj, int32_t uid)
{
  uint32_t mask, pos;

  if (!adj->map || (uint64_t)(adj->map_count + 1) * 4ULL >= (uint64_t)adj->map_cap * 3ULL) {
    if (!sj_adj_grow_map(adj, adj->map_cap ? adj->map_cap * 2 : 256U))
      return NULL;
  }
  mask = adj->map_mask;
  pos = sj_uid_hash(uid) & mask;
  while (adj->map[pos].used) {
    if (adj->map[pos].uid == uid)
      return &adj->map[pos];
    pos = (pos + 1) & mask;
  }
  adj->map[pos].uid = uid;
  adj->map[pos].head = -1;
  adj->map[pos].used = 1;
  adj->map_count++;
  return &adj->map[pos];
}

/* Linear-probing backward-shift deletion (Knuth Algorithm R, zero tombstones). */
static void sj_adj_map_erase_pos(SjBulletAdj *adj, uint32_t pos)
{
  uint32_t mask = adj->map_mask;
  uint32_t hole = pos;
  uint32_t cur = (hole + 1) & mask;

  while (adj->map[cur].used) {
    uint32_t home = sj_uid_hash(adj->map[cur].uid) & mask;
    if (((cur - home) & mask) >= ((cur - hole) & mask)) {
      adj->map[hole] = adj->map[cur];
      hole = cur;
    }
    cur = (cur + 1) & mask;
  }
  adj->map[hole].used = 0;
  adj->map[hole].head = -1;
  adj->map_count--;
}

static inline int32_t sj_adj_head(const SjBulletAdj *adj, int32_t uid)
{
  SjUidSlot *slot = sj_adj_map_find(adj, uid, NULL);
  return slot ? slot->head : -1;
}

static int sj_adj_link_insert(SjBulletAdj *adj, int32_t uid, int32_t node)
{
  SjUidSlot *slot = sj_adj_map_get_or_insert(adj, uid);
  int32_t old_head;

  if (!slot)
    return 0;
  old_head = slot->head;
  adj->links[node].prev = -1;
  adj->links[node].next = old_head;
  if (old_head != -1)
    adj->links[old_head].prev = node;
  slot->head = node;
  return 1;
}

static void sj_adj_link_unlink(SjBulletAdj *adj, int32_t uid, int32_t node)
{
  int32_t p = adj->links[node].prev;
  int32_t n = adj->links[node].next;

  if (p != -1) {
    adj->links[p].next = n;
  } else {
    uint32_t pos = 0;
    SjUidSlot *slot = sj_adj_map_find(adj, uid, &pos);
    if (slot) {
      if (n == -1)
        sj_adj_map_erase_pos(adj, pos);
      else
        slot->head = n;
    }
  }
  if (n != -1)
    adj->links[n].prev = p;
  adj->links[node].prev = -1;
  adj->links[node].next = -1;
}

static void sj_adj_link_relocate(SjBulletAdj *adj, int32_t uid,
                                 int32_t old_node, int32_t new_node)
{
  int32_t p = adj->links[old_node].prev;
  int32_t n = adj->links[old_node].next;

  adj->links[new_node].prev = p;
  adj->links[new_node].next = n;
  if (p != -1) {
    adj->links[p].next = new_node;
  } else {
    SjUidSlot *slot = sj_adj_map_find(adj, uid, NULL);
    if (slot)
      slot->head = new_node;
  }
  if (n != -1)
    adj->links[n].prev = new_node;
  adj->links[old_node].prev = -1;
  adj->links[old_node].next = -1;
}

static int sj_adj_insert_pair(SjBulletAdj *adj, int32_t pair_idx,
                              int32_t uid0, int32_t uid1)
{
  int32_t node0 = (pair_idx << 1) | 0;
  int32_t node1 = (pair_idx << 1) | 1;

  if (!sj_adj_ensure_links(adj, pair_idx + 1))
    return 0;
  if (!sj_adj_link_insert(adj, uid0, node0))
    return 0;
  if (!sj_adj_link_insert(adj, uid1, node1)) {
    sj_adj_link_unlink(adj, uid0, node0);
    return 0;
  }
  adj->tracked_size = pair_idx + 1;
  return 1;
}

/* Remove pair at `idx`, swapping `last` into `idx` when `idx != last`.
   Unlinks BOTH endpoints of `idx` first before relocating `last` so shared
   proxies between `idx` and `last` (and even degenerate self-pairs) stay
   100% consistent. */
static void sj_adj_remove_swap(SjBulletAdj *adj, int32_t idx, int32_t last,
                               int32_t rem_u0, int32_t rem_u1,
                               int32_t last_u0, int32_t last_u1)
{
  sj_adj_link_unlink(adj, rem_u0, (idx << 1) | 0);
  sj_adj_link_unlink(adj, rem_u1, (idx << 1) | 1);
  if (idx != last) {
    sj_adj_link_relocate(adj, last_u0, (last << 1) | 0, (idx << 1) | 0);
    sj_adj_link_relocate(adj, last_u1, (last << 1) | 1, (idx << 1) | 1);
  }
  adj->tracked_size = last;
}
#endif /* SJ_BULLET_ADJ_UNIT_TEST */

/* =========================================================================
** Pure-C Opt 7 / Opt 8 / Opt 9A Logic Helpers (host unit-testable)
** ========================================================================= */

static inline float sj_fabsf(float x)
{
  return (x < 0.0f) ? -x : x;
}

static inline int sj_isfinitef(float x)
{
  uint32_t bits;
  memcpy(&bits, &x, sizeof(bits));
  return (bits & 0x7f800000U) != 0x7f800000U;
}

/* --- Opt 7: Bloom NDC AABB Projection & Overlap State -------------------- */

#define SJ_BLOOM_MAX_RECTS 64

typedef struct SjBloomRect {
  float minx;
  float miny;
  float maxx;
  float maxy;
} SjBloomRect;

typedef struct SjBloomState {
  SjBloomRect rects[SJ_BLOOM_MAX_RECTS];
  int         count;
  int         fullscreen;
  int         pv_valid;
  int32_t     last_view_id;
  float       pv[16];
} SjBloomState;

static inline void sj_bloom_reset(SjBloomState *st)
{
  st->count = 0;
  st->fullscreen = 0;
  st->pv_valid = 0;
  st->last_view_id = -1;
}

/* Conservative rotation-invariant upper bound on world matrix scale (>= 1.0).
   World matrix is row-major with translation in [3, 7, 11] (column-vector
   convention p_world = M * [x, y, z, 1]^T), so the tight L_inf half-extent
   bound is the maximum ROW L1 norm over [0,1,2], [4,5,6], [8,9,10] (A-17). */
static inline float sj_bloom_mat4_max_scale(const float m[16])
{
  float r0 = sj_fabsf(m[0]) + sj_fabsf(m[1]) + sj_fabsf(m[2]);
  float r1 = sj_fabsf(m[4]) + sj_fabsf(m[5]) + sj_fabsf(m[6]);
  float r2 = sj_fabsf(m[8]) + sj_fabsf(m[9]) + sj_fabsf(m[10]);
  float s = r0 > r1 ? r0 : r1;
  if (r2 > s) s = r2;
  if (!(s > 1.0f) || !sj_isfinitef(s)) s = 1.0f;
  return s;
}

/* Project an axis-aligned world box [x0..x1] x [y0..y1] x [z0..z1] through
   row-major PV (column-vector convention: clip = PV * [x, y, z, 1]^T).
   Returns 1 on success, 0 if any corner is behind camera (w <= 0.1) or non-finite. */
static inline int sj_bloom_project_aabb(const float pv[16],
                                        float x0, float y0, float z0,
                                        float x1, float y1, float z1,
                                        SjBloomRect *out_rect)
{
  const float xs[2] = { x0, x1 };
  const float ys[2] = { y0, y1 };
  const float zs[2] = { z0, z1 };
  float minx = 0.0f, miny = 0.0f, maxx = 0.0f, maxy = 0.0f;
  int first = 1;
  int ix, iy, iz;

  for (ix = 0; ix < 2; ix++) {
    float x = xs[ix];
    float px0 = pv[0] * x + pv[3];
    float py0 = pv[4] * x + pv[7];
    float pw0 = pv[12] * x + pv[15];
    for (iy = 0; iy < 2; iy++) {
      float y = ys[iy];
      float pxy0 = px0 + pv[1] * y;
      float pyy0 = py0 + pv[5] * y;
      float pwy0 = pw0 + pv[13] * y;
      for (iz = 0; iz < 2; iz++) {
        float z = zs[iz];
        float cw = pwy0 + pv[14] * z;
        float inv_w, nx, ny;
        if (!(cw > 0.1f) || !sj_isfinitef(cw))
          return 0;
        inv_w = 1.0f / cw;
        nx = (pxy0 + pv[2] * z) * inv_w;
        ny = (pyy0 + pv[6] * z) * inv_w;
        if (!sj_isfinitef(nx) || !sj_isfinitef(ny))
          return 0;
        if (first) {
          minx = maxx = nx;
          miny = maxy = ny;
          first = 0;
        } else {
          if (nx < minx) minx = nx;
          if (nx > maxx) maxx = nx;
          if (ny < miny) miny = ny;
          if (ny > maxy) maxy = ny;
        }
      }
    }
  }
  out_rect->minx = minx;
  out_rect->miny = miny;
  out_rect->maxx = maxx;
  out_rect->maxy = maxy;
  return 1;
}

static inline void sj_bloom_add_world_aabb(SjBloomState *st, const float pv[16],
                                           float x0, float y0, float z0,
                                           float x1, float y1, float z1)
{
  SjBloomRect r;
  if (st->fullscreen)
    return;
  if (st->count >= SJ_BLOOM_MAX_RECTS) {
    st->fullscreen = 1;
    return;
  }
  if (!sj_bloom_project_aabb(pv, x0, y0, z0, x1, y1, z1, &r)) {
    st->fullscreen = 1;
    return;
  }
  st->rects[st->count++] = r;
}

static inline int sj_bloom_rects_overlap(const SjBloomRect *a, const SjBloomRect *b)
{
  return !(a->maxx < b->minx || a->minx > b->maxx ||
           a->maxy < b->miny || a->miny > b->maxy);
}

static inline int sj_bloom_overlaps_any(const SjBloomState *st, const SjBloomRect *r)
{
  int i;
  for (i = 0; i < st->count; i++) {
    if (sj_bloom_rects_overlap(r, &st->rects[i]))
      return 1;
  }
  return 0;
}

/* --- Opt 8: Uniform Value Cache, Hash-Slot Cache & fastanim_bones Trim --- */

#define SJ_UC_VAL_SETS   2048U
#define SJ_UC_VAL_MASK   (SJ_UC_VAL_SETS - 1U)
#define SJ_UC_SLOT_CAP   512U
#define SJ_UC_SLOT_MASK  (SJ_UC_SLOT_CAP - 1U)
#define SJ_FASTANIM_BONES_HASH 0x16b27f9dU

typedef struct SjUniformValEntry {
  const void *shader;
  const void *defs_base;
  uint32_t    gl_prog;
  int32_t     gl_loc;
  uint16_t    type;
  uint16_t    byte_size;
  uint8_t     valid;
  uint8_t     pad[3];
  uint8_t     bytes[64];
} SjUniformValEntry;

typedef struct SjUniformValSet {
  SjUniformValEntry way[2];
  uint8_t           next_evict;
} SjUniformValSet;

typedef struct SjUniformValCache {
  SjUniformValSet sets[SJ_UC_VAL_SETS];
} SjUniformValCache;

typedef struct SjUniformSlotEntry {
  uint32_t hash;
  uint32_t slot_idx;
  uint32_t gen;
} SjUniformSlotEntry;

typedef struct SjUniformSlotCache {
  const void        *last_utable;
  uint32_t           last_num_slots;
  uint32_t           gen;
  SjUniformSlotEntry entries[SJ_UC_SLOT_CAP];
} SjUniformSlotCache;

static inline uint32_t sj_uc_mix32(uint32_t x)
{
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return x;
}

static inline void sj_uc_slot_validate_table(SjUniformSlotCache *sc,
                                             const void *utable,
                                             uint32_t num_slots)
{
  if (sc->last_utable != utable || num_slots < sc->last_num_slots || sc->gen == 0) {
    sc->gen++;
    if (sc->gen == 0) {
      memset(sc->entries, 0, sizeof(sc->entries));
      sc->gen = 1;
    }
    sc->last_utable = utable;
  }
  sc->last_num_slots = num_slots;
}

static inline int sj_uc_slot_lookup(const SjUniformSlotCache *sc,
                                    uint32_t hash, uint32_t num_slots,
                                    uint32_t *out_slot_idx)
{
  uint32_t base = sj_uc_mix32(hash) & SJ_UC_SLOT_MASK;
  uint32_t gen = sc->gen;
  uint32_t p;

  for (p = 0; p < 4; p++) {
    const SjUniformSlotEntry *e = &sc->entries[(base + p) & SJ_UC_SLOT_MASK];
    if (e->gen == gen && e->hash == hash) {
      if (e->slot_idx < num_slots) {
        *out_slot_idx = e->slot_idx;
        return 1;
      }
      return 0;
    }
  }
  return 0;
}

static inline void sj_uc_slot_insert(SjUniformSlotCache *sc,
                                     uint32_t hash, uint32_t slot_idx)
{
  uint32_t base = sj_uc_mix32(hash) & SJ_UC_SLOT_MASK;
  uint32_t gen = sc->gen;
  uint32_t p;
  SjUniformSlotEntry *target = &sc->entries[base];

  for (p = 0; p < 4; p++) {
    SjUniformSlotEntry *e = &sc->entries[(base + p) & SJ_UC_SLOT_MASK];
    if (e->gen != gen || e->hash == hash) {
      target = e;
      break;
    }
  }
  target->hash = hash;
  target->slot_idx = slot_idx;
  target->gen = gen;
}

/* Returns 1 if the cached uniform value matches (skip GL upload),
   or 0 if GL upload is required (updating the cache entry). */
static inline int sj_uc_val_check_and_update(SjUniformValCache *vc,
                                             const void *shader,
                                             const void *defs_base,
                                             uint32_t gl_prog, int32_t gl_loc,
                                             uint16_t type,
                                             const void *data, size_t byte_size,
                                             int force_upload)
{
  uint32_t h;
  SjUniformValSet *set;
  SjUniformValEntry *e;
  int w;

  if (gl_prog == 0 || gl_loc < 0 || byte_size == 0 || byte_size > 64)
    return 0;

  h = (gl_prog * 2654435761U) ^ ((uint32_t)gl_loc * 2246822519U);
  h ^= h >> 16;
  set = &vc->sets[h & SJ_UC_VAL_MASK];

  for (w = 0; w < 2; w++) {
    e = &set->way[w];
    if (e->valid && e->gl_prog == gl_prog && e->gl_loc == gl_loc) {
      if (!force_upload &&
          e->shader == shader &&
          e->defs_base == defs_base &&
          e->type == type &&
          e->byte_size == (uint16_t)byte_size &&
          memcmp(e->bytes, data, byte_size) == 0) {
        return 1;
      }
      e->shader = shader;
      e->defs_base = defs_base;
      e->type = type;
      e->byte_size = (uint16_t)byte_size;
      memcpy(e->bytes, data, byte_size);
      return 0;
    }
  }

  if (!set->way[0].valid) {
    w = 0;
  } else if (!set->way[1].valid) {
    w = 1;
  } else {
    w = (int)(set->next_evict & 1U);
    set->next_evict ^= 1U;
  }
  e = &set->way[w];
  e->shader = shader;
  e->defs_base = defs_base;
  e->gl_prog = gl_prog;
  e->gl_loc = gl_loc;
  e->type = type;
  e->byte_size = (uint16_t)byte_size;
  e->valid = 1;
  memcpy(e->bytes, data, byte_size);
  return 0;
}

static inline int sj_fastanim_bone_vec4_count_from_n(uint32_t n)
{
  if (n == 0)
    return 2;
  if (n >= 32U)
    return 64;
  return (int)(n * 2U);
}

static inline int32_t sj_fastanim_trim_count(int32_t orig_count, int active_vec4s)
{
  if (active_vec4s > 0 && active_vec4s < orig_count)
    return (int32_t)active_vec4s;
  return orig_count;
}

/* --- Opt 9A: Bullet stepSimulation maxSubSteps Cap (mirrors sj_dst_opt_win64_server.c) --- */

static inline int sj_bt_clamp_step_params(int max_sub_steps, float fixed_time_step,
                                          int cap, float *local_time)
{
  if (cap > 0 && max_sub_steps > cap) {
    max_sub_steps = cap;
    if (local_time && fixed_time_step > 0.0f) {
      float max_accum = (float)cap * fixed_time_step;
      if (*local_time > max_accum)
        *local_time = max_accum;
    }
  }
  return max_sub_steps;
}

static inline int sj_bt_resolve_step_params(int is_client, int max_sub_steps,
                                            float fixed_time_step, int cap,
                                            int cap_explicit, float *local_time)
{
  int eff_cap = cap;
  if (eff_cap <= 0)
    return max_sub_steps;
  if (is_client) {
    if (!cap_explicit)
      return max_sub_steps;
  } else {
    if (!cap_explicit && fixed_time_step > 0.0f && fixed_time_step < 0.02f && eff_cap < 2)
      eff_cap = 2;
  }
  return sj_bt_clamp_step_params(max_sub_steps, fixed_time_step, eff_cap, local_time);
}

/* Effective substep cap for dontstarve_steam_x64.exe:
   - By default (explicit_cap == 0), Win64 client does NOT clamp maxSubSteps
     (returns 0 / uncapped stock maxSubSteps = 4), preserving 100% 60 Hz Bullet
     prediction speed for ThePlayer under Lag Compensation (<60 FPS and 60 FPS
     frame jitter).
   - Explicit STARVEJIT_DST_BT_MAX_SUBSTEPS override still applies. */
static inline int sj_bt_effective_substep_cap(int cap, int explicit_cap,
                                              int is_pure_client)
{
  (void)is_pure_client;
  if (!explicit_cap || cap <= 0)
    return 0;
  return cap;
}

/* --- Opt 2: cNetworkReplicaManager 3x64 OrderedList occupancy check ------ */
/* Matches RemoveReplicaFromAllMaps (0x140240810): three 64-slot OrderedList
   arrays at self+0x8a8, +0x12a8 (+0xa00), +0x1ca8 (+0x1400), stride 0x28,
   with uint32_t OrderedList::size at slot+0x08. */
static inline int sj_opt2_rm_has_any_entries(const void *self)
{
  const uint8_t *base;
  uint32_t i;
  if (!self)
    return 0;
  base = (const uint8_t *)self + 0x8a8;
  for (i = 0; i < 64U; i++, base += 0x28) {
    if (*(const uint32_t *)(base + 0x08) != 0U ||
        *(const uint32_t *)(base + 0xa00 + 0x08) != 0U ||
        *(const uint32_t *)(base + 0x1400 + 0x08) != 0U) {
      return 1;
    }
  }
  return 0;
}

