/*
** StarveJIT Win64 DST Dedicated Server C++ Engine Optimizations
** (dontstarve_dedicated_server_nullrenderer_x64.exe — Build 765779, PE64/MSVC)
**
** Verified against Build 765779:
**   TimeDateStamp       = 0x6b0f53a4
**   SizeOfImage         = 0x006d4000
**   AddressOfEntryPoint = 0x0043a0ac
**   ImageBase           = 0x140000000
**
** Wave 1–8 Optimizations (full Linux-Server parity through R34B; zero
** network protocol changes, zero Lua edits):
**   Opt 1:  Bullet Physics 5-layer fix
**             - O(degree) per-proxy adjacency index (btHashedOverlappingPairCache)
**             - btDbvtBroadphase::m_deferedcollide = 1 (ctor + resetPool)
**             - PhysicsComponent::Deserialize 0xac -> 0xb0 typo fix
**             - btDiscreteDynamicsWorld::stepSimulation substep cap
**             - 16B-aligned multi-class lock-free slab allocator (.data swap)
**   Opt 2:  Per-frame JIT compile budget reset at cSimulation::UpdateGC
**   Opt 3:  SSE2 Matrix4x4::Multiply & Matrix4x4::Transpose
**   Opt 4:  Branchless inline ASCII Klei StringHash (replaces IAT tolower loop)
**   Opt 5:  cEntityManager::PostUpdateComponents O(1) filter + noop skip
**   Opt 6:  cEntityManager::GetEntityByGUID fast binary search (no ScopedProfile)
**   Opt 7:  Zero-copy SpatialHash::QueryCircle (both cached & raw visitors)
**           + 64-slot direct-mapped (cx, cz) cell hash cache (SjSrvShCellHt64)
**   Opt 8:  SimProxy::FindEntities v5 fast path (column-wise SpatialHash scan,
**           64-bit 2-bit/tag Bloom filter + 64-slot 32B packed cell snapshot
**           cache with mutation-safe epoch, SSE2 XMM register-resident tag
**           matcher, 4-pass 8-bit LSD radix sort, 8-ahead prefetched direct
**           Ents gather, and dead 2nd query elimination)
**   Opt 9:  Zero-Lua-API Luna<T>::thunk cached-metatable Node* dispatch (33 server
**           proxy & net_* classes, coroutine/ABA-safe + zero-stack-shift Entity,
**           net_entity, Sim:SpawnPrefab, Sim:FindEntities, and
**           Physics:SetCollisionMask inline fast paths)
**   Opt 10: Win64 Direct-Bridge (251 verified zero-Lua-reentry C++ leaves
**           across 28 classes, incl. PlayAnimation/PlaySound 2..3-arg,
**           HasAnyTag/HasAllTags 1..3-tag, guarded Entity:Retire, post-flush
**           Entity:SetParent(ent|nil), net_entity:set/set_local(nil),
**           SJ_DRET_NUM2 Map:GetTileCoordsAtPoint/GetTileXYAtPoint/GetSize/
**           GetWorldSize & Pathfinder:GetPathTileIndexFromPoint,
**           Sim:GetRealTime, Physics:ClearLocalCollisionMask/SetLocalCollisionMask,
**           Map:GetTileCenterPoint/TileVisited, Pathfinder:HasStaticHoppable/
**           AddWall/RemoveWall, Entity:SetSelected/CanPredictMovement,
**           GCstr-aware 1024-slot flat string hash cache, and
**           zero-throw Sim:CreateEntity SJ_DRET_UDATA, Opt 64A guarded)
**   Opt 11: Win32 mmap ZIP EOCD/CD O(1) index + reusable LLP64 zlib z_stream
**           engine (verified against DST's statically linked zlib 1.2.3)
**   Opt 12: cAnimManager::FindBuild & FindAnim self-verifying O(1) index caches
**   Opt 13: Fast C++ proxy & Lua C paths (9 hooks): EntityProxy::HasAnyTag/
**           HasAllTags/SetParent, PhysicsProxy::SetCollisionMask,
**           PathfinderProxy::IsClear, SimProxy::FindEntities_Registered,
**           MapProxy::GetTileCoordsAtPoint/GetTileXYAtPoint, and toarrayornil
**   Opt 14: RM3 v4 Full Serialization Pipeline:
**             - Connection_RM3::SendSerializeIfChanged 11-class clean-entity skip
**               + fast byte-aligned BitStream::Write(BitStream*) copy (4 sites)
**             - cNetworkComponent::Serialize incremental & initial full-sync
**               clean-component skip & deferred trailing-zero-header elimination
**             - cNetworkComponent::PostSerialize O(1) clean-replica skip +
**               zero-virtual-call inlined bit-clears for 10/11 component classes
**             - Zero-alloc bit-exact cEntity::SerializeTags encoder
**   Opt 15: cEntityManager::Update & WallUpdate O(1) noop pool skip
**   Opt 16: NetVar scalar + net_string fast set/set_local (nv-lua-set-fast)
**   Opt 17: Bullet Step Pipeline Fast (bullet-step-fast):
**             - btRigidBody::applyDamping zero-damping skip + bit-exact powf cache
**             - btRigidBody::predictIntegratedTransform zero-angVel fast path
**             - btDiscreteDynamicsWorld::createPredictiveContacts CCD pre-check
**             - btUnionFind::sortIslands O(N) counting sort + already-sorted check
**   Opt 18: Bullet Integration & Activation Fast (bt-integ-fast):
**             - Fused btDiscreteDynamicsWorld::integrateTransforms (zero-angVel/
**               no-CCD inline origin += linVel*dt + proceedToTransform + prefetch)
**             - btRigidBody::updateInertiaTensor identity-basis fast path
**             - btDiscreteDynamicsWorld::updateActivationState fused loop +
**               inlined setActivationState + prefetch
**   Opt 19: Physics SetShape & Compound Inertia Fast (phys-setshape-fast):
**             - cPhysicsComponent::SetShape duplicate calculateLocalInertia /
**               setMassProps / updateInertiaTensor elimination (inline CF_STATIC_OBJECT)
**             - btCompoundShape::calculateLocalInertia cached AABB/margin fast path
**   Opt 20: Bullet Physics Wave 5 (bt-phys-w5):
**             - btDiscreteDynamicsWorld::predictUnconstrainedMotion powf skip+memo
**             - cEntityManager::UpdateEntityPosition root fast path + O(1) same-cell
**               SpatialHash::UpdateEntityPosition short-circuit
**             - btDbvtBroadphase SSE2 AABB cleanup loop (eliminates idiv)
**   Opt 21: Physics In-Place Collision Mask/Group Update (phys-mask-inplace):
**             - cPhysicsComponent::SetCollisionMask/SetCollidesMask/SetCollisionGroup
**               in-place btBroadphaseProxy filter update + O(degree) adjacency removal
**               + stack-based SSE2 btDbvt::collideTV incremental pair insertion
**   Opt 22: Bullet SynchronizeMotionStates Fast (bt-sync-motion-fast):
**             - btDiscreteDynamicsWorld::synchronizeMotionStates stationary-body skip
**               + inline translation-only 4x4 affine local/world/inverse matrix update
**   Opt 23: ReplicaManager3::SetVisibilityMask Fast (rm3-vismask-fast):
**             - ctzll bit iteration + empty OrderedList (slot+0x08 == 0) remove elision
**   Opt 24: Direct-Bridge SJ_DRET_NUM2 Promotion (Opt 74E-1):
**             - Map:GetTileCoordsAtPoint & Map:GetTileXYAtPoint promoted to
**               SJ_DRET_NUM2 pure read-only leaves (243 -> 245 Direct-Bridge leaves)
**   Opt 25: Classified-Child Passthrough (Opt 74B-1):
**             - Transformless/lightless classified children pass through inline
**               bt-sync-motion-fast (Opt 22) & UpdateEntityPosition (Opt 20)
**   Opt 26: FindEntities v5 Tag Bloom + Packed Cell Snapshot Cache (Opt 74D-2):
**             - 64-bit 2-bit/tag bloom filter + 64-slot 32B packed cell snapshot
**               cache with mutation-safe epoch hooks (AddTag, RemoveTag,
**               UpdateCachedPos, FlushPending, UpdateEntityPos, SpatialHash)
**   Opt 27: Zero-Stack-Shift Luna Dispatch Expansion (Opt 74D-1):
**             - SimProxy:FindEntities & Physics:SetCollisionMask inline in LunaThunk
**   Opt 28: No-Bailout Rehash & Idle-Frame Pre-Fault Reserve (Opt 74E-2/3):
**             - Pre-rehash decision kernel for starvejit_tab_setstr_udata_nothrow
**             - Idle-frame VM 64 KB slab pre-fault reserve refill at UpdateGC
**
** Every target RVA, prologue byte sequence, vtable slot, and .data function
** pointer is verified before patching a single byte. Any mismatch cleanly
** skips that optimization without crashing.
*/

#ifndef SJ_DST_OPT_WIN64_SERVER_H
#define SJ_DST_OPT_WIN64_SERVER_H

#include <stddef.h>
#include <stdint.h>

struct lua_State;

typedef void (*sj_dst_opt_srv_log_fn)(const char *fmt, ...);

/* Expected PE TimeDateStamp values for DST Build 765779 (Win64). */
#define SJ_DST_WIN64_SRV_TIMESTAMP_765779 0x6b0f53a4U
#define SJ_DST_WIN64_CLI_TIMESTAMP_765779 0x6b0f537aU

typedef void (*sj_dst_opt_sim_gc_cb_fn)(void *sim, struct lua_State *L);

/* Install verified unified Win64 DST Engine C++ optimizations (supports BOTH
   dontstarve_dedicated_server_nullrenderer_x64.exe and dontstarve_steam_x64.exe).
   If L_or_null is non-NULL, also registers Win64 Direct-Bridge C++ leaf
   intrinsics on that Lua state. */
void sj_dst_opt_win64_engine_init(uintptr_t exe_base, uint32_t timestamp,
                                  int is_client, struct lua_State *L_or_null,
                                  sj_dst_opt_srv_log_fn log_fn);

/* Backwards-compatible server/auto-profile wrapper around sj_dst_opt_win64_engine_init. */
void sj_dst_opt_win64_server_init(uintptr_t exe_base, uint32_t timestamp,
                                  struct lua_State *L_or_null,
                                  sj_dst_opt_srv_log_fn log_fn);

/* Client-only coordination hooks used by sj_dst_opt_win64.c (Opt 3 / Opt 2):
   - Register per-frame cSimulation::UpdateGC callback (tracks g_pace_sim).
   - Notify unified Opt 2/23 visibility hook after ~ReplicaManager3 finishes.
   - Query whether Opt 31 already verified & detoured RM3 deref helpers. */
void sj_dst_opt_win64_server_set_sim_gc_cb(sj_dst_opt_sim_gc_cb_fn cb);
typedef void (*sj_dst_opt_chunk_load_cb_fn)(struct lua_State *L);
void sj_dst_opt_win64_server_set_chunk_load_cb(sj_dst_opt_chunk_load_cb_fn cb);
void sj_dst_opt_win64_server_on_rm3_dtor(void);
int  sj_dst_opt_win64_server_rm3_deref_hooks_active(void);

/* Register verified Win64 Direct-Bridge C++ leaf intrinsics on a newly created
   Lua state (no-op if disabled or server binary was not verified).
   Also purges stale Lua/GC caches for ABA safety. Returns registered count. */
int sj_dst_opt_win64_server_register_direct(struct lua_State *L);

/* Purge all cached Lua/GC pointers associated with a closing lua_State
   (ABA safety across lua_close / lua_newstate heap reuse). */
void sj_dst_opt_win64_server_on_lua_close(struct lua_State *L);

/* =========================================================================
** Unit-Testable Pure Kernels (exposed under STARVEJIT_WIN64_SRV_UNIT_TEST)
** ========================================================================= */
#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST

/* MSVC 32-byte std::vector<T*, KleiAllocator> layout */
typedef struct SjMsvcPtrVec {
  void  *alloc_proxy; /* +0x00 */
  void **begin;       /* +0x08 */
  void **end;         /* +0x10 */
  void **cap;         /* +0x18 */
} SjMsvcPtrVec;

/* MSVC 40-byte SpatialHash cell layout */
typedef struct SjMsvcSpatialCell {
  int32_t      cx;    /* +0x00 */
  int32_t      cz;    /* +0x04 */
  SjMsvcPtrVec ents;  /* +0x08..+0x27 */
} SjMsvcSpatialCell;

/* Win64 LLP64 zlib 1.2.3 z_stream (88 bytes = 0x58; uLong is 4 bytes!) */
typedef struct SjZStreamWin64 {
  const uint8_t *next_in;   /* +0x00 */
  uint32_t       avail_in;  /* +0x08 */
  uint32_t       total_in;  /* +0x0c */
  uint8_t       *next_out;  /* +0x10 */
  uint32_t       avail_out; /* +0x18 */
  uint32_t       total_out; /* +0x1c */
  char          *msg;       /* +0x20 */
  void          *state;     /* +0x28 */
  void          *zalloc;    /* +0x30 */
  void          *zfree;     /* +0x38 */
  void          *opaque;    /* +0x40 */
  int32_t        data_type; /* +0x48 */
  uint32_t       adler;     /* +0x4c */
  uint32_t       reserved;  /* +0x50 */
  uint32_t       pad54;     /* +0x54 */
} SjZStreamWin64;

/* Opt 1A: Bullet O(degree) adjacency index */
typedef struct SjSrvAdjLink {
  int32_t prev;
  int32_t next;
} SjSrvAdjLink;

typedef struct SjSrvUidSlot {
  int32_t uid;
  int32_t head;
  uint8_t used;
} SjSrvUidSlot;

typedef struct SjSrvBtAdj {
  SjSrvAdjLink *links;
  int32_t       links_cap;
  SjSrvUidSlot *map;
  uint32_t      map_cap;
  uint32_t      map_mask;
  uint32_t      map_count;
  int32_t       tracked_size;
  int           valid;
} SjSrvBtAdj;

void    sj_srv_adj_init(SjSrvBtAdj *adj);
void    sj_srv_adj_free(SjSrvBtAdj *adj);
void    sj_srv_adj_clear(SjSrvBtAdj *adj);
int     sj_srv_adj_insert_pair(SjSrvBtAdj *adj, int32_t pair_idx,
                               int32_t uid0, int32_t uid1);
void    sj_srv_adj_remove_swap(SjSrvBtAdj *adj, int32_t idx, int32_t last,
                               int32_t rem_u0, int32_t rem_u1,
                               int32_t last_u0, int32_t last_u1);
int32_t sj_srv_adj_head(const SjSrvBtAdj *adj, int32_t uid);

/* Opt 1D: Bullet substep clamp */
int sj_srv_bt_clamp_step_params(int max_substeps, float fixed_dt,
                                int cap_substeps, float *local_time);
int sj_srv_bt_resolve_step_params(int is_client, int max_substeps,
                                  float fixed_dt, int cap_substeps,
                                  int cap_explicit, float *local_time);

/* Opt 1E: Bullet 16B-aligned multi-class slab */
int   sj_srv_bt_slab_class(size_t size, int alignment);
void *sj_srv_bt_slab_alloc(size_t size, int alignment);
void  sj_srv_bt_slab_free(void *ptr);

/* Opt 3: SSE2 Matrix4x4 */
float *sj_srv_mat4_mul(float *out, const float *a, const float *b);
float *sj_srv_mat4_transpose(float *out, const float *in);

/* Opt 4: Inline ASCII StringHash */
uint32_t sj_srv_string_hash(const char *s);
uint32_t sj_srv_string_hash_len(const char *s, size_t len);

/* Opt 6: Entity vector binary search */
void *sj_srv_search_entity_vec(uint8_t *const *begin, uint8_t *const *end,
                               uint32_t guid);

/* Opt 7: SpatialHash 40B cell binary search & cTagSet binary search */
const SjMsvcSpatialCell *sj_srv_spatial_find_cell(const SjMsvcSpatialCell *begin,
                                                  const SjMsvcSpatialCell *end,
                                                  int32_t cx, int32_t cz);
int sj_srv_tagset_has_tag(const uint32_t *tags, uint32_t count, uint32_t hash);

/* Opt 11: Win32 mmap ZIP EOCD/CD parser & O(1) index */
typedef struct SjWinZipEntry {
  uint32_t hash;
  uint32_t local_hdr_off;
  uint32_t comp_size;
  uint32_t uncomp_size;
  uint16_t method;
  uint16_t name_len;
  uint32_t name_off; /* offset in mapped buffer (CD filename) */
} SjWinZipEntry;

typedef struct SjWinZipIndex {
  const uint8_t *base;
  size_t         size;
  SjWinZipEntry *slots;
  uint32_t       cap;
  uint32_t       mask;
  uint32_t       count;
} SjWinZipIndex;

int  sj_srv_zip_parse(SjWinZipIndex *idx, const uint8_t *buf, size_t sz);
void sj_srv_zip_free(SjWinZipIndex *idx);
const SjWinZipEntry *sj_srv_zip_find(const SjWinZipIndex *idx, const char *path);
int  sj_srv_zip_get_data_slice(const SjWinZipIndex *idx,
                               const SjWinZipEntry *ent,
                               const uint8_t **out_ptr,
                               uint32_t *out_comp_size);

/* Opt 10: Direct-Bridge leaf helpers & Opt 64A safety guards */
int32_t sj_srv_dir_ent_is_valid(void *proxy);
int32_t sj_srv_dir_ent_is_awake(void *proxy);
int32_t sj_srv_dir_ent_get_guid(void *proxy, double *out);
int32_t sj_srv_dir_ent_has_tag(void *proxy, uint32_t hash);
int32_t sj_srv_dir_ent_set_in_limbo(void *proxy, int32_t val);
int32_t sj_srv_dir_tr_get_scale(void *proxy, double *out3);
int32_t sj_srv_dir_phys_get_radius(void *proxy, double *out);
int32_t sj_srv_dir_phys_get_motor_vel(void *proxy, double *out3);
int32_t sj_srv_dir_anim_is_cur(void *proxy, uint32_t hash);
int32_t sj_srv_dir_nv_float_val(void *nv, double *out);
int32_t sj_srv_dir_nv_u8_val(void *nv, double *out);
int32_t sj_srv_dir_nv_bool_val(void *nv);

int sj_srv_dir_setpos_is_leaf_safe(int ent_registered, int em_sleep_on,
                                   int has_parent, float dx, float dy, float dz,
                                   int has_phys, int phys_in_bullet,
                                   int phys_want_active, int phys_body_flag0);
int sj_srv_phys_vel_is_leaf_safe(int has_waker, int waker_enabled);

/* Opt 12: Self-verifying O(1) AnimManager index cache kernels */
typedef struct SjMsvcBuildEntry {
  uint32_t hash;
  uint32_t pad04;
  void    *debug_str;
  void    *build_ptr;
} SjMsvcBuildEntry;

typedef struct SjMsvcAnimEntry {
  uint32_t hash;
  uint32_t pad04;
  void    *debug_str;
  uint8_t  bank_anim_data[0x40];
} SjMsvcAnimEntry;

typedef struct SjMsvcBankEntry {
  uint32_t         hash;
  uint32_t         pad04;
  void            *debug_str;
  void            *alloc_proxy;
  SjMsvcAnimEntry *anim_beg;
  SjMsvcAnimEntry *anim_end;
  SjMsvcAnimEntry *anim_cap;
} SjMsvcBankEntry;

void *sj_srv_anim_cache_lookup_build(const void *mgr,
                                     const SjMsvcBuildEntry *beg,
                                     const SjMsvcBuildEntry *end,
                                     uint32_t hash, int *out_hit);
void  sj_srv_anim_cache_store_build(const void *mgr,
                                    const SjMsvcBuildEntry *beg,
                                    const SjMsvcBuildEntry *end,
                                    uint32_t hash, uint32_t idx);
const SjMsvcAnimEntry *sj_srv_anim_cache_lookup_anim(const void *mgr,
                                                     const SjMsvcBankEntry *beg,
                                                     const SjMsvcBankEntry *end,
                                                     uint32_t bank_hash,
                                                     uint32_t anim_hash,
                                                     int *out_hit);
void sj_srv_anim_cache_store_anim(const void *mgr,
                                  const SjMsvcBankEntry *beg,
                                  const SjMsvcBankEntry *end,
                                  uint32_t bank_hash, uint32_t anim_hash,
                                  uint32_t bank_idx, uint32_t anim_idx);
void sj_srv_anim_cache_reset(void);

/* Opt 13: Multi-tag match & Pathfinder flag parser kernels */
int sj_srv_tagset_match_multi(const uint32_t *tags, uint32_t count,
                              const uint32_t *query, size_t nq,
                              int require_all);
int sj_srv_pf_apply_flag_hash(uint8_t flags[6], uint32_t hash, uint8_t val);

/* Opt 14: RM3 11-class clean-entity & SendSerializeIfChanged kernels */
int sj_srv_rm3_comp_is_clean(const uint8_t *comp, uintptr_t exe_base);
int sj_srv_rm3_send_serialize_decide(int is_netcomp_vtbl, int has_net_id,
                                     int force_send, int is_initial,
                                     int nm_is_client, int ent_invalid,
                                     uint32_t last_mode, uint32_t bs_bits,
                                     int all_clean);

/* Opt 14 v3: RM3 inlined PostSerialize, Uses32BitSize, and length-header writer */
int  sj_srv_rm3_comp_postser_inline(uint8_t *comp, uintptr_t exe_base);
int  sj_srv_rm3_comp_uses_u32_size(const uint8_t *comp, uintptr_t exe_base);
void sj_srv_rm3_bs_write_len_hdr(uint8_t *buf, uint32_t bit_ofs,
                                 uint32_t len_bits, int is32, int is_net_order);

/* Opt 16: Scalar NetVar value-apply kernel (returns 1 if MarkDirty needed) */
int sj_srv_nv_apply_f32(uint8_t *nv, float v, int is_local);
int sj_srv_nv_apply_u8(uint8_t *nv, uint8_t v, int is_local);
int sj_srv_nv_apply_u16(uint8_t *nv, uint16_t v, int is_local);
int sj_srv_nv_apply_u32(uint8_t *nv, uint32_t v, int is_local);
int32_t sj_srv_dir_anim_get_facing(void *proxy, double *out);

/* Opt 17: Bullet Step Pipeline Fast (bullet-step-fast) kernels */
#define SJ_SRV_BT_DAMP_CACHE_SIZE 8u

typedef struct SjSrvBtDampCacheSlot {
  uint32_t damp_bits;
  uint32_t dt_bits;
  float    factor;
  uint32_t valid;
} SjSrvBtDampCacheSlot;

typedef struct SjSrvBtDampCache {
  SjSrvBtDampCacheSlot slots[SJ_SRV_BT_DAMP_CACHE_SIZE];
} SjSrvBtDampCache;

typedef struct SjSrvBtUfElem {
  int32_t m_id;
  int32_t m_sz;
} SjSrvBtUfElem;

float sj_srv_bt_damping_factor_cached(SjSrvBtDampCache *c, float damp, float dt);
int   sj_srv_bt_predict_integrated_zero_angvel(const uint8_t *body, float dt,
                                               uint8_t *out_tr);
int   sj_srv_bt_uf_sort_islands_kernel(SjSrvBtUfElem *elems, int n,
                                       int32_t *counts, SjSrvBtUfElem *tmp);

/* Opt 8 v4: Single-pass SSE2 register-resident FindEntities tag matcher */
int sj_srv_find_ent_match_tags_sse2(const uint32_t *etags, uint32_t ecnt,
                                    const uint32_t *must, uint32_t n_must,
                                    const uint32_t *cant, uint32_t n_cant,
                                    const uint32_t *oneof, uint32_t n_oneof);

/* Opt 18: Bullet Integration & Activation Fast (bt-integ-fast) kernels */
int  sj_srv_bt_integrate_body_zero_angvel(uint8_t *body, float dt, int use_ccd);
int  sj_srv_bt_update_inertia_tensor_fast(uint8_t *body);
void sj_srv_bt_update_activation_body(uint8_t *body, float dt,
                                      uint8_t disable_deact, float deact_time);

/* Opt 19: Physics SetShape & Compound Inertia Fast (phys-setshape-fast) kernels */
uint32_t sj_srv_phys_setshape_fix_flags(uint32_t cur_flags, float mass);
void sj_srv_bt_compound_calc_inertia(const float local_aabb_min[3],
                                     const float local_aabb_max[3],
                                     float margin, float mass,
                                     float out_inertia[3]);

/* Opt 9 v3 & Opt 10 v5: Wave 5 Luna/Direct-Bridge pure kernels */
int sj_srv_luna_cached_mt_valid(const void *reg_tab, const void *cached_reg_tab,
                                uint32_t reg_hmask, uint32_t cached_reg_hmask,
                                const void *cached_node, const void *node_key_str,
                                const void *cn_str, int node_val_istab,
                                const void *node_val_tab, const void *mt);
int sj_srv_ent_retire_is_nonreentrant(const void *netcomp,
                                      const void *ch_beg, const void *ch_end,
                                      const void *fl_beg, const void *fl_end);
int sj_srv_setparent_decide(const void *ent, const void *cur_parent,
                            const void *new_parent, uint8_t pre_flush_flag);
int sj_srv_createent_precheck(int has_ents_tab, int ents_has_mt,
                              uint32_t next_guid, int can_setint,
                              int has_mt_ref, int has_str_entity);

/* Opt 14 v4: RM3 Full Pipeline pure kernels */
int sj_srv_rm3_ent_header_is_clean(uint8_t tag_dirty, uint8_t ent_flags,
                                   uint64_t nv_count);
int sj_srv_rm3_ent_postser_rearm_only(uint8_t tag_dirty, uint8_t ent_flags,
                                      uint64_t nv_count);
int sj_srv_rm3_postser_can_skip_clean(uint32_t last_mode, uint32_t bs_bits,
                                      uint8_t tag_dirty, uint8_t nv_ever_dirty);
int sj_srv_ent_serialize_tags_encode(const uint32_t *cur, uint32_t n_cur,
                                     const uint32_t *prev, uint32_t n_prev,
                                     int has_prev_vec, uint8_t dirty_flag,
                                     uint8_t ever_tags_bit, uint8_t full_sync,
                                     int is_net_order, uint8_t *out_buf,
                                     uint32_t out_cap_bits, uint32_t *io_bit_pos);
int sj_srv_bs_fast_copy_reset(uint8_t *dst_data, uint32_t dst_alloc_bits,
                              uint32_t *dst_bits_used, uint32_t *dst_read_off,
                              const uint8_t *src_data, uint32_t src_bits_used,
                              uint32_t *src_read_off);

/* Opt 20: Bullet Physics Wave 5 (bt-phys-w5) pure kernels */
int     sj_srv_bt_predict_unconstrained_body(uint8_t *body, float dt,
                                             SjSrvBtDampCache *dc);
int     sj_srv_em_update_pos_can_fast(const uint8_t *ent,
                                      uint8_t em_wake_enabled,
                                      float dx, float dy, float dz);
int     sj_srv_bt_dbvt_aabb_overlap_sse2(const float a_min[4],
                                         const float a_max[4],
                                         const float b_min[4],
                                         const float b_max[4]);
int32_t sj_srv_bt_dbvt_next_idx(int32_t idx, int32_t cnt);

/* Opt 7 v2 & Opt 8 v5: SpatialHash 64-slot cell cache & FindEntities LSD radix sort */
#define SJ_SRV_SH_CELL_HT64_SIZE 64u

typedef struct SjSrvShCellHt64Slot {
  const void              *sh;
  const SjMsvcSpatialCell *beg;
  const SjMsvcSpatialCell *end;
  const SjMsvcSpatialCell *cell;
  int32_t                  cx;
  int32_t                  cz;
} SjSrvShCellHt64Slot;

typedef struct SjSrvShCellHt64 {
  SjSrvShCellHt64Slot slots[SJ_SRV_SH_CELL_HT64_SIZE];
} SjSrvShCellHt64;

typedef struct SjSrvFindEntItem {
  float    dist2;
  uint32_t guid;
} SjSrvFindEntItem;

const SjMsvcSpatialCell *sj_srv_sh_cell_ht64_find(SjSrvShCellHt64 *ht,
                                                  const void *sh,
                                                  const SjMsvcSpatialCell *beg,
                                                  const SjMsvcSpatialCell *end,
                                                  int32_t cx, int32_t cz);
void sj_srv_find_ent_radix_sort(SjSrvFindEntItem *items, size_t n);

/* Opt 21: Physics in-place collision filter update (phys-mask-inplace) */
int sj_srv_phys_mask_pair_matches(int16_t g0, int16_t m0, int16_t g1, int16_t m1);
int sj_srv_phys_mask_inplace_plan(int16_t old_grp, int16_t old_msk,
                                  int16_t new_grp, int16_t new_msk,
                                  int *out_bits_cleared, int *out_bits_added);
int sj_srv_bt_dbvt_collide_tv_sse2(const uint8_t *root,
                                   const uint8_t *self_proxy,
                                   const uint8_t *self_leaf,
                                   const float q_min[4],
                                   const float q_max[4],
                                   int32_t prev_gid,
                                   int check_filter,
                                   void **out_other_proxies,
                                   int max_out);

/* Opt 22: Bullet synchronizeMotionStates fast (bt-sync-motion-fast) */
int sj_srv_bt_sync_motion_can_skip_pos(float px, float py, float pz,
                                       const float tr_lpos[3],
                                       const float tr_wpos[3],
                                       uint16_t dirty_flags,
                                       const void *parent,
                                       const void *plat_beg,
                                       const void *plat_end);
int sj_srv_bt_transform_translate_only(uint8_t *tr, const float pos[3],
                                       float out_old_wpos[3]);

/* Opt 23: ReplicaManager3::SetVisibilityMask fast (rm3-vismask-fast) */
int sj_srv_rm3_vismask_plan(uint64_t new_mask, uint64_t changed_bits,
                            const uint32_t slot_sizes[64],
                            int *out_removes, int *out_inserts,
                            int *out_skipped_empty);

/* Opt 9 v4 & Opt 10 v6: Wave 6 Direct-Bridge & TValue pure kernels */
int sj_srv_setparent_decide_v2(const void *ent, const void *cur_parent,
                               const void *new_parent,
                               uint8_t in_pending_add,
                               uint8_t in_spatial_hash,
                               uint8_t can_sleep,
                               uint8_t is_sleeping,
                               int has_children);
int sj_srv_sim_spawnprefab_args_ok(int nargs, int arg0_is_str,
                                   int tail_all_nil, int sim_state);
int sj_srv_toarrayornil_trim_len(const uint8_t *is_nil_flags, int top);

/* Opt 24 (Opt 74E-1): SJ_DRET_NUM2 Map tile pack helpers */
void sj_srv_map_tile_coords_pack(float rx, float rz, double out[2]);
void sj_srv_map_tile_xy_pack(int32_t tx, int32_t ty, double out[2]);

/* Opt 25 (Opt 74B-1): Classified-child passthrough kernel */
int sj_srv_ent_children_all_classified(const uint8_t *ent);

/* Opt 26 (Opt 74D-2): 64-bit Tag Bloom Filter + 64-slot Packed Cell Snapshot Cache */
uint64_t sj_srv_fe_tag_bloom_hash(uint32_t tag);
uint64_t sj_srv_fe_tags_bloom_mask(const uint32_t *tags, uint32_t n);
int      sj_srv_fe_bloom_may_match(uint64_t ent_bloom, uint64_t must_mask,
                                   uint64_t oneof_mask, uint32_t n_oneof);
size_t   sj_srv_fe_scan_cells_raw(const SjMsvcSpatialCell *cells_beg,
                                  const SjMsvcSpatialCell *cells_end,
                                  float cell_sz,
                                  float qx, float qy, float qz, float r,
                                  const uint32_t *must, uint32_t n_must,
                                  const uint32_t *cant, uint32_t n_cant,
                                  const uint32_t *oneof, uint32_t n_oneof,
                                  SjSrvFindEntItem *out_items, size_t max_items);
void     sj_srv_fe_cell_snap_invalidate(void);

/* Opt 28 (Opt 74E-2/3): No-bailout rehash precheck & idle-frame pre-fault gate */
int sj_srv_addcomp_precheck_v2(int ents_tab_ok, int ents_has_mt,
                               int inst_tab_ok, int can_norehash,
                               int allow_nothrow_rehash, int mt_ref_ok,
                               int mgr_cache_ok, int *out_need_rehash);
int sj_srv_idle_prefault_should_run(int enabled, uint64_t frame_elapsed_ns,
                                    uint32_t frames_since_refill, int init_done,
                                    uint64_t max_frame_ns, uint32_t cadence_frames);

/* Opt 29 (Opt 75B-1): FindEntities v5.5 monotonic tag-bloom & per-cell pos epochs */
uint32_t sj_srv_fe_pos_bucket(int32_t cx, int32_t cz);
void     sj_srv_fe_on_add_tag(uint32_t tag_hash);
void     sj_srv_fe_on_remove_tag(void);
void     sj_srv_fe_on_pos_change(float old_x, float old_z,
                                 float new_x, float new_z, float cell_sz);
uint64_t sj_srv_fe_get_added_bloom(void);
uint64_t sj_srv_fe_get_cell_epoch(void);
uint32_t sj_srv_fe_get_pos_epoch(int32_t cx, int32_t cz);

/* Opt 30 (Opt 75B-2): PostUpdateComponents O(K) entity-driven filtered path */
int sj_srv_pu_can_use_entity_driven(const uint8_t *const *pools_beg,
                                    const uint8_t *const *pools_end,
                                    size_t fcnt,
                                    const void *noop_fn,
                                    const void *se_vtbl,
                                    const void *fol_vtbl,
                                    const void *out_target_vtbls[2],
                                    int *out_n_targets);

/* Opt 31 (Opt 75C): RM3::Update dirty-only alreadyPreSerialized reset */
#define SJ_SRV_RM3_PRESER_MAX 4096u
typedef struct SjSrvRm3PreSerState {
  uint8_t *dirty[SJ_SRV_RM3_PRESER_MAX];
  uint32_t count;
  uint8_t  any_serialized;
  uint8_t  overflow;
} SjSrvRm3PreSerState;

void sj_srv_rm3_preser_mark_dirty(SjSrvRm3PreSerState *st, uint8_t *replica);
void sj_srv_rm3_preser_on_deref(SjSrvRm3PreSerState *st, const void *replica);
int  sj_srv_rm3_preser_reset_tick(SjSrvRm3PreSerState *st,
                                  void *const *all_replicas,
                                  uint32_t all_count);

/* Opt 32 (Wave 12): GCstr flat hash cache, RGBA packing, Map size pack */
uint32_t sj_srv_pack_rgba_f4(float r, float g, float b, float a);
void     sj_srv_gcstr_hcache_reset(void);
uint32_t sj_srv_gcstr_klei_hash_raw(uint32_t lj_hash, const char *s,
                                    uint32_t len, int *out_hit);
void     sj_srv_map_size_pack(int32_t w, int32_t h, double out[2]);

/* Opt 64A / Opt 61B: Physics UpdateActiveState zero-Lua-reentry guards &
   STARVEJIT-N Follower::SetOffset ABI test shims */
int sj_srv_phys_should_be_active(const uint8_t *phys);
int sj_srv_phys_is_in_world_now(const uint8_t *phys);
int sj_srv_phys_direct_action_decide(int has_body, int in_world,
                                     int want_after, int notify_lua,
                                     int wake_skip_proven);
int sj_srv_pw_ro_chain_decide_step(int has_key, int has_mt, int idx_kind,
                                   int depth, int max_depth);

typedef struct SjSrvUtPhysMockFns {
  void (*fol_set_offset)(void *comp, const float v[3]);
  void (*phys_set_pos)(void *comp, const float pos[3], uint8_t flag);
  void (*phys_clr_hist)(void *comp);
  void (*phys_set_active)(void *comp, uint8_t en);
  void (*phys_set_dontrem)(void *comp, uint8_t en);
  void (*phys_set_shape)(void *comp, int32_t shape_type, float r, float h);
  void (*phys_orig_update_active)(void *comp, uint8_t notify_lua);
  int   update_active_hooked;
} SjSrvUtPhysMockFns;

void    sj_srv_ut_setup_phys_mocks(const SjSrvUtPhysMockFns *fns);
void    sj_srv_ut_call_phys_update_active_hook(void *comp, uint8_t notify_lua);
int     sj_srv_ut_phys_can_skip_wake_readonly(const uint8_t *comp);
int32_t sj_srv_ut_dir_fol_set_offset(void *proxy, double x, double y, double z);
int32_t sj_srv_ut_dir_phys_teleport(void *proxy, double x, double y, double z);
int32_t sj_srv_ut_dir_phys_set_active(void *proxy, int32_t b);
int32_t sj_srv_ut_dir_phys_set_dontrem(void *proxy, int32_t b);
int32_t sj_srv_ut_dir_phys_set_sphere(void *proxy, double r);
int32_t sj_srv_ut_dir_phys_set_capsule(void *proxy, double r, double h);
int32_t sj_srv_ut_dir_phys_set_cylinder(void *proxy, double r, double h);

#endif /* STARVEJIT_WIN64_SRV_UNIT_TEST */

#endif /* SJ_DST_OPT_WIN64_SERVER_H */
