/* =========================================================================
** Opt 1A: Bullet Per-Proxy O(degree) Adjacency Index
** ========================================================================= */

static inline uint32_t sj_srv_uid_hash(int32_t uid)
{
  uint32_t x = (uint32_t)uid;
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return x;
}

SJ_SRV_API void sj_srv_adj_init(SjSrvBtAdj *adj)
{
  memset(adj, 0, sizeof(*adj));
  adj->valid = 1;
}

SJ_SRV_API void sj_srv_adj_free(SjSrvBtAdj *adj)
{
  free(adj->links);
  free(adj->map);
  memset(adj, 0, sizeof(*adj));
}

SJ_SRV_API void sj_srv_adj_clear(SjSrvBtAdj *adj)
{
  if (adj->map && adj->map_cap > 0)
    memset(adj->map, 0, (size_t)adj->map_cap * sizeof(SjSrvUidSlot));
  adj->map_count = 0;
  adj->tracked_size = 0;
  adj->valid = 1;
}

static int sj_srv_adj_ensure_links(SjSrvBtAdj *adj, int32_t min_pair_cap)
{
  int32_t new_cap;
  SjSrvAdjLink *new_links;

  if (min_pair_cap <= adj->links_cap)
    return 1;
  new_cap = adj->links_cap ? adj->links_cap : 256;
  while (new_cap < min_pair_cap) {
    if (new_cap > (INT32_MAX / 4))
      return 0;
    new_cap *= 2;
  }
  new_links = (SjSrvAdjLink *)realloc(adj->links, (size_t)new_cap * 2 * sizeof(SjSrvAdjLink));
  if (!new_links)
    return 0;
  adj->links = new_links;
  adj->links_cap = new_cap;
  return 1;
}

static int sj_srv_adj_grow_map(SjSrvBtAdj *adj, uint32_t min_cap)
{
  uint32_t new_cap = adj->map_cap ? (adj->map_cap * 2) : 256U;
  uint32_t new_mask, i;
  SjSrvUidSlot *new_map;

  while (new_cap < min_cap) {
    if (new_cap > 0x40000000U)
      return 0;
    new_cap *= 2;
  }
  new_map = (SjSrvUidSlot *)calloc(new_cap, sizeof(SjSrvUidSlot));
  if (!new_map)
    return 0;
  new_mask = new_cap - 1;
  if (adj->map) {
    for (i = 0; i < adj->map_cap; i++) {
      if (adj->map[i].used) {
        uint32_t pos = sj_srv_uid_hash(adj->map[i].uid) & new_mask;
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

static SjSrvUidSlot *sj_srv_adj_map_find(const SjSrvBtAdj *adj, int32_t uid, uint32_t *out_pos)
{
  uint32_t mask, pos;

  if (!adj->map || adj->map_cap == 0)
    return NULL;
  mask = adj->map_mask;
  pos = sj_srv_uid_hash(uid) & mask;
  while (adj->map[pos].used) {
    if (adj->map[pos].uid == uid) {
      if (out_pos) *out_pos = pos;
      return &adj->map[pos];
    }
    pos = (pos + 1) & mask;
  }
  return NULL;
}

static SjSrvUidSlot *sj_srv_adj_map_get_or_insert(SjSrvBtAdj *adj, int32_t uid)
{
  uint32_t mask, pos;

  if (!adj->map || (uint64_t)(adj->map_count + 1) * 4ULL >= (uint64_t)adj->map_cap * 3ULL) {
    if (!sj_srv_adj_grow_map(adj, adj->map_cap ? adj->map_cap * 2 : 256U))
      return NULL;
  }
  mask = adj->map_mask;
  pos = sj_srv_uid_hash(uid) & mask;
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

static void sj_srv_adj_map_erase_pos(SjSrvBtAdj *adj, uint32_t pos)
{
  uint32_t mask = adj->map_mask;
  uint32_t hole = pos;
  uint32_t cur = (hole + 1) & mask;

  while (adj->map[cur].used) {
    uint32_t home = sj_srv_uid_hash(adj->map[cur].uid) & mask;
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

SJ_SRV_API int32_t sj_srv_adj_head(const SjSrvBtAdj *adj, int32_t uid)
{
  SjSrvUidSlot *slot = sj_srv_adj_map_find(adj, uid, NULL);
  return slot ? slot->head : -1;
}

static int sj_srv_adj_link_insert(SjSrvBtAdj *adj, int32_t uid, int32_t node)
{
  SjSrvUidSlot *slot = sj_srv_adj_map_get_or_insert(adj, uid);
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

static void sj_srv_adj_link_unlink(SjSrvBtAdj *adj, int32_t uid, int32_t node)
{
  int32_t p = adj->links[node].prev;
  int32_t n = adj->links[node].next;

  if (p != -1) {
    adj->links[p].next = n;
  } else {
    uint32_t pos = 0;
    SjSrvUidSlot *slot = sj_srv_adj_map_find(adj, uid, &pos);
    if (slot) {
      if (n == -1)
        sj_srv_adj_map_erase_pos(adj, pos);
      else
        slot->head = n;
    }
  }
  if (n != -1)
    adj->links[n].prev = p;
  adj->links[node].prev = -1;
  adj->links[node].next = -1;
}

static void sj_srv_adj_link_relocate(SjSrvBtAdj *adj, int32_t uid,
                                     int32_t old_node, int32_t new_node)
{
  int32_t p = adj->links[old_node].prev;
  int32_t n = adj->links[old_node].next;

  adj->links[new_node].prev = p;
  adj->links[new_node].next = n;
  if (p != -1) {
    adj->links[p].next = new_node;
  } else {
    SjSrvUidSlot *slot = sj_srv_adj_map_find(adj, uid, NULL);
    if (slot)
      slot->head = new_node;
  }
  if (n != -1)
    adj->links[n].prev = new_node;
  adj->links[old_node].prev = -1;
  adj->links[old_node].next = -1;
}

SJ_SRV_API int sj_srv_adj_insert_pair(SjSrvBtAdj *adj, int32_t pair_idx,
                                      int32_t uid0, int32_t uid1)
{
  int32_t node0 = (pair_idx << 1) | 0;
  int32_t node1 = (pair_idx << 1) | 1;

  if (!sj_srv_adj_ensure_links(adj, pair_idx + 1))
    return 0;
  if (!sj_srv_adj_link_insert(adj, uid0, node0))
    return 0;
  if (!sj_srv_adj_link_insert(adj, uid1, node1)) {
    sj_srv_adj_link_unlink(adj, uid0, node0);
    return 0;
  }
  adj->tracked_size = pair_idx + 1;
  return 1;
}

SJ_SRV_API void sj_srv_adj_remove_swap(SjSrvBtAdj *adj, int32_t idx, int32_t last,
                                       int32_t rem_u0, int32_t rem_u1,
                                       int32_t last_u0, int32_t last_u1)
{
  sj_srv_adj_link_unlink(adj, rem_u0, (idx << 1) | 0);
  sj_srv_adj_link_unlink(adj, rem_u1, (idx << 1) | 1);
  if (idx != last) {
    sj_srv_adj_link_relocate(adj, last_u0, (last << 1) | 0, (idx << 1) | 0);
    sj_srv_adj_link_relocate(adj, last_u1, (last << 1) | 1, (idx << 1) | 1);
  }
  adj->tracked_size = last;
}

/* Bullet hooks */
static inline int32_t sj_srv_bt_proxy_uid(const void *proxy)
{
  return *(const int32_t *)((const uint8_t *)proxy + 0x18);
}

typedef void        *(*srv_bt_dtor_fn)(void *self, uint32_t flags);
typedef SjSrvBtPair *(*srv_bt_add_fn)(void *self, void *p0, void *p1);
typedef void        *(*srv_bt_rm_fn)(void *self, void *p0, void *p1, void *disp);
typedef void         (*srv_bt_rm_contain_fn)(void *self, void *proxy, void *disp);
typedef void         (*srv_bt_clean_proxy_fn)(void *self, void *proxy, void *disp);
typedef SjSrvBtPair *(*srv_bt_find_pair_fn)(void *self, void *p0, void *p1);
typedef void         (*srv_bt_clean_pair_fn)(void *self, SjSrvBtPair *pair, void *disp);

static srv_bt_dtor_fn        g_srv_orig_bt_dtor = NULL;
static srv_bt_add_fn         g_srv_orig_bt_add = NULL;
static srv_bt_rm_fn          g_srv_orig_bt_rm = NULL;
static srv_bt_rm_contain_fn  g_srv_orig_bt_rm_contain = NULL;
static srv_bt_clean_proxy_fn g_srv_orig_bt_clean_proxy = NULL;
static srv_bt_find_pair_fn   g_srv_bt_find_pair = NULL;
static srv_bt_clean_pair_fn  g_srv_bt_clean_pair = NULL;
static int32_t              *g_srv_bt_overlapping_pairs = NULL;

#define SJ_SRV_BT_MAX_CACHES 16
typedef struct SjSrvBtSidecar {
  void      *cache_ptr;
  SjSrvBtAdj adj;
} SjSrvBtSidecar;

static SjSrvBtSidecar g_srv_bt_caches[SJ_SRV_BT_MAX_CACHES];

static SjSrvBtAdj *sj_srv_bt_get_sidecar(void *cache_ptr, int create)
{
  int i, free_idx = -1;
  for (i = 0; i < SJ_SRV_BT_MAX_CACHES; i++) {
    if (g_srv_bt_caches[i].cache_ptr == cache_ptr)
      return &g_srv_bt_caches[i].adj;
    if (free_idx < 0 && g_srv_bt_caches[i].cache_ptr == NULL)
      free_idx = i;
  }
  if (!create || free_idx < 0)
    return NULL;
  g_srv_bt_caches[free_idx].cache_ptr = cache_ptr;
  sj_srv_adj_init(&g_srv_bt_caches[free_idx].adj);
  return &g_srv_bt_caches[free_idx].adj;
}

static void sj_srv_bt_free_sidecar(void *cache_ptr)
{
  int i;
  for (i = 0; i < SJ_SRV_BT_MAX_CACHES; i++) {
    if (g_srv_bt_caches[i].cache_ptr == cache_ptr) {
      sj_srv_adj_free(&g_srv_bt_caches[i].adj);
      g_srv_bt_caches[i].cache_ptr = NULL;
      return;
    }
  }
}

static int sj_srv_bt_rebuild_sidecar(SjSrvBtAdj *adj, const SjSrvBtHashedCache *cache)
{
  int32_t i;
  sj_srv_adj_clear(adj);
  if (cache->m_capacity > 0 && !sj_srv_adj_ensure_links(adj, cache->m_capacity)) {
    adj->valid = 0;
    return 0;
  }
  for (i = 0; i < cache->m_size; i++) {
    const SjSrvBtPair *p = &cache->m_data[i];
    if (!p->p0 || !p->p1 ||
        !sj_srv_adj_insert_pair(adj, i, sj_srv_bt_proxy_uid(p->p0), sj_srv_bt_proxy_uid(p->p1))) {
      adj->valid = 0;
      return 0;
    }
  }
  adj->tracked_size = cache->m_size;
  adj->valid = 1;
  return 1;
}

static void *sj_srv_bt_dtor_hook(void *self, uint32_t flags)
{
  sj_srv_bt_free_sidecar(self);
  return g_srv_orig_bt_dtor(self, flags);
}

static SjSrvBtPair *sj_srv_bt_add_hook(void *self, void *p0, void *p1)
{
  SjSrvBtHashedCache *cache = (SjSrvBtHashedCache *)self;
  SjSrvBtAdj *adj = sj_srv_bt_get_sidecar(self, 1);
  int32_t old_size;
  SjSrvBtPair *ret;

  if (adj && (!adj->valid || adj->tracked_size != cache->m_size))
    sj_srv_bt_rebuild_sidecar(adj, cache);

  old_size = cache->m_size;
  ret = g_srv_orig_bt_add(self, p0, p1);

  if (adj && adj->valid) {
    if (ret && cache->m_size == old_size + 1) {
      if ((cache->m_capacity > adj->links_cap && !sj_srv_adj_ensure_links(adj, cache->m_capacity)) ||
          !sj_srv_adj_insert_pair(adj, old_size,
                                  sj_srv_bt_proxy_uid(ret->p0), sj_srv_bt_proxy_uid(ret->p1))) {
        adj->valid = 0;
      }
    } else if (cache->m_size != old_size) {
      sj_srv_bt_rebuild_sidecar(adj, cache);
    }
  }
  return ret;
}

static void *sj_srv_bt_rm_hook(void *self, void *p0, void *p1, void *disp)
{
  SjSrvBtHashedCache *cache = (SjSrvBtHashedCache *)self;
  SjSrvBtAdj *adj = sj_srv_bt_get_sidecar(self, 0);
  SjSrvBtPair *found;
  int32_t size, idx, last;
  int32_t rem_u0, rem_u1, last_u0, last_u1;
  void *ret;

  if (!adj || !adj->valid)
    return g_srv_orig_bt_rm(self, p0, p1, disp);
  if (adj->tracked_size != cache->m_size) {
    if (!sj_srv_bt_rebuild_sidecar(adj, cache))
      return g_srv_orig_bt_rm(self, p0, p1, disp);
  }

  found = g_srv_bt_find_pair(self, p0, p1);
  if (!found)
    return g_srv_orig_bt_rm(self, p0, p1, disp);

  size = cache->m_size;
  idx = (int32_t)(found - cache->m_data);
  last = size - 1;
  if (idx < 0 || idx >= size) {
    adj->valid = 0;
    return g_srv_orig_bt_rm(self, p0, p1, disp);
  }

  rem_u0  = sj_srv_bt_proxy_uid(cache->m_data[idx].p0);
  rem_u1  = sj_srv_bt_proxy_uid(cache->m_data[idx].p1);
  last_u0 = sj_srv_bt_proxy_uid(cache->m_data[last].p0);
  last_u1 = sj_srv_bt_proxy_uid(cache->m_data[last].p1);

  ret = g_srv_orig_bt_rm(self, p0, p1, disp);

  if (cache->m_size == last) {
    sj_srv_adj_remove_swap(adj, idx, last, rem_u0, rem_u1, last_u0, last_u1);
  } else if (cache->m_size != size) {
    sj_srv_bt_rebuild_sidecar(adj, cache);
  }
  return ret;
}

static void sj_srv_bt_clean_proxy_hook(void *self, void *proxy, void *disp)
{
  SjSrvBtHashedCache *cache = (SjSrvBtHashedCache *)self;
  SjSrvBtAdj *adj;
  int32_t uid, node;

  if (!proxy || cache->m_size <= 0)
    return;
  adj = sj_srv_bt_get_sidecar(self, 0);
  if (!adj || !adj->valid) {
    g_srv_orig_bt_clean_proxy(self, proxy, disp);
    return;
  }
  if (adj->tracked_size != cache->m_size) {
    if (!sj_srv_bt_rebuild_sidecar(adj, cache)) {
      g_srv_orig_bt_clean_proxy(self, proxy, disp);
      return;
    }
  }

  uid = sj_srv_bt_proxy_uid(proxy);
  node = sj_srv_adj_head(adj, uid);
  while (node != -1) {
    int32_t next = adj->links[node].next;
    int32_t idx = node >> 1;
    if (idx < 0 || idx >= cache->m_size) {
      adj->valid = 0;
      g_srv_orig_bt_clean_proxy(self, proxy, disp);
      return;
    }
    SjSrvBtPair *pair = &cache->m_data[idx];
    if (pair->p0 == proxy || pair->p1 == proxy)
      g_srv_bt_clean_pair(self, pair, disp);
    node = next;
  }
}

static void sj_srv_bt_rm_contain_hook(void *self, void *proxy, void *disp)
{
  SjSrvBtHashedCache *cache = (SjSrvBtHashedCache *)self;
  SjSrvBtAdj *adj;
  int32_t uid;

  if (!proxy || cache->m_size <= 0)
    return;
  adj = sj_srv_bt_get_sidecar(self, 0);
  if (!adj || !adj->valid) {
    g_srv_orig_bt_rm_contain(self, proxy, disp);
    return;
  }
  if (adj->tracked_size != cache->m_size) {
    if (!sj_srv_bt_rebuild_sidecar(adj, cache)) {
      g_srv_orig_bt_rm_contain(self, proxy, disp);
      return;
    }
  }

  uid = sj_srv_bt_proxy_uid(proxy);
  for (;;) {
    int32_t node = sj_srv_adj_head(adj, uid);
    int32_t idx, before;
    SjSrvBtPair *p;

    if (node == -1)
      break;
    idx = node >> 1;
    if (idx < 0 || idx >= cache->m_size) {
      adj->valid = 0;
      g_srv_orig_bt_rm_contain(self, proxy, disp);
      return;
    }
    p = &cache->m_data[idx];
    before = cache->m_size;
    sj_srv_bt_rm_hook(self, p->p0, p->p1, disp);
    if (cache->m_size < before) {
      (*g_srv_bt_overlapping_pairs)--;
    } else {
      adj->valid = 0;
      g_srv_orig_bt_rm_contain(self, proxy, disp);
      return;
    }
  }
}

/* =========================================================================
** Opt 1D: Bullet btDiscreteDynamicsWorld::stepSimulation Substep Cap
** ========================================================================= */

SJ_SRV_API int sj_srv_bt_clamp_step_params(int max_substeps, float fixed_dt,
                                           int cap_substeps, float *local_time)
{
  if (cap_substeps > 0 && max_substeps > cap_substeps) {
    max_substeps = cap_substeps;
    if (local_time && fixed_dt > 0.0f) {
      float max_accum = (float)cap_substeps * fixed_dt;
      if (*local_time > max_accum)
        *local_time = max_accum;
    }
  }
  return max_substeps;
}

SJ_SRV_API int sj_srv_bt_resolve_step_params(int is_client, int max_substeps,
                                             float fixed_dt, int cap_substeps,
                                             int cap_explicit,
                                             float *local_time)
{
  int eff_cap = cap_substeps;
  if (eff_cap <= 0)
    return max_substeps;
  if (is_client) {
    /* On Win64 Client, do NOT clamp maxSubSteps by default: pure clients run
       60 Hz Bullet prediction for ThePlayer under Lag Compensation, and
       clamping deletes physics substeps at <60 FPS or under 60 FPS frame
       jitter (causing authoritative movement slowdown via PredictWalking).
       Only clamp if the user explicitly set STARVEJIT_DST_BT_MAX_SUBSTEPS. */
    if (!cap_explicit)
      return max_substeps;
  } else {
    /* On Win64 Dedicated Server, 60 Hz Bullet worlds (fixedTimeStep < 0.02 s,
       the default when netbook_mode == false) must floor eff_cap >= 2 unless
       explicitly overridden so 2x speed (SetTimeScale(2) -> dt=1/30 s) and
       <60 FPS ticks never drop substeps, with 0 extra work at 1x 60 Hz. */
    if (!cap_explicit && fixed_dt > 0.0f && fixed_dt < 0.02f && eff_cap < 2)
      eff_cap = 2;
  }
  return sj_srv_bt_clamp_step_params(max_substeps, fixed_dt, eff_cap, local_time);
}

typedef int (*srv_bt_step_sim_fn)(void *world, float timeStep,
                                  int maxSubSteps, float fixedTimeStep);
static srv_bt_step_sim_fn g_srv_orig_bt_step_sim = NULL;
static int                g_srv_bt_max_substeps = 1;

static int sj_srv_bt_step_sim_hook(void *world, float timeStep,
                                   int maxSubSteps, float fixedTimeStep)
{
  if (world && g_srv_bt_max_substeps > 0) {
    float *local_time = (float *)((uint8_t *)world + 0x170);
    maxSubSteps = sj_srv_bt_resolve_step_params(g_srv_rvas->is_client,
                                                maxSubSteps, fixedTimeStep,
                                                g_srv_bt_max_substeps,
                                                g_srv_bt_max_substeps_explicit,
                                                local_time);
  }
  return g_srv_orig_bt_step_sim(world, timeStep, maxSubSteps, fixedTimeStep);
}

/* =========================================================================
** Opt 1E: Bullet 16B-Aligned Multi-Class Slab Allocator (.data ptr swap)
**
** Reserves a single 16 MB contiguous virtual address range (4 classes x 4 MB:
** 64B, 128B, 256B, 512B), committing lazily in 64 KB chunks.
** Because all slab addresses lie strictly inside [arena, arena + 16MB),
** sj_srv_bt_slab_free() identifies foreign pointers in 2 instructions without
** ever dereferencing a header before the pointer!
** ========================================================================= */

#define SJ_BT_SLAB_NCLASSES    4U
#define SJ_BT_SLAB_CLASS_SHIFT 22U                         /* 4 MB per class */
#define SJ_BT_SLAB_CLASS_BYTES (1UL << SJ_BT_SLAB_CLASS_SHIFT)
#define SJ_BT_SLAB_ARENA_BYTES (SJ_BT_SLAB_NCLASSES * SJ_BT_SLAB_CLASS_BYTES)
#define SJ_BT_SLAB_COMMIT_STEP (64U * 1024U)               /* 64 KB commit */

static const size_t g_bt_slab_slot_sz[SJ_BT_SLAB_NCLASSES] = {
  64U, 128U, 256U, 512U
};

typedef void *(*srv_bt_aligned_alloc_fn)(size_t size, int alignment);
typedef void  (*srv_bt_aligned_free_fn)(void *ptr);

static srv_bt_aligned_alloc_fn g_srv_orig_bt_aligned_alloc = NULL;
static srv_bt_aligned_free_fn  g_srv_orig_bt_aligned_free = NULL;

static uint8_t  *g_bt_slab_arena = NULL;
static SRWLOCK   g_bt_slab_lock = SRWLOCK_INIT;
static void     *g_bt_slab_free_head[SJ_BT_SLAB_NCLASSES];
static size_t    g_bt_slab_committed[SJ_BT_SLAB_NCLASSES];
static size_t    g_bt_slab_bump[SJ_BT_SLAB_NCLASSES];

SJ_SRV_API int sj_srv_bt_slab_class(size_t size, int alignment)
{
  /* Only handle alignments <= 64 (power of two; all slots are >= 64B aligned). */
  if (size == 0 || size > 512U)
    return -1;
  if (alignment <= 0 || alignment > 64 || (alignment & (alignment - 1)) != 0)
    return -1;
  if (size <= 64U)  return 0;
  if (size <= 128U) return 1;
  if (size <= 256U) return 2;
  return 3;
}

static int sj_srv_bt_slab_ensure_arena(void)
{
  if (g_bt_slab_arena)
    return 1;
  g_bt_slab_arena = (uint8_t *)VirtualAlloc(NULL, SJ_BT_SLAB_ARENA_BYTES,
                                            MEM_RESERVE, PAGE_NOACCESS);
  return g_bt_slab_arena != NULL;
}

SJ_SRV_API void *sj_srv_bt_slab_alloc(size_t size, int alignment)
{
  int cls = sj_srv_bt_slab_class(size, alignment);
  void *ret = NULL;

  if (cls >= 0) {
    AcquireSRWLockExclusive(&g_bt_slab_lock);
    if (!g_bt_slab_arena)
      sj_srv_bt_slab_ensure_arena();
    if (g_bt_slab_arena) {
      if (g_bt_slab_free_head[cls]) {
        ret = g_bt_slab_free_head[cls];
        g_bt_slab_free_head[cls] = *(void **)ret;
      } else {
        size_t slot_sz = g_bt_slab_slot_sz[cls];
        size_t next_bump = g_bt_slab_bump[cls] + slot_sz;
        if (next_bump <= SJ_BT_SLAB_CLASS_BYTES) {
          uint8_t *cls_base = g_bt_slab_arena + ((size_t)cls << SJ_BT_SLAB_CLASS_SHIFT);
          if (next_bump > g_bt_slab_committed[cls]) {
            size_t new_comm = g_bt_slab_committed[cls] + SJ_BT_SLAB_COMMIT_STEP;
            if (new_comm > SJ_BT_SLAB_CLASS_BYTES)
              new_comm = SJ_BT_SLAB_CLASS_BYTES;
            if (VirtualAlloc(cls_base + g_bt_slab_committed[cls],
                             new_comm - g_bt_slab_committed[cls],
                             MEM_COMMIT, PAGE_READWRITE)) {
              g_bt_slab_committed[cls] = new_comm;
            }
          }
          if (next_bump <= g_bt_slab_committed[cls]) {
            ret = cls_base + g_bt_slab_bump[cls];
            g_bt_slab_bump[cls] = next_bump;
          }
        }
      }
    }
    ReleaseSRWLockExclusive(&g_bt_slab_lock);
    if (ret)
      return ret;
  }

  if (g_srv_orig_bt_aligned_alloc)
    return g_srv_orig_bt_aligned_alloc(size, alignment);
  return _aligned_malloc(size, (size_t)(alignment > 0 ? alignment : 16));
}

SJ_SRV_API void sj_srv_bt_slab_free(void *ptr)
{
  if (!ptr)
    return;
  if (g_bt_slab_arena) {
    uintptr_t off = (uintptr_t)ptr - (uintptr_t)g_bt_slab_arena;
    if (off < SJ_BT_SLAB_ARENA_BYTES) {
      uint32_t cls = (uint32_t)(off >> SJ_BT_SLAB_CLASS_SHIFT);
      AcquireSRWLockExclusive(&g_bt_slab_lock);
      *(void **)ptr = g_bt_slab_free_head[cls];
      g_bt_slab_free_head[cls] = ptr;
      ReleaseSRWLockExclusive(&g_bt_slab_lock);
      return;
    }
  }
  if (g_srv_orig_bt_aligned_free)
    g_srv_orig_bt_aligned_free(ptr);
  else
    _aligned_free(ptr);
}

static int sj_srv_install_opt1_bullet(int want_slab, int *out_adj, int *out_defer,
                                      int *out_phys, int *out_sub, int *out_slab)
{
  /* Byte 7 is the first byte of a RIP-rel disp32 (differs between server & client). */
  static const uint8_t sig_find_pair[7] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0xff, 0x05
  };
  static const uint8_t sig_clean_pair[8] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83
  };
  static const uint8_t sig_defer[7] = {
    0xc6, 0x83, 0x1d, 0x01, 0x00, 0x00, 0x00
  };
  static const uint8_t sig_phys_deser[16] = {
    0x66, 0x39, 0x83, 0xac, 0x00, 0x00, 0x00, 0x74,
    0x0b, 0x66, 0x89, 0x83, 0xb0, 0x00, 0x00, 0x00
  };
  static const uint8_t sig_step_sim[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74,
    0x24, 0x18, 0x57, 0x48, 0x83, 0xec, 0x30, 0x33
  };
  static const uint8_t byte_01[1] = {0x01};
  static const uint8_t byte_b0[1] = {0xb0};

  int adj_ok = 0, defer_ok = 0, phys_ok = 0, sub_ok = 0, slab_ok = 0;

  /* Layer A: btHashedOverlappingPairCache O(degree) adjacency index */
  if (sj_srv_verify_vtable_slot(g_srv_rvas->bullet.cache_vtable, 0, g_srv_rvas->bullet.cache_dtor, "btCache::dtor") &&
      sj_srv_verify_vtable_slot(g_srv_rvas->bullet.cache_vtable, 1, g_srv_rvas->bullet.cache_add, "btCache::addPair") &&
      sj_srv_verify_vtable_slot(g_srv_rvas->bullet.cache_vtable, 2, g_srv_rvas->bullet.cache_remove, "btCache::removePair") &&
      sj_srv_verify_vtable_slot(g_srv_rvas->bullet.cache_vtable, 3, g_srv_rvas->bullet.cache_rm_contain, "btCache::rmContaining") &&
      sj_srv_verify_vtable_slot(g_srv_rvas->bullet.cache_vtable, 7, g_srv_rvas->bullet.cache_clean_pair, "btCache::cleanPairVt") &&
      sj_srv_verify_vtable_slot(g_srv_rvas->bullet.cache_vtable, 9, g_srv_rvas->bullet.cache_clean_proxy, "btCache::cleanProxy") &&
      sj_srv_verify_vtable_slot(g_srv_rvas->bullet.cache_vtable, 12, g_srv_rvas->bullet.cache_find_pair, "btCache::findPairVt") &&
      sj_srv_verify_bytes(g_srv_rvas->bullet.cache_find_pair, sig_find_pair, sizeof(sig_find_pair), "btCache::findPair") &&
      sj_srv_verify_bytes(g_srv_rvas->bullet.cache_clean_pair, sig_clean_pair, sizeof(sig_clean_pair), "btCache::cleanPair")) {
    uintptr_t o0 = 0, o1 = 0, o2 = 0, o3 = 0, o9 = 0;
    g_srv_bt_find_pair         = (srv_bt_find_pair_fn)(g_srv_base + g_srv_rvas->bullet.cache_find_pair);
    g_srv_bt_clean_pair        = (srv_bt_clean_pair_fn)(g_srv_base + g_srv_rvas->bullet.cache_clean_pair);
    g_srv_bt_overlapping_pairs = (int32_t *)(g_srv_base + g_srv_rvas->bullet.g_overlapping);

    g_srv_orig_bt_dtor        = (srv_bt_dtor_fn)(g_srv_base + g_srv_rvas->bullet.cache_dtor);
    g_srv_orig_bt_add         = (srv_bt_add_fn)(g_srv_base + g_srv_rvas->bullet.cache_add);
    g_srv_orig_bt_rm          = (srv_bt_rm_fn)(g_srv_base + g_srv_rvas->bullet.cache_remove);
    g_srv_orig_bt_rm_contain  = (srv_bt_rm_contain_fn)(g_srv_base + g_srv_rvas->bullet.cache_rm_contain);
    g_srv_orig_bt_clean_proxy = (srv_bt_clean_proxy_fn)(g_srv_base + g_srv_rvas->bullet.cache_clean_proxy);

    if (sj_srv_patch_vtable_slot(g_srv_rvas->bullet.cache_vtable, 0, g_srv_rvas->bullet.cache_dtor, (uintptr_t)sj_srv_bt_dtor_hook, &o0, "btCache[0]") &&
        sj_srv_patch_vtable_slot(g_srv_rvas->bullet.cache_vtable, 1, g_srv_rvas->bullet.cache_add, (uintptr_t)sj_srv_bt_add_hook, &o1, "btCache[1]") &&
        sj_srv_patch_vtable_slot(g_srv_rvas->bullet.cache_vtable, 2, g_srv_rvas->bullet.cache_remove, (uintptr_t)sj_srv_bt_rm_hook, &o2, "btCache[2]") &&
        sj_srv_patch_vtable_slot(g_srv_rvas->bullet.cache_vtable, 3, g_srv_rvas->bullet.cache_rm_contain, (uintptr_t)sj_srv_bt_rm_contain_hook, &o3, "btCache[3]") &&
        sj_srv_patch_vtable_slot(g_srv_rvas->bullet.cache_vtable, 9, g_srv_rvas->bullet.cache_clean_proxy, (uintptr_t)sj_srv_bt_clean_proxy_hook, &o9, "btCache[9]")) {
      adj_ok = 1;
    } else {
      uintptr_t *vt = (uintptr_t *)(g_srv_base + g_srv_rvas->bullet.cache_vtable);
      DWORD old_prot = 0;
      if (VirtualProtect(vt, 10 * sizeof(uintptr_t), PAGE_READWRITE, &old_prot)) {
        if (o0) vt[0] = o0;
        if (o1) vt[1] = o1;
        if (o2) vt[2] = o2;
        if (o3) vt[3] = o3;
        if (o9) vt[9] = o9;
        VirtualProtect(vt, 10 * sizeof(uintptr_t), old_prot, &old_prot);
      }
    }
  }

  /* Layer B: Enable btDbvtBroadphase::m_deferedcollide = 1 */
  if (sj_srv_verify_bytes(g_srv_rvas->bullet.dbvt_ctor_defer, sig_defer, sizeof(sig_defer), "btDbvt::ctor_defer") &&
      sj_srv_verify_bytes(g_srv_rvas->bullet.dbvt_reset_defer, sig_defer, sizeof(sig_defer), "btDbvt::reset_defer")) {
    int b1 = sj_srv_patch_bytes(g_srv_rvas->bullet.dbvt_ctor_defer, sig_defer, sizeof(sig_defer), 6, byte_01, 1, "btDbvt::ctor_defer");
    int b2 = sj_srv_patch_bytes(g_srv_rvas->bullet.dbvt_reset_defer, sig_defer, sizeof(sig_defer), 6, byte_01, 1, "btDbvt::reset_defer");
    defer_ok = (b1 && b2);
  }

  /* Layer C: Fix Klei PhysicsComponent::Deserialize 0xac -> 0xb0 typo */
  phys_ok = sj_srv_patch_bytes(g_srv_rvas->bullet.phys_deser_typo, sig_phys_deser, sizeof(sig_phys_deser),
                               3, byte_b0, 1, "PhysicsComponent::Deserialize");

  /* Layer D: btDiscreteDynamicsWorld::stepSimulation substep cap */
  if (g_srv_bt_max_substeps > 0 &&
      sj_srv_verify_bytes(g_srv_rvas->bullet.step_sim, sig_step_sim, sizeof(sig_step_sim), "btDDW::stepSimulation")) {
    uintptr_t o_step = 0;
    if (sj_srv_patch_vtable_slot(g_srv_rvas->bullet.ddw_vtable, 0, g_srv_rvas->bullet.step_sim,
                                 (uintptr_t)sj_srv_bt_step_sim_hook, &o_step,
                                 "btDDW::stepSimulation")) {
      g_srv_orig_bt_step_sim = (srv_bt_step_sim_fn)o_step;
      sub_ok = 1;
    }
  }

  /* Layer E: Bullet 16B-aligned multi-class slab via .data pointer swap */
  if (want_slab) {
    uintptr_t *p_alloc = (uintptr_t *)(g_srv_base + g_srv_rvas->bullet.aligned_alloc_ptr);
    uintptr_t *p_free  = (uintptr_t *)(g_srv_base + g_srv_rvas->bullet.aligned_free_ptr);
    uintptr_t exp_alloc = g_srv_base + g_srv_rvas->bullet.aligned_alloc_def;
    uintptr_t exp_free  = g_srv_base + g_srv_rvas->bullet.aligned_free_def;
    if (*p_alloc == exp_alloc && *p_free == exp_free && sj_srv_bt_slab_ensure_arena()) {
      g_srv_orig_bt_aligned_alloc = (srv_bt_aligned_alloc_fn)exp_alloc;
      g_srv_orig_bt_aligned_free  = (srv_bt_aligned_free_fn)exp_free;
      *p_alloc = (uintptr_t)sj_srv_bt_slab_alloc;
      *p_free  = (uintptr_t)sj_srv_bt_slab_free;
      slab_ok = 1;
    }
  }

  *out_adj   = adj_ok;
  *out_defer = defer_ok;
  *out_phys  = phys_ok;
  *out_sub   = sub_ok;
  *out_slab  = slab_ok;
  return (adj_ok || defer_ok || phys_ok || sub_ok || slab_ok);
}

/* =========================================================================
** Opt 2: Per-Frame JIT Compile Budget Reset & Opt 28 (Opt 74E-3) Idle-Frame
**        Pre-Fault Reserve Refill at cSimulation::UpdateGC
** ========================================================================= */

static uint64_t g_srv_fe_cell_epoch = 1ULL;
static uint64_t g_srv_fe_added_bloom = 0ULL;
static uint32_t g_srv_fe_pos_epoch[256];
static float    g_srv_fe_last_cell_sz = 0.0f;
static int      g_srv_fe_inval_hooks_ok = 0;

SJ_SRV_API int sj_srv_addcomp_precheck_v2(int ents_tab_ok, int ents_has_mt,
                                          int inst_tab_ok, int can_norehash,
                                          int allow_nothrow_rehash, int mt_ref_ok,
                                          int mgr_cache_ok, int *out_need_rehash)
{
  if (out_need_rehash) *out_need_rehash = 0;
  if (!ents_tab_ok || ents_has_mt || !inst_tab_ok || !mt_ref_ok || !mgr_cache_ok)
    return 0;
  if (can_norehash)
    return 1;
  if (allow_nothrow_rehash) {
    if (out_need_rehash) *out_need_rehash = 1;
    return 1;
  }
  return 0;
}

SJ_SRV_API int sj_srv_idle_prefault_should_run(int enabled,
                                               uint64_t frame_elapsed_ns,
                                               uint32_t frames_since_refill,
                                               int init_done,
                                               uint64_t max_frame_ns,
                                               uint32_t cadence_frames)
{
  if (!enabled)
    return 0;
  if (frame_elapsed_ns >= max_frame_ns)
    return 0;
  if (!init_done)
    return 1;
  return (frames_since_refill >= cadence_frames) ? 1 : 0;
}

typedef void (*srv_sim_update_gc_fn)(void *sim);
static srv_sim_update_gc_fn g_srv_orig_update_gc = NULL;
#if defined(STARVEJIT_HAS_JIT_FRAME_BUDGET) && defined(STARVEJIT_HAS_R32_BRIDGE_HELPERS)
static int      g_srv_idle_prefault_on = 1;
static int      g_srv_idle_prefault_init = 0;
static uint32_t g_srv_idle_prefault_frames = 0u;
static uint64_t g_srv_idle_last_qpc = 0ULL;
static uint64_t g_srv_idle_qpc_freq = 0ULL;
#endif

static void sj_srv_sim_update_gc_hook(void *sim)
{
  if (sim) {
    lua_State *L = *(lua_State *const *)((const uint8_t *)sim + 0xb0);
    if (g_srv_rvas->is_client && !sj_srv_is_pure_client())
      g_srv_opt2_host_dirty = 1;
    if (g_srv_sim_gc_client_cb)
      g_srv_sim_gc_client_cb(sim, L);
    if (L && g_srv_jit_reset_enabled) {
#ifdef STARVEJIT_HAS_JIT_FRAME_BUDGET
      starvejit_jit_frame_reset(L);
#ifdef STARVEJIT_HAS_R32_BRIDGE_HELPERS
      if (g_srv_idle_prefault_on) {
        LARGE_INTEGER now, freq;
        uint64_t elapsed_ns = 0ULL;
        QueryPerformanceCounter(&now);
        if (g_srv_idle_qpc_freq == 0ULL) {
          QueryPerformanceFrequency(&freq);
          g_srv_idle_qpc_freq = (freq.QuadPart > 0) ? (uint64_t)freq.QuadPart : 1ULL;
        }
        if (g_srv_idle_last_qpc != 0ULL && (uint64_t)now.QuadPart > g_srv_idle_last_qpc) {
          uint64_t delta = (uint64_t)now.QuadPart - g_srv_idle_last_qpc;
          elapsed_ns = (delta * 1000000000ULL) / g_srv_idle_qpc_freq;
        }
        g_srv_idle_last_qpc = (uint64_t)now.QuadPart;
        g_srv_idle_prefault_frames++;
        if (sj_srv_idle_prefault_should_run(1, elapsed_ns, g_srv_idle_prefault_frames,
                                            g_srv_idle_prefault_init,
                                            10000000ULL /* 10 ms */, 60u)) {
          (void)starvejit_prefault_reserve(L, 4u * 1024u * 1024u);
          g_srv_idle_prefault_init = 1;
          g_srv_idle_prefault_frames = 0u;
        }
      }
#endif
#endif
    }
  }
  g_srv_orig_update_gc(sim);
}

static int sj_srv_install_opt2_jit_reset(void)
{
  static const uint8_t sig_upd_gc[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x83,
    0xec, 0x20, 0x45, 0x33, 0xc0, 0x48, 0x8b, 0xf9
  };
  uintptr_t orig = 0;

  if (!sj_srv_install_detour(g_srv_rvas->core.sim_update_gc, sig_upd_gc, sizeof(sig_upd_gc), 10,
                             (uintptr_t)sj_srv_sim_update_gc_hook, &orig,
                             "cSimulation::UpdateGC"))
    return 0;
  g_srv_orig_update_gc = (srv_sim_update_gc_fn)orig;
  return 1;
}

/* =========================================================================
** Opt 3: SSE2 Matrix4x4::Multiply & Matrix4x4::Transpose
** ========================================================================= */

SJ_SRV_API float *sj_srv_mat4_mul(float *out, const float *a, const float *b)
{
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

SJ_SRV_API float *sj_srv_mat4_transpose(float *out, const float *in)
{
  __m128 r0 = _mm_loadu_ps(in + 0);
  __m128 r1 = _mm_loadu_ps(in + 4);
  __m128 r2 = _mm_loadu_ps(in + 8);
  __m128 r3 = _mm_loadu_ps(in + 12);

  _MM_TRANSPOSE4_PS(r0, r1, r2, r3);

  _mm_storeu_ps(out + 0, r0);
  _mm_storeu_ps(out + 4, r1);
  _mm_storeu_ps(out + 8, r2);
  _mm_storeu_ps(out + 12, r3);
  return out;
}

static int sj_srv_install_opt3_mat4(int *out_mul, int *out_tr)
{
  static const uint8_t sig_mul[16] = {
    0x4c, 0x8b, 0xdc, 0x48, 0x81, 0xec, 0xb8, 0x00,
    0x00, 0x00, 0xf3, 0x0f, 0x10, 0x5a, 0x34, 0xf3
  };
  static const uint8_t sig_tr[16] = {
    0x4c, 0x8b, 0xdc, 0x48, 0x81, 0xec, 0x98, 0x00,
    0x00, 0x00, 0x8b, 0x02, 0xf3, 0x0f, 0x10, 0x6a
  };
  uintptr_t orig_mul = 0, orig_tr = 0;

  *out_mul = sj_srv_install_detour(g_srv_rvas->core.mat4_mul, sig_mul, sizeof(sig_mul), 10,
                                   (uintptr_t)sj_srv_mat4_mul, &orig_mul,
                                   "Matrix4x4::Multiply");
  *out_tr  = sj_srv_install_detour(g_srv_rvas->core.mat4_transpose, sig_tr, sizeof(sig_tr), 10,
                                   (uintptr_t)sj_srv_mat4_transpose, &orig_tr,
                                   "Matrix4x4::Transpose");
  return (*out_mul || *out_tr);
}

/* =========================================================================
** Opt 4: Branchless Inline ASCII Klei StringHash (0x362540)
** ========================================================================= */

SJ_SRV_API uint32_t sj_srv_string_hash(const char *s)
{
  uint32_t h = 0;
  if (!s)
    return 0;
  for (;;) {
    int8_t sc = (int8_t)(*s++);
    if (sc == 0)
      break;
    int32_t c = (int32_t)sc;
    if ((uint32_t)(c - 'A') <= (uint32_t)('Z' - 'A'))
      c += 32;
    h = h * 0x1003fU + (uint32_t)c;
  }
  return h;
}

SJ_SRV_API uint32_t sj_srv_string_hash_len(const char *s, size_t len)
{
  uint32_t h = 0;
  size_t i;
  if (!s)
    return 0;
  for (i = 0; i < len; i++) {
    int8_t sc = (int8_t)s[i];
    if (sc == 0)
      break;
    int32_t c = (int32_t)sc;
    if ((uint32_t)(c - 'A') <= (uint32_t)('Z' - 'A'))
      c += 32;
    h = h * 0x1003fU + (uint32_t)c;
  }
  return h;
}

/* =========================================================================
** Opt 32 (Wave 12): GCstr-Aware 1024-Slot Flat Klei StringHash Cache
**   Keyed by LuaJIT GCstr::hash & 1023u, verified via exact len + memcmp
**   against an inline 48B copy (100% GC-ABA safe with zero GC hooks!).
** ========================================================================= */
#define SJ_SRV_GCSTR_HCACHE_SLOTS 1024u
#define SJ_SRV_GCSTR_HCACHE_MASK  (SJ_SRV_GCSTR_HCACHE_SLOTS - 1u)
#define SJ_SRV_GCSTR_HCACHE_MAXL  48u

typedef struct SjSrvGcStrHashSlot {
  uint32_t lj_hash;
  uint32_t len;
  uint32_t klei_hash;
  uint8_t  valid;
  uint8_t  pad[3];
  char     bytes[SJ_SRV_GCSTR_HCACHE_MAXL];
} SjSrvGcStrHashSlot;

static SjSrvGcStrHashSlot g_srv_gcstr_hcache[SJ_SRV_GCSTR_HCACHE_SLOTS];

SJ_SRV_API void sj_srv_gcstr_hcache_reset(void)
{
  memset(g_srv_gcstr_hcache, 0, sizeof(g_srv_gcstr_hcache));
}

SJ_SRV_API uint32_t sj_srv_gcstr_klei_hash_raw(uint32_t lj_hash, const char *s,
                                               uint32_t len, int *out_hit)
{
  if (out_hit) *out_hit = 0;
  if (!s) return 0u;
  if (__builtin_expect(len <= SJ_SRV_GCSTR_HCACHE_MAXL, 1)) {
    SjSrvGcStrHashSlot *sl = &g_srv_gcstr_hcache[lj_hash & SJ_SRV_GCSTR_HCACHE_MASK];
    if (__builtin_expect(sl->valid != 0u && sl->lj_hash == lj_hash &&
                         sl->len == len &&
                         (len == 0u || memcmp(sl->bytes, s, len) == 0), 1)) {
      if (out_hit) *out_hit = 1;
      return sl->klei_hash;
    }
    {
      uint32_t kh = sj_srv_string_hash_len(s, len);
      sl->lj_hash = lj_hash;
      sl->len = len;
      sl->klei_hash = kh;
      if (len > 0u) memcpy(sl->bytes, s, len);
      sl->valid = 1u;
      return kh;
    }
  }
  return sj_srv_string_hash_len(s, len);
}

static inline uint32_t sj_srv_gcstr_klei_hash(const GCstr *gs)
{
  if (!gs) return 0u;
  return sj_srv_gcstr_klei_hash_raw(gs->hash, strdata(gs), gs->len, NULL);
}

/* For StarveJIT Direct-Bridge SJ_DARG_STR_PTR / SJ_DARG_OPT_STR_PTR leaves:
** s is GUARANTEED to be strdata(GCstr *), so (const GCstr *)s - 1 is valid! */
static inline uint32_t sj_srv_strptr_klei_hash(const char *s)
{
  if (!s) return 0u;
  return sj_srv_gcstr_klei_hash(((const GCstr *)s) - 1);
}

static int sj_srv_install_opt4_strhash(void)
{
  static const uint8_t sig_hash[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83,
    0xec, 0x20, 0x0f, 0xbe, 0x01, 0x33, 0xdb, 0x48
  };
  uintptr_t orig = 0;
  return sj_srv_install_detour(g_srv_rvas->core.string_hash, sig_hash, sizeof(sig_hash), 10,
                               (uintptr_t)sj_srv_string_hash, &orig,
                               "Klei::StringHash");
}

