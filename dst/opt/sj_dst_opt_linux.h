/*
** StarveJIT Linux x86-64 DST Dedicated Server C++ Engine Optimizations
** (Build 765779 — PIE ELF64)
**
** Isolated engine-level optimizations installed only after GNU Build-ID
** verification succeeds in sj_dst_inject.c. Every hook verifies exact
** expected prologue bytes or vtable slot contents before patching.
**
** Zero network protocol changes. Zero official DST Lua script modifications.
*/

#ifndef SJ_DST_OPT_LINUX_H
#define SJ_DST_OPT_LINUX_H

#include <stddef.h>
#include <stdint.h>

/* Install enabled Linux dedicated-server C++ engine optimizations for
   DST build 765779 at the verified PIE load address pie_base. */
void sj_dst_opt_linux_init(uintptr_t pie_base);
const char *sj_dst_opt_linux_summary(uintptr_t *trampoline, size_t *used);

/* Register verified direct-to-native C++ JIT intrinsics on a newly created
   Lua state (no-op if STARVEJIT_DST_DIRECT_BRIDGE=0 or build unverified).
   Returns the number of registered intrinsics. */
struct lua_State;
int sj_dst_opt_linux_register_direct(struct lua_State *L);

/* Must be invoked before lua_close(L) to purge all Lua-state / global_State /
   registry-ref / raw GC object caches (prevents pointer-reuse ABA bugs when
   a subsequent lua_newstate() returns the exact same L address). */
void sj_dst_opt_on_lua_close(struct lua_State *L);

typedef struct SjFindEntItem {
  float    dist2;
  uint32_t guid;
} SjFindEntItem;

typedef struct SjFindEntBuffer {
  SjFindEntItem *items;
  size_t capacity;
} SjFindEntBuffer;

#ifdef STARVEJIT_OPT_UNIT_TEST

/* Expose pure algorithmic kernels directly for host C unit testing. */

float *sj_mat4_mul(float *out, const float *a, const float *b);

typedef struct SjBtPairLinks {
  void *p0;
  void *p1;
  int32_t prev0;
  int32_t next0;
  int32_t prev1;
  int32_t next1;
} SjBtPairLinks;

typedef struct SjBtProxySlot {
  uintptr_t key;  /* 0 = empty, 1 = tombstone, else proxy pointer */
  int32_t head;
  int32_t pad;
} SjBtProxySlot;

typedef struct SjBtAdjIndex {
  void *cache;
  SjBtPairLinks *links;
  int32_t links_cap;
  int32_t tracked_count;
  SjBtProxySlot *pmap;
  uint32_t pmap_cap;
  uint32_t pmap_size;
  uint32_t pmap_used;
} SjBtAdjIndex;

void sj_bt_adj_init(SjBtAdjIndex *adj, void *cache);
void sj_bt_adj_free(SjBtAdjIndex *adj);
void sj_bt_adj_on_add(SjBtAdjIndex *adj, int32_t idx, void *p0, void *p1);
void sj_bt_adj_on_remove(SjBtAdjIndex *adj, int32_t idx, int32_t last_idx);
int32_t sj_bt_adj_head(const SjBtAdjIndex *adj, void *proxy);
int32_t sj_bt_adj_next(const SjBtAdjIndex *adj, int32_t idx, void *proxy);

void *sj_search_entity_vec(uint8_t *const *begin, uint8_t *const *end,
                           uint32_t guid);

void sj_bs_write_zero_bits_raw(uint32_t *bits_used, uint8_t *data,
                               uint32_t count);

#define SJ_NV_MAX_VARS         256u
#define SJ_NV_MASK_WORDS       (SJ_NV_MAX_VARS / 64u)
#define SJ_NV_EV_DIRTY_MAX     32u
#define SJ_NV_EV_DIRTY_INLINE  4u

typedef struct SjEntNetCache {
  void *ent;
  uint8_t **vars;
  uint64_t dirty_mask[SJ_NV_MASK_WORDS];
  uint64_t nondefault_mask[SJ_NV_MASK_WORDS];
  uint64_t event_mask[SJ_NV_MASK_WORDS];
  uint32_t layout_gen;
  uint16_t count;
  uint16_t vars_cap;
  uint8_t mask_words;
  uint8_t layout_dirty;
  uint8_t has_unknown_dirty;
  uint8_t in_wall_queue;
  uint8_t ev_dirty_cnt;
  uint8_t ev_dirty_overflow;
  uint8_t ev_dirty_pad[2];
  uint8_t *inline_vars[4];
  uint8_t *ev_dirty_inline[SJ_NV_EV_DIRTY_INLINE];
  uint8_t **ev_dirty_list;
} SjEntNetCache;

int  sj_ent_cache_rebuild(uint8_t *ent, SjEntNetCache *c);
void sj_ent_cache_on_set(SjEntNetCache *c, uint8_t *nv);
void sj_ent_cache_on_set_local(SjEntNetCache *c, uint8_t *nv);
void sj_ent_cache_on_register_nv(SjEntNetCache *c);
void sj_ent_cache_on_post_serialize_fast(SjEntNetCache *c, uint8_t *ent_dirty,
                                         uint8_t *ent_ever);
void sj_ent_cache_on_set_pristine(SjEntNetCache *c);
void sj_ent_cache_clear_ev_dirty(SjEntNetCache *c);
void sj_ent_cache_free_vars(SjEntNetCache *c);

/* Opt 14: cSimulation::FixedUpdate backlog pacing kernel */
typedef struct SjFixedUpdatePacer {
  void *last_sim;
  float backlog;
} SjFixedUpdatePacer;

float sj_fixed_update_pace(SjFixedUpdatePacer *pacer, void *sim, float dt,
                           float time_scale, float sim_acc, float static_acc,
                           int paused_or_reset);

/* Opt 16: cEntityManager mAwakeEntities O(1) hash-index kernel */
typedef struct SjAwakeSlot {
  uintptr_t key; /* 0 = empty, 1 = tombstone, else cEntity* */
  uint32_t idx;
  uint32_t pad;
} SjAwakeSlot;

typedef struct SjAwakeIndex {
  void *mgr;
  SjAwakeSlot *slots;
  uint32_t cap;
  uint32_t size;
  uint32_t used;
  size_t tracked_count;
} SjAwakeIndex;

void sj_awake_idx_init(SjAwakeIndex *ai, void *mgr);
void sj_awake_idx_free(SjAwakeIndex *ai);
void sj_awake_idx_clear(SjAwakeIndex *ai);
void sj_awake_idx_rebuild(SjAwakeIndex *ai, void *const *begin, size_t len);
int  sj_awake_idx_remove(SjAwakeIndex *ai, void **vec_begin, void ***vec_end_ptr,
                         void *ent);
int  sj_awake_idx_contains(const SjAwakeIndex *ai, void *const *vec_begin,
                           size_t len, void *ent);
void sj_awake_idx_record_add(SjAwakeIndex *ai, void *ent, uint32_t new_idx);

/* Opt 17: SpatialHash zero-copy cell binary search kernel */
typedef struct SjSpatialCell {
  int32_t cx;
  int32_t cz;
  void **begin;
  void **end;
  void **cap;
} SjSpatialCell;

const SjSpatialCell *sj_spatial_find_cell(const SjSpatialCell *begin,
                                          const SjSpatialCell *end,
                                          int32_t cx, int32_t cz);

/* Opt 18: Deferred cPhysicsComponent broadphase queue kernel */
typedef struct SjPhysDeferSlot {
  void *ptr;
  uint32_t idx;
  uint32_t pad;
} SjPhysDeferSlot;

typedef struct SjPhysDeferQueue {
  void **items;
  uint32_t cnt;
  uint32_t cap;
  SjPhysDeferSlot *map;
  uint32_t map_cap;
  uint32_t map_mask;
} SjPhysDeferQueue;

void  sj_phys_defer_init(SjPhysDeferQueue *q);
void  sj_phys_defer_free(SjPhysDeferQueue *q);
int   sj_phys_defer_contains(const SjPhysDeferQueue *q, const void *phys);
int   sj_phys_defer_add(SjPhysDeferQueue *q, void *phys);
int   sj_phys_defer_remove(SjPhysDeferQueue *q, const void *phys);
void *sj_phys_defer_pop(SjPhysDeferQueue *q);
int   sj_phys_should_be_active(const uint8_t *phys);
int   sj_phys_should_be_in_world(const uint8_t *phys);

/* Opt 20C: Lua-only OnEntityWake FIFO burst pacing kernel */
typedef struct SjWakeFifoEntry {
  uint32_t guid;
  uint32_t gen;
} SjWakeFifoEntry;

typedef struct SjWakeHashSlot {
  uint32_t key;  /* 0 = empty, 0xffffffffu = tombstone, else guid */
  uint32_t gen;  /* active generation for this guid */
} SjWakeHashSlot;

typedef struct SjWakeFifo {
  void *owner_sim;
  SjWakeFifoEntry *ring;
  uint32_t ring_cap;
  uint32_t head;
  uint32_t tail;
  SjWakeHashSlot *map;
  uint32_t map_cap;
  uint32_t map_size;
  uint32_t map_used;
  uint32_t next_gen;
  int wakes_this_frame;
  int budget;
  int active;
} SjWakeFifo;

void sj_wake_fifo_init(SjWakeFifo *q, int budget);
void sj_wake_fifo_free(SjWakeFifo *q);
void sj_wake_fifo_clear(SjWakeFifo *q);
int  sj_wake_fifo_contains(const SjWakeFifo *q, uint32_t guid);
int  sj_wake_fifo_push(SjWakeFifo *q, uint32_t guid);
int  sj_wake_fifo_cancel(SjWakeFifo *q, uint32_t guid);
int  sj_wake_fifo_pop(SjWakeFifo *q, uint32_t *out_guid);
void sj_wake_fifo_on_frame_begin(SjWakeFifo *q, void *sim);
int  sj_wake_fifo_on_wake(SjWakeFifo *q, void *sim, uint32_t guid,
                          int sim_playing, int is_exempt);

/* Opt 21A/B/D: Bullet analytical narrowphase & SSE2 AABB kernels */
void sj_bt_capsule_capsule_contact(const float c0[3], const float u0[3],
                                   float h0, float r0,
                                   const float c1[3], const float u1[3],
                                   float h1, float r1,
                                   float normalOnB[3], float pointOnB[3],
                                   float *out_depth);
void sj_bt_capsule_plane_contact(const float c[3], const float u[3],
                                 float h, float r,
                                 const float planeN[3], float planeD,
                                 int is_swapped,
                                 float normalOnB[3], float pointOnB[3],
                                 float *out_depth);
void sj_bt_capsule_get_aabb_raw(const float dims[3], int up_axis, float margin,
                                const float trans[16],
                                float aabbMin[4], float aabbMax[4]);
void sj_bt_trimesh_get_aabb_raw(const float localMin[3], const float localMax[3],
                                float margin, const float trans[16],
                                float aabbMin[4], float aabbMax[4]);
int  sj_bt_aabb_overlap_sse2(const float min0[4], const float max0[4],
                             const float min1[4], const float max1[4]);
int  sj_bt_aabb_contains_sse2(const float outerMin[4], const float outerMax[4],
                              const float innerMin[4], const float innerMax[4]);

/* Opt 22: cTransform closed-form TRS + Inverse & SSE2 Matrix4x4::Inverse */
void   sj_transform_compute_trs_inv(const float pos[3], const float scale[3],
                                    float rot_rad, float out_local[16],
                                    float out_inv[16]);
float *sj_mat4_inv(float *out, const float *in);

/* Opt 23: SSE2 cTagSet::HasTag & 64-bit RakNet::BitStream::WriteBits */
uint8_t sj_tagset_has_tag_u32(const uint32_t *arr, uint32_t n, uint32_t target);
void    sj_bs_write_bits_raw(uint32_t *bits_used, uint8_t *data,
                             const uint8_t *in, uint32_t num_bits,
                             uint8_t right_aligned);

/* Opt 25: Fast inline StringHash & single-pass RB-tree RegisterNetVar */
uint32_t sj_string_hash_fast(const char *s);
uint32_t sj_string_hash_fast_len(const char *s, size_t len);
void    *sj_rbtree_find_insert_pos(void *header, uint32_t key,
                                   int *out_insert_left, int *out_duplicate);

/* Opt 26: No-op PushEvent / OnEntityWake skip decision kernels */
int sj_push_event_skip_decide(int stock_ok, int has_any_field,
                              int has_listener_key);
int sj_entity_wake_skip_decide(int stock_ok, int has_any_field,
                               int has_wake_listener, int comps_empty);

/* Opt 27: Direct-Bridge Round 2 clamping & color conversion kernels */
int32_t sj_dir_clamp_sort_order(int32_t v);
int32_t sj_dir_clamp_final_offset(int32_t v);
uint8_t sj_dir_light_colour_byte(double v);

/* Opt 28: Bullet solver iterations & lazy btDbvt decision kernels */
int sj_bt_sanitize_solver_iters(int requested);
int sj_bt_compound_needs_dbvt(const void *compound_shape);

/* Opt 29: cNode::mChildren O(1) hash-index kernel */
#define SJ_CNODE_INDEX_THRESHOLD 32u

typedef struct SjNodeChildSlot {
  uintptr_t key; /* 0 = empty, 1 = tombstone, else cNode* child */
  uint32_t idx;
  uint32_t pad;
} SjNodeChildSlot;

typedef struct SjNodeChildIndex {
  void *parent;
  SjNodeChildSlot *slots;
  uint32_t cap;
  uint32_t size;
  uint32_t used;
  size_t tracked_len;
  uint8_t ordered_only;
} SjNodeChildIndex;

void    sj_cnode_idx_init(SjNodeChildIndex *ci, void *parent);
void    sj_cnode_idx_free(SjNodeChildIndex *ci);
void    sj_cnode_idx_clear(SjNodeChildIndex *ci);
void    sj_cnode_idx_rebuild(SjNodeChildIndex *ci, void *const *begin, size_t len);
int32_t sj_cnode_idx_find(SjNodeChildIndex *ci, void *const *begin, size_t len,
                          void *child);
void    sj_cnode_idx_record_add(SjNodeChildIndex *ci, void *child,
                                uint32_t new_idx, size_t new_len);
int     sj_cnode_idx_remove(SjNodeChildIndex *ci, void **vec_begin,
                            void ***vec_end_ptr, void *child);

/* Opt 30: RakNet::NetworkIDManager O(1) hash-map & ID allocator kernel */
typedef struct SjNetIdSlot {
  uint64_t id;
  void *obj; /* NULL = empty, (void*)1 = tombstone, else NetworkIDObject* */
} SjNetIdSlot;

typedef struct SjNetIdMap {
  void *mgr;
  SjNetIdSlot *slots;
  uint32_t cap;
  uint32_t size;
  uint32_t used;
  uint32_t dup_count;
} SjNetIdMap;

void     sj_netid_map_init(SjNetIdMap *m, void *mgr);
void     sj_netid_map_free(SjNetIdMap *m);
void     sj_netid_map_clear(SjNetIdMap *m);
void    *sj_netid_map_find(const SjNetIdMap *m, uint64_t id);
void     sj_netid_map_insert(SjNetIdMap *m, uint64_t id, void *obj);
int      sj_netid_map_remove(SjNetIdMap *m, uint64_t id, void *obj);
uint64_t sj_netid_mgr_get_new_id_kernel(const SjNetIdMap *m,
                                        uint64_t *shared_id_ptr,
                                        uint64_t min_id, uint64_t max_id);

/* Opt 31: Early no-listener skip decision & tuned default wake budget (40) */
#define SJ_WAKE_BUDGET_DEFAULT 40
int sj_push_all_events_skip_decide(int stock_ok, int has_any_field,
                                   int listeners_empty);

/* Opt 32: Fast cEntity::CreateSceneNode "ENT_%u" SDBM hash kernel */
uint32_t sj_ent_guid_hash(uint32_t guid);

/* Opt 33: Heavy-frame adaptive OnEntityWake deferral & drain frame-cap kernels */
#define SJ_WAKE_HEAVY_MS_DEFAULT     12
#define SJ_WAKE_DRAIN_CAP_MS_DEFAULT 20
int sj_wake_fifo_on_wake_ex(SjWakeFifo *q, void *sim, uint32_t guid,
                            int sim_playing, int is_exempt,
                            uint64_t frame_elapsed_ns,
                            uint64_t heavy_defer_ns);
int sj_wake_drain_should_stop(int drained, uint64_t drain_elapsed_ns,
                              uint64_t drain_cap_ns,
                              uint64_t frame_elapsed_ns,
                              uint64_t frame_cap_ns);

/* Opt 34: ReplicaManager OrderedList bulk kernels & net_ushortarray diff kernel */
typedef struct SjOrderedPair {
  void *key;
  void *val;
} SjOrderedPair;

void     sj_ol_remove_at_index_raw(SjOrderedPair *arr, uint32_t *size_ptr,
                                   uint32_t idx);
uint32_t sj_ol_compact_keep_mask(SjOrderedPair *arr, uint32_t size,
                                 const uint8_t *remove_flags);
uint32_t sj_ol_merge_sorted_dedup(const SjOrderedPair *a, uint32_t na,
                                  void *const *b_sorted, uint32_t nb,
                                  SjOrderedPair *out);
int      sj_ol_find_ptr(const SjOrderedPair *arr, uint32_t n, const void *key);
int      sj_ushort_vec_diff(const uint16_t *old_arr, size_t old_n,
                            const uint16_t *new_arr, size_t new_n);

/* Opt 35: AnimState RGBA packing kernel (for SetAddColour / SetMultColour fast-path) */
uint32_t sj_anim_pack_rgba(double r, double g, double b, double a);

/* Opt 37: SG/Brain-aware PushEvent skip decision kernel */
int sj_push_event_skip_decide_ex(int stock_ok, int has_method_override,
                                 int has_listener, int sg_listens,
                                 int brain_listens);

/* Opt 38: O(1) noop-pool check & headless SoundEmitter empty-check kernels */
int sj_postupdate_pool_is_noop(void *const *begin, void *const *end,
                               void *noop_fn);
int sj_sound_emitter_is_empty(const uint8_t *comp);

/* Opt 39: Main-thread lock-free slab allocator, SetPristine RB-tree walk &
   NetworkComponent fast visibility reject kernels */
#define SJ_SLAB_MAX_CHUNKS 64u

typedef struct SjSlabChunk {
  uintptr_t base;
  uintptr_t end;
} SjSlabChunk;

typedef struct SjSlabPool {
  size_t elem_size;
  size_t chunk_elems;
  void *freelist;
  uint8_t *bump;
  uint8_t *bump_end;
  uintptr_t min_addr;
  uintptr_t max_addr;
  uint32_t nchunks;
  SjSlabChunk chunks[SJ_SLAB_MAX_CHUNKS];
} SjSlabPool;

void  sj_slab_init(SjSlabPool *p, size_t elem_size, size_t chunk_elems);
void  sj_slab_free_all(SjSlabPool *p);
void *sj_slab_alloc(SjSlabPool *p);
int   sj_slab_owns(const SjSlabPool *p, const void *ptr);
int   sj_slab_free(SjSlabPool *p, void *ptr);

uint64_t sj_set_pristine_clear_rbtree(void *header, void *leftmost,
                                      uint64_t max_nodes);
int      sj_netcomp_vis_fast_reject(const uint8_t *net, uint64_t unassigned_sa);

/* Opt 40: TagSet sorted binary-search & early-exit remove + AnimState RGBA skip */
int sj_tagset_contains_u32(const uint32_t *arr, uint32_t n, uint32_t target);
int sj_tagset_try_remove_u32(uint32_t *arr, uint32_t *n_ptr, uint8_t *dirty_ptr,
                             uint32_t target);
int sj_anim_colour_unchanged(uint32_t current_rgba, double r, double g,
                             double b, double a, uint32_t *out_rgba);

/* Opt 42: Multi-Threaded Bullet Physics worker pool, island LPT partitioner,
   and deterministic narrowphase staged/serial index merge kernels */
#define SJ_BT_POOL_MAX_THREADS 8

typedef void (*sj_bt_job_fn)(int tid, int nthreads, void *ctx);

typedef struct SjBtPool SjBtPool;

SjBtPool *sj_bt_pool_create(int num_threads);
int       sj_bt_pool_num_threads(const SjBtPool *pool);
void      sj_bt_pool_run(SjBtPool *pool, sj_bt_job_fn fn, void *ctx);
void      sj_bt_pool_destroy(SjBtPool *pool);

void sj_bt_partition_islands_lpt(const int *man_counts, int n_islands,
                                 int n_workers, int *out_worker_of_island);
size_t sj_bt_merge_staged_and_serial_order(const uint32_t *staged_idxs,
                                           size_t n_staged,
                                           const uint32_t *serial_idxs,
                                           size_t n_serial,
                                           uint32_t *out_idxs,
                                           uint8_t *out_is_serial);

/* Opt 43: Class(Brain) / StateGraphInstance shallow-copy metatable verification */
int sj_ev_verify_class_method_decide(int raw_is_nil, int raw_matches_stock,
                                     int mt_is_table, int mt_index_is_self,
                                     int mt_method_matches_stock,
                                     int events_is_plain_table);

/* Opt 44: Zero-copy SpatialHash::QueryTwoCircles & CheckSleepers kernels */
const SjSpatialCell *sj_spatial_lower_bound(const SjSpatialCell *begin,
                                            const SjSpatialCell *end,
                                            int32_t cx, int32_t cz);
int sj_spatial_cell_in_two_circles(int32_t cx, int32_t cz, float cell_size,
                                   float c1x, float c1z, float c2x, float c2z,
                                   float r1, float r2, float pad);
int sj_sleep_unchanged_skip_decide(int num_clients, int prev_state,
                                   int final_state, int cur_is_sleeping);

/* Opt 45: AutoConstructByQuery O(N log N) bulk OrderedList merge */
typedef struct SjMockLsr {
  void *replica;
  uint64_t f8;
  uint64_t f10;
} SjMockLsr;

uint32_t sj_conn_ol_bulk_merge(SjMockLsr *const *old_arr, uint32_t n_old,
                               SjMockLsr **new_arr, uint32_t n_new,
                               SjMockLsr **out_arr,
                               uint32_t (*get_key)(const void *replica));

/* Opt 46: Fast FlushPendingEntities (batch wake cache, fast PostFlush,
   O(1) RemoveFromAwakeList, batched Phase D compaction) */
#define SJ_PW_MT_CACHE_SIZE 256u

typedef struct SjPwMtSlot {
  const void *mt;
  uint32_t epoch;
  uint8_t status; /* 0 = empty, 1 = safe no-prop, 2 = safe class_idx, 3 = has wake/unknown */
  uint8_t pad[3];
} SjPwMtSlot;

typedef struct SjPwMtCache {
  uint32_t epoch;
  SjPwMtSlot slots[SJ_PW_MT_CACHE_SIZE];
} SjPwMtCache;

void sj_pw_mt_cache_invalidate(SjPwMtCache *c);
uint8_t sj_pw_mt_cache_lookup(const SjPwMtCache *c, const void *mt);
void sj_pw_mt_cache_store(SjPwMtCache *c, const void *mt, uint8_t status);

int sj_wake_should_predefer_heavy(int fifo_active, int sim_playing,
                                  int is_exempt, uint64_t frame_elapsed_ns,
                                  uint64_t heavy_defer_ns);

void sj_ent_post_flush_fast(void *ent, void *noop_fn);

size_t sj_phase_d_compact_sorted_ptrs(void **arr, size_t n,
                                      void *const *rem_sorted, size_t k,
                                      const void *(*get_ent)(const void *elem),
                                      void **out_removed, size_t *io_rem_cnt);

/* Opt 47: Zero-churn EMWU (eventless netvar skip & O(1) pending-event check) */
int sj_nv_has_event_name(const uint8_t *nv);
int sj_ent_cache_has_pending_events(const SjEntNetCache *c, uint64_t node_count,
                                    int evfast_on);

/* Opt 48: Bullet MT v2 (1-child cache recovery, lowered thresholds, substep cap) */
int sj_bt_cc_cache_can_recover(int cache_size, int rem_children_ok,
                               int sh0_single, int sh1_single);
int sj_bt_should_parallel_islands(int n_par, int total_par_mans);
void sj_bt_compute_substep_params(float dt, int is_30hz, int cap_substeps,
                                  float dt_30hz, float dt_60hz,
                                  int *out_max_substeps, float *out_fixed_dt);

/* Opt 49: Fast AddTag (2048-slot intern cache + inline 12-tag SBO/heap insert) */
#define SJ_HS_INTERN_CACHE_SIZE 2048u
#define SJ_HS_INTERN_CACHE_MASK (SJ_HS_INTERN_CACHE_SIZE - 1u)

typedef struct SjHsInternSlot {
  uint32_t hash;
  uint32_t pad;
  const char *interned;
} SjHsInternSlot;

const char *sj_hs_intern_cache_lookup(const SjHsInternSlot *cache, uint32_t hash);
void sj_hs_intern_cache_store(SjHsInternSlot *cache, uint32_t hash,
                              const char *interned);
int sj_tagset_try_insert_inline_u32(uint8_t *tagset, uint32_t hash);

/* Opt 50: Direct-Bridge DynamicShadow / AnimState:SetRayTestOnBB / Hide / Show
   + 8-slot RM3 client cmask cache */
void sj_dynshadow_set_size_raw(uint8_t *comp, float w, float h);
void sj_dynshadow_enable_raw(uint8_t *comp, int32_t en);
void sj_anim_set_ray_test_on_bb_raw(uint8_t *comp, int32_t en);
int  sj_anim_hide_inline(uint8_t *comp, uint32_t hash, const char *interned_str);
void sj_anim_show_inline(uint8_t *comp, uint32_t hash);

#define SJ_CLI_CMASK_CACHE_SLOTS 8u

typedef struct SjCliCmaskEntry {
  uint64_t sa_q0;
  uint16_t sa_w4;
  uint8_t  valid;
  uint8_t  found;
  uint32_t pad;
  uint64_t cmask;
} SjCliCmaskEntry;

typedef struct SjCliCmaskCache {
  const void *nm;
  const void *session;
  const void *rb_root;
  uint64_t    rb_count;
  uint32_t    next_evict;
  uint32_t    pad;
  SjCliCmaskEntry slots[SJ_CLI_CMASK_CACHE_SLOTS];
} SjCliCmaskCache;

void sj_cli_cmask_cache_reset(SjCliCmaskCache *cc);
int  sj_cli_cmask_cache_sync(SjCliCmaskCache *cc, const void *nm,
                             const void *session, const void *rb_root,
                             uint64_t rb_count);
int  sj_cli_cmask_cache_lookup(const SjCliCmaskCache *cc,
                               uint64_t sa_q0, uint16_t sa_w4,
                               uint64_t *out_cmask);
void sj_cli_cmask_cache_store(SjCliCmaskCache *cc,
                              uint64_t sa_q0, uint16_t sa_w4,
                              int found, uint64_t cmask);

/* Round 12 (Opts 51-55): EMPU v2, EMWU Zero-Stack, NetVar Direct v2,
   Spawn Entity v2, Bullet MT v3 */

/* Opt 51B: RM3 userReplicaList O(N) batch compaction & sorted lookup */
int      sj_rm3_bsearch_ptr(void *const *sorted, size_t n, const void *key);
uint32_t sj_rm3_compact_ptr_list(void **arr, uint32_t n,
                                 void *const *rem_sorted, size_t k);

/* Opt 53A: 512-slot GC-safe interned-string SDBM hash cache */
#define SJ_NV_HASH_CACHE_SIZE 512u
#define SJ_NV_HASH_CACHE_MASK (SJ_NV_HASH_CACHE_SIZE - 1u)
#define SJ_NV_HASH_KEY_MAX    56u

typedef struct SjNvHashSlot {
  const char *ptr;
  uint32_t len;
  uint32_t hash;
  char key[SJ_NV_HASH_KEY_MAX];
} SjNvHashSlot;

uint32_t sj_nv_hash_cached(SjNvHashSlot *cache, const char *s, size_t len);

/* Opt 53B: Inline libstdc++ _Rb_tree_insert_and_rebalance */
void sj_rbtree_insert_and_rebalance(int insert_left, void *x_ptr,
                                    void *p_ptr, void *header_ptr);

/* Opt 53D: net_ushortarray 32B/64B backing-buffer slab helpers */
void *sj_u16vec_slab_alloc(SjSlabPool *s16, SjSlabPool *s32, size_t need_elems,
                           size_t *out_cap, void *(*fallback_alloc)(size_t));
void  sj_u16vec_slab_free(SjSlabPool *s16, SjSlabPool *s32, void *ptr,
                          void (*fallback_free)(void *));

/* Opt 54A: OnEntitySleep no-op skip decision kernel */
int sj_entity_sleep_skip_decide(int stock_ok, int has_any_field,
                                int has_sleep_listener, int comps_no_sleep);

/* Opt 55A: Lock-free read-only btHashedOverlappingPairCache probe */
uint32_t sj_bt_pair_hash_raw(int32_t id0, int32_t id1);
int      sj_bt_paircache_contains_raw(const void *pairCache,
                                      const void *p0, const void *p1);

/* Round 13 (Opts 56, 57, 58, 55D): Net WallUpdate Fast, EMPU v3,
   AnimState RGBA Dedup, Giant-Island Parallel Bullet Solver */

/* Opt 56: Inline 4-slot dirty-event list & single-probe EMWU gate */
int sj_emwu_should_early_probe(int use_incremental, int use_mask,
                               uint64_t node_count, int net_wall_fast);

/* Opt 57A: 128-slot direct-mapped open-addressing component awake-pool hash */
#define SJ_COMP_AWAKE_HT_SIZE 128u
#define SJ_COMP_AWAKE_HT_MASK (SJ_COMP_AWAKE_HT_SIZE - 1u)

typedef struct SjCompAwakeHtSlot {
  void    *vec;
  uint32_t pool_idx_plus1;
  uint32_t pad;
} SjCompAwakeHtSlot;

uint32_t sj_comp_awake_ht_lookup(const SjCompAwakeHtSlot *ht, const void *vec);
void     sj_comp_awake_ht_insert(SjCompAwakeHtSlot *ht, void *vec,
                                 uint32_t pool_idx);

/* Opt 57C: Batched Connection_RM3 LastSerializationResult* list compaction */
uint32_t sj_rm3_compact_lsr_list(void **arr, uint32_t n,
                                 void *const *rem_sorted, size_t k,
                                 void **out_lsr, size_t *io_lsr_cnt,
                                 size_t max_lsr);
size_t   sj_rm3_dedup_ptrs(void **ptrs, size_t n);

/* Opt 58: Bitwise-safe AnimState RGBA dedup & 1-entry MRU */
typedef struct SjAnimRgbaMru {
  const void *comp;
  uint64_t    r_bits;
  uint64_t    g_bits;
  uint64_t    b_bits;
  uint64_t    a_bits;
  uint32_t    packed_rgba;
  uint32_t    valid;
} SjAnimRgbaMru;

int sj_anim_rgba_dedup_raw(uint32_t cur_rgba, double r, double g,
                           double b, double a, uint32_t *out_rgba);
int sj_anim_rgba_mru_hit(const SjAnimRgbaMru *mru, const void *comp,
                         uint32_t cur_rgba, double r, double g,
                         double b, double a);
void sj_anim_rgba_mru_store(SjAnimRgbaMru *mru, const void *comp,
                            double r, double g, double b, double a,
                            uint32_t packed_rgba);

/* Opt 55D: Giant-island graph-colored parallel Bullet constraint solver */
#define SJ_BT_SOLVER_MAX_COLORS 64u

typedef struct SjBtColorPlan {
  int32_t  color_off[SJ_BT_SOLVER_MAX_COLORS + 1u];
  int32_t  n_colors;
  int32_t  overflow_off;
  int32_t  overflow_cnt;
  int32_t  fric_overflow_cnt;
} SjBtColorPlan;

int sj_bt_should_parallel_giant_island(int man_cnt, int has_kinematic,
                                       int num_threads);
int sj_bt_color_constraints(int32_t n_bodies, const uint8_t *body_is_dyn,
                            int32_t n_contacts, const int32_t *c_body_a,
                            const int32_t *c_body_b,
                            int32_t n_frics, const int32_t *f_contact_idx,
                            int32_t *out_contact_order,
                            int32_t *out_c_fric0,
                            int32_t *out_c_fric1,
                            int32_t *out_fric_overflow,
                            SjBtColorPlan *out_plan);

/* Round 16 (Opts 59A, 59B, 59C, 59D): Precision C++ Engine Surgery kernels */

/* Opt 59A + 59D-4: Batch event-name string cache (64-slot O(1) open-addressed, zero interning) */
#define SJ_EMWU_EV_CACHE_SIZE 64u
#define SJ_EMWU_EV_HT_SIZE    128u
#define SJ_EMWU_EV_HT_MASK    (SJ_EMWU_EV_HT_SIZE - 1u)

typedef struct SjEmwuEvCache {
  const char *cstr[SJ_EMWU_EV_CACHE_SIZE];
  uint32_t    len[SJ_EMWU_EV_CACHE_SIZE];
  const void *gstr[SJ_EMWU_EV_CACHE_SIZE];
  uint8_t     ht[SJ_EMWU_EV_HT_SIZE]; /* 0 = empty, else index + 1 */
  uint32_t    cnt;
} SjEmwuEvCache;

const void *sj_emwu_ev_cache_lookup(const SjEmwuEvCache *cache,
                                    const char *s, uint32_t len);
int         sj_emwu_ev_cache_insert(SjEmwuEvCache *cache,
                                    const char *s, uint32_t len,
                                    const void *gstr);
uint64_t    sj_fastmod_u32_compute_inv(uint32_t d);
uint32_t    sj_fastmod_u32(uint32_t n, uint64_t inv, uint32_t d);

/* Opt 59B-2: OnEntityWake/Sleep sleepstatepending-clearing skip decision */
int sj_wake_skip_clear_pending_decide(int stock_ok, int mt_no_newindex,
                                      int has_any_field, int has_ev,
                                      int comps_no_wake);

/* Opt 59B-3: 16-slot direct-mapped (mgr, comp_vtbl) -> (awake_vec, ai) cache */
#define SJ_COMP_VTBL_CACHE_SIZE 16u

typedef struct SjCompVtblAwakeSlot {
  const void *mgr;
  const void *vtbl;
  void       *vec;
  SjAwakeIndex *ai;
} SjCompVtblAwakeSlot;

const SjCompVtblAwakeSlot *sj_comp_vtbl_awake_lookup(
    const SjCompVtblAwakeSlot *slots, const void *mgr, const void *vtbl);
void sj_comp_vtbl_awake_insert(SjCompVtblAwakeSlot *slots,
                               const void *mgr, const void *vtbl,
                               void *vec, SjAwakeIndex *ai);

/* Opt 59C-1: Continuous rigid-body AABB SSE2 merge (m_worldTransform + m_interp) */
void sj_bt_merge_aabb_sse2(float mn[4], float mx[4],
                           const float mn2[4], const float mx2[4]);

/* Opt 59C-2: O(M) stable counting sort of Bullet manifolds by islandId */
int sj_bt_counting_sort_manifolds(void **mans, int n, const int32_t *ids,
                                  void **tmp, uint32_t *counts,
                                  size_t counts_cap);

/* Opt 59C-3: Dominant-island-only giant solver gate (lets LPT parallelize medium islands) */
int sj_bt_should_parallel_giant_island_v2(int man_cnt, int has_kinematic,
                                          int num_threads, int total_par_mans);

/* Opt 59D-1: Bit-exact stationary motion-state SetPosition skip decision */
int sj_bt_sync_motion_can_skip_pos(float nx, float ny, float nz,
                                   const float tr_lpos[3],
                                   const float tr_wpos[3],
                                   uint16_t dirty_flags,
                                   const void *parent,
                                   const void *foll_beg,
                                   const void *foll_end);

/* Opt 59D-2: Read-only stackless btQuantizedBvh leaf-overlap query (for parallel narrowphase) */
int sj_bt_quantized_bvh_has_overlap(const uint8_t *bvh,
                                    const float aabb_min[3],
                                    const float aabb_max[3]);

/* Round 17 (Opts 60A-60E): FindEntities v2, Bullet v5, EMPU v5, Direct-Bridge R17, LoadLua Fast */

/* Opt 60A: Fast FindEntities tag-set matching, CLASSIFIED auto-exclusion,
   column-wise SpatialHash scan, and scalar dist2 sort */
int  sj_find_ent_add_tag_unique(uint32_t *tags, uint32_t *io_cnt,
                                uint32_t cap, uint32_t tag);
void sj_find_ent_apply_classified_rule(const uint32_t *must, uint32_t n_must,
                                       uint32_t *cant, uint32_t *io_n_cant,
                                       uint32_t cant_cap,
                                       const uint32_t *oneof, uint32_t n_oneof);
int  sj_find_ent_match_tags_u32(const uint32_t *etags, uint32_t ecnt,
                                const uint32_t *must, uint32_t n_must,
                                const uint32_t *cant, uint32_t n_cant,
                                const uint32_t *oneof, uint32_t n_oneof);
void sj_find_ent_sort_items(SjFindEntItem *items, size_t n);
void sj_fe_test_snapshots(int enable);
void sj_fe_test_move_cell(int32_t x, int32_t z);
void sj_fe_test_add_tag(uint32_t tag);
unsigned sj_fe_test_index_calls(void);

size_t sj_find_ent_scan_cells_grow(const SjSpatialCell *cells_beg,
                                   const SjSpatialCell *cells_end,
                                   float cell_sz,
                                   float qx, float qy, float qz, float r,
                                   const uint32_t *must, uint32_t n_must,
                                   const uint32_t *cant, uint32_t n_cant,
                                   const uint32_t *oneof, uint32_t n_oneof,
                                   SjFindEntItem *out_items, size_t max_items,
                                   SjFindEntBuffer *spill);
size_t sj_find_ent_scan_cells_raw(const SjSpatialCell *cells_beg,
                                  const SjSpatialCell *cells_end,
                                  float cell_sz,
                                  float qx, float qy, float qz, float r,
                                  const uint32_t *must, uint32_t n_must,
                                  const uint32_t *cant, uint32_t n_cant,
                                  const uint32_t *oneof, uint32_t n_oneof,
                                  SjFindEntItem *out_items, size_t max_items);

/* Opt 60B: Fat-margin createProxy AABB inflation & batch PhysDefer drain */
void   sj_bt_inflate_aabb_margin(const float in_min[4], const float in_max[4],
                                 float margin,
                                 float out_min[4], float out_max[4]);
size_t sj_phys_defer_drain_all(SjPhysDeferQueue *q, void **out_items,
                               size_t max_items);

/* Opt 60C: 4-slot MRU SpatialHash cell index cache & single-pass RB-tree lookup */
#define SJ_SH_CELL_MRU_SIZE 4u

typedef struct SjShCellMruSlot {
  const void *sh;
  const void *cells_beg;
  int32_t     cx;
  int32_t     cz;
  size_t      cell_idx;
} SjShCellMruSlot;

typedef struct SjShCellMru {
  SjShCellMruSlot slots[SJ_SH_CELL_MRU_SIZE];
  uint32_t        next_evict;
} SjShCellMru;

const SjSpatialCell *sj_sh_cell_mru_find(SjShCellMru *mru, const void *sh,
                                         const SjSpatialCell *beg,
                                         const SjSpatialCell *end,
                                         int32_t cx, int32_t cz);
void *sj_sh_rbtree_find_ptr(void *header, const void *key,
                            int *out_insert_left, int *out_found);

/* Opt 60E: Zero-alloc libzip FNV-1a hashtable lookup & safe relative path check */
int32_t sj_zip_ht_lookup_raw(const void *ht, const char *name);
int     sj_path_is_simple_safe_rel(const char *path, size_t *out_len);

/* Round 18 (Opts 61A-61D): Spawn R18, Direct-Bridge R18, Physics/EMPU R18, FindEnt v3 */

/* Opt 61A-1: Zero-strlen pointer-indexed NUL-safe SDBM C-string hash cache */
#define SJ_CSTR_HASH_CACHE_SIZE 512u
#define SJ_CSTR_HASH_CACHE_MASK (SJ_CSTR_HASH_CACHE_SIZE - 1u)
#define SJ_CSTR_HASH_KEY_MAX    56u

typedef struct SjCstrHashSlot {
  const char *ptr;
  uint32_t    hash;
  uint32_t    len;
  char        key[SJ_CSTR_HASH_KEY_MAX]; /* NUL-terminated for single-pass compare */
} SjCstrHashSlot;

uint32_t sj_cstr_hash_cached(SjCstrHashSlot *cache, const char *s);

/* Opt 61A-2: 2-slot MRU + negative-miss cache for SjEntNetCache lookups */
typedef struct SjEntCacheMru {
  const void *ent[2];
  void       *val[2];
  const void *miss_ent;
  uint32_t    next_evict;
} SjEntCacheMru;

int  sj_ent_cache_mru_lookup(const SjEntCacheMru *mru, const void *ent,
                             int create, void **out_val);
void sj_ent_cache_mru_record(SjEntCacheMru *mru, const void *ent, void *val);
void sj_ent_cache_mru_invalidate(SjEntCacheMru *mru, const void *ent);

/* Opt 61B: Exact zero-Lua-reentry decision kernel for Direct-Bridge Physics
   methods that call UpdateActiveState (SetShape / SetActive / SetDontRemoveOnSleep).
   Returns: 0 = safe direct (no Lua possible), 1 = safe direct with notify_lua
   suppressed (wake proved no-op), -1 = must fall back to stock Lua C-call. */
int sj_phys_direct_action_decide(int has_body, int in_world, int want_after,
                                 int notify_lua, int wake_skip_proven);

/* Opt 61C: Exact createProxy fat-AABB margin & O(1) swap-with-last cell erase */
float sj_bt_create_proxy_margin(uint32_t cflags, float contact_thresh);
int   sj_sh_cell_swap_erase(void **beg, void ***io_end, const void *target);

/* Opt 61D: 8-slot GC-safe & mutation-safe FindEntities tag-table cache */
#define SJ_FE_TAG_TAB_CACHE_SIZE 8u
#define SJ_FE_TAG_TAB_MAX_ELEMS  8u

typedef struct SjFeTagTabSlot {
  const void *tab;
  uint32_t    asize;
  uint32_t    n_elems;
  uint32_t    n_tags;
  uint8_t     valid;
  const void *str_ptrs[SJ_FE_TAG_TAB_MAX_ELEMS];
  uint32_t    str_hashes[SJ_FE_TAG_TAB_MAX_ELEMS];
  uint32_t    str_lens[SJ_FE_TAG_TAB_MAX_ELEMS];
  uint32_t    tags[SJ_FE_TAG_TAB_MAX_ELEMS];
} SjFeTagTabSlot;

typedef struct SjFeTagTabCache {
  SjFeTagTabSlot slots[SJ_FE_TAG_TAB_CACHE_SIZE];
  uint32_t       next_evict;
} SjFeTagTabCache;

int  sj_fe_tag_tab_cache_lookup(const SjFeTagTabCache *cache, const void *tab,
                                uint32_t asize, uint32_t n_elems,
                                const void *const *str_ptrs,
                                const uint32_t *str_hashes,
                                const uint32_t *str_lens,
                                uint32_t *out_tags, uint32_t *out_cnt,
                                uint32_t max_tags);
void sj_fe_tag_tab_cache_insert(SjFeTagTabCache *cache, const void *tab,
                                uint32_t asize, uint32_t n_elems,
                                const void *const *str_ptrs,
                                const uint32_t *str_hashes,
                                const uint32_t *str_lens,
                                const uint32_t *tags, uint32_t n_tags);

/* Round 19 (Opts 62A-62D): Physics Wake RO v2, Direct-Bridge R19 + GCstr Tag
   Cache, EntityManager Update/WallUpdate Fast-Skip, RM3 SendSerialize Fast-Skip */

/* Opt 62A: Bounded read-only __index metatable-chain step decision kernel.
   idx_kind: 0=nil/absent, 1=table, 2=stock Class __index closure, 3=other/unknown.
   Returns: 1=proven absent (safe), 0=cannot prove (fallback), 2=follow table,
   3=follow Class(props) closure (check "_" + advance to mt). */
int sj_pw_ro_chain_decide_step(int has_key, int has_mt, int idx_kind,
                               int depth, int max_depth);

/* Opt 62B-1: Exact ambient luminance computation matching cSimulation::0x19c6a0 */
float sj_sim_ambient_lum_f32(uint8_t r, uint8_t g, uint8_t b);

/* Opt 62B-3: GCstr-keyed 256-slot tag-hash cache (validated on ptr + lua_hash + len) */
#define SJ_FE_STR_HASH_CACHE_SIZE 256u
#define SJ_FE_STR_HASH_CACHE_MASK (SJ_FE_STR_HASH_CACHE_SIZE - 1u)

typedef struct SjFeStrHashSlot {
  const void *str_ptr;
  uint32_t    lua_hash;
  uint32_t    len;
  uint32_t    tag_hash;
  uint8_t     valid;
} SjFeStrHashSlot;

int  sj_fe_str_hash_lookup(const SjFeStrHashSlot *cache, const void *str_ptr,
                           uint32_t lua_hash, uint32_t len, uint32_t *out_tag);
void sj_fe_str_hash_store(SjFeStrHashSlot *cache, const void *str_ptr,
                          uint32_t lua_hash, uint32_t len, uint32_t tag_hash);

/* Opt 62C: ComponentList no-op skip & server-Transform WallUpdate skip kernels */
int sj_em_complist_is_noop_vfn(void *const *beg, void *const *end,
                               size_t vtbl_off, const void *noop_fn);
int sj_transform_wall_update_is_noop(const uint8_t *tr);

/* Opt 62D: Connection_RM3::SendSerializeIfChanged clean-entity decision kernel */
int sj_netcomp_comp_is_clean_r19(const uint8_t *comp, uintptr_t pie_base);
int sj_netcomp_entity_is_clean_r19(const uint8_t *ent, uintptr_t pie_base);
int sj_rm3_send_serialize_decide(int is_netcomp_vtbl, int has_net_id,
                                 int force_send, int is_initial,
                                 int nm_shutting_down, int ent_invalid,
                                 uint32_t last_mode, uint32_t bs_bits,
                                 int all_clean);

/* Round 20 (Opts 63A-63D): Mmap+WILLNEED ZIP Index & Reusable Inflate,
   Zero-Lua-API Scalar+String NetVar Set, Direct-Bridge R20 (+7), and
   100%-Component RM3 Clean Serialize + Fast PostSerialize */

/* Opt 63A: Pure mmap ZIP EOCD / Central Directory / Local File Header parser */
typedef struct SjMmapZipEntry {
  uint32_t hash;       /* FNV-1a 32-bit hash of filename (0 reserved as empty -> remapped to 1) */
  uint32_t name_off;   /* byte offset of filename inside mapped ZIP Central Directory */
  uint16_t name_len;
  uint16_t method;     /* 0 = STORED, 8 = DEFLATE */
  uint16_t flags;      /* GP bit flag (bit 0 = encrypted) */
  uint16_t pad;
  uint32_t lhdr_off;   /* byte offset of Local File Header */
  uint32_t comp_size;
  uint32_t uncomp_size;
} SjMmapZipEntry;

typedef struct SjMmapZipIndex {
  const uint8_t  *map_base;
  size_t          map_size;
  SjMmapZipEntry *slots;
  uint32_t        mask;
  uint32_t        count;
} SjMmapZipIndex;

int sj_mmap_zip_parse_index(const uint8_t *buf, size_t len, SjMmapZipIndex *out);
const SjMmapZipEntry *sj_mmap_zip_lookup(const SjMmapZipIndex *idx,
                                         const char *name, size_t name_len);
int sj_mmap_zip_resolve_data(const SjMmapZipIndex *idx,
                             const SjMmapZipEntry *ent,
                             const uint8_t **out_data,
                             uint32_t *out_comp_size);
void sj_mmap_zip_free(SjMmapZipIndex *idx);

/* Opt 63B: Scalar NetVar value-apply & net_string unchanged fast-check kernels.
   nv_kind: 0=float, 1=u8(byte/tiny/small), 2=i16, 3=u16, 4=i32, 5=u32, 6=bool, 7=hash.
   Returns 1 if dirty/must-mark (changed or force bit 0x04), 0 if no-op. */
int sj_nv_scalar_apply_num(uint8_t *nv, int nv_kind, double v);
int sj_nv_scalar_apply_bool(uint8_t *nv, int b);
int sj_nv_scalar_apply_hash(uint8_t *nv, uint32_t hash);
int sj_nv_string_is_unchanged(const uint8_t *nv, const char *s);

/* Opt 63D: Full 11-class networked component clean & PostSerialize no-op kernels */
int sj_netcomp_comp_is_clean_r20(const uint8_t *comp, uintptr_t pie_base);
int sj_netcomp_comp_postser_is_noop_r20(const uint8_t *comp, uintptr_t pie_base);

/* Round 21 (Opts 64A-64D): Mandatory Direct-Bridge Leaf-C Soundness Guards +
   OnPhysicsSleep Skip, Zero-Lua-API HasAnyTag/HasAllTags, Direct-Bridge R21
   (TheNet + Map:GetTile), and 32K NetVar/RBNode Slabs */

/* Opt 64A: Mandatory zero-Lua-reentry decision kernels for Direct-Bridge
   Transform:SetPosition / Physics:Teleport (0x1bb060 OnEntityMoved +
   0x129610 CheckActive) and Physics velocity/damping (0x1440e0 PhysicsWaker).
   Returns 1 ONLY when mathematically proven ZERO Lua calls can occur;
   returns 0 to force clean fallback (-1) to stock Lua C-call. */
int sj_dir_setpos_is_leaf_safe(int ent_registered, int em_sleep_on,
                               int has_parent, float dx, float dy, float dz,
                               int has_phys, int phys_in_bullet,
                               int phys_want_active, int phys_body_flag0);
int sj_phys_vel_is_leaf_safe_decide(int has_waker, int waker_enabled);

/* Opt 64B: Vectorized multi-tag match kernel for Entity:HasAnyTag / HasAllTags.
   Matches Build 765779 exact empty-query semantics (nq == 0 -> returns 0 for both). */
int sj_tagset_match_multi(const uint32_t *beg, const uint32_t *end,
                          const uint32_t *query, size_t nq, int require_all);

/* Round 22 (Opt 64A-Fix + Opts 65A-65D): Physics Sleep-Skip v2 (zero-waste
   inactive guard + batch O(1) MT cache), Self-Verifying O(1) Anim/Build Index
   Cache, Zero-Lua-API Physics:SetCollisionMask, Fast FindEntities_Registered,
   and Zero-Lua-API Pathfinder:IsClear */

/* Opt 64A-Fix: Physics sleep-skip mode decision kernel.
   Returns: 0 = already inactive (return immediately, 0 work),
            1 = empty components (instant skip),
            2 = inside FlushPendingEntities batch (use O(1) MT-cached scan),
            3 = outside batch with non-empty components (let JIT OnPhysicsSleep run). */
int sj_phys_sleep_skip_mode_decide(int in_bullet, int in_defer,
                                   int in_flush_batch, int comps_empty);

/* Opt 65A: Self-verifying O(1) direct-mapped index caches for cAnimManager::FindBuild
   (24B sorted vector entries) and cAnimManager::FindAnim (40B banks -> 80B anims).
   Zero stale-pointer risk: live-verifies key hashes against the vectors on every hit. */
#define SJ_BUILD_IDX_CACHE_SIZE 1024u
#define SJ_BUILD_IDX_CACHE_MASK (SJ_BUILD_IDX_CACHE_SIZE - 1u)
#define SJ_ANIM_IDX_CACHE_SIZE  2048u
#define SJ_ANIM_IDX_CACHE_MASK  (SJ_ANIM_IDX_CACHE_SIZE - 1u)

typedef struct SjBuildIdxCache {
  uint32_t idx[SJ_BUILD_IDX_CACHE_SIZE];
} SjBuildIdxCache;

typedef struct SjAnimIdxCache {
  uint32_t bank_idx[SJ_ANIM_IDX_CACHE_SIZE];
  uint32_t anim_idx[SJ_ANIM_IDX_CACHE_SIZE];
} SjAnimIdxCache;

void *sj_anim_find_build_lookup(const uint8_t *beg, const uint8_t *end,
                                uint32_t hash, SjBuildIdxCache *cache,
                                int *out_found);
void *sj_anim_find_anim_lookup(const uint8_t *banks_beg, const uint8_t *banks_end,
                               uint32_t bank_hash, uint32_t anim_hash,
                               uint32_t facing, SjAnimIdxCache *cache,
                               int *out_found);

/* Opt 65C: Exact FindEntities_Registered uint16 tag-registration ID coercion */
uint16_t sj_find_ent_reg_id_from_double(double d);
int sj_registered_query_empty(const SjSpatialCell *begin,
                              const SjSpatialCell *end,
                              float cs, const float pos[3], float r,
                              uint16_t id, uint8_t stamp);

/* Opt 65D: Exact Pathfinder:IsClear option StringHash -> flags[0..5] slot mapper */
int sj_pathfinder_opt_hash_to_slot(uint32_t h);

/* Round 23 (Opts 66A-66C): Thread-Safe 16B-Aligned Bullet Size-Class Slab
   Allocator, Zero-Lua-API Hot Luna Thunks (7 classes), and Zero-Lua-API
   Entity:SetParent + SSO Entity:SetPrefabName + AnimState:Hide Reserve-8 */

/* Opt 66A: Thread-safe 16B-aligned 5-class slab allocator for Bullet
   (sAlignedAllocFunc @ 0x531c68 / sAlignedFreeFunc @ 0x531c60).
   Size classes: 64B, 80B, 128B, 256B, 672B (covers btDbvtNode, btCapsuleShape,
   btCompoundShape, collision algos, and 664B btRigidBody). */
#define SJ_BT_SLAB_NUM_CLASSES 5u
#define SJ_BT_SLAB_MAX_CHUNKS  64u

typedef struct SjBtSlabChunk {
  uintptr_t base;
  uintptr_t end;
} SjBtSlabChunk;

typedef struct SjBtSlabClass {
  size_t        slot_size;
  size_t        chunk_slots;
  void         *freelist;
  uint8_t      *bump;
  uint8_t      *bump_end;
  uint32_t      nchunks;
  uintptr_t     min_addr;
  uintptr_t     max_addr;
  SjBtSlabChunk chunks[SJ_BT_SLAB_MAX_CHUNKS];
} SjBtSlabClass;

typedef struct SjBtAlignedSlab {
  volatile int  lock;
  uintptr_t     global_min;
  uintptr_t     global_max;
  SjBtSlabClass cls[SJ_BT_SLAB_NUM_CLASSES];
} SjBtAlignedSlab;

int   sj_bt_slab_class_for_size(size_t size, int alignment);
void  sj_bt_slab_init(SjBtAlignedSlab *s);
void *sj_bt_slab_alloc(SjBtAlignedSlab *s, size_t size, int alignment);
int   sj_bt_slab_free(SjBtAlignedSlab *s, void *ptr);
void  sj_bt_slab_destroy(SjBtAlignedSlab *s);

/* Opt 66B: Itanium C++ pointer-to-member-function resolver (handles both
   direct and virtual member pointers + this-pointer adjustment). */
int sj_luna_resolve_mfunc(uintptr_t mfunc_raw, intptr_t adj, void *proxy,
                          uintptr_t *out_fn, void **out_this);

/* Opt 66C: Inline libstdc++ SSO fast path for cEntity::SetPrefabName (0x1a9c30).
   Returns 1 if written inline (SSO active & len <= 15), 0 to call stock 0x1a9c30. */
int sj_ent_set_prefab_sso_fast(uint8_t *ent, const char *name, uint32_t hash);

/* Round 24 (Opts 67A-67D): Fast cNetworkComponent::Serialize & Inlined
   PostSerialize, Bullet Step Pipeline (applyDamping / predictIntegratedTransform /
   createPredictiveContacts / O(N) UnionFind::sortIslands), 33-Class Zero-Lua-API
   Luna Thunks, and Direct-Bridge Round 24 (+15 verified leaves). */

/* Opt 67A: Zero-virtual-call inlined PostSerialize for 10/11 networked component
   classes (returns 1 if handled inline, 0 to call stock vtbl[0x88]/vtbl[0xb0]). */
int sj_netcomp_comp_postser_inline_r24(uint8_t *comp, uintptr_t pie_base);

/* Opt 67A: Exact Uses32BitSize check for known networked components
   (returns 1 for Net6C28/MapExplorer, 0 for the other 10 classes, -1 unknown). */
int sj_netcomp_comp_uses_u32_size_r24(const uint8_t *comp, uintptr_t pie_base);

/* Opt 67A: Write 16-bit or 32-bit length header at byte-aligned bit_ofs
   matching RakNet BitStream endianness (is_net_order==0 => big-endian). */
void sj_rm3_bitstream_write_len_hdr(uint8_t *buf, uint32_t bit_ofs,
                                    uint32_t len_bits, int is32,
                                    int is_net_order);

/* Opt 67B-1: 8-slot direct-mapped cache for powf(1.0f - damp, dt) in
   btRigidBody::applyDamping (0x36e6e0). */
#define SJ_BT_DAMP_CACHE_SIZE 8u

typedef struct SjBtDampCacheSlot {
  uint32_t damp_bits;
  uint32_t dt_bits;
  float    factor;
  uint32_t valid;
} SjBtDampCacheSlot;

typedef struct SjBtDampCache {
  SjBtDampCacheSlot slots[SJ_BT_DAMP_CACHE_SIZE];
} SjBtDampCache;

float sj_bt_damping_factor_cached(SjBtDampCache *c, float damp, float dt);

/* Opt 67B-2: Zero-angular-velocity fast path for btRigidBody::predictIntegratedTransform
   (0x36d5d0). Returns 1 if handled inline (angVel == 0), 0 to call stock. */
int sj_bt_predict_integrated_zero_angvel(const uint8_t *body, float dt,
                                         uint8_t *out_tr);

/* Opt 67B-4: O(N) path-compression + already-sorted check + counting sort
   replacing O(N log N) quicksort in btUnionFind::sortIslands (0x3c5830).
   Returns 1 on success, 0 to fall back to stock. */
typedef struct SjBtUfElem {
  int32_t m_id;
  int32_t m_sz;
} SjBtUfElem;

int sj_bt_uf_sort_islands_kernel(SjBtUfElem *elems, int n,
                                 int32_t *counts, SjBtUfElem *tmp);

/* Round 25 (Opts 68A-68D): AddComponent v2 (Network TypeID Fix + Zero-Vcall
   Inlined AttachComponent + Fast Direct Ents[guid] Lookup), AddTag v2 (Unified
   Pointer-Indexed Hash+Intern Cache + Single-Bsearch Merged Insert),
   Physics::SetShape Duplicate Inertia/MassProps/Tensor Elimination + Cached
   btCompoundShape::calculateLocalInertia, and Direct-Bridge Round 25 (+14). */

/* Opt 68A: Known component vtable -> TypeID mapper (returns 0 if unknown)
   and sorted insertion-index finder for cEntity::mComponents. */
uint32_t sj_ent_comp_vtable_to_tid_r25(uintptr_t comp_vtbl, uintptr_t pie_base);
size_t   sj_ent_attach_sorted_pos_u32(const uint32_t *tids, size_t n,
                                      uint32_t new_tid, int *out_exists);

/* Opt 68B: Unified 2048-slot pointer-indexed (hash + interned StringTable ptr)
   cache for Entity:AddTag + single-binary-search merged SBO/heap insert. */
#define SJ_TAG_ADD_CACHE_SIZE 2048u
#define SJ_TAG_ADD_CACHE_MASK (SJ_TAG_ADD_CACHE_SIZE - 1u)
#define SJ_TAG_ADD_KEY_MAX    48u

typedef struct SjTagAddSlot {
  const char *ptr;
  const char *interned;
  uint32_t    hash;
  uint32_t    len;
  char        key[SJ_TAG_ADD_KEY_MAX];
} SjTagAddSlot;

int sj_tag_add_cache_lookup_r25(const SjTagAddSlot *cache, const char *s,
                                uint32_t *out_hash, const char **out_interned);
void sj_tag_add_cache_store_r25(SjTagAddSlot *cache, const char *s, size_t len,
                                uint32_t hash, const char *interned);
/* Returns: 1 = already present (no-op), 2 = inserted inline (dirty=1),
            0 = spill/grow needed (caller falls back to 0x3463f0). */
int sj_tagset_add_merged_u32(uint8_t *tagset, uint32_t hash);

/* Opt 68C: Bit-exact CF_STATIC_OBJECT (bit 0) collisionFlags update matching
   btRigidBody::setMassProps (0x36ebe0), and bit-exact cached-AABB
   btCompoundShape::calculateLocalInertia (0x3a03e0) kernel. */
uint32_t sj_phys_setshape_fix_flags_r25(uint32_t cur_flags, float mass);
void     sj_bt_compound_calc_inertia_r25(const float local_aabb_min[3],
                                         const float local_aabb_max[3],
                                         float margin, float mass,
                                         float out_inertia[3]);

/* Round 26 (Opts 69A-69E): Direct-Bridge R26 (+6 new + upgraded PlayAnimation),
   Fused Bullet integrateTransforms/updateInertiaTensor/updateActivationState,
   EMPU v6 (Phase B Batch Awake-Add + Phase D No-Op OnRemoveEntity Skip +
   cComponentAllocator::Free Dead-Loop Bypass), Sleep Verify O(1) Cache +
   SetParent No-Op Skip + FindEntities SSE2 Register Tag Matcher, and
   Spawn R26 (CreateEntity 1-slot table + EntityProxy 32B slab +
   cTransformMotionState 80B slab + AnimState::OnAttach zero-vcall). */

/* Opt 69B-1: Zero-angVel/no-CCD fused integrateTransforms + proceedToTransform
   body kernel (skips updateInertiaTensor since basis is unchanged).
   Returns 1 if handled inline, 0 if caller must run stock predict+proceed. */
int sj_bt_integrate_body_zero_angvel_r26(uint8_t *body, float dt, int use_ccd);

/* Opt 69B-2: Identity-basis / zero-invInertiaLocal fast path for
   btRigidBody::updateInertiaTensor (0x36ed70).
   Returns 1 if handled inline, 0 to fall back to stock 0x36ed70. */
int sj_bt_update_inertia_tensor_fast_r26(uint8_t *body);

/* Opt 69B-3: Bit-exact single-body btDiscreteDynamicsWorld::updateActivationState
   kernel (0x364240..0x364420) with inlined setActivationState (0x38e530). */
void sj_bt_update_activation_body_r26(uint8_t *body, float dt,
                                      uint8_t disable_deact, float deact_time);

/* Phase D must deliver every removal to the engine in queue order. */
int sj_em_phase_d_dispatch(void *mgr, void (*notify)(void *, uint32_t));

/* Opt 69D-3: Single-pass SSE2 register-resident tag matcher for Sim::FindEntities
   (loads each 4-tag chunk of etags once and compares against pre-splatted
   must/cant/oneof vectors in XMM registers). */
int sj_find_ent_match_tags_sse2_r26(const uint32_t *etags, uint32_t ecnt,
                                    const uint32_t *must, uint32_t n_must,
                                    const uint32_t *cant, uint32_t n_cant,
                                    const uint32_t *oneof, uint32_t n_oneof);

/* Returns count of sj_dst_opt_on_lua_close() invalidation cycles (unit test). */
uint32_t sj_dst_opt_lua_close_reset_count(void);

/* Round 27 (Opts 70A-70E): Bullet Physics Wave 5 (predictUnconstrainedMotion
   zero-damping/cached-damping + parallel fused dispatchAllCollisionPairs +
   root-entity fast UpdateEntityPosition + SSE2 btDbvtBroadphase cleanup loop),
   EMPU v7 (Phase D Loop 2 dead chunk-walk bypass + SpatialHash 48B RB-node
   slab + fast OnEntityWake/PostFlush), Pre-Flush NetVar Zero-Cache + Pristine
   Tail-Pop + Cached MT/MRU, Luna Thunk v2 (cached registry MT Node* + zero-
   stack-shift Entity fast paths), and Direct-Bridge R27. */

/* Opt 70A-1: Single-body predictUnconstrainedMotion fast path (0x364150):
   skips powf when linDamp==0, memoizes non-zero linDamp in SjBtDampCache,
   and inlines zero-angVel predictIntegratedTransform.
   Returns 1 if handled inline, 0 if caller must run stock applyDamping+predict. */
int sj_bt_predict_unconstrained_body_r27(uint8_t *body, float dt,
                                         SjBtDampCache *dc);

/* Opt 70A-3: Guard kernel for cEntityManager::UpdateEntityPosition (0x1bb060)
   root-entity fast path (same-cell SpatialHash O(1) + inline tag check +
   dist_sq <= 1.0f check). Returns 1 if safe to fast-path, 0 for stock. */
int sj_em_update_pos_can_fast_r27(const uint8_t *ent, uint8_t em_wake_enabled,
                                  float dx, float dy, float dz);

/* Opt 70A-4: SSE2 AABB overlap test matching btDbvtBroadphase cleanup loop
   (0x3949ff..0x394a3d `comiss; jb`) bit-for-bit including NaN semantics.
   Returns 1 iff overlapping on X,Y,Z (keep pair); 0 if separated/NaN (remove). */
int sj_bt_dbvt_aabb_overlap_sse2_r27(const float a_min[4], const float a_max[4],
                                     const float b_min[4], const float b_max[4]);

/* Opt 70A-4: Branchless modular increment replacing `idiv` in dbvt cleanup. */
int32_t sj_bt_dbvt_next_idx_r27(int32_t idx, int32_t cnt);

/* Opt 70C: Pre-flush NetVar zero-cache guard (skip SjEntNetCache alloc while
   owner[0x1aa] == 0 and no existing cache) & O(1) pristine tail-pop from
   dirty_nv_vec. */
int sj_nv_preflush_should_skip_cache_r27(uint8_t post_flushed,
                                         int has_existing_cache);
int sj_nv_pristine_tail_pop_r27(void **q_beg, void ***q_end_ptr,
                                const void *ent);

/* Opt 70D: Mutation-safe validation kernel for cached Luna registry MT Node*.
   Returns 1 iff cached Node* still matches (reg_tab, hmask, cn_str, mt). */
int sj_luna_cached_mt_valid_r27(const void *reg_tab, const void *cached_reg_tab,
                                uint32_t reg_hmask, uint32_t cached_reg_hmask,
                                const void *cached_node,
                                const void *node_key_str, const void *cn_str,
                                int node_val_istab, const void *node_val_tab,
                                const void *mt);

/* Opt 70E: Direct-Bridge Entity:Retire Lua-reentry safety guard:
   returns 1 iff entity has no cNetworkComponent, no children, and no followers
   (mathematically proven zero Lua re-entry inside 0x1acac0). */
int sj_dir_ent_retire_is_nonreentrant_r27(const void *netcomp,
                                          const void *ch_beg, const void *ch_end,
                                          const void *fl_beg, const void *fl_end);

/* Round 28 (Opts 71B-71F + 71A-Part1):
   - Opt 71B: EMPU Phase A overhaul (g_ew_verified_ok fix, zero-Lua-API
     OnPhysicsWake skip via sj_phys_can_skip_cb_readonly, hoisted
     ServerSleepPred::operator() 0x2747c0 client snapshot, cEntity::SetSleeping
     wake OnWake-noop 0x06ea00 skip).
   - Opt 71C: Bullet bulk-flush m_deferedcollide (bp[0x11d]) + 4-thread parallel
     SSE2 collideTV with inline group/mask filter & prev_gid dedup + 128-color
     giant-island constraint solver.
   - Opt 71D: NetVar 64B event-string slab (15 < len <= 63, all 15 dtor0+dtor1
     hooked), 1-entry same-GUID entity cache in sj_dir_nv_ctor_common, and
     cached strlen in SjCstrHashSlot.
   - Opt 71E: RM3 full-pipeline (PostSerialize clean-replica O(1) skip, initial-
     sync Serialize support, zero-alloc stack-buffered cEntity::SerializeTags
     0x1aa7e0, and fast reset-BitStream copy in SendSerializeIfChanged).
   - Opt 71F: Variadic Physics:SetCollisionMask(1..6) metatable packer + 2-arg
     Direct-Bridge, net_entity fast paths (value/set(nil)/set_local(nil)), and
     FindEntities reusable scratch buffer. */

/* Opt 71B: Hoisted ServerSleepPred::operator() (0x2747c0) client snapshot &
   exact distance/vismask evaluator matching 0x2747c0 + 0x1b2a40. */
#define SJ_FLUSH_CLIENT_SNAP_MAX 64u

typedef struct SjFlushClientEntry {
  const void *player_ent;
  float       px;
  float       pz;
  uint64_t    client_bit;
} SjFlushClientEntry;

typedef struct SjFlushClientSnap {
  int                valid;
  uint32_t           count;
  SjFlushClientEntry entries[SJ_FLUSH_CLIENT_SNAP_MAX];
} SjFlushClientSnap;

int sj_server_sleep_pred_eval_r28(const SjFlushClientSnap *snap,
                                  const void *ent,
                                  const void *root_ent,
                                  float root_x, float root_z,
                                  int has_net,
                                  uint64_t cur_vismask,
                                  uint8_t cur_sleeping,
                                  int (*is_descendant_of)(const void *ent, const void *anc),
                                  uint64_t *out_awake_mask,
                                  uint8_t *out_should_sleep);

/* Opt 71C-1: Stack-based SSE2 btDbvt::collideTV query matching createProxy
   (0x393540..0x393790) + addOverlappingPair filter (0x397540) + prev_gid dedup.
   Returns number of overlapping colliding proxies written (capped at max_out;
   returns -1 on stack overflow requiring caller fallback). */
int sj_bt_dbvt_collide_tv_sse2_r28(const uint8_t *root,
                                   const uint8_t *self_proxy,
                                   const uint8_t *self_leaf,
                                   const float q_min[4],
                                   const float q_max[4],
                                   int32_t prev_gid,
                                   int check_filter,
                                   void **out_other_proxies,
                                   int max_out);

/* Opt 71C-2: 128-color giant-island constraint solver plan & colorer. */
#define SJ_BT_SOLVER_MAX_COLORS_128 128u

typedef struct SjBtColorPlan128 {
  int32_t n_colors;
  int32_t color_off[SJ_BT_SOLVER_MAX_COLORS_128 + 1u];
  int32_t overflow_off;
  int32_t overflow_cnt;
  int32_t fric_overflow_cnt;
} SjBtColorPlan128;

int sj_bt_color_constraints_128_r28(int32_t n_bodies, const uint8_t *is_dyn,
                                    int32_t n_contacts,
                                    const int32_t *c_body_a,
                                    const int32_t *c_body_b,
                                    int32_t n_frics,
                                    const int32_t *f_contact_idx,
                                    int32_t *out_contact_order,
                                    int32_t *out_c_fric0,
                                    int32_t *out_c_fric1,
                                    int32_t *out_fric_overflow,
                                    SjBtColorPlan128 *out_plan);

/* Opt 71D: 64B slab libstdc++ __cxx11::basic_string writer/freer & cached strlen. */
int    sj_nv_evstr_write_long_r28(uint8_t *nv, SjSlabPool *slab,
                                  const char *ev, size_t evlen);
int    sj_nv_evstr_free_if_slab_r28(uint8_t *nv, SjSlabPool *slab);
size_t sj_cstr_len_cached_r28(SjCstrHashSlot *cache, const char *s);

/* Opt 71E-1: Clean-replica PostSerialize O(1) skip decision kernel. */
int sj_netcomp_postser_can_skip_clean_r28(uint32_t last_mode, uint32_t bs_bits,
                                          uint8_t tag_dirty,
                                          uint8_t nv_ever_dirty);

/* Opt 71E-3: Zero-alloc bit-exact cEntity::SerializeTags (0x1aa7e0) encoder
   writing into caller's bit buffer (bit_pos updated in-place).
   Returns 0/1 matching stock SerializeTags return value, or -1 if >63 tags. */
int sj_ent_serialize_tags_encode_r28(const uint32_t *cur, uint32_t n_cur,
                                     const uint32_t *prev, uint32_t n_prev,
                                     int has_prev_vec,
                                     uint8_t dirty_flag, uint8_t ever_tags_bit,
                                     uint8_t full_sync, int is_net_order,
                                     uint8_t *out_buf, uint32_t out_cap_bits,
                                     uint32_t *io_bit_pos);

/* Opt 71E-4: Fast byte-aligned Reset+Copy for RakNet::BitStream when dst is
   reset (dst_bits==0) and src_read_off==0 with sufficient dst capacity.
   Returns 1 if copied inline, 0 to fall back to stock BitStream::Write. */
int sj_bs_fast_copy_reset_r28(uint8_t *dst_data, uint32_t dst_alloc_bits,
                              uint32_t *dst_bits_used, uint32_t *dst_read_off,
                              const uint8_t *src_data, uint32_t src_bits_used,
                              uint32_t *src_read_off);

/* Opt 71F-1: Variadic Physics:SetCollisionMask (1..6 masks) combiner. */
int16_t sj_phys_pack_coll_mask_r28(const uint32_t *masks, int count);

/* Opt 71A-Part2: Direct-Bridge Entity:Add* (x9), Sim:CreateEntity,
   Entity:SetParent(parent_ent), and net_entity:set(inst)/set_local(inst)
   pure pre-mutation safety & decision kernels. */
int sj_dir_addcomp_precheck_r28(int has_ents_tab, int ents_has_mt,
                                int has_inst_tab, int can_setstr,
                                int has_mt_ref, int has_factory_clist);
int sj_dir_createent_precheck_r28(int has_ents_tab, int ents_has_mt,
                                  uint32_t next_guid, int can_setint,
                                  int has_mt_ref, int has_str_entity);
int sj_dir_setparent_decide_r28(const void *ent, const void *cur_parent,
                                const void *new_parent, uint8_t pre_flush_flag);
uint64_t sj_nv_entity_extract_netid_r28(const uint8_t *ent);

/* Round 29 (Opts 72A-72D): Bullet Physics R29, EMPU/EMWU Flush R29,
   SimProxy::SpawnPrefab Luna R29, SetParent Post-Flush & Defer-BP R29 */

/* Opt 72A-1: Zero-work worker-pool wake gate for Opt 70A-2 fused dispatch.
   Returns 0 (all sleeping -> skip), 1 (run serial fused on main thread),
   or 2 (run parallel across worker pool). */
int sj_bt_dispatch_choose_mode_r29(int pair_count, int any_awake,
                                   int mt_min_pairs);

/* Opt 72A-2: Per-island constraint isolation (marks only islands containing
   at least one btTypedConstraint as serial, keeping all others parallel).
   Returns number of newly marked islands. */
int sj_bt_mark_constraint_islands_r29(const int32_t *constraint_island_ids,
                                      int n_cons,
                                      const int32_t *island_ids,
                                      uint8_t *has_kin_flags,
                                      size_t n_islands);

/* Opt 72A-4: Fast translation-only 4x4 local/world + inverse matrix update
   for parentless/childless rigid bodies during synchronizeMotionStates.
   Returns 1 if updated inline, 0 to fall back to stock cTransformComponent::SetPosition. */
int sj_bt_transform_translate_only_r29(uint8_t *tr, const float pos[3],
                                       float out_old_wpos[3]);

/* Opt 72A-5: Parallel giant-island convertContacts merge helpers. */
void sj_bt_merge_worker_deltas_r29(uint8_t *main_bodies,
                                   const uint8_t *const *worker_bodies,
                                   int nw, int32_t n_bodies);
void sj_bt_merge_worker_frics_r29(uint8_t *dst_frics, const uint8_t *src_frics,
                                  int32_t n_frics, int32_t contact_base_off);

/* Opt 72B-1: 64-slot direct-mapped (cx, cz) SpatialHash cell hash cache. */
#define SJ_SH_CELL_HT64_SIZE 64u
#define SJ_SH_CELL_HT64_MASK (SJ_SH_CELL_HT64_SIZE - 1u)

typedef struct SjShCellHt64Slot {
  const void *sh;
  const SjSpatialCell *beg;
  const SjSpatialCell *end;
  const SjSpatialCell *cell;
  int32_t cx;
  int32_t cz;
} SjShCellHt64Slot;

typedef struct SjShCellHt64 {
  SjShCellHt64Slot slots[SJ_SH_CELL_HT64_SIZE];
} SjShCellHt64;

const SjSpatialCell *sj_sh_cell_ht64_find_r29(SjShCellHt64 *ht, const void *sh,
                                              const SjSpatialCell *beg,
                                              const SjSpatialCell *end,
                                              int32_t cx, int32_t cz);

/* Opt 72B-2: Bit-exact ReplicaManager3::SetVisibilityMask (0x27dc80) ctzll +
   empty-list remove elision planner. Writes bit indices to remove/insert. */
void sj_rm3_vismask_plan_r29(uint64_t new_mask, uint64_t changed_bits,
                             const uint32_t slot_sizes[64],
                             int *out_rem_bits, int *out_n_rem,
                             int *out_ins_bits, int *out_n_ins);

/* Opt 72C: SimProxy::SpawnPrefab nil-tail arg validator (pure decision kernel). */
int sj_sim_spawnprefab_args_ok_r29(int nargs, int arg0_is_str,
                                   int tail_all_nil, int sim_state);

/* Opt 72D-1: Post-flush Entity:SetParent safe direct-C++ decision kernel.
   Returns 0 (no-op), 1 (safe direct C++ 0x1ad610), or -1 (bail to stock). */
int sj_dir_setparent_decide_r29(const void *ent, const void *cur_parent,
                                const void *new_parent,
                                uint8_t in_pending_add,
                                uint8_t in_spatial_hash,
                                uint8_t can_sleep,
                                uint8_t is_sleeping,
                                int has_children);

/* Round 30 (Opts 73A-73E): Physics Mask In-Place R30, FindEntities v4 R30,
   EMPU/EMWU R30, Bullet Barrier/Coloring/Fused Giant R30, Direct-Bridge R30 */

/* Opt 73A: Bullet broadphase filter equivalence & in-place bit-diff planner. */
int sj_phys_mask_pair_matches_r30(int16_t g0, int16_t m0, int16_t g1, int16_t m1);
int sj_phys_mask_inplace_plan_r30(int16_t old_grp, int16_t old_msk,
                                  int16_t new_grp, int16_t new_msk,
                                  int *out_bits_cleared, int *out_bits_added);

/* Opt 73B: 3-pass IEEE-754 non-negative float dist2 radix sort + 64-slot
   direct-mapped tag-table cache for SimProxy::FindEntities. */
void sj_find_ent_radix_sort_r30(SjFindEntItem *items, size_t n);

#define SJ_FE_TAG_TAB_HT64_SIZE 64u
#define SJ_FE_TAG_TAB_HT64_MASK (SJ_FE_TAG_TAB_HT64_SIZE - 1u)

typedef struct SjFeTagTabHt64 {
  SjFeTagTabSlot slots[SJ_FE_TAG_TAB_HT64_SIZE];
} SjFeTagTabHt64;

int sj_fe_tag_tab_ht64_lookup_r30(const SjFeTagTabHt64 *cache,
                                  const void *tab,
                                  uint32_t asize, uint32_t n_elems,
                                  const void *const *str_ptrs,
                                  const uint32_t *str_hashes,
                                  const uint32_t *str_lens,
                                  uint32_t *out_tags, uint32_t *out_cnt,
                                  uint32_t max_tags);
void sj_fe_tag_tab_ht64_insert_r30(SjFeTagTabHt64 *cache,
                                   const void *tab,
                                   uint32_t asize, uint32_t n_elems,
                                   const void *const *str_ptrs,
                                   const uint32_t *str_hashes,
                                   const uint32_t *str_lens,
                                   const uint32_t *tags, uint32_t n_tags);

/* Opt 73C-2: Phase A -> Phase B deferred AddToAwakeList gate. */
int sj_empu_should_defer_add_awake_r30(int in_flush_phase_a,
                                       int phase_b_batch_ok,
                                       uint8_t ent_flushed_1aa);

/* Opt 73D: 128-color constraint colorer with small-color coalescing into overflow. */
int sj_bt_color_constraints_128_min_r30(int32_t n_bodies,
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
                                        SjBtColorPlan128 *out_plan);

/* Opt 73E: toarrayornil trailing-nil trim length helper. */
int sj_toarrayornil_trim_len_r30(const uint8_t *is_nil_flags, int top);

/* Round 31 (Opts 74A, 74B, 74C, 74D, 74F): EMWU Pre-Flush Side-Buffer,
   Bullet Classified-Child Sync & Lock-Free Slab, EMPU Phase D RM3 Batch
   Compaction, FindEntities Packed Cell Cache + 64-Bit Tag Bloom, EMPU Phase A
   Hinted RB-Tree Insert & SetSleeping Awake-Loop Skip */

/* Opt 74A: Per-tick O(1)-reset pre-flush dirty event side-buffer. */
#define SJ_PREFLUSH_EV_MAX_R31  32768u
#define SJ_PREFLUSH_HT_SIZE_R31 8192u
#define SJ_PREFLUSH_HT_MASK_R31 (SJ_PREFLUSH_HT_SIZE_R31 - 1u)

typedef struct SjPreflushEvNodeR31 {
  uint8_t *nv;
  int32_t  next; /* -1 = end */
} SjPreflushEvNodeR31;

typedef struct SjPreflushEntSlotR31 {
  uint8_t *ent;
  int32_t  head;
  uint32_t gen;
} SjPreflushEntSlotR31;

typedef struct SjPreflushDirtyBufR31 {
  SjPreflushEntSlotR31 ht[SJ_PREFLUSH_HT_SIZE_R31];
  SjPreflushEvNodeR31  nodes[SJ_PREFLUSH_EV_MAX_R31];
  uint32_t             node_cnt;
  uint32_t             ent_cnt;
  uint32_t             gen;
  int                  overflowed;
} SjPreflushDirtyBufR31;

void sj_preflush_buf_reset_r31(SjPreflushDirtyBufR31 *buf);
int sj_preflush_buf_record_r31(SjPreflushDirtyBufR31 *buf, uint8_t *ent,
                               uint8_t *nv, int *out_already_queued);
int32_t sj_preflush_buf_find_head_r31(const SjPreflushDirtyBufR31 *buf,
                                      const uint8_t *ent);

/* Opt 74B: Classified-child passthrough validator & lock-free slab toggle. */
int sj_ent_children_all_classified_r31(const uint8_t *ent);
void sj_bt_slab_set_workers_active_r31(int active);

/* Opt 74C: O(N) two-pointer sorted OrderedList compaction removing sorted_reps. */
size_t sj_rm3_ol_compact_sorted_r31(SjOrderedPair *arr, size_t n,
                                    void *const *sorted_reps, size_t n_reps);

/* Opt 74D: 64-bit 2-bit-per-tag bloom filter for packed FindEntities cell cache. */
uint64_t sj_fe_tag_bloom_hash_r31(uint32_t tag_hash);
uint64_t sj_fe_tags_bloom_mask_r31(const uint32_t *tags, uint32_t n);
int sj_fe_bloom_may_match_r31(uint64_t ent_bloom, uint64_t must_bloom,
                              uint64_t oneof_bloom, uint32_t n_oneof);

/* Opt 74F-1: O(1) hinted RB-tree lookup for monotonically ascending keys. */
void *sj_sh_rbtree_find_hinted_r31(void *header, const void *key,
                                   void *hint_node, int *out_ins_left,
                                   int *out_found);

/* Round 33 (Opt 74E + Idle-Frame Pre-Fault Reserve Refill) */
void sj_map_tile_coords_pack_r33(float rx, float rz, double out[2]);
void sj_map_tile_xy_pack_r33(int32_t tx, int32_t ty, double out[2]);
int sj_dir_addcomp_precheck_r33(int ents_tab_ok, int ents_has_mt,
                                int inst_tab_ok, int can_norehash,
                                int allow_nothrow_rehash, int mt_ref_ok,
                                int mgr_cache_ok, int *out_need_rehash);
int sj_idle_prefault_should_run_r33(int enabled, uint64_t frame_elapsed_ns,
                                    uint32_t frames_since_refill, int init_done,
                                    uint64_t max_frame_ns,
                                    uint32_t cadence_frames);

/* Round 34B (Opts 75A..D) */
#define SJ_GCSTR_HASH_CACHE_SIZE_R34 1024u
#define SJ_GCSTR_HASH_CACHE_MASK_R34 (SJ_GCSTR_HASH_CACHE_SIZE_R34 - 1u)
#define SJ_GCSTR_HASH_KEY_MAX_R34    44u

typedef struct SjGcstrHashSlotR34 {
  const void *gs;
  uint32_t    lj_hash;
  uint32_t    len;
  uint32_t    klei_hash;
  char        key[SJ_GCSTR_HASH_KEY_MAX_R34];
} SjGcstrHashSlotR34;

void *sj_ent_dense_pad_get_r34(const uint8_t *ent, void *const *dense,
                               uint32_t dense_used);
int sj_set_pristine_can_skip_nv_r34(uint64_t node_count, uint8_t ever_dirty,
                                    uint8_t cur_dirty);
int sj_rm_gen_stamp_is_present_r34(const uint8_t *replica, uint32_t cur_gen);
uint32_t sj_gcstr_hash_cache_lookup_r34(SjGcstrHashSlotR34 *cache,
                                        const void *gs_ptr, uint32_t lj_hash,
                                        uint32_t len, const char *s);

uint32_t sj_fe_pos_epoch_idx_r34(int32_t cx, int32_t cz);
int sj_fe_bloom_add_tag_r34(uint64_t *added_bloom, uint64_t *global_epoch,
                            uint32_t tag_hash);
uint64_t sj_fe_bloom_eff_r34(uint64_t ent_bloom, uint64_t added_bloom);
int sj_postupdate_should_use_ent_driven_r34(size_t fcnt, size_t total_pool_ents,
                                            int only_sound_follower,
                                            int n_active_pools);

typedef struct SjRm3PreSerDirtyR34 {
  void   **items;
  uint32_t cnt;
  uint32_t cap;
  int      any_set;
  int      overflow;
} SjRm3PreSerDirtyR34;

void sj_rm3_preser_record_r34(SjRm3PreSerDirtyR34 *st, void *rep);
void sj_rm3_preser_remove_r34(SjRm3PreSerDirtyR34 *st, void *rep);
uint32_t sj_rm3_preser_drain_r34(SjRm3PreSerDirtyR34 *st,
                                 void *const *all_reps, uint32_t all_cnt);

double sj_sim_realtime_ms_r34(int64_t ticks);
void sj_pf_tile_index_pack_r34(int32_t tx, int32_t tz, double out[2]);
int sj_klei_malloc_can_fast_r34(uint8_t track_flag);

/* Round 36 / Round 6 DST Audit unit-test exports */
int  sj_ent_cache_has_pending_events(const SjEntNetCache *c,
                                     uint64_t node_count, int evfast_on);
void sj_ent_cache_on_mark_all_dirty(SjEntNetCache *c);

#endif /* STARVEJIT_OPT_UNIT_TEST */

#endif /* SJ_DST_OPT_LINUX_H */
