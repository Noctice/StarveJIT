/*
** StarveJIT Linux x86-64 DST Dedicated Server C++ Engine Optimizations
** (Build 765779 — PIE ELF64)
**
** Verified optimizations implemented here:
**   1. Dead headless server render-culling QuadTree bypass
**   2. Matrix4x4::Multiply unaligned SSE2 vectorization (aliasing-safe)
**   3. ContactProcessedCallback 2-instruction collision-flag fast path
**   4. PostUpdateComponents noop-first + O(1) filter hash-set lookup
**   5. Bullet btHashedOverlappingPairCache O(degree) per-proxy adjacency
**      index + btDbvtBroadphase::m_deferedcollide = 1
**   6. SpatialHash::UpdatePosition same-cell O(1) cache (with lifecycle
**      invalidation on FlushPendingEntities and ~cEntityManager)
**   7. GetEntityByGUID profiler-free safeguarded interpolation search
**   8. Server 64-slot UpdateReplicaVisibilityMask lazy connected-slots fix
**   9. Retired. Replica construction must remain atomic within each query.
**  10. cEntity NetVar dirty bitset + fix forced 0x1a9=0x02 +
**      ComponentWallUpdate O(1) dedup
**  11. cNetworkTileChunk::Serialize unchanged chunk fast-path
**  12. Safe headless AnimState micro-nops (UpdateHaunt,
**      CheckClientSideBuildOverride)
**  13. Direct-to-Native C++ JIT Intrinsics (51 verified DST methods)
**  14. cSimulation::FixedUpdate 1-sim-tick/60Hz-frame backlog pacing
**  15. RakNet::ReplicaManager3::ReferenceInternal O(1) new-entity fast-path
**  16. cEntityManager::SetEntitySleeping & FlushPendingEntities O(1)
**      mAwakeEntities hash index
**  17. Zero-copy SpatialHash cell iteration in FindEntities & CheckSleepers
**      + Sim::FindEntities lua_rawgeti/lua_rawseti table fill
**  18. cPhysicsComponent deferred broadphase registration & coalesced
**      SetCollisionMask / SetMass / SetCollisionGroup re-insert
**  19. Sidecar RAM shrink (SpatialHash 6MB->1.5MB, NetVar 256-bit & bounded
**      freelist) + expanded Direct-Bridge intrinsics (36 -> 51)
**  20. C-level OnPhysicsWake fast-skip + Sim::FindEntities bulk table gather
**      + Lua-only OnEntityWake FIFO burst pacing (64/60Hz frame)
**  21. Bullet physics overhaul: analytical 1-child Capsule/Sphere vs
**      Capsule/Sphere & StaticPlane, SSE2 btDbvtBroadphase::collideTT with
**      inline filter check, SSE2 Capsule/TriMesh getAabb, fat-AABB skip
**  22. cTransform::UpdateMatrices closed-form T*S*R_y & inverse + SSE2
**      Matrix4x4::Inverse
**  23. SSE2 cTagSet::HasTag + 64-bit RakNet::BitStream::WriteBits
**  24. cEntity mComponents pre-reserve (cap=8 on first attach)
**  25. Fast inline ASCII StringHash + single-pass RegisterNetVar + fast cNetVar ctor
**  26. C-level no-op PushEvent/OnEntityWake skip + wake budget 24 +
**      cSimulation::Update per-frame JIT budget reset
**  27. Direct-Bridge expansion round 2 (51 -> 93 verified leaf intrinsics)
**  28. Bullet SetShape skip btDbvt (with lazy fallback guard) + solver
**      optional solver iteration setting and native spawn handling
**  29. O(1) cNode::AddChild / RemoveChild hash index + ~cNode cleanup
**      (eliminates O(N^2) std::find scan 0x9a8b0 during SpawnPrefab)
**  30. O(1) RakNet::NetworkIDManager open-addressing hash map + zero-vcall
**      GetNewNetworkID / GET_BASE_OBJECT_FROM_ID / Track / StopTrack
**  31. Incremental dirty-event list eliminating O(V^2) sj_ent_cache_rebuild +
**      early no-listener skip & hoisted batch verification in PushDirtyEvents/
**      WallUpdate + tuned default wake budget (40)
**  32. Fast cEntity::CreateSceneNode inline "ENT_%u" SDBM hash (zero snprintf)
**  33. Heavy-frame adaptive OnEntityWake deferral (frame elapsed >= 12ms) &
**      20ms frame-cap in WallUpdate wake drain (guaranteed >= 1/tick)
**  34. Fast Entity:AddNetwork (O(1) ReplicaManager pending staging + O(N) bulk
**      QueryReplicaList compaction + memmove OL::RemoveAtIndex + inlined
**      cNetworkComponent ctor + fast AddNetwork) & dense net_ushortarray:set
**  35. Direct-Bridge expansion round 3 (93 -> 130 verified leaf intrinsics) +
**      AnimState:SetAddColour / SetMultColour identical-colour early-exit hooks
**  36. Fast Sim::SpawnPrefab (0x1d20d0 zero-interning arg1 + live
**      SpawnPrefabFromSim closure)
**
** Every hook verifies exact Build-765779 prologue bytes or vtable slots
** before patching. Zero network protocol changes. Zero Lua edits.
*/

#define _GNU_SOURCE
#include <ctype.h>
#include <emmintrin.h>
#include <errno.h>
#include <fcntl.h>
#include <float.h>
#include <limits.h>
#include <linux/futex.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <xmmintrin.h>

#include "../sj_dst_opt_linux.h"
#include "../../inject/sj_dst_guid.h"
#ifndef STARVEJIT_OPT_UNIT_TEST
#include "luajit.h"
#include "lauxlib.h"
#include "lj_tab.h"
#include "lj_gc.h"
#else
#include "luajit.h"
#include "lauxlib.h"
#include "lj_tab.h"
static inline const Node *sj_guid_hash(const GCtab *t, const TValue *key,
                                       uint64_t inv, uint32_t divisor)
{
  if (divisor == (t->hmask | 1u)) {
    uint32_t slot = sj_guid_remainder(key->u32.lo + key->u32.hi, inv, divisor);
    return &noderef(t->node)[slot];
  }
  return hashnum(t, key);
}
static inline cTValue *sj_lj_tab_getu32_fastmod(const GCtab *t, uint32_t k,
                                                uint64_t inv, uint32_t divisor)
{
  TValue key;
  const Node *n;
  if (!t) return NULL;
  if (inarray(t, k)) return arrayslot(t, k);
  key.n = (lua_Number)k;
  n = sj_guid_hash(t, &key, inv, divisor);
  do {
    if (tvisnum(&n->key) && n->key.n == key.n)
      return &n->val;
  } while ((n = nextnode(n)));
  return NULL;
}
static inline cTValue *sj_lj_tab_getu32_fast(const GCtab *t, uint32_t k)
{
  return sj_lj_tab_getu32_fastmod(t, k, 0, 0);
}
#endif

/* Canonical component-MT cache states shared with vm/src/lj_api.c (P0-3). */
#ifndef SJ_COMP_MT_SAFE
#define SJ_COMP_MT_SAFE   1u
#define SJ_COMP_MT_UNSAFE 2u
#define SJ_COMP_MT_PROP   3u
#endif

/* Exact normalized DST stock script path check (A-05).
   Accepts "scripts/...", "@scripts/...", "=scripts/...", Windows backslashes,
   optional "./", "../data/", or "data/" prefix; rejects mod paths like
   "@../mods/workshop-123/scripts/mainfunctions.lua" or suffix matches. */
static int sj_source_is_stock_script(const char *src, const char *rel_path)
{
  const char *p = src;
  const char *q = rel_path;
  if (!p || !q)
    return 0;
  if (*p == '@' || *p == '=')
    p++;
  while (p[0] == '.' && (p[1] == '/' || p[1] == '\\'))
    p += 2;
  if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || p[2] == '\\') &&
      p[3] == 'd' && p[4] == 'a' && p[5] == 't' && p[6] == 'a' &&
      (p[7] == '/' || p[7] == '\\')) {
    p += 8;
  } else if (p[0] == 'd' && p[1] == 'a' && p[2] == 't' && p[3] == 'a' &&
             (p[4] == '/' || p[4] == '\\')) {
    p += 5;
  }
  while (*p && *q) {
    char cp = (*p == '\\') ? '/' : *p;
    if (cp != *q)
      return 0;
    p++;
    q++;
  }
  return (*p == '\0' && *q == '\0') ? 1 : 0;
}

#if defined(STARVEJIT_OPT_UNIT_TEST) || defined(STARVEJIT_HAS_ENTITY_SKIP_PROBES)
static int sj_verify_fn_source(lua_State *L, int fn_idx, const char *rel_script,
                               const void **cached_ptr)
{
  const void *fn_ptr;
  if (!lua_isfunction(L, fn_idx))
    return 0;
  fn_ptr = lua_topointer(L, fn_idx);
  if (!*cached_ptr) {
    lua_Debug ar;
    memset(&ar, 0, sizeof(ar));
    lua_pushvalue(L, fn_idx);
    if (!lua_getinfo(L, ">S", &ar) ||
        !sj_source_is_stock_script(ar.source, rel_script))
      return 0;
    *cached_ptr = fn_ptr;
    return 1;
  }
  if (fn_ptr == *cached_ptr)
    return 1;
  return 0;
}
#endif

static inline void sj_ro_mt_epoch_bump(uint32_t *epoch, uint32_t *gen, size_t n)
{
  if (++(*epoch) == 0u) {
    if (gen && n > 0u)
      memset(gen, 0, n * sizeof(uint32_t));
    *epoch = 1u;
  }
}

#ifdef STARVEJIT_OPT_UNIT_TEST
#define SJ_OPT_API
#else
#define SJ_OPT_API static __attribute__((unused))
#endif

/* =========================================================================
** Build 765779 PIE RVAs (verified against ELF64 Build-ID f8a0fb2c...78b76e)
** ========================================================================= */

/* Opt 1: Headless server render-culling QuadTree */
#define DST_OFF_QT_MARK_DIRTY       0x090810UL
#define DST_OFF_QT_QUERY            0x090990UL
#define DST_OFF_QT_GENERATE         0x0909e0UL
#define DST_OFF_QT_ADD_CHILD        0x090b50UL
#define DST_OFF_QT_REM_CHILD        0x090bb0UL
#define DST_OFF_SCENE_ADD_BASE      0x09a970UL
#define DST_OFF_SCENE_REM_BASE      0x09aaa0UL
#define DST_OFF_SCENE_ADD_COUNTER   0x57fe08UL

/* Opt 2: Matrix4x4::Multiply */
#define DST_OFF_MAT4_MUL            0x05a270UL

/* Opt 3: Bullet ContactProcessedCallback -> cSimulation::OnPhysicsCollision */
#define DST_OFF_CONTACT_CB          0x1bf080UL
#define DST_OFF_ON_PHYS_COLL        0x1a2790UL

/* Opt 4: cEntityManager::PostUpdateComponents & Component::PostUpdate noop */
#define DST_OFF_POSTUPDATE          0x1b5e10UL
#define DST_OFF_COMP_NOOP_PU        0x06e990UL

/* Opt 5: Bullet btHashedOverlappingPairCache & btDbvtBroadphase */
#define DST_OFF_BT_PAIRCACHE_VTBL   0x51c730UL
#define DST_OFF_BT_DTOR             0x396d90UL
#define DST_OFF_BT_DEL_DTOR         0x396e20UL
#define DST_OFF_BT_ADD_PAIR         0x397500UL
#define DST_OFF_BT_REM_PAIR         0x396a70UL
#define DST_OFF_BT_REM_PROXY        0x396970UL
#define DST_OFF_BT_CLEAN_PROXY      0x3968f0UL
#define DST_OFF_BT_FIND_PAIR        0x3969c0UL
#define DST_OFF_BT_CLEAN_PAIR       0x3968a0UL
#define DST_OFF_BT_G_OVERLAP_CNT    0x5e6978UL
#define DST_OFF_BT_DBVT_CTOR_IMM    0x39473dUL
#define DST_OFF_BT_DBVT_CTOR_MOV    0x394750UL
#define DST_OFF_BT_DBVT_RSET_IMM    0x3923d6UL
#define DST_OFF_BT_DBVT_RSET_MOV    0x3923e6UL

/* Opt 6: SpatialHash::UpdatePosition & entity lifecycle */
#define DST_OFF_SH_UPDATE_POS       0x1b9380UL
#define DST_OFF_EM_FLUSH_PENDING    0x1b9790UL
#define DST_OFF_EM_VTBL             0x51a070UL
#define DST_OFF_EM_DTOR             0x1b4450UL
#define DST_OFF_EM_DEL_DTOR         0x1b47d0UL

/* Opt 7: cEntityManager::GetEntityByGUID */
#define DST_OFF_GET_ENT_BY_GUID     0x1b2310UL

/* Opt 8: ReplicaManager 64-slot visibility & slot maps */
#define DST_OFF_RM_REM_ALL          0x27dc10UL
#define DST_OFF_RM_UPDATE_VIS       0x27dc80UL
#define DST_OFF_RM_RESET_SLOTS      0x27e680UL
#define DST_OFF_RM_VTBL             0x520568UL
#define DST_OFF_RM_DTOR             0x27e530UL
#define DST_OFF_RM_DEL_DTOR         0x27e5d0UL
#define DST_OFF_OL_INSERT           0x26f190UL
#define DST_OFF_OL_REMOVE_KEY       0x27db60UL
#define DST_OFF_OL_CLEAR            0x27e480UL
#define DST_OFF_OP_NEW_ARR          0x3240f0UL
#define DST_OFF_NM_GLOBAL_PTR       0x57dda8UL
#define DST_OFF_NM_FIND_CLIENT      0x202ea0UL

/* Replica visibility and construction */
#define DST_OFF_QUERY_REP_LIST         0x26f4c0UL

/* Opt 10: cEntity NetVar Dirty Bitset + ComponentWallUpdate Dedup */
#define DST_OFF_NV_VTBL_FLOAT          0x519980UL
#define DST_OFF_NV_SL_FLOAT            0x1914e0UL
#define DST_OFF_NV_SET_FLOAT           0x196ed0UL

#define DST_OFF_NV_VTBL_BYTE           0x5199e0UL
#define DST_OFF_NV_SL_BYTE             0x191680UL
#define DST_OFF_NV_SET_BYTE            0x197370UL

#define DST_OFF_NV_VTBL_SHORTINT       0x519a40UL
#define DST_OFF_NV_SL_SHORTINT         0x191740UL
#define DST_OFF_NV_SET_SHORTINT        0x1972c0UL

#define DST_OFF_NV_VTBL_USHORTINT      0x519aa0UL
#define DST_OFF_NV_SL_USHORTINT        0x1916e0UL
#define DST_OFF_NV_SET_USHORTINT       0x197160UL

#define DST_OFF_NV_VTBL_INT            0x519b00UL
#define DST_OFF_NV_SL_INT              0x191860UL
#define DST_OFF_NV_SET_INT             0x1970b0UL

#define DST_OFF_NV_VTBL_UINT           0x519b60UL
#define DST_OFF_NV_SL_UINT             0x1917a0UL
#define DST_OFF_NV_SET_UINT            0x197210UL

#define DST_OFF_NV_VTBL_BOOL           0x519800UL
#define DST_OFF_NV_SL_BOOL             0x191800UL
#define DST_OFF_NV_SET_BOOL            0x197000UL

#define DST_OFF_NV_VTBL_HASH           0x519860UL
#define DST_OFF_NV_SL_HASH             0x18e7a0UL
#define DST_OFF_NV_SET_HASH            0x1975a0UL

#define DST_OFF_NV_VTBL_STRING         0x5198c0UL
#define DST_OFF_NV_SL_STRING           0x18f420UL
#define DST_OFF_NV_SET_STRING          0x196df0UL

#define DST_OFF_NV_VTBL_ENTITY         0x519920UL
#define DST_OFF_NV_SL_ENTITY           0x18e810UL
#define DST_OFF_NV_SET_ENTITY          0x196f80UL

#define DST_OFF_NV_VTBL_TINYBYTE       0x519c20UL
#define DST_OFF_NV_SL_TINYBYTE         0x18e840UL
#define DST_OFF_NV_SET_TINYBYTE        0x1974e0UL

#define DST_OFF_NV_VTBL_SMALLBYTE      0x519c80UL
#define DST_OFF_NV_SL_SMALLBYTE        0x18e8b0UL
#define DST_OFF_NV_SET_SMALLBYTE       0x197420UL

#define DST_OFF_NV_VTBL_BYTEARRAY      0x519bc0UL
#define DST_OFF_NV_SL_BYTEARRAY        0x197940UL
#define DST_OFF_NV_SET_BYTEARRAY       0x1978e0UL

#define DST_OFF_NV_VTBL_USHORTARRAY    0x519da0UL
#define DST_OFF_NV_SL_USHORTARRAY      0x198170UL
#define DST_OFF_NV_SET_USHORTARRAY     0x198110UL

#define DST_OFF_NV_VTBL_SMALLBYTEARRAY 0x519d40UL
#define DST_OFF_NV_SL_SMALLBYTEARRAY   0x197d30UL
#define DST_OFF_NV_SET_SMALLBYTEARRAY  0x197cd0UL

#define DST_OFF_DIRTY_NV_VEC_BEGIN     0x580c90UL
#define DST_OFF_DIRTY_NV_VEC_END       0x580c98UL
#define DST_OFF_DIRTY_NV_VEC_CAP       0x580ca0UL

#define DST_OFF_BS_ADD_BITS_REALLOC    0x2ed030UL
#define DST_OFF_BS_WRITE1              0x2ed3d0UL
#define DST_OFF_BS_WRITE_BITS          0x2ed420UL
#define DST_OFF_BS_SET_WRITE_OFFSET    0x2ed8e0UL

#define DST_OFF_SIM_PUSH_EVENT         0x1a2680UL
#define DST_OFF_ENT_SERIALIZE          0x1ab610UL
#define DST_OFF_ENT_SERIALIZE_LUA      0x1ab4a0UL
#define DST_OFF_ENT_POST_SERIALIZE     0x1ac480UL
#define DST_OFF_ENT_SET_PRISTINE       0x1ab910UL
#define DST_OFF_ENT_MARK_ALL_DIRTY     0x1ac6c0UL
#define DST_OFF_ENT_REGISTER_NV        0x1ae9b0UL
#define DST_OFF_ENT_PUSH_DIRTY_EV      0x1ae2e0UL
#define DST_OFF_NET_COMP_WALL_UPDATE   0x0e5b30UL
#define DST_OFF_ENT_DTOR               0x1ad0f0UL
#define DST_OFF_ENT_CLEAR_NV_OWNERS    0x1a99b0UL
#define DST_OFF_NV_CLEAR_DIRTY_QUEUE   0x196db0UL

/* Opt 11: cNetworkTileChunk::Serialize Unchanged Fast-Path */
#define DST_OFF_TC_SERIALIZE_SLOT      0x520438UL
#define DST_OFF_TC_SERIALIZE_FN        0x275160UL

/* Opt 12: Safe Headless AnimState Micro-Nops */
#define DST_OFF_ANIM_UPDATE_HAUNT      0x0b3490UL
#define DST_OFF_ANIM_CHECK_CS_BUILD    0x0b7b40UL

/* Opt 13: Direct-to-Native C++ JIT Intrinsics (Build 765779 LuaLunar RVAs) */
#define DST_OFF_DIRTY_NV_VEC_REALLOC   0x0e5620UL

#define DST_OFF_DB_TRANSFORM_THUNK     0x0acba0UL
#define DST_OFF_DB_TRANSFORM_CN        0x5256a0UL
#define DST_OFF_DB_TRANSFORM_SETPOS    0x5252e0UL
#define DST_OFF_DB_TRANSFORM_GETWPOS   0x525320UL
#define DST_OFF_DB_TRANSFORM_GETROT    0x5253a0UL
#define DST_OFF_DB_TRANSFORM_SETROT    0x5253c0UL
#define DST_OFF_DB_TRANSFORM_SETPOS_M  0x0aca30UL
#define DST_OFF_DB_TRANSFORM_GETWPOS_M 0x0ae840UL
#define DST_OFF_DB_TRANSFORM_GETROT_M  0x0ac800UL
#define DST_OFF_DB_TRANSFORM_SETROT_M  0x0ac920UL
#define DST_OFF_DB_TRANSFORM_WPOS_VFN  0x0ac7c0UL
#define DST_OFF_DB_TRANSFORM_SETPOS_FN 0x150cb0UL
#define DST_OFF_DB_TRANSFORM_SETROT_FN 0x150e80UL
#define DST_OFF_DB_PHYS_SETPOS_FN      0x1296b0UL
#define DST_OFF_DB_DEG2RAD_F32         0x4400bcUL

#define DST_OFF_DB_ENTITY_THUNK        0x1b0a60UL
#define DST_OFF_DB_ENTITY_CN           0x52bb20UL
#define DST_OFF_DB_ENTITY_GETGUID      0x52b5a0UL
#define DST_OFF_DB_ENTITY_ISVALID      0x52b680UL
#define DST_OFF_DB_ENTITY_ADDTAG       0x52b6a0UL
#define DST_OFF_DB_ENTITY_REMOVETAG    0x52b6c0UL
#define DST_OFF_DB_ENTITY_ISAWAKE      0x52b6e0UL
#define DST_OFF_DB_ENTITY_HASTAG       0x52b700UL
#define DST_OFF_DB_ENTITY_ISVISIBLE    0x52b880UL
#define DST_OFF_DB_ENTITY_GETGUID_M    0x1af5d0UL
#define DST_OFF_DB_ENTITY_ISVALID_M    0x1af2b0UL
#define DST_OFF_DB_ENTITY_ADDTAG_M     0x1aecd0UL
#define DST_OFF_DB_ENTITY_REMOVETAG_M  0x1aedd0UL
#define DST_OFF_DB_ENTITY_ISAWAKE_M    0x1af350UL
#define DST_OFF_DB_ENTITY_HASTAG_M     0x1af770UL
#define DST_OFF_DB_ENTITY_ISVISIBLE_M  0x1af230UL
#define DST_OFF_DB_EMPTY_STR_PTR       0x531be0UL
#define DST_OFF_DB_HASHSTR_CTOR_REG    0x3577a0UL
#define DST_OFF_DB_TAGSET_ADD          0x3463f0UL
#define DST_OFF_DB_TAGSET_REMOVE       0x346230UL

#define DST_OFF_DB_SIM_THUNK           0x1ca590UL
#define DST_OFF_DB_SIM_CN              0x52d6c0UL
#define DST_OFF_DB_SIM_GETTICK         0x52bbe0UL
#define DST_OFF_DB_SIM_GETSTEP         0x52bc20UL
#define DST_OFF_DB_SIM_GETTICKTIME     0x52bc40UL
#define DST_OFF_DB_SIM_GETTICK_M       0x1c9420UL
#define DST_OFF_DB_SIM_GETSTEP_M       0x1c93f0UL
#define DST_OFF_DB_SIM_GETTICKTIME_M   0x1c9390UL
#define DST_OFF_DB_TICK_TIME_F64       0x448df0UL

#define DST_OFF_DB_PHYSICS_THUNK       0x12c0b0UL
#define DST_OFF_DB_PHYSICS_CN          0x529900UL
#define DST_OFF_DB_PHYSICS_SETMVEL     0x529320UL
#define DST_OFF_DB_PHYSICS_SETMVELOVR  0x529360UL
#define DST_OFF_DB_PHYSICS_CLRMVELOVR  0x529380UL
#define DST_OFF_DB_PHYSICS_GETMSPD     0x5293c0UL
#define DST_OFF_DB_PHYSICS_STOP        0x529400UL
#define DST_OFF_DB_PHYSICS_TELEPORT    0x529580UL
#define DST_OFF_DB_PHYSICS_SETCMASK    0x5296a0UL
#define DST_OFF_DB_PHYSICS_COLLWITH    0x529740UL
#define DST_OFF_DB_PHYSICS_CLRCOLLWITH 0x529760UL
#define DST_OFF_DB_PHYSICS_CLRCMASK    0x529780UL
#define DST_OFF_DB_PHYSICS_SETMVEL_M   0x12d0e0UL
#define DST_OFF_DB_PHYSICS_SETMVELOVR_M 0x12f0d0UL
#define DST_OFF_DB_PHYSICS_CLRMVELOVR_M 0x12f290UL
#define DST_OFF_DB_PHYSICS_GETMSPD_M   0x130390UL
#define DST_OFF_DB_PHYSICS_STOP_M      0x12d2a0UL
#define DST_OFF_DB_PHYSICS_TELEPORT_M  0x12e4a0UL
#define DST_OFF_DB_PHYSICS_SETCMASK_M  0x12ef50UL
#define DST_OFF_DB_PHYSICS_COLLWITH_M  0x12ec90UL
#define DST_OFF_DB_PHYSICS_CLRCOLLWITH_M 0x12edf0UL
#define DST_OFF_DB_PHYSICS_CLRCMASK_M  0x12f9f0UL
#define DST_OFF_DB_PHYSICS_SETMVEL_FN  0x128d20UL
#define DST_OFF_DB_PHYSICS_GETMSPD_FN  0x12ada0UL
#define DST_OFF_DB_PHYSICS_STOP_FN     0x128ab0UL
#define DST_OFF_DB_PHYSICS_SETMVELOVR_FN 0x128da0UL
#define DST_OFF_DB_PHYSICS_CLRMVELOVR_FN 0x128dd0UL
#define DST_OFF_DB_PHYSICS_TELEPOST_FN 0x128740UL
#define DST_OFF_DB_PHYSICS_SETCMASK_FN 0x129340UL

#define DST_OFF_DB_ENTITY_SHOW         0x52b840UL
#define DST_OFF_DB_ENTITY_HIDE         0x52b860UL
#define DST_OFF_DB_ENTITY_SETPRISTINE  0x52ba00UL
#define DST_OFF_DB_ENTITY_SHOW_M       0x1af150UL
#define DST_OFF_DB_ENTITY_HIDE_M       0x1af1c0UL
#define DST_OFF_DB_ENTITY_SETPRISTINE_M 0x1afc80UL
#define DST_OFF_DB_ENTITY_SETVIS_FN    0x1aa0e0UL

#define DST_OFF_DB_ANIM_THUNK          0x0cd990UL
#define DST_OFF_DB_ANIM_CN             0x526ba0UL
#define DST_OFF_DB_ANIM_ANIMDONE       0x525f20UL
#define DST_OFF_DB_ANIM_ISCURANIM      0x526760UL
#define DST_OFF_DB_ANIM_ANIMDONE_M     0x0d3d10UL
#define DST_OFF_DB_ANIM_ISCURANIM_M    0x0d42a0UL
#define DST_OFF_DB_ANIM_ANIMDONE_FN    0x0b3560UL

#define DST_OFF_DB_MAP_THUNK           0x10eb00UL
#define DST_OFF_DB_MAP_CN              0x5291a0UL
#define DST_OFF_DB_MAP_GETTILEATPT     0x528620UL
#define DST_OFF_DB_MAP_ISVISGNDATPT    0x528c00UL
#define DST_OFF_DB_MAP_GETTILEATPT_M   0x10e9e0UL
#define DST_OFF_DB_MAP_ISVISGNDATPT_M  0x113870UL
#define DST_OFF_DB_MAP_GETTILEATPT_FN  0x0e6f30UL
#define DST_OFF_DB_MAP_ISVISGNDATPT_FN 0x0e7550UL

/* Opt 14: cSimulation::FixedUpdate backlog pacing */
#define DST_OFF_SIM_FIXED_UPDATE       0x1a2b50UL
#define DST_OFF_SIM_CALL_LUA           0x1a03a0UL

/* Opt 15: RakNet::ReplicaManager3::ReferenceInternal O(1) fast-path */
#define DST_OFF_RM3_REF_INTERNAL       0x30d8f0UL
#define DST_OFF_RM3_REF_SCAN           0x30d910UL
#define DST_OFF_RM3_REF_SCAN_CONT      0x30d917UL
#define DST_OFF_RM3_REF_NOT_FOUND      0x30d950UL

/* Opt 16: cEntityManager mAwakeEntities O(1) index */
#define DST_OFF_EM_CLEAR               0x1b1ee0UL
#define DST_OFF_EM_SET_SLEEPING        0x1bb1a0UL
#define DST_OFF_EM_SLEEP_SCAN          0x1bb1f4UL
#define DST_OFF_EM_SLEEP_REMOVED       0x1bb24dUL
#define DST_OFF_EM_WAKE_SCAN           0x1bb3f0UL
#define DST_OFF_EM_WAKE_ADDED          0x1bb440UL
#define DST_OFF_EM_SLEEP_DONE          0x1bb50aUL
#define DST_OFF_EM_FLUSH_AWAKE_SCAN    0x1b9ad5UL
#define DST_OFF_EM_FLUSH_AWAKE_DONE    0x1b9b54UL

/* Opt 17: Zero-copy SpatialHash iteration & Sim::FindEntities rawgeti/gather */
#define DST_OFF_EM_FIND_ENT_COPY       0x1be95cUL
#define DST_OFF_EM_FIND_ENT_POST_DEL   0x1beba7UL
#define DST_OFF_EM_SLEEP_CHECK_COPY    0x1b6f52UL
#define DST_OFF_SIM_FIND_ENT_CREATE    0x1ce89eUL
#define DST_OFF_SIM_FIND_ENT_FILL      0x1ce8b9UL
#define DST_OFF_SIM_FIND_ENT_AFTER     0x1ce932UL

/* Opt 18: cPhysicsComponent deferred broadphase registration */
#define DST_OFF_PHYS_ADD_TO_WORLD      0x128f40UL
#define DST_OFF_PHYS_REM_FROM_WORLD    0x128fc0UL
#define DST_OFF_PHYS_UPDATE_ACTIVE     0x1294e0UL
#define DST_OFF_PHYS_VTBL              0x518408UL
#define DST_OFF_PHYS_DTOR              0x129ad0UL
#define DST_OFF_PHYS_DEL_DTOR          0x129c80UL
#define DST_OFF_PHYS_WORLD_UPDATE      0x1bfa00UL

/* Opt 20A: cPhysicsComponent::UpdateActiveState OnPhysicsWake fast-skip */
#define DST_OFF_PHYS_WAKE_SITE         0x1295c8UL
#define DST_OFF_PHYS_WAKE_SKIP_RET     0x12953fUL
#define DST_OFF_PHYS_WAKE_CONT         0x129569UL
#define DST_OFF_STR_ON_PHYSICS_WAKE    0x4454b4UL

/* Opt 20C: Lua-only OnEntityWake FIFO burst pacing (cEntity::SetSleeping + WallUpdate) */
#define DST_OFF_ENT_SETSLEEP_RET       0x1aa6e9UL
#define DST_OFF_ENT_SLEEP_BRANCH       0x1aa750UL
#define DST_OFF_ENT_WAKE_BRANCH        0x1aa787UL
#define DST_OFF_ENT_LUA_CALL_TAIL      0x1aa78eUL
#define DST_OFF_STR_ON_ENTITY_SLEEP    0x448e50UL
#define DST_OFF_STR_ON_ENTITY_WAKE     0x448e5eUL
#define DST_OFF_EM_WALL_UPDATE         0x1b7300UL

/* Opt 21: Bullet physics narrowphase, broadphase SSE2, getAabb SSE2, fat-AABB skip */
#define DST_OFF_BT_CC_VTBL             0x51cb00UL
#define DST_OFF_BT_CC_DTOR             0x3c7cf0UL
#define DST_OFF_BT_CC_DEL_DTOR         0x3c7d50UL
#define DST_OFF_BT_CC_PROCESS          0x3c7d70UL
#define DST_OFF_BT_CC_GET_MANIFOLDS    0x3c71c0UL

#define DST_OFF_BT_COMP_VTBL           0x51c9b0UL
#define DST_OFF_BT_COMP_DTOR           0x3c4010UL
#define DST_OFF_BT_COMP_DEL_DTOR       0x3c4050UL
#define DST_OFF_BT_COMP_PROCESS        0x3c4620UL
#define DST_OFF_BT_COMP_GET_MANIFOLDS  0x3c3780UL

#define DST_OFF_BT_ALIGNED_ALLOC       0x362de0UL
#define DST_OFF_BT_ALIGNED_FREE        0x362e00UL
#define DST_OFF_BT_MANIFOLD_REFRESH    0x380970UL
#define DST_OFF_BT_CONVEX_GET_MARGIN   0x383a10UL
#define DST_OFF_BT_CONCAVE_GET_MARGIN  0x383a30UL

#define DST_OFF_BT_DBVT_VTBL           0x51c6b0UL
#define DST_OFF_BT_DBVT_COLLIDE_SITE   0x394b18UL
#define DST_OFF_BT_DBVT_COLLIDE_DONE   0x39496dUL

#define DST_OFF_BT_CAPSULE_GET_AABB_SL 0x522400UL
#define DST_OFF_BT_CAPSULE_GET_AABB_FN 0x39da00UL
#define DST_OFF_BT_TRIMESH_GET_AABB_S1 0x522740UL
#define DST_OFF_BT_TRIMESH_GET_AABB_S2 0x5230a0UL
#define DST_OFF_BT_TRIMESH_GET_AABB_FN 0x3d9450UL

#define DST_OFF_BT_UPD_SINGLE_AABB     0x388200UL
#define DST_OFF_BT_CONTACT_THRESH_F32  0x531c88UL
#define DST_OFF_BT_MAX_DIAG_SQ_F32     0x46e638UL

/* Opt 22: cTransform::UpdateMatrices & Matrix4x4::Inverse */
#define DST_OFF_TRANSFORM_UPD_MAT      0x150420UL
#define DST_OFF_ENT_GET_WORLD_MAT      0x1aa470UL
#define DST_OFF_ENT_GET_WORLD_INV_MAT  0x1aa4a0UL
#define DST_OFF_ENT_UPD_CACHED_POS     0x1aa4d0UL
#define DST_OFF_EM_MARK_SLEEP_DIRTY    0x1b2ab0UL
#define DST_OFF_SCENENODE_SET_MAT      0x0998e0UL
#define DST_OFF_MAT4_MUL_VEC3          0x0827b0UL
#define DST_OFF_VEC3_ZERO              0x5db170UL
#define DST_OFF_MAT4_INV               0x0b5ba0UL

/* Opt 23: cTagSet::HasTag & RakNet::BitStream::WriteBits */
#define DST_OFF_TAGSET_HAS_TAG         0x345fb0UL

/* Opt 24: cEntityManager::AttachComponent & operator new */
#define DST_OFF_EM_ATTACH_COMP         0x1b40f0UL
#define DST_OFF_OP_NEW                 0x324080UL

#define DST_OFF_DB_NV_FLOAT_THUNK      0x18f610UL
#define DST_OFF_DB_NV_FLOAT_CN         0x52b480UL
#define DST_OFF_DB_NV_FLOAT_SET_REG    0x52b420UL
#define DST_OFF_DB_NV_FLOAT_VAL_REG    0x52b440UL

#define DST_OFF_DB_NV_BYTE_THUNK       0x18f720UL
#define DST_OFF_DB_NV_BYTE_CN          0x52b3e0UL
#define DST_OFF_DB_NV_BYTE_SET_REG     0x52b380UL
#define DST_OFF_DB_NV_BYTE_VAL_REG     0x52b3a0UL

#define DST_OFF_DB_NV_SHORT_THUNK      0x18f830UL
#define DST_OFF_DB_NV_SHORT_CN         0x52b340UL
#define DST_OFF_DB_NV_SHORT_SET_REG    0x52b2e0UL
#define DST_OFF_DB_NV_SHORT_VAL_REG    0x52b300UL

#define DST_OFF_DB_NV_USHORT_THUNK     0x18f940UL
#define DST_OFF_DB_NV_USHORT_CN        0x52b2a0UL
#define DST_OFF_DB_NV_USHORT_SET_REG   0x52b240UL
#define DST_OFF_DB_NV_USHORT_VAL_REG   0x52b260UL

#define DST_OFF_DB_NV_INT_THUNK        0x18fa50UL
#define DST_OFF_DB_NV_INT_CN           0x52b200UL
#define DST_OFF_DB_NV_INT_SET_REG      0x52b1a0UL
#define DST_OFF_DB_NV_INT_VAL_REG      0x52b1c0UL

#define DST_OFF_DB_NV_UINT_THUNK       0x18fb60UL
#define DST_OFF_DB_NV_UINT_CN          0x52b160UL
#define DST_OFF_DB_NV_UINT_SET_REG     0x52b100UL
#define DST_OFF_DB_NV_UINT_VAL_REG     0x52b120UL

#define DST_OFF_DB_NV_BOOL_THUNK       0x18fc70UL
#define DST_OFF_DB_NV_BOOL_CN          0x52b0c0UL
#define DST_OFF_DB_NV_BOOL_SET_REG     0x52b060UL
#define DST_OFF_DB_NV_BOOL_VAL_REG     0x52b080UL

#define DST_OFF_DB_NV_HASH_THUNK       0x18fd80UL
#define DST_OFF_DB_NV_HASH_CN          0x52b020UL
#define DST_OFF_DB_NV_HASH_SET_REG     0x52afc0UL
#define DST_OFF_DB_NV_HASH_VAL_REG     0x52afe0UL

#define DST_OFF_DB_NV_TINYBYTE_THUNK   0x1901c0UL
#define DST_OFF_DB_NV_TINYBYTE_CN      0x52ada0UL
#define DST_OFF_DB_NV_TINYBYTE_SET_REG 0x52ad40UL
#define DST_OFF_DB_NV_TINYBYTE_VAL_REG 0x52ad60UL

#define DST_OFF_DB_NV_SMBYTE_THUNK     0x1902d0UL
#define DST_OFF_DB_NV_SMBYTE_CN        0x52ad00UL
#define DST_OFF_DB_NV_SMBYTE_SET_REG   0x52aca0UL
#define DST_OFF_DB_NV_SMBYTE_VAL_REG   0x52acc0UL

/* Opt 25: Fast StringHash, single-pass RegisterNetVar, fast cNetVar ctor */
#define DST_OFF_STRING_HASH            0x34bbf0UL
#define DST_OFF_NETVAR_CTOR            0x195e10UL
#define DST_OFF_NETVAR_BASE_VTBL       0x51fe28UL
#define DST_OFF_RBTREE_INS_REBAL       0x040ad0UL
#define DST_OFF_STR_M_REPLACE          0x03ff90UL

/* Opt 26: cSimulation::Update per-frame JIT budget reset */
#define DST_OFF_SIM_UPDATE             0x1a3100UL

/* Opt 27: Direct-Bridge Expansion Round 2 (Build 765779 LuaLunar RVAs) */
#define DST_OFF_DB_TRANSFORM_SETSCALE    0x525420UL
#define DST_OFF_DB_TRANSFORM_SETNOFACED  0x525480UL
#define DST_OFF_DB_TRANSFORM_SET2FACED   0x5254a0UL
#define DST_OFF_DB_TRANSFORM_SET4FACED   0x5254c0UL
#define DST_OFF_DB_TRANSFORM_SET6FACED   0x5254e0UL
#define DST_OFF_DB_TRANSFORM_SET8FACED   0x525500UL
#define DST_OFF_DB_TRANSFORM_SETSCALE_M  0x0ac840UL
#define DST_OFF_DB_TRANSFORM_SETNOF_M    0x0ad0f0UL
#define DST_OFF_DB_TRANSFORM_SET2F_M     0x0ad390UL
#define DST_OFF_DB_TRANSFORM_SET4F_M     0x0ad4d0UL
#define DST_OFF_DB_TRANSFORM_SET6F_M     0x0ad240UL
#define DST_OFF_DB_TRANSFORM_SET8F_M     0x0ad8c0UL
#define DST_OFF_DB_TRANSFORM_SETSCALE_FN 0x150de0UL
#define DST_OFF_DB_TRANSFORM_SETFACED_FN 0x151250UL

#define DST_OFF_DB_PHYSICS_GETRADIUS     0x5294a0UL
#define DST_OFF_DB_PHYSICS_SETMASS       0x529500UL
#define DST_OFF_DB_PHYSICS_SETCGROUP     0x529720UL
#define DST_OFF_DB_PHYSICS_SETFRIC       0x5297a0UL
#define DST_OFF_DB_PHYSICS_SETREST       0x5297c0UL
#define DST_OFF_DB_PHYSICS_SETDAMP       0x5297e0UL
#define DST_OFF_DB_PHYSICS_GETRADIUS_M   0x12fc90UL
#define DST_OFF_DB_PHYSICS_SETMASS_M     0x12d680UL
#define DST_OFF_DB_PHYSICS_SETCGROUP_M   0x12d530UL
#define DST_OFF_DB_PHYSICS_SETFRIC_M     0x12e660UL
#define DST_OFF_DB_PHYSICS_SETREST_M     0x12e1e0UL
#define DST_OFF_DB_PHYSICS_SETDAMP_M     0x12d7d0UL
#define DST_OFF_DB_PHYSICS_SETMASS_FN    0x129020UL
#define DST_OFF_DB_PHYSICS_SETCGROUP_FN  0x129450UL
#define DST_OFF_DB_PHYSICS_SETFRIC_FN    0x128f00UL
#define DST_OFF_DB_PHYSICS_SETREST_FN    0x128eb0UL
#define DST_OFF_DB_PHYSICS_SETDAMP_FN    0x12ad90UL

#define DST_OFF_DB_ANIM_PLAYANIM         0x525da0UL
#define DST_OFF_DB_ANIM_SETBUILD         0x525dc0UL
#define DST_OFF_DB_ANIM_SETBANK          0x525e20UL
#define DST_OFF_DB_ANIM_SETLAYER         0x525e60UL
#define DST_OFF_DB_ANIM_PUSHANIM         0x525f40UL
#define DST_OFF_DB_ANIM_PAUSE            0x525fe0UL
#define DST_OFF_DB_ANIM_RESUME           0x526000UL
#define DST_OFF_DB_ANIM_SETPERCENT       0x526020UL
#define DST_OFF_DB_ANIM_SETTIME          0x526100UL
#define DST_OFF_DB_ANIM_SETDTMUL         0x526140UL
#define DST_OFF_DB_ANIM_OVRSYM           0x5261a0UL
#define DST_OFF_DB_ANIM_CLROVRSYM        0x526260UL
#define DST_OFF_DB_ANIM_SETFINOFS        0x5262e0UL
#define DST_OFF_DB_ANIM_SETSORTORD       0x526300UL
#define DST_OFF_DB_ANIM_SETORIENT        0x5263a0UL
#define DST_OFF_DB_ANIM_CLRBLOOM         0x5266a0UL
#define DST_OFF_DB_ANIM_SETBLOOM         0x5266c0UL
#define DST_OFF_DB_ANIM_SETHAUNT         0x526720UL
#define DST_OFF_DB_ANIM_PLAYANIM_M       0x0d6e90UL
#define DST_OFF_DB_ANIM_SETBUILD_M       0x0cfa40UL
#define DST_OFF_DB_ANIM_SETBANK_M        0x0d02f0UL
#define DST_OFF_DB_ANIM_SETLAYER_M       0x0d1910UL
#define DST_OFF_DB_ANIM_PUSHANIM_M       0x0d6c90UL
#define DST_OFF_DB_ANIM_PAUSE_M          0x0d4990UL
#define DST_OFF_DB_ANIM_RESUME_M         0x0d4160UL
#define DST_OFF_DB_ANIM_SETPERCENT_M     0x0d1a60UL
#define DST_OFF_DB_ANIM_SETTIME_M        0x0d0040UL
#define DST_OFF_DB_ANIM_SETDTMUL_M       0x0d2d50UL
#define DST_OFF_DB_ANIM_OVRSYM_M         0x0d7810UL
#define DST_OFF_DB_ANIM_CLROVRSYM_M      0x0cfd60UL
#define DST_OFF_DB_ANIM_SETFINOFS_M      0x0d2360UL
#define DST_OFF_DB_ANIM_SETSORTORD_M     0x0d2090UL
#define DST_OFF_DB_ANIM_SETORIENT_M      0x0cea50UL
#define DST_OFF_DB_ANIM_CLRBLOOM_M       0x0cd950UL
#define DST_OFF_DB_ANIM_SETBLOOM_M       0x0cf4f0UL
#define DST_OFF_DB_ANIM_SETHAUNT_M       0x0cf640UL
#define DST_OFF_DB_ANIM_PLAYANIM_FN      0x0b31f0UL
#define DST_OFF_DB_ANIM_SETBUILD_FN      0x0b2da0UL
#define DST_OFF_DB_ANIM_SETBANK_FN       0x0b3260UL
#define DST_OFF_DB_ANIM_SETLAYER_FN      0x0b2a40UL
#define DST_OFF_DB_ANIM_PUSHANIM_FN      0x0b7570UL
#define DST_OFF_DB_ANIM_PAUSERES_FN      0x0b4590UL
#define DST_OFF_DB_ANIM_SETPERCENT_FN    0x0b3890UL
#define DST_OFF_DB_ANIM_SETTIME_FN       0x0b37b0UL
#define DST_OFF_DB_ANIM_SETDTMUL_FN      0x0b5280UL
#define DST_OFF_DB_ANIM_OVRSYM_FN        0x0b1560UL
#define DST_OFF_DB_ANIM_CLROVRSYM_FN     0x0b2720UL
#define DST_OFF_DB_ANIM_SETFINOFS_FN     0x0b38e0UL
#define DST_OFF_DB_ANIM_SETSORTORD_FN    0x0b4670UL
#define DST_OFF_DB_ANIM_SETORIENT_FN     0x0b4a00UL
#define DST_OFF_DB_ANIM_SETBLOOM_FN      0x0b4840UL
#define DST_OFF_DB_ANIM_SETHAUNT_FN      0x0b4730UL

#define DST_OFF_DB_SOUND_THUNK           0x0fa950UL
#define DST_OFF_DB_SOUND_CN              0x527ce0UL
#define DST_OFF_DB_SOUND_KILL            0x527b80UL
#define DST_OFF_DB_SOUND_KILLALL         0x527ba0UL
#define DST_OFF_DB_SOUND_PLAY            0x527bc0UL
#define DST_OFF_DB_SOUND_KILL_M          0x0fabc0UL
#define DST_OFF_DB_SOUND_KILLALL_M       0x0fb020UL
#define DST_OFF_DB_SOUND_PLAY_M          0x0fb790UL
#define DST_OFF_DB_SOUND_KILL_FN         0x0ef2e0UL
#define DST_OFF_DB_SOUND_KILLALL_FN      0x0efb60UL
#define DST_OFF_DB_SOUND_PLAY1_FN        0x0ee630UL

#define DST_OFF_DB_DYNSHAD_THUNK         0x154fd0UL
#define DST_OFF_DB_DYNSHAD_CN            0x52a380UL
#define DST_OFF_DB_DYNSHAD_SETSIZE       0x52a320UL
#define DST_OFF_DB_DYNSHAD_ENABLE        0x52a340UL
#define DST_OFF_DB_DYNSHAD_SETSIZE_M     0x155140UL
#define DST_OFF_DB_DYNSHAD_ENABLE_M      0x1551a0UL
#define DST_OFF_DB_DYNSHAD_SETSIZE_FN    0x147f60UL

#define DST_OFF_DB_LIGHT_THUNK           0x0fec20UL
#define DST_OFF_DB_LIGHT_CN              0x527ee0UL
#define DST_OFF_DB_LIGHT_ENABLE          0x527d00UL
#define DST_OFF_DB_LIGHT_SETRADIUS       0x527d40UL
#define DST_OFF_DB_LIGHT_SETFALLOFF      0x527da0UL
#define DST_OFF_DB_LIGHT_SETINTENS       0x527de0UL
#define DST_OFF_DB_LIGHT_SETCOLOUR       0x527e20UL
#define DST_OFF_DB_LIGHT_ENABLE_M        0x0ff3e0UL
#define DST_OFF_DB_LIGHT_SETRADIUS_M     0x0feff0UL
#define DST_OFF_DB_LIGHT_SETFALLOFF_M    0x0ff140UL
#define DST_OFF_DB_LIGHT_SETINTENS_M     0x0ff290UL
#define DST_OFF_DB_LIGHT_SETCOLOUR_M     0x0ff7d0UL
#define DST_OFF_DB_LIGHT_ENABLE_FN       0x13fcd0UL
#define DST_OFF_DB_LIGHT_SETRADIUS_FN    0x13fee0UL
#define DST_OFF_DB_LIGHT_SETFALLOFF_FN   0x13ff10UL
#define DST_OFF_DB_LIGHT_SETINTENS_FN    0x13ff40UL
#define DST_OFF_DB_LIGHT_SETCOLOUR_FN    0x13fe00UL

#define DST_OFF_DB_MINIMAP_THUNK         0x0da290UL
#define DST_OFF_DB_MINIMAP_CN            0x526d60UL
#define DST_OFF_DB_MINIMAP_SETICON       0x526c20UL
#define DST_OFF_DB_MINIMAP_SETPRIO       0x526c60UL
#define DST_OFF_DB_MINIMAP_SETICON_M     0x0db2e0UL
#define DST_OFF_DB_MINIMAP_SETPRIO_M     0x0d9de0UL
#define DST_OFF_DB_MINIMAP_SETICON_FN    0x0dcf40UL

/* Opt 28: SetShape skip btDbvt + Bullet solver m_numIterations + SpawnPrefabFromSim */
#define DST_OFF_SETSHAPE_DBVT_SITE       0x12a420UL
#define DST_OFF_BT_DBVT_CTOR             0x3962b0UL
#define DST_OFF_BT_DBVT_INSERT           0x3963c0UL
#define DST_OFF_BT_SOLVER_ITERS_SITE     0x366cc3UL
#define DST_OFF_SIM_SPAWN_PREFAB         0x1a1eb0UL
#define DST_OFF_ENT_POST_SPAWN_FN        0x1a9d00UL
#define DST_OFF_LUAL_CHECKINTEGER        0x42ea00UL

/* Opt 29: O(1) cNode::AddChild / RemoveChild / ~cNode */
#define DST_OFF_CNODE_DTOR               0x099700UL
#define DST_OFF_CNODE_MARK_DIRTY         0x099850UL
#define DST_OFF_CNODE_INIT               0x0998b0UL
#define DST_OFF_CNODE_CTOR               0x099990UL
#define DST_OFF_CNODE_VEC_REALLOC        0x099df0UL
#define DST_OFF_CNODE_ADD_CHILD          0x09a970UL
#define DST_OFF_CNODE_REMOVE_CHILD       0x09aaa0UL
#define DST_OFF_CNODE_VTBL               0x5166e0UL
#define DST_OFF_OP_DELETE                0x324110UL

/* Opt 30: O(1) RakNet::NetworkIDManager */
#define DST_OFF_NETIDOBJ_GET_ID          0x2e6780UL
#define DST_OFF_NETIDMGR_DTOR            0x2e8a80UL
#define DST_OFF_NETIDMGR_DEL_DTOR        0x2e8a90UL
#define DST_OFF_NETIDMGR_CTOR            0x2e8aa0UL
#define DST_OFF_NETIDMGR_GET_OBJ         0x2e8b00UL
#define DST_OFF_NETIDMGR_GET_NEW_ID      0x2e8b60UL
#define DST_OFF_NETIDMGR_TRACK           0x2e8c70UL
#define DST_OFF_NETIDMGR_STOP_TRACK      0x2e8cd0UL
#define DST_OFF_NETIDMGR_VTBL            0x51b0f0UL

/* Opt 32: Fast cEntity::CreateSceneNode */
#define DST_OFF_ENT_CREATE_SCENENODE     0x1aa110UL

/* Opt 34: Fast Entity:AddNetwork, ReplicaManager bulk QueryReplicaList,
   cNetworkComponent ctor, and dense net_ushortarray:set */
#define DST_OFF_OL_REMOVE_AT_INDEX       0x26ee00UL
#define DST_OFF_QRL_PUSH_OUT             0x26f400UL
#define DST_OFF_QRL_SKIP_DEFAULT_VFN     0x24b300UL
#define DST_OFF_QRL_QDEST_DEFAULT_VFN    0x0e3460UL
#define DST_OFF_QRL_FILE_STR             0x45a648UL
#define DST_OFF_OP_DEL_ARR               0x324140UL
#define DST_OFF_NETCOMP_CTOR             0x0e48a0UL
#define DST_OFF_NETCOMP_VTBL             0x51edf0UL
#define DST_OFF_NETCOMP_TYPEID           0x64d5c3eeU
#define DST_OFF_NETCOMP_GUID_DEFAULT     0x5e4690UL
#define DST_OFF_NETCOMP_ADDR_DEFAULT     0x580280UL
#define DST_OFF_ENT_ADD_NETWORK          0x0f5620UL
#define DST_OFF_ENT_COMP_PROXY_VTBL      0x517998UL
#define DST_OFF_ENT_ATTACH_COMP          0x1b40f0UL
#define DST_OFF_ENT_COMPLIST_PUSH        0x0a5980UL
#define DST_OFF_MUTEX_LOCK               0x32cb00UL
#define DST_OFF_MUTEX_UNLOCK             0x32cb10UL
#define DST_OFF_NET_PROXY_COUNTER        0x580344UL
#define DST_OFF_LUA_PUSH_UDATA           0x4215c0UL

/* Opt 35: Direct-Bridge Round 3 (+37 Verified Leaf Intrinsics: 93 -> 130) +
   AnimState SetAddColour / SetMultColour fast-path hooks */
#define DST_OFF_DB_ENTITY_SETCANSLEEP    0x52b900UL
#define DST_OFF_DB_ENTITY_SETINLIMBO     0x52b8a0UL
#define DST_OFF_DB_ENTITY_SETCLICKABLE   0x52b940UL
#define DST_OFF_DB_ENTITY_SETPREFAB      0x52b640UL
#define DST_OFF_DB_ENTITY_SETAABB        0x52b620UL
#define DST_OFF_DB_ENTITY_SETCANSLEEP_M  0x1aef40UL
#define DST_OFF_DB_ENTITY_SETINLIMBO_M   0x1aefd0UL
#define DST_OFF_DB_ENTITY_SETCLICKABLE_M 0x1af050UL
#define DST_OFF_DB_ENTITY_SETPREFAB_M    0x1b00b0UL
#define DST_OFF_DB_ENTITY_SETAABB_M      0x1b01e0UL
#define DST_OFF_DB_ENTITY_SETPREFAB_FN   0x1a9c30UL
#define DST_OFF_DB_ENTITY_SETAABB_FN     0x1aa040UL

#define DST_OFF_DB_TRANSFORM_GETFACING   0x525440UL
#define DST_OFF_DB_TRANSFORM_GETFROT     0x525460UL
#define DST_OFF_DB_TRANSFORM_GETSCALE    0x525400UL
#define DST_OFF_DB_TRANSFORM_UPDATE      0x525380UL
#define DST_OFF_DB_TRANSFORM_CLRHIST     0x5255e0UL
#define DST_OFF_DB_TRANSFORM_GETFACING_M 0x0aeb90UL
#define DST_OFF_DB_TRANSFORM_GETFROT_M   0x0aecf0UL
#define DST_OFF_DB_TRANSFORM_GETSCALE_M  0x0ae4c0UL
#define DST_OFF_DB_TRANSFORM_UPDATE_M    0x0ae380UL
#define DST_OFF_DB_TRANSFORM_CLRHIST_M   0x0adf90UL
#define DST_OFF_DB_TRANSFORM_GETFROT_FN  0x14f320UL
#define DST_OFF_DB_TRANSFORM_UPDATE_FN   0x150420UL
#define DST_OFF_DB_TRANSFORM_CLRHIST_FN  0x14f5d0UL

#define DST_OFF_DB_PHYSICS_ISACTIVE      0x529600UL
#define DST_OFF_DB_PHYSICS_GETMASS       0x5294e0UL
#define DST_OFF_DB_PHYSICS_GETHEIGHT     0x5294c0UL
#define DST_OFF_DB_PHYSICS_GETCMASK      0x529680UL
#define DST_OFF_DB_PHYSICS_GETCGROUP     0x529700UL
#define DST_OFF_DB_PHYSICS_GETVEL        0x529420UL
#define DST_OFF_DB_PHYSICS_GETMVEL       0x529340UL
#define DST_OFF_DB_PHYSICS_SETCOLL       0x529540UL
#define DST_OFF_DB_PHYSICS_SETTEMPM0     0x529520UL
#define DST_OFF_DB_PHYSICS_CLRHIST       0x529840UL
#define DST_OFF_DB_PHYSICS_ISACTIVE_M    0x130230UL
#define DST_OFF_DB_PHYSICS_GETMASS_M     0x12fdf0UL
#define DST_OFF_DB_PHYSICS_GETHEIGHT_M   0x12fb30UL
#define DST_OFF_DB_PHYSICS_GETCMASK_M    0x12ff50UL
#define DST_OFF_DB_PHYSICS_GETCGROUP_M   0x1300c0UL
#define DST_OFF_DB_PHYSICS_GETVEL_M      0x12f710UL
#define DST_OFF_DB_PHYSICS_GETMVEL_M     0x12f590UL
#define DST_OFF_DB_PHYSICS_SETCOLL_M     0x12e330UL
#define DST_OFF_DB_PHYSICS_SETTEMPM0_M   0x12d3e0UL
#define DST_OFF_DB_PHYSICS_CLRHIST_M     0x12dee0UL
#define DST_OFF_DB_PHYSICS_GETVEL_FN     0x12ad40UL
#define DST_OFF_DB_PHYSICS_SETCOLL_FN    0x12ac80UL
#define DST_OFF_DB_PHYSICS_SETTEMPM0_FN  0x129160UL
#define DST_OFF_DB_PHYSICS_CLRHIST_FN    0x128740UL

#define DST_OFF_DB_ANIM_HIDE             0x525f60UL
#define DST_OFF_DB_ANIM_SHOW             0x525f80UL
#define DST_OFF_DB_ANIM_HIDESYM          0x525fa0UL
#define DST_OFF_DB_ANIM_SHOWSYM          0x525fc0UL
#define DST_OFF_DB_ANIM_SETHUE           0x526080UL
#define DST_OFF_DB_ANIM_SETSAT           0x5260a0UL
#define DST_OFF_DB_ANIM_SETBRIGHT        0x5260c0UL
#define DST_OFF_DB_ANIM_SETFRAME         0x526120UL
#define DST_OFF_DB_ANIM_GETLAYER         0x525e80UL
#define DST_OFF_DB_ANIM_CLRALLOVR        0x526240UL
#define DST_OFF_DB_ANIM_HIDE_M           0x0d27a0UL
#define DST_OFF_DB_ANIM_SHOW_M           0x0d21f0UL
#define DST_OFF_DB_ANIM_HIDESYM_M        0x0d2630UL
#define DST_OFF_DB_ANIM_SHOWSYM_M        0x0d24c0UL
#define DST_OFF_DB_ANIM_SETHUE_M         0x0d12c0UL
#define DST_OFF_DB_ANIM_SETSAT_M         0x0d0bd0UL
#define DST_OFF_DB_ANIM_SETBRIGHT_M      0x0d0d20UL
#define DST_OFF_DB_ANIM_SETFRAME_M       0x0d2ea0UL
#define DST_OFF_DB_ANIM_GETLAYER_M       0x0d5700UL
#define DST_OFF_DB_ANIM_CLRALLOVR_M      0x0cfc20UL
#define DST_OFF_DB_ANIM_HIDE_FN          0x0b7610UL
#define DST_OFF_DB_ANIM_SHOW_FN          0x0b3590UL
#define DST_OFF_DB_ANIM_HIDESYM_FN       0x0b3660UL
#define DST_OFF_DB_ANIM_SHOWSYM_FN       0x0b36c0UL
#define DST_OFF_DB_ANIM_SETHUE_FN        0x0b3940UL
#define DST_OFF_DB_ANIM_SETSAT_FN        0x0b39f0UL
#define DST_OFF_DB_ANIM_SETBRIGHT_FN     0x0b3a80UL
#define DST_OFF_DB_ANIM_SETFRAME_FN      0x0b37e0UL
#define DST_OFF_DB_ANIM_CLRALLOVR_FN     0x0b2790UL
#define DST_OFF_ANIM_SETADDCOL_M         0x0d8ae0UL
#define DST_OFF_ANIM_SETMULTCOL_M        0x0d8840UL
#define DST_OFF_ANIM_SETADDCOL_FN        0x0b3e50UL
#define DST_OFF_ANIM_SETMULTCOL_FN       0x0b4050UL

#define DST_OFF_DB_LIGHT_ISENABLED       0x527d20UL
#define DST_OFF_DB_LIGHT_GETRADIUS       0x527d60UL
#define DST_OFF_DB_LIGHT_GETFALLOFF      0x527dc0UL
#define DST_OFF_DB_LIGHT_GETINTENS       0x527e00UL
#define DST_OFF_DB_LIGHT_ENCLIMOD        0x527ea0UL
#define DST_OFF_DB_LIGHT_ISENABLED_M     0x100160UL
#define DST_OFF_DB_LIGHT_GETRADIUS_M     0x100000UL
#define DST_OFF_DB_LIGHT_GETFALLOFF_M    0x0ffd40UL
#define DST_OFF_DB_LIGHT_GETINTENS_M     0x0ffbe0UL
#define DST_OFF_DB_LIGHT_ENCLIMOD_M      0x0ff530UL
#define DST_OFF_DB_LIGHT_ENCLIMOD_FN     0x13fdd0UL

#define DST_OFF_DB_SOUND_PLAYING         0x527c60UL
#define DST_OFF_DB_SOUND_PLAYING_M       0x0fb600UL
#define DST_OFF_DB_SOUND_PLAYING_FN      0x0ec2f0UL

#define DST_OFF_DB_NETWORK_THUNK         0x0f3430UL
#define DST_OFF_DB_NETWORK_CN            0x527680UL
#define DST_OFF_DB_NETWORK_GETNETID      0x527640UL
#define DST_OFF_DB_NETWORK_GETNETID_M    0x0f4300UL

/* Opt 36: Fast SimProxy::SpawnPrefab */
#define DST_OFF_SIM_PROXY_SPAWN_PREFAB   0x1d20d0UL
#define DST_OFF_RM3_REFERENCE            0x30eb20UL

/* Opt 38: Headless cEntityManager::PostUpdateComponents & SoundEmitter::PostUpdate */
#define DST_OFF_SOUND_POSTUPDATE         0x0eee60UL
#define DST_OFF_FOLLOWER_POSTUPDATE      0x0c92e0UL
#define DST_OFF_FMOD_EV_GETSTATE_PLT     0x040860UL
#define DST_OFF_FMOD_EV_RELEASE_PLT      0x03f700UL

/* Opt 39: NetVar / RB-tree Slab Pools, SetPristine Fast, QueryConstruction IsVis */
#define DST_OFF_RBTREE_MNETVARS_ERASE    0x1accc0UL
#define DST_OFF_COMP_ASNET_NULL1         0x0a4270UL
#define DST_OFF_COMP_ASNET_NULL2         0x06ea50UL
#define DST_OFF_COMP_ASNET_THIS          0x06ea40UL
#define DST_OFF_SET_PRISTINE_TAGCOPY     0x346890UL
#define DST_OFF_NETCOMP_IS_VIS_CLI       0x0e51f0UL
#define DST_OFF_NETCOMP_IS_VIS_INNER     0x0e5010UL
#define DST_OFF_RAKSTR_CTOR              0x2e6e10UL
#define DST_OFF_RAKSTR_DTOR              0x2e75d0UL

/* 15 net_* Lua constructors (0x195f30..0x196ca0) & deleting dtors (vtable[1]) */
#define DST_OFF_NV_CTOR_FLOAT            0x195f30UL
#define DST_OFF_NV_CTOR_BYTE             0x196020UL
#define DST_OFF_NV_CTOR_SHORTINT         0x196110UL
#define DST_OFF_NV_CTOR_USHORTINT        0x196200UL
#define DST_OFF_NV_CTOR_INT              0x1962f0UL
#define DST_OFF_NV_CTOR_UINT             0x1963e0UL
#define DST_OFF_NV_CTOR_BOOL             0x1964d0UL
#define DST_OFF_NV_CTOR_HASH             0x1965c0UL
#define DST_OFF_NV_CTOR_STRING           0x1966c0UL
#define DST_OFF_NV_CTOR_ENTITY           0x1967b0UL
#define DST_OFF_NV_CTOR_TINYBYTE         0x1968a0UL
#define DST_OFF_NV_CTOR_SMALLBYTE        0x196990UL
#define DST_OFF_NV_CTOR_BYTEARRAY        0x196a80UL
#define DST_OFF_NV_CTOR_USHORTARRAY      0x196b90UL
#define DST_OFF_NV_CTOR_SMALLBYTEARRAY   0x196ca0UL

#define DST_OFF_NV_DTOR1_FLOAT           0x18eb30UL
#define DST_OFF_NV_DTOR1_BYTE            0x18eb90UL
#define DST_OFF_NV_DTOR1_SHORTINT        0x18ebf0UL
#define DST_OFF_NV_DTOR1_USHORTINT       0x18ec50UL
#define DST_OFF_NV_DTOR1_INT             0x18ecb0UL
#define DST_OFF_NV_DTOR1_UINT            0x18ed10UL
#define DST_OFF_NV_DTOR1_BOOL            0x18ea10UL
#define DST_OFF_NV_DTOR1_HASH            0x18ea70UL
#define DST_OFF_NV_DTOR1_STRING          0x192180UL
#define DST_OFF_NV_DTOR1_ENTITY          0x18ead0UL
#define DST_OFF_NV_DTOR1_TINYBYTE        0x18ed70UL
#define DST_OFF_NV_DTOR1_SMALLBYTE       0x18edd0UL
#define DST_OFF_NV_DTOR1_BYTEARRAY       0x192220UL
#define DST_OFF_NV_DTOR1_USHORTARRAY     0x1921d0UL
#define DST_OFF_NV_DTOR1_SMALLBYTEARRAY  0x192380UL

#define DST_OFF_NV_CN_STRING             0x52af80UL
#define DST_OFF_NV_CN_ENTITY             0x52aee0UL
#define DST_OFF_NV_CN_BYTEARRAY          0x52ae40UL
#define DST_OFF_NV_CN_USHORTARRAY        0x52abc0UL
#define DST_OFF_NV_CN_SMALLBYTEARRAY     0x52ac60UL

#define DST_OFF_NV_CNT_FLOAT             0x580c8cUL
#define DST_OFF_NV_CNT_BYTE              0x580c88UL
#define DST_OFF_NV_CNT_SHORTINT          0x580c84UL
#define DST_OFF_NV_CNT_USHORTINT         0x580c80UL
#define DST_OFF_NV_CNT_INT               0x580c7cUL
#define DST_OFF_NV_CNT_UINT              0x580c78UL
#define DST_OFF_NV_CNT_BOOL              0x580c74UL
#define DST_OFF_NV_CNT_HASH              0x580c70UL
#define DST_OFF_NV_CNT_STRING            0x580c6cUL
#define DST_OFF_NV_CNT_ENTITY            0x580c68UL
#define DST_OFF_NV_CNT_TINYBYTE          0x580c60UL
#define DST_OFF_NV_CNT_SMALLBYTE         0x580c5cUL
#define DST_OFF_NV_CNT_BYTEARRAY         0x580c64UL
#define DST_OFF_NV_CNT_USHORTARRAY       0x580c54UL
#define DST_OFF_NV_CNT_SMALLBYTEARRAY    0x580c58UL

/* Opt 39B: Scalar net_* set_local Luna reg entries (SET_REG - 0x20, mfunc=0x39) */
#define DST_OFF_DB_NV_FLOAT_SL_REG       0x52b400UL
#define DST_OFF_DB_NV_BYTE_SL_REG        0x52b360UL
#define DST_OFF_DB_NV_SHORT_SL_REG       0x52b2c0UL
#define DST_OFF_DB_NV_USHORT_SL_REG      0x52b220UL
#define DST_OFF_DB_NV_INT_SL_REG         0x52b180UL
#define DST_OFF_DB_NV_UINT_SL_REG        0x52b0e0UL
#define DST_OFF_DB_NV_BOOL_SL_REG        0x52b040UL
#define DST_OFF_DB_NV_HASH_SL_REG        0x52afa0UL
#define DST_OFF_DB_NV_TINYBYTE_SL_REG    0x52ad20UL
#define DST_OFF_DB_NV_SMBYTE_SL_REG      0x52ac80UL

/* Opt 40: Direct-Bridge AnimState SetAddColour/SetMultColour + Fast Entity:Add* */
#define DST_OFF_DB_ANIM_SETADDCOL        0x526040UL
#define DST_OFF_DB_ANIM_SETMULTCOL       0x526060UL
#define DST_OFF_ENT_GETCOMP_BY_ID        0x1b3f10UL
#define DST_OFF_ENT_ADD_TRANSFORM        0x0af090UL
#define DST_OFF_ENT_ADD_ANIMSTATE        0x0d92a0UL
#define DST_OFF_ENT_ADD_SOUND            0x0fc270UL
#define DST_OFF_ENT_ADD_PHYSICS          0x130f50UL
#define DST_OFF_COMP_PROXY_VTBL_TR       0x516a78UL
#define DST_OFF_COMP_PROXY_VTBL_ANIM     0x5172c0UL
#define DST_OFF_COMP_PROXY_VTBL_SND      0x517a58UL
#define DST_OFF_COMP_PROXY_VTBL_PHYS     0x518508UL
#define DST_OFF_PROXY_CNT_TR             0x57ff54UL
#define DST_OFF_PROXY_CNT_ANIM           0x580174UL
#define DST_OFF_PROXY_CNT_SND            0x5803b4UL
#define DST_OFF_PROXY_CNT_PHYS           0x5806b4UL
#define DST_COMP_TYPEID_TRANSFORM        0x36e2166cu
#define DST_COMP_TYPEID_ANIMSTATE        0x1f59da00u
#define DST_COMP_TYPEID_NETWORK          0x64d5c3eeu
#define DST_COMP_TYPEID_SOUND            0xeea70effu
#define DST_COMP_TYPEID_PHYSICS          0xea2ffc07u

/* Opt 41: Native cEntity::PostSpawn */
#define DST_OFF_DB_SIM_SPAWNPREFAB       0x52c200UL
#define DST_OFF_COMP_POSTSPAWN_NOOP      0x06e9b0UL

/* Opt 42: Multi-Threaded Bullet Physics (narrowphase + island solver) */
#define DST_OFF_BT_DISPATCH_ALL_PAIRS    0x38d830UL
#define DST_OFF_BT_DEFAULT_NEAR_CB       0x38d440UL
#define DST_OFF_BT_NEEDS_COLLISION       0x38d930UL
#define DST_OFF_BT_MANIFOLD_RES_CTOR     0x3839e0UL
#define DST_OFF_BT_MANIFOLD_ADD_CP       0x383920UL
#define DST_OFF_BT_CONTACT_PROC_CB_PTR   0x5e6558UL
#define DST_OFF_BT_CONTACT_DEST_CB_PTR   0x5e6560UL
#define DST_OFF_BT_CONTACT_ADD_CB_PTR    0x5e6960UL
#define DST_OFF_BT_BUILD_PROC_ISLANDS    0x3829b0UL
#define DST_OFF_BT_BUILD_ISLANDS         0x382390UL
#define DST_OFF_BT_INPLACE_ISLAND_VTBL   0x51bea0UL
#define DST_OFF_BT_SOLVER_CTOR           0x374560UL
#define DST_OFF_BT_SOLVER_DTOR           0x373320UL
#define DST_OFF_BT_SOLVER_SOLVE_GROUP    0x373280UL

/* Opt 44: Zero-copy SpatialHash::QueryTwoCircles + CheckSleepers */
#define DST_OFF_SH_QUERY_TWO_CIRCLES     0x203a60UL
#define DST_OFF_CHECKSLEEPERS_COPY_SITE  0x211923UL
#define DST_OFF_SERVER_SLEEP_CB          0x274ba0UL
#define DST_OFF_NETCOMP_SET_CLIENT_BIT   0x0e4f40UL
#define DST_OFF_NETCOMP_SET_ALL_BITS     0x0e4f90UL
#define DST_OFF_SLEEP_DIST_SQ_SLEEPING   0x44980cUL
#define DST_OFF_SLEEP_DIST_SQ_AWAKE      0x449810UL
#define DST_OFF_VEC_ENT_PUSH_SLOW        0x0e5620UL

/* Opt 45: Fast AutoConstructByQuery (bulk OnLocalReference) */
#define DST_OFF_RM3_AUTOCONSTRUCT_QUERY  0x3103b0UL
#define DST_OFF_RM3_ON_LOCAL_REF         0x30f100UL
#define DST_OFF_RM3_OL_REMOVE_AT         0x30af20UL
#define DST_OFF_RM3_OL_GET_IDX           0x30c5a0UL
#define DST_OFF_RM3_CMP_REF_IDX          0x30ab50UL
#define DST_OFF_RM3_QCM_DEFAULT          0x30ab30UL
#define DST_OFF_RM3_QRL_DEFAULT          0x30ab40UL
#define DST_OFF_OP_NEW                   0x324080UL
#define DST_OFF_OP_DEL_ARR               0x324140UL

/* Round 11 (Opts 46-50) verified Build 765779 offsets */
/* Opt 46: Fast FlushPendingEntities (PostFlush, RemoveFromAwakeList, Phase D) */
#define DST_OFF_ENT_POSTFLUSH            0x1a9d90UL
#define DST_OFF_COMP_NOOP_POSTFLUSH      0x06e9c0UL
#define DST_OFF_COMP_REMOVE_AWAKE        0x1b3340UL
#define DST_OFF_COMP_ADD_AWAKE           0x1b5870UL
#define DST_OFF_EM_FLUSH_PHASE_D_SITE    0x1b9a93UL
#define DST_OFF_EM_FLUSH_PHASE_D_CONT    0x1b9a98UL
#define DST_OFF_EM_FLUSH_PHASE_D_LOOP2   0x1b9dadUL
#define DST_OFF_SH_FIND_CELL_ENT         0x1b5000UL
#define DST_OFF_SH_FIND_CELL_NODE        0x1b5cb0UL
#define DST_OFF_VEC_ERASE_ENT            0x1acec0UL
#define DST_OFF_VEC_ERASE_NODE           0x1b5d10UL
#define DST_OFF_SIM_ON_REMOVE_ENT        0x1a0950UL
#define DST_OFF_RBTREE_ERASE_REBAL       0x0406b0UL

/* Opt 48: Bullet MT v2 (btCC::removeChildAlgorithms + substep cap constants) */
#define DST_OFF_BT_CC_REMOVE_CHILDREN    0x3c7c70UL
#define DST_OFF_FLOAT_ZERO               0x442054UL
#define DST_OFF_FLOAT_DT_30HZ            0x43f4c4UL
#define DST_OFF_FLOAT_DT_60HZ            0x43d4bcUL

/* Opt 50: Direct-Bridge AnimState:SetRayTestOnBB */
#define DST_OFF_DB_ANIM_SETRAYTEST       0x526160UL
#define DST_OFF_DB_ANIM_SETRAYTEST_M     0x0d04d0UL
#define DST_OFF_DB_ANIM_SETRAYTEST_FN    0x0b5260UL

/* Round 12 (Opts 51-55) verified Build 765779 offsets */
/* Opt 51B: RM3::Dereference + Connection_RM3::DereferenceFromConstructedList */
#define DST_OFF_RM3_DEREFERENCE          0x30c7f0UL
#define DST_OFF_RM3_DEREF_CONSTRUCTED    0x30c670UL
#define DST_OFF_NETCOMP_VTBL             0x51edf0UL

/* Opt 53D: net_ushortarray Luna thunk, set/set_local regs, dtor0 & Deserialize */
#define DST_OFF_DB_NV_USHORTARR_THUNK    0x1904f0UL
#define DST_OFF_DB_NV_USHORTARR_SL_REG   0x52ab40UL
#define DST_OFF_DB_NV_USHORTARR_SET_REG  0x52ab60UL
#define DST_OFF_NV_DTOR0_USHORTARRAY     0x18eea0UL
#define DST_OFF_NV_DESER_USHORTARRAY     0x198190UL

/* Opt 54B/C: SimProxy::CreateEntity + EntityProxy + 5 cComponentProxy del_dtors */
#define DST_OFF_SIM_PROXY_CREATE_ENTITY  0x1ca160UL
#define DST_OFF_EM_CREATE_ENTITY         0x1b3bf0UL
#define DST_OFF_ENTITY_PROXY_COUNTER     0x580de4UL
#define DST_OFF_COMP_PROXY_DTOR1_NET     0x0f32b0UL
#define DST_OFF_COMP_PROXY_DTOR1_TR      0x0aca10UL
#define DST_OFF_COMP_PROXY_DTOR1_ANIM    0x0cd970UL
#define DST_OFF_COMP_PROXY_DTOR1_SND     0x0fa930UL
#define DST_OFF_COMP_PROXY_DTOR1_PHYS    0x12c090UL

/* Opt 55C: btCollisionWorld::updateAabbs (vtable-only in Build 765779) */
#define DST_OFF_BT_UPDATE_AABBS_FN       0x3884d0UL
#define DST_OFF_BT_CW_UPDATE_AABBS_SL1   0x51c1a0UL
#define DST_OFF_BT_CW_UPDATE_AABBS_SL2   0x521ce0UL
#define DST_OFF_BT_CW_UPDATE_AABBS_SL3   0x521e08UL

/* Round 13 (Opts 56, 57, 58, 55D) verified Build 765779 offsets */
/* Opt 57C: Batched RM3 BroadcastDestructionList & LastSerializationResult dtor */
#define DST_OFF_RM3_BCAST_DESTRUCT_LIST  0x30db40UL
#define DST_OFF_RM3_BCAST_DESTRUCT       0x30deb0UL
#define DST_OFF_RM3_LSR_DELETE           0x30aeb0UL
#define DST_OFF_NM_GET_SERVER_ADDR       0x1fe230UL
#define DST_OFF_SYSADDR_NE               0x2ec990UL
#define DST_OFF_UNASSIGNED_SYSADDR       0x580280UL

/* Opt 55D: btSequentialImpulseConstraintSolver giant-island parallel solver */
#define DST_OFF_BT_SOLVER_VTBL           0x51bfa8UL
#define DST_OFF_BT_SOLVER_SETUP          0x376fb0UL
#define DST_OFF_BT_SOLVER_ITERS          0x3731c0UL
#define DST_OFF_BT_SOLVER_FINISH         0x3735c0UL
#define DST_OFF_BT_SOLVER_ROW_GENERIC    0x374660UL
#define DST_OFF_BT_SOLVER_ROW_LOWER      0x374900UL
#define DST_OFF_BT_SOLVER_SPLIT_IMPULSE  0x374b90UL

/* Track 16B: Env-gated C++ engine sub-zone profiler offsets (STARVEJIT_DST_OPT_PROFILE_CPP=1) */
#define DST_OFF_EM_POST_UPDATE           0x1ba390UL
#define DST_OFF_EM_CHECK_SLEEPERS        0x1b6ba0UL
#define DST_OFF_BT_DBVT_CALC_PAIRS       0x394800UL
#define DST_OFF_BT_PRED_CONTACTS         0x366f60UL
#define DST_OFF_BT_CALC_ISLANDS          0x365e00UL
#define DST_OFF_BT_INTEG_TRANSFORMS      0x3662f0UL
#define DST_OFF_BT_SYNC_MOTION           0x364c90UL
#define DST_OFF_BT_SYNC_SINGLE_MOTION    0x364430UL
#define DST_OFF_PHYS_MOTION_VTBL         0x5183d8UL
#define DST_OFF_PHYS_THREADED_FLAG       0x57de40UL
#define DST_OFF_TRANSFORM_SETPOS_FN      0x150bb0UL
#define DST_OFF_BT_TRIMESH_VTBL          0x522730UL
#define DST_OFF_BT_CONVEX_CONCAVE_VTBL   0x51cce8UL

/* Round 17 (Opts 60A-60E) verified Build 765779 PIE RVAs */
/* Opt 60A: SimProxy::FindEntities full fast-path */
#define DST_OFF_SIM_PROXY_FIND_ENTITIES  0x1ce700UL

/* Opt 60B: btDbvtBroadphase::createProxy fat-margin & Bullet v5 */
#define DST_OFF_BT_DBVT_CREATE_PROXY     0x393380UL

/* Opt 60D: Direct-Bridge Round 4 (+13 verified leaf intrinsics) */
#define DST_OFF_DB_TRANSFORM_GETLPOS     0x525340UL
#define DST_OFF_DB_TRANSFORM_GETLPOS_M   0x0ae640UL
#define DST_OFF_DB_TRANSFORM_LPOS_VFN    0x0ac7a0UL

#define DST_OFF_DB_PHYSICS_SETVEL        0x5293e0UL
#define DST_OFF_DB_PHYSICS_SETACTIVE     0x5295e0UL
#define DST_OFF_DB_PHYSICS_SETSPHERE     0x529440UL
#define DST_OFF_DB_PHYSICS_SETCAPSULE    0x529460UL
#define DST_OFF_DB_PHYSICS_SETCYLINDER   0x529480UL
#define DST_OFF_DB_PHYSICS_SETDONTREMSLP 0x529620UL
#define DST_OFF_DB_PHYSICS_SETVEL_M      0x12cf20UL
#define DST_OFF_DB_PHYSICS_SETACTIVE_M   0x12cb00UL
#define DST_OFF_DB_PHYSICS_SETSPHERE_M   0x12dbc0UL
#define DST_OFF_DB_PHYSICS_SETCAPSULE_M  0x12cc50UL
#define DST_OFF_DB_PHYSICS_SETCYLINDER_M 0x12e7b0UL
#define DST_OFF_DB_PHYSICS_SETDONTREM_M  0x12c9b0UL
#define DST_OFF_DB_PHYSICS_SETVEL_FN     0x128a30UL
#define DST_OFF_DB_PHYSICS_SETACTIVE_FN  0x12abb0UL
#define DST_OFF_DB_PHYSICS_SETSHAPE_FN   0x12a1a0UL
#define DST_OFF_DB_PHYSICS_SETDONTREM_FN 0x12ac10UL

#define DST_OFF_DB_ENTITY_PREFABCOMP     0x52b920UL
#define DST_OFF_DB_ENTITY_PREFABCOMP_M   0x1affe0UL
#define DST_OFF_DB_ENTITY_PREFABCOMP_FN  0x1a9d00UL

#define DST_OFF_DB_ANIM_SETSCALE         0x525ea0UL
#define DST_OFF_DB_ANIM_SETDEPTHWRITE    0x525ee0UL
#define DST_OFF_DB_ANIM_SETDEPTHTEST     0x525ec0UL
#define DST_OFF_DB_ANIM_SETSCALE_M       0x0ced80UL
#define DST_OFF_DB_ANIM_SETDEPTHWRITE_M  0x0cf7a0UL
#define DST_OFF_DB_ANIM_SETDEPTHTEST_M   0x0d1010UL
#define DST_OFF_DB_ANIM_SETSCALE_FN      0x0b5360UL
#define DST_OFF_DB_ANIM_SETDEPTHWRITE_FN 0x0b4600UL
#define DST_OFF_DB_ANIM_SETDEPTHTEST_FN  0x0b45d0UL

#define DST_OFF_DB_SOUND_SETVOL          0x527c20UL
#define DST_OFF_DB_SOUND_SETMUTE         0x527c80UL
#define DST_OFF_DB_SOUND_SETVOL_M        0x0fad30UL
#define DST_OFF_DB_SOUND_SETMUTE_M       0x0fb310UL
#define DST_OFF_DB_SOUND_SETVOL_FN       0x0ed0e0UL
#define DST_OFF_DB_SOUND_SETMUTE_FN      0x0efe10UL

/* Opt 60E: kleiloadlua / libzip / cZipFileSystem / cDiskFileSystem / GetFileModificationTime */
#define DST_OFF_ZIP_HT_LOOKUP            0x41cd90UL
#define DST_OFF_ZIP_NAME_LOCATE          0x416d40UL
#define DST_OFF_ZIP_STAT_INDEX           0x41ca90UL
#define DST_OFF_ZIP_FOPEN_INDEX          0x41e4a0UL
#define DST_OFF_ZIP_FREAD                0x41c3c0UL
#define DST_OFF_ZIP_FCLOSE               0x41a5f0UL
#define DST_OFF_ZIP_FS_OPEN_FILE         0x329e40UL
#define DST_OFF_DISK_FS_OPEN_FILE        0x32b6b0UL
#define DST_OFF_SIM_GET_FILE_MOD_TIME    0x1cc240UL

/* Round 18 (Opts 61A-61D) verified Build 765779 PIE RVAs */
/* Opt 61A-4: Extend fast Entity:Add* & 32B cComponentProxy slab (+4 components) */
#define DST_OFF_ENT_ADD_FOLLOWER         0x0c3290UL
#define DST_OFF_ENT_ADD_MINIMAP          0x0dc330UL
#define DST_OFF_ENT_ADD_LIGHT            0x100500UL
#define DST_OFF_ENT_ADD_DYNSHADOW        0x156690UL
#define DST_OFF_COMP_PROXY_VTBL_FOL      0x516d20UL
#define DST_OFF_COMP_PROXY_VTBL_MM       0x517340UL
#define DST_OFF_COMP_PROXY_VTBL_LT       0x517b98UL
#define DST_OFF_COMP_PROXY_VTBL_DS       0x519398UL
#define DST_OFF_COMP_PROXY_DTOR1_FOL     0x0c2640UL
#define DST_OFF_COMP_PROXY_DTOR1_MM      0x0d9c20UL
#define DST_OFF_COMP_PROXY_DTOR1_LT      0x0fec00UL
#define DST_OFF_COMP_PROXY_DTOR1_DS      0x154d90UL
#define DST_OFF_DB_FOLLOWER_CN           0x525800UL
#define DST_OFF_PROXY_CNT_FOL            0x580014UL
#define DST_OFF_PROXY_CNT_MM             0x580194UL
#define DST_OFF_PROXY_CNT_LT             0x580490UL
#define DST_OFF_PROXY_CNT_DS             0x580954UL
#define DST_COMP_TYPEID_FOLLOWER         0x3f8e281eu
#define DST_COMP_TYPEID_MINIMAP          0xdf465b08u
#define DST_COMP_TYPEID_LIGHT            0xb7134338u
#define DST_COMP_TYPEID_DYNSHADOW        0x56462bdfu

/* Opt 61B: Direct-Bridge Round 18 (+15 verified zero-Lua-reentry leaves) */
#define DST_OFF_COMP_PREFABCOMP_NOOP     0x06e9b0UL
#define DST_OFF_DB_TRANSFORM_GETSCALE    0x525400UL
#define DST_OFF_DB_TRANSFORM_GETSCALE_M  0x0ae4c0UL
#define DST_OFF_DB_NETWORK_GETAGE        0x5274a0UL
#define DST_OFF_DB_NETWORK_GETAGE_M      0x0f4720UL
#define DST_OFF_DB_NETWORK_GETAGE_FN     0x0e4f20UL
#define DST_OFF_DB_ANIM_SETBANKPLAY      0x525e40UL
#define DST_OFF_DB_ANIM_SETBANKPLAY_M    0x0d7ff0UL
#define DST_OFF_DB_ANIM_SETBANKPLAY_FN   0x0b3290UL
#define DST_OFF_DB_ANIM_GETCURLEN        0x5267a0UL
#define DST_OFF_DB_ANIM_GETCURLEN_M      0x0d59c0UL
#define DST_OFF_DB_ANIM_GETCURLEN_FN     0x0b53e0UL
#define DST_OFF_DB_ANIM_GETCURTIME       0x5267c0UL
#define DST_OFF_DB_ANIM_GETCURTIME_M     0x0d5b20UL
#define DST_OFF_DB_ANIM_GETCURTIME_FN    0x0b5410UL
#define DST_OFF_DB_ANIM_SETLIGHTOVR      0x526740UL
#define DST_OFF_DB_ANIM_SETLIGHTOVR_M    0x0d1f40UL
#define DST_OFF_DB_ANIM_SETLIGHTOVR_FN   0x0b46d0UL
#define DST_OFF_DB_ANIM_SETFLOATP        0x5268e0UL
#define DST_OFF_DB_ANIM_SETFLOATP_M      0x0cebc0UL
#define DST_OFF_DB_ANIM_SETFLOATP_FN     0x0b5340UL
#define DST_OFF_DB_ANIM_ADDOVRBLD        0x526280UL
#define DST_OFF_DB_ANIM_ADDOVRBLD_M      0x0cdf70UL
#define DST_OFF_DB_ANIM_ADDOVRBLD_FN     0x0b2600UL
#define DST_OFF_DB_ANIM_CLROVRBLD        0x5262a0UL
#define DST_OFF_DB_ANIM_CLROVRBLD_M      0x0ce5d0UL
#define DST_OFF_DB_ANIM_CLROVRBLD_FN     0x0b33c0UL
#define DST_OFF_DB_ANIM_ANIMPAUSED       0x526b20UL
#define DST_OFF_DB_ANIM_ANIMPAUSED_M     0x0d31c0UL
#define DST_OFF_DB_ANIM_ANIMPAUSED_FN    0x0b5450UL
#define DST_OFF_DB_MINIMAP_SETEN         0x526c80UL
#define DST_OFF_DB_MINIMAP_SETEN_M       0x0d9db0UL
#define DST_OFF_DB_MINIMAP_SETEN_FN      0x0dcfd0UL

/* Round 19 (Opts 62A-62D) verified Build 765779 PIE RVAs */
/* Opt 62B: Direct-Bridge Round 19 (+4 pure TheSim leaves) */
#define DST_OFF_DB_SIM_GETLIGHT          0x52d4c0UL
#define DST_OFF_DB_SIM_GETLIGHT_M        0x1ccb30UL
#define DST_OFF_EM_GET_LIGHT_AT_PT       0x1b7ad0UL
#define DST_OFF_DB_SIM_GETAMB            0x52c1c0UL
#define DST_OFF_DB_SIM_GETAMB_M          0x1c9480UL
#define DST_OFF_DB_SIM_GETSTATICK        0x52bc00UL
#define DST_OFF_DB_SIM_GETSTATICK_M      0x1c9450UL
#define DST_OFF_DB_SIM_GETTIMESCALE      0x52bf00UL
#define DST_OFF_DB_SIM_GETTIMESCALE_M    0x1c93c0UL

/* Opt 62C: EntityManager::Update (0x1b25b0) & WallUpdate (0x1b7300) fast-skip */
#define DST_OFF_EM_UPDATE                0x1b25b0UL
#define DST_OFF_COMP_WALLUPD_NOOP        0x06e960UL
#define DST_OFF_COMP_UPD_NOOP            0x06e970UL
#define DST_OFF_COMP_UPD2_NOOP           0x06e9a0UL
#define DST_OFF_TRANSFORM_WALLUPD_FN     0x1512e0UL

/* Opt 62D: Connection_RM3::SendSerializeIfChanged (0x30bb70) clean-entity skip */
#define DST_OFF_RM3_SEND_SERIALIZE       0x30bb70UL
#define DST_OFF_RM3_NETCOMP_GETNID       0x2e6780UL
#define DST_OFF_RM3_NETCOMP_QSER         0x0e3610UL
#define DST_OFF_RM3_NETCOMP_SER          0x0e4270UL
#define DST_OFF_COMP_GETNET_NULL         0x0a4270UL
#define DST_OFF_COMP_GETNET_SELF         0x06ea40UL
#define DST_OFF_VTBL_COMP_ANIMSTATE      0x516a98UL
#define DST_OFF_VTBL_COMP_TRANSFORM      0x518fe0UL
#define DST_OFF_VTBL_COMP_PHYSICS        0x518408UL
#define DST_OFF_VTBL_COMP_MINIMAP        0x517388UL
#define DST_OFF_VTBL_COMP_LIGHT          0x518708UL
#define DST_OFF_VTBL_COMP_NET6C28        0x516c28UL
#define DST_OFF_VTBL_COMP_NET7148        0x517148UL
#define DST_OFF_VTBL_COMP_NET7BF8        0x517bf8UL

/* Round 20 (Opts 63A-63D) verified Build 765779 PIE RVAs */
/* Opt 63A: Mmap + MADV_WILLNEED ZIP index & reusable zlib inflate */
#define DST_OFF_ZIP_CLOSE                0x41ab40UL
#define DST_OFF_ZLIB_INFLATE_INIT2       0x35f940UL
#define DST_OFF_ZLIB_INFLATE_RESET       0x35f850UL
#define DST_OFF_ZLIB_INFLATE             0x35fa90UL
#define DST_OFF_ZLIB_INFLATE_END         0x3615f0UL
#define DST_OFF_ZLIB_VERSION             0x361ca0UL
#define DST_OFF_OP_DEL_ARR               0x324140UL

/* Opt 63C: Direct-Bridge Round 20 (+7 verified zero-Lua-reentry leaves) */
#define DST_OFF_DB_ANIM_BUILDHASSYM      0x525e00UL
#define DST_OFF_DB_ANIM_BUILDHASSYM_M    0x0d4600UL
#define DST_OFF_DB_ANIM_BUILDHASSYM_FN   0x0b3300UL
#define DST_OFF_DB_ANIM_SETDEPTHBIAS     0x525f00UL
#define DST_OFF_DB_ANIM_SETDEPTHBIAS_M   0x0cf8f0UL
#define DST_OFF_DB_ANIM_SETDEPTHBIAS_FN  0x0b4630UL
#define DST_OFF_DB_ANIM_GETSORTORDER     0x526320UL
#define DST_OFF_DB_ANIM_GETSORTORDER_M   0x0d34d0UL
#define DST_OFF_DB_ANIM_GETSORTORDER_DEF 0x0af630UL
#define DST_OFF_DB_ANIM_USEPTFILT        0x526a80UL
#define DST_OFF_DB_ANIM_USEPTFILT_M      0x0d08e0UL
#define DST_OFF_DB_ANIM_USEPTFILT_FN     0x0b2980UL
#define DST_OFF_DB_ANIM_GETNUMFRAMES     0x5267e0UL
#define DST_OFF_DB_ANIM_GETNUMFRAMES_M   0x0d3e70UL
#define DST_OFF_DB_ANIM_GETNUMFRAMES_FN  0x0b5240UL
#define DST_OFF_DB_ANIM_GETCURFRAME      0x526800UL
#define DST_OFF_DB_ANIM_GETCURFRAME_M    0x0d3fd0UL
#define DST_OFF_DB_ANIM_GETCURFRAME_FN   0x0b4a40UL
#define DST_OFF_DB_NV_STRING_THUNK       0x18fe90UL
#define DST_OFF_DB_NV_STRING_CN          0x52af80UL
#define DST_OFF_DB_NV_STRING_SET_REG     0x52af20UL

/* Opt 63D: Full 11-class RM3 clean serialize + fast cNetworkComponent::PostSerialize */
#define DST_OFF_VTBL_COMP_SOUNDEMITTER   0x5177c8UL
#define DST_OFF_VTBL_COMP_SHARDCLIENT    0x5178a0UL
#define DST_OFF_VTBL_COMP_DYNSHADOW      0x51e8b0UL
#define DST_OFF_RM3_NETCOMP_POSTSER      0x0e3910UL
#define DST_OFF_RM3_NETCOMP_POSTSER_FN   0x0e3830UL
#define DST_OFF_ANIM_POSTSER_FN          0x0af6c0UL

/* Round 21 (Opts 64A-64D) verified Build 765779 PIE RVAs */
/* Opt 64B: EntityProxy::HasAnyTag & EntityProxy::HasAllTags zero-Lua-API fast path */
#define DST_OFF_ENT_HAS_ANY_TAG          0x1af8c0UL
#define DST_OFF_ENT_HAS_ALL_TAGS         0x1afa60UL

/* Opt 64C: Direct-Bridge Round 21 (+10 verified zero-Lua-reentry leaves: TheNet + Map:GetTile) */
#define DST_OFF_DB_NET_THUNK             0x239250UL
#define DST_OFF_DB_NET_CN                0x52fa40UL
#define DST_OFF_DB_NET_GETPVP            0x52f220UL
#define DST_OFF_DB_NET_GETPVP_M          0x23aed0UL
#define DST_OFF_DB_NET_GETISSERVER       0x52df60UL
#define DST_OFF_DB_NET_GETISSERVER_M     0x239380UL
#define DST_OFF_DB_NET_GETISCLIENT       0x52dfa0UL
#define DST_OFF_DB_NET_GETISCLIENT_M     0x2393c0UL
#define DST_OFF_DB_NET_GETISMASTERSIM    0x52dfe0UL
#define DST_OFF_DB_NET_GETISMASTERSIM_M  0x2393b0UL
#define DST_OFF_DB_NET_ISDEDICATED       0x52e940UL
#define DST_OFF_DB_NET_ISDEDICATED_M     0x23c2a0UL
#define DST_OFF_DB_NET_GETISHOSTING      0x52df80UL
#define DST_OFF_DB_NET_GETISHOSTING_M    0x2393f0UL
#define DST_OFF_DB_NET_GETSRVDED         0x52f300UL
#define DST_OFF_DB_NET_GETSRVDED_M       0x23afc0UL
#define DST_OFF_DB_NET_GETSRVCLIHOST     0x52f320UL
#define DST_OFF_DB_NET_GETSRVCLIHOST_M   0x23aff0UL
#define DST_OFF_DB_NET_GETSRVMAXPL       0x52e740UL
#define DST_OFF_DB_NET_GETSRVMAXPL_M     0x23b080UL
#define DST_OFF_DB_MAP_GETTILE           0x528600UL
#define DST_OFF_DB_MAP_GETTILE_M         0x10eaa0UL
#define DST_OFF_DB_MAP_GETTILE_FN        0x0e6a90UL

/* Round 22 (Opt 64A-Fix + Opts 65A-65D) verified Build 765779 PIE RVAs */
/* Opt 65A: cAnimManager::FindAnim & cAnimManager::FindBuild O(1) index cache */
#define DST_OFF_ANIM_FIND_ANIM           0x1e8c80UL
#define DST_OFF_ANIM_FIND_BUILD          0x1e8eb0UL
/* Opt 65B: PhysicsProxy::SetCollisionMask zero-Lua-API TValue loop */
#define DST_OFF_PHYS_SETMASK_M           0x12ef50UL
#define DST_OFF_PHYS_SETMASK_FN          0x129340UL
/* Opt 65C: SimProxy::FindEntities_Registered reusable-buffer + direct gather */
#define DST_OFF_SIM_FIND_ENTS_REG_M      0x1ce4d0UL
#define DST_OFF_EM_FIND_ENTS_REG_FN      0x1bdd30UL
#define DST_OFF_FIND_TAG_REG_COUNT       0x580e20UL
/* Opt 65D: PathfinderProxy::IsClear zero-Lua-API TValue + hash-table fast path */
#define DST_OFF_PF_ISCLEAR_M             0x0aaca0UL
#define DST_OFF_PF_POS_TO_TILE_FN        0x1398e0UL
#define DST_OFF_PF_ISCLEAR_FN            0x13afd0UL

/* Round 23 (Opts 66A-66C) verified Build 765779 PIE RVAs */
/* Opt 66A: Bullet custom aligned allocator pointers in .data (0x362de0 / 0x362e00) */
#define DST_OFF_BT_ALIGNED_FREE_PTR      0x531c60UL
#define DST_OFF_BT_ALIGNED_ALLOC_PTR     0x531c68UL
#define DST_OFF_BT_ALIGNED_ALLOC_DEF     0x362d50UL
#define DST_OFF_BT_ALIGNED_FREE_DEF      0x362d90UL
/* Opt 66C: EntityProxy::SetParent zero-Lua-API fast path */
#define DST_OFF_ENT_SETPARENT_M          0x1b0380UL
#define DST_OFF_ENT_SETPARENT_FN         0x1ad610UL

/* Round 24 (Opts 67A-67D) verified Build 765779 PIE RVAs */
/* Opt 67A: Fast cNetworkComponent::Serialize (0xe3a50) & inlined PostSerialize */
#define DST_OFF_NETCOMP_SERIALIZE_IMPL   0x0e3a50UL
#define DST_OFF_ENT_SERIALIZE_FN         0x1ab610UL
#define DST_OFF_BS_WRITE_BITS            0x2ed420UL
#define DST_OFF_BS_ADD_BITS_REALLOC      0x2ed030UL
#define DST_OFF_BS_NETORDER_GUARD        0x57ffb0UL
#define DST_OFF_BS_NETORDER_FLAG         0x57ffb8UL
#define DST_OFF_COMP_USES32_FALSE        0x06ea50UL
#define DST_OFF_COMP_USES32_TRUE         0x0bbcc0UL
/* Opt 67B: Fast Bullet step pipeline (applyDamping, predictIntegratedTransform,
   createPredictiveContacts, btUnionFind::sortIslands) */
#define DST_OFF_BT_APPLY_DAMPING         0x36e6e0UL
#define DST_OFF_BT_PREDICT_INTEGRATED    0x36d5d0UL
#define DST_OFF_BT_UF_SORT_ISLANDS       0x3c5830UL
/* Opt 67C: Additional Luna::thunk & className RVAs (expanding 7 -> 33 classes) */
#define DST_OFF_DB_FOLLOWER_THUNK        0x0c2660UL
#define DST_OFF_DB_FOLLOWER_CN           0x525800UL
#define DST_OFF_DB_PATHFINDER_THUNK      0x0aafc0UL
#define DST_OFF_DB_PATHFINDER_CN         0x5252c0UL
#define DST_OFF_DB_LW_THUNK              0x0e09b0UL
#define DST_OFF_DB_LW_CN                 0x527120UL
#define DST_OFF_DB_GCREEP_THUNK          0x0cc140UL
#define DST_OFF_DB_GCREEP_CN             0x525d80UL
#define DST_OFF_DB_GCREEPENT_THUNK       0x0cc250UL
#define DST_OFF_DB_GCREEPENT_CN          0x525c20UL
#define DST_OFF_DB_ROADMGR_THUNK         0x133ac0UL
#define DST_OFF_DB_ROADMGR_CN            0x529ca0UL
#define DST_OFF_DB_NV_ENTITY_THUNK       0x18ffa0UL
#define DST_OFF_DB_NV_ENTITY_CN          0x52aee0UL
#define DST_OFF_DB_NV_BYTEARR_THUNK      0x1900b0UL
#define DST_OFF_DB_NV_BYTEARR_CN         0x52ae40UL
#define DST_OFF_DB_NV_SMBYTEARR_THUNK    0x1903e0UL
#define DST_OFF_DB_NV_SMBYTEARR_CN       0x52ac60UL
#define DST_OFF_DB_NV_USHORTARR_CN       0x52abc0UL
/* Opt 67D: Direct-Bridge Round 24 (+15 verified lua=0, ind=0 leaf intrinsics) */
#define DST_OFF_DB_LW_ISINLIGHT          0x527000UL
#define DST_OFF_DB_LW_ISINLIGHT_M        0x0e1470UL
#define DST_OFF_DB_LW_GETTIMEINLIGHT     0x527020UL
#define DST_OFF_DB_LW_GETTIMEINLIGHT_M   0x0e15d0UL
#define DST_OFF_DB_LW_GETTIMEINLIGHT_FN  0x0cbd50UL
#define DST_OFF_DB_LW_GETTIMEINDARK      0x527040UL
#define DST_OFF_DB_LW_GETTIMEINDARK_M    0x0e0ac0UL
#define DST_OFF_DB_LW_GETTIMEINDARK_FN   0x0cbd70UL
#define DST_OFF_DB_LW_SETLIGHTTHRESH     0x527060UL
#define DST_OFF_DB_LW_SETLIGHTTHRESH_M   0x0e0ed0UL
#define DST_OFF_DB_LW_SETLIGHTTHRESH_FN  0x0cbcf0UL
#define DST_OFF_DB_LW_SETDARKTHRESH      0x527080UL
#define DST_OFF_DB_LW_SETDARKTHRESH_M    0x0e1020UL
#define DST_OFF_DB_LW_SETDARKTHRESH_FN   0x0cbd30UL
#define DST_OFF_DB_LW_GETLIGHTVALUE      0x5270c0UL
#define DST_OFF_DB_LW_GETLIGHTVALUE_M    0x0e1310UL
#define DST_OFF_DB_LW_SETMINLIGHTTHRESH  0x5270e0UL
#define DST_OFF_DB_LW_SETMINLIGHTTHRESH_M 0x0e0d80UL
#define DST_OFF_DB_LW_SETMINLIGHTTHRESH_FN 0x0cbd10UL
#define DST_OFF_DB_FOL_ISFOLLOWING       0x5257c0UL
#define DST_OFF_DB_FOL_ISFOLLOWING_M     0x0c2ef0UL
#define DST_OFF_DB_FOL_SETOFFSET         0x525780UL
#define DST_OFF_DB_FOL_SETOFFSET_M       0x0c2be0UL
#define DST_OFF_DB_FOL_SETOFFSET_FN      0x0c8440UL
#define DST_OFF_DB_LIGHT_GETCALCRAD      0x527d80UL
#define DST_OFF_DB_LIGHT_GETCALCRAD_M    0x0ffea0UL
#define DST_OFF_DB_LIGHT_GETDISSR        0x527e80UL
#define DST_OFF_DB_LIGHT_GETDISSR_M      0x0fed30UL
#define DST_OFF_DB_LIGHT_SETDISSR        0x527e60UL
#define DST_OFF_DB_LIGHT_SETDISSR_M      0x0ff680UL
#define DST_OFF_DB_LIGHT_SETDISSR_FN     0x140350UL
#define DST_OFF_DB_MM_SETCANUSECACHE     0x526ca0UL
#define DST_OFF_DB_MM_SETCANUSECACHE_M   0x0d9d80UL
#define DST_OFF_DB_MM_SETCANUSECACHE_FN  0x0dcff0UL
#define DST_OFF_DB_MM_SETISPROXY         0x526d00UL
#define DST_OFF_DB_MM_SETISPROXY_M       0x0d9d50UL
#define DST_OFF_DB_MM_SETISPROXY_FN      0x0dd000UL
#define DST_OFF_DB_SND_OVERVOLMULT       0x527c40UL
#define DST_OFF_DB_SND_OVERVOLMULT_M     0x0faed0UL
#define DST_OFF_DB_SND_OVERVOLMULT_FN    0x0ec540UL

/* Round 25 (Opts 68A-68D) verified Build 765779 PIE RVAs */
/* Opt 68A: AddComponent v2 (Network TypeID fix + zero-vcall inlined AttachComponent) */
#define DST_OFF_VTBL_COMP_FOLLOWER       0x517060UL
#define DST_OFF_COMP_ONATTACH_NOOP       0x06ea30UL
#define DST_COMP_TYPEID_NET6C28          0xb66c4a9bu
#define DST_COMP_TYPEID_NET7148          0x8a4ef7a6u
#define DST_COMP_TYPEID_NET7BF8          0x7eebc81du

/* Opt 68C: Physics::SetShape duplicate inertia/setMassProps/updateInertiaTensor
   elimination (0x12a5fb..0x12a623) + btCompoundShape::calculateLocalInertia */
#define DST_OFF_PHYS_SETSHAPE_DUP_SITE   0x12a5fbUL
#define DST_OFF_BT_COMP_SHAPE_VTBL       0x522690UL
#define DST_OFF_BT_COMP_GET_AABB         0x3a0580UL
#define DST_OFF_BT_COMP_CALC_INERTIA     0x3a03e0UL
#define DST_OFF_BT_COMP_GET_MARGIN       0x3a02c0UL

/* Opt 68D: Direct-Bridge Round 25 (+14 verified lua=0, ind=0 leaf intrinsics) */
#define DST_OFF_DB_TR_SETISONPLAT        0x525620UL
#define DST_OFF_DB_TR_SETISONPLAT_M      0x0ae230UL
#define DST_OFF_DB_PHYS_ISPASSABLE       0x529640UL
#define DST_OFF_DB_PHYS_ISPASSABLE_M     0x12da70UL
#define DST_OFF_DB_PHYS_CHKGRIDOFF       0x529660UL
#define DST_OFF_DB_PHYS_CHKGRIDOFF_M     0x12d920UL
#define DST_OFF_DB_ANIM_GETCURFACING     0x526920UL
#define DST_OFF_DB_ANIM_GETCURFACING_M   0x0d5860UL
#define DST_OFF_DB_ANIM_GETBANKHASH      0x526840UL
#define DST_OFF_DB_ANIM_GETBANKHASH_M    0x0d52f0UL
#define DST_OFF_DB_ANIM_GETINHSORT       0x526380UL
#define DST_OFF_DB_ANIM_GETINHSORT_M     0x0d4fb0UL
#define DST_OFF_DB_ANIM_SETINHSORT       0x526360UL
#define DST_OFF_DB_ANIM_SETINHSORT_M     0x0d1160UL
#define DST_OFF_DB_ANIM_GETHUE           0x526440UL
#define DST_OFF_DB_ANIM_GETHUE_M         0x0d5c80UL
#define DST_OFF_DB_ANIM_GETSAT           0x526460UL
#define DST_OFF_DB_ANIM_GETSAT_M         0x0d5df0UL
#define DST_OFF_DB_ANIM_GETBRIGHT        0x526480UL
#define DST_OFF_DB_ANIM_GETBRIGHT_M      0x0d5f60UL
#define DST_OFF_DB_ANIM_OVRSHADE         0x526520UL
#define DST_OFF_DB_ANIM_OVRSHADE_M       0x0d2ab0UL
#define DST_OFF_DB_ANIM_OVRSHADE_FN      0x0b40e0UL
#define DST_OFF_DB_ANIM_SETEROSION       0x5268a0UL
#define DST_OFF_DB_ANIM_SETEROSION_M     0x0d3310UL
#define DST_OFF_DB_ANIM_SETEROSION_FN    0x0b52a0UL
#define DST_OFF_DB_ANIM_MKFACEDIRTY      0x526b60UL
#define DST_OFF_DB_ANIM_MKFACEDIRTY_M    0x0cf3b0UL
#define DST_OFF_DB_ANIM_MKFACEDIRTY_FN   0x0b31e0UL
#define DST_OFF_DB_ANIM_SETHATOFF        0x526a20UL
#define DST_OFF_DB_ANIM_SETHATOFF_M      0x0cef10UL
#define DST_OFF_DB_ANIM_SETHATOFF_FN     0x0b1910UL

/* Round 26 (Opts 69A-69E) verified Build 765779 PIE RVAs */
/* Opt 69A: Direct-Bridge Round 26 (+6 new leaves + upgraded PlayAnimation) */
#define DST_OFF_DB_ENT_HASANYTAG         0x52b720UL
#define DST_OFF_DB_ENT_HASALLTAGS        0x52b740UL
#define DST_OFF_DB_GCREEP_ONCREEP        0x525c40UL
#define DST_OFF_DB_GCREEP_ONCREEP_M      0x0cc080UL
#define DST_OFF_DB_GCREEP_ONCREEP_FN     0x102ae0UL
#define DST_OFF_DB_ROADMGR_ISONROAD      0x529b40UL
#define DST_OFF_DB_ROADMGR_ISONROAD_M    0x135110UL
#define DST_OFF_DB_ROADMGR_ISONROAD_FN   0x134f70UL
#define DST_OFF_DB_PF_GETSTATUS          0x525220UL
#define DST_OFF_DB_PF_GETSTATUS_M        0x0aa700UL
#define DST_OFF_DB_PF_GETSTATUS_FN       0x139880UL
#define DST_OFF_DB_PF_KILLSEARCH         0x525260UL
#define DST_OFF_DB_PF_KILLSEARCH_M       0x0aa4b0UL
#define DST_OFF_DB_PF_KILLSEARCH_FN      0x13b240UL

/* Opt 69B: Bullet fused integrateTransforms + updateInertiaTensor + updateActivationState */
#define DST_OFF_BT_PROCEED_TO_TR         0x36f7e0UL
#define DST_OFF_BT_UPDATE_INERTIA        0x36ed70UL
#define DST_OFF_BT_UPDATE_ACT_STATE      0x364210UL
#define DST_OFF_BT_DISABLE_DEACT_B       0x5e6538UL
#define DST_OFF_BT_DEACT_TIME_F32        0x531c80UL

/* Opt 69C: EMPU Phase B batch awake-add + cComponentAllocator::Free dead-loop bypass */
#define DST_OFF_EM_PHASE_B_LOOP_SITE     0x1b99f8UL
#define DST_OFF_EM_PHASE_B_CLEAR_DST     0x1b9a48UL
#define DST_OFF_COMP_ALLOC_FREE_LOOP     0x1b1850UL

/* Opt 69D: cEntity::SetParent vtbl[0x78] (0x06ea10) noop-skip sites */
#define DST_OFF_COMP_ONPARENT_NOOP       0x06ea10UL
#define DST_OFF_ENT_SETPARENT_LOOP1      0x1ad798UL
#define DST_OFF_ENT_SETPARENT_LOOP1_END  0x1ad7ceUL
#define DST_OFF_ENT_SETPARENT_LOOP2      0x1ad880UL
#define DST_OFF_ENT_SETPARENT_LOOP2_END  0x1ad8adUL

/* Opt 69E: Spawn R26 (EntityProxy 32B slab + cTransformMotionState 80B slab +
   cAnimState::OnAttach zero-vcall UITransform search) */
#define DST_OFF_ENT_PROXY_GC_DEL_CALL    0x1b0687UL
#define DST_OFF_PHYS_TMOTION_NEW_CALL    0x12843aUL
#define DST_OFF_TMOTION_VTBL             0x5183d8UL
#define DST_OFF_TMOTION_DEL_DTOR         0x128230UL
#define DST_OFF_ANIM_ONATTACH_FIND_SITE  0x0b2ef7UL
#define DST_OFF_ANIM_ONATTACH_FIND_END   0x0b2f82UL
#define DST_COMP_TYPEID_UITRANSFORM      0xd74dae38u

/* Round 27 (Opts 70A-70E) verified Build 765779 PIE RVAs */
/* Opt 70A: Bullet Physics Wave 5 */
#define DST_OFF_BT_DDW_VTBL              0x521df8UL
#define DST_OFF_BT_PRED_UNCON_SLOT       (DST_OFF_BT_DDW_VTBL + 0x118UL)
#define DST_OFF_BT_PRED_UNCON_FN         0x364150UL
#define DST_OFF_BT_APPLY_DAMPING_FN      0x36e6e0UL
#define DST_OFF_BT_PRED_INTEG_TR_FN      0x36d5d0UL
#define DST_OFF_EM_UPDATE_ENT_POS_FN     0x1bb060UL
#define DST_OFF_BT_DBVT_CLEANUP_SITE     0x3949d2UL
#define DST_OFF_BT_DBVT_CLEANUP_END      0x394a90UL
#define DST_TAG_HASH_PLATFORM_WALK       0x383225a1u

/* Opt 70B: EMPU Wave 7 (Phase D Loop 2 dead chunk-walk bypass + SpatialHash 48B RB-node slab) */
#define DST_OFF_EM_PHASE_D_LOOP2_SITE    0x1b9e47UL
#define DST_OFF_SH_ENT_RBTREE_ERASE_DEL  0x1b43d8UL
#define DST_OFF_SH_ENT_PHASED_DEL        0x1b9c94UL

/* Opt 70E: Direct-Bridge Round 27 */
#define DST_OFF_DB_SOUND_PLAY2_FN        0x0f04b0UL
#define DST_OFF_DB_SOUND_SETPARAM        0x527c00UL
#define DST_OFF_DB_SOUND_SETPARAM_M      0x0fb160UL
#define DST_OFF_DB_SOUND_SETPARAM_FN     0x0ede10UL
#define DST_OFF_DB_ANIM_SETCSBO          0x526980UL
#define DST_OFF_DB_ANIM_SETCSBO_M        0x0d1c00UL
#define DST_OFF_DB_ANIM_SETCSBO_FN       0x0b9ae0UL
#define DST_OFF_DB_ENTITY_RETIRE         0x52b5c0UL
#define DST_OFF_DB_ENTITY_RETIRE_M       0x1af0d0UL
#define DST_OFF_DB_ENTITY_RETIRE_FN      0x1acac0UL
#define DST_OFF_DB_ENTITY_SETPARENT      0x52b7c0UL
#define DST_OFF_DB_ENTITY_SETPARENT_M    0x1b0380UL
#define DST_OFF_HASHED_STR_CTOR          0x356f10UL

/* Round 28 (Opts 71B-71F + 71A-Part1) verified Build 765779 PIE RVAs */
/* Opt 71B: EMPU Phase A overhaul */
#define DST_OFF_SERVER_SLEEP_PRED_FN     0x2747c0UL
#define DST_OFF_GET_CONN_CLIENTS_FN      0x1fe210UL
#define DST_OFF_NETCOMP_SET_VISMASK_FN   0x0e4f90UL
#define DST_OFF_COMP_ONWAKE_NOOP         0x06ea00UL
#define DST_OFF_ENT_WAKE_COMPS_LOOP      0x1aa760UL
#define DST_OFF_SLEEP_WAKE_R2_F32        0x44980cUL /* 4096.0f (64^2) */
#define DST_OFF_SLEEP_SLEEP_R2_F32       0x449810UL /* 5898.240234375f (76.8^2) */

/* Opt 71D: All 15 cNetVar non-deleting dtor0 RVAs (vtbl + 0x00) */
#define DST_OFF_NV_DTOR0_FLOAT           0x18eb00UL
#define DST_OFF_NV_DTOR0_BYTE            0x18eb60UL
#define DST_OFF_NV_DTOR0_SHORTINT        0x18ebc0UL
#define DST_OFF_NV_DTOR0_USHORTINT       0x18ec20UL
#define DST_OFF_NV_DTOR0_INT             0x18ec80UL
#define DST_OFF_NV_DTOR0_UINT            0x18ece0UL
#define DST_OFF_NV_DTOR0_BOOL            0x18e9e0UL
#define DST_OFF_NV_DTOR0_HASH            0x18ea40UL
#define DST_OFF_NV_DTOR0_STRING          0x18f4a0UL
#define DST_OFF_NV_DTOR0_ENTITY          0x18eaa0UL
#define DST_OFF_NV_DTOR0_TINYBYTE        0x18ed40UL
#define DST_OFF_NV_DTOR0_SMALLBYTE       0x18eda0UL
#define DST_OFF_NV_DTOR0_BYTEARRAY       0x18ee00UL
#define DST_OFF_NV_DTOR0_SMALLBYTEARRAY  0x1922e0UL

/* Opt 71E: RM3 full-pipeline (SerializeTags + SendSerializeIfChanged BitStream::Write) */
#define DST_OFF_ENT_SERIALIZE_TAGS_FN    0x1aa7e0UL
#define DST_OFF_BS_ADD_BITS_REALLOC_FN   0x2ed030UL
#define DST_OFF_BS_WRITE_BS_FN           0x2ed290UL

/* Round 29 (Opts 72A-72D) verified Build 765779 PIE RVAs */
/* Opt 72A: Bullet Physics R29 (parallel convertContacts + fast Transform sync + disp) */
#define DST_OFF_BT_SOLVER_GET_OR_INIT    0x376050UL
#define DST_OFF_BT_SOLVER_CONVERT_CONT   0x37bf10UL
#define DST_OFF_TRANSFORM_SET_LISTENER   0x0998e0UL
#define DST_OFF_BT_DISP_VTBL             0x51c370UL
#define DST_OFF_BT_DISP_FIND_ALGO        0x38d8a0UL
#define DST_OFF_BT_DISP_NEW_MANIFOLD     0x38d610UL
/* Opt 72B-2: ReplicaManager3::SetVisibilityMask ctzll + empty-list elision */
#define DST_OFF_RM3_SET_VISMASK_FN       0x27dc80UL
#define DST_OFF_RM3_VIS_REMOVE_FN        0x27db60UL
#define DST_OFF_RM3_VIS_INSERT_FN        0x26f190UL
#define DST_OFF_RM3_SSIC_BSWRITE_1       0x30bd42UL
#define DST_OFF_RM3_SSIC_BSWRITE_2       0x30bdccUL
#define DST_OFF_RM3_SSIC_BSWRITE_3       0x30be21UL
#define DST_OFF_RM3_SSIC_BSWRITE_4       0x30be90UL

/* Opt 71F: net_entity Direct-Bridge & Luna fast paths */
#define DST_OFF_DB_NV_ENTITY_SETLOCAL    0x52ae60UL
#define DST_OFF_DB_NV_ENTITY_SET         0x52ae80UL
#define DST_OFF_DB_NV_ENTITY_VALUE       0x52aea0UL
#define DST_OFF_NM_GET_ENT_BY_NETID_FN   0x1fdcd0UL
/* Opt 71A-Part2: Sim:CreateEntity Lunar method registration entry */
#define DST_OFF_DB_SIM_CREATEENT         0x52bba0UL

/* Round 30 (Opts 73A-73E) verified Build 765779 PIE RVAs */
/* Opt 73A: cPhysicsComponent in-place collision mask/collides/group updates */
#define DST_OFF_PHYS_SETCOLLIDES_MASK_FN 0x1293d0UL
#define DST_OFF_PHYS_SETGROUP_FN         0x129450UL
/* Opt 73E: Direct-Bridge R30 (+8 leaves: 257 -> 265) + fast TValue hooks */
#define DST_OFF_DB_MAP_GETTILECENTER     0x5289a0UL
#define DST_OFF_DB_MAP_GETTILECENTER_M   0x10e660UL
#define DST_OFF_DB_MAP_GETTILECENTER_FN  0x0e6db0UL
#define DST_OFF_DB_MAP_ISNOTVALGND       0x528c40UL
#define DST_OFF_DB_MAP_ISNOTVALGND_M     0x114640UL
#define DST_OFF_DB_MAP_ISNOTVALGND_FN    0x0e7de0UL
#define DST_OFF_DB_MAP_GETNODEID         0x528a20UL
#define DST_OFF_DB_MAP_GETNODEID_M       0x10e5a0UL
#define DST_OFF_DB_MAP_GETNODEID_FN      0x0e6be0UL
#define DST_OFF_DB_PF_HASHOPPABLE        0x5251e0UL
#define DST_OFF_DB_PF_HASHOPPABLE_M      0x0aa7a0UL
#define DST_OFF_DB_PF_HASHOPPABLE_FN     0x13a910UL
#define DST_OFF_DB_PF_HASWALL            0x525180UL
#define DST_OFF_DB_PF_HASWALL_M          0x0aaa20UL
#define DST_OFF_DB_PF_HASWALL_FN         0x13a8f0UL
#define DST_OFF_DB_PF_POS2CELL_FN        0x1398e0UL
#define DST_OFF_DB_ENT_SETSELECTED       0x52b960UL
#define DST_OFF_DB_ENT_SETSELECTED_M     0x1aeec0UL
#define DST_OFF_DB_ENT_CANPREDICTMVMT    0x52ba40UL
#define DST_OFF_DB_ENT_CANPREDICTMVMT_M  0x1afd80UL
#define DST_OFF_DB_ENT_CANPREDICTMVMT_FN 0x1abaf0UL
#define DST_OFF_DB_ENT_FLUSHLOCALNV      0x52b9e0UL
#define DST_OFF_DB_ENT_FLUSHLOCALNV_M    0x1afc00UL
#define DST_OFF_DB_ENT_FLUSHLOCALNV_FN   0x1ae2e0UL
#define DST_OFF_MAP_GETTILECOORDS_M      0x10e900UL
#define DST_OFF_MAP_GETTILECOORDS_FN     0x0e6d20UL
#define DST_OFF_MAP_GETTILEXY_M          0x10e2f0UL
#define DST_OFF_MAP_GETTILEXY_FN         0x0e6b60UL
#define DST_OFF_LUA_TOARRAYORNIL_FN      0x1c5460UL

/* Round 31 (Opts 74A, 74B, 74C, 74D, 74F) verified Build 765779 PIE RVAs */
#define DST_OFF_DB_SIM_FINDENT           0x52bda0UL
#define DST_OFF_DB_SIM_FINDENT_REG       0x52bd80UL
#define DST_OFF_TAGSET_REM_FN            0x346230UL
#define DST_OFF_ENT_UPD_CACHED_POS_FN    0x1aa4d0UL
#define DST_OFF_EM_SETSLEEPING_COMP_LOOP 0x1bb440UL
#define DST_OFF_EM_SETSLEEPING_COMP_CONT 0x1bb447UL
#define DST_OFF_EM_SETSLEEPING_COMP_DONE 0x1bb48fUL

/* Round 33 (Opt 74E-1: SJ_DRET_NUM2 Map Direct-Bridge LunaReg RVAs, Build 765779) */
#define DST_OFF_DB_MAP_GETTILECOORDS     0x528640UL
#define DST_OFF_DB_MAP_GETTILEXY         0x528980UL

/* Round 34B (Opts 75A..D) verified Build 765779 PIE RVAs */
#define DST_OFF_ENT_CTOR_TAIL_R34        0x1a9c1dUL
#define DST_OFF_RM3_CTOR_TAIL_R34        0x30c57aUL
#define DST_OFF_RM3_PRESER_LOOP_R34      0x27e05aUL
#define DST_OFF_DB_PF_GETPATHTILEIDX     0x525280UL
#define DST_OFF_DB_PF_GETPATHTILEIDX_M   0x0aa3d0UL
#define DST_OFF_DB_PF_GETPATHTILEIDX_FN  0x1398e0UL
#define DST_OFF_DB_SIM_GETREALTIME       0x52bbc0UL
#define DST_OFF_DB_SIM_GETREALTIME_M     0x1c9ae0UL
#define DST_OFF_DB_PHYS_CLRLOCALCMASK    0x5296e0UL
#define DST_OFF_DB_PHYS_CLRLOCALCMASK_M  0x12f8b0UL
#define DST_OFF_DB_PHYS_SETLOCALCMASK    0x5296c0UL
#define DST_OFF_DB_PHYS_SETLOCALCMASK_M  0x12c860UL
#define DST_OFF_DB_PHYS_SETLOCALCMASK_FN 0x1293d0UL
#define DST_OFF_DB_ANIM_SETADDCOLOUR     0x526040UL
#define DST_OFF_DB_ANIM_SETMULTCOLOUR    0x526060UL
#define DST_OFF_DB_ANIM_OVRMULTCOLOUR    0x5264a0UL
#define DST_OFF_DB_ANIM_OVRMULTCOLOUR_FN 0x0b4080UL
#define DST_OFF_DB_ENTITY_GETPARENT      0x52b7e0UL
#define DST_OFF_DB_ENTITY_GETPLATFORM    0x52b820UL
#define DST_OFF_DB_NET_SETCLASSTARGET    0x527460UL
#define DST_OFF_DB_NET_SETCLASSTARGET_FN 0x0e4960UL
#define DST_OFF_DB_NET_UNASSIGNED_ADDR   0x580350UL
#define DST_OFF_DB_NET_GET_LOCAL_ADDR_FN 0x1fe260UL
#define DST_OFF_KLEI_MALLOC_FN           0x323cc0UL
#define DST_OFF_KLEI_FREE_FN             0x323e60UL
#define DST_OFF_KLEI_MEM_TRACK_FLAG      0x5e49b8UL

#ifndef STARVEJIT_OPT_UNIT_TEST
#define SJ_WAKE_BUDGET_DEFAULT           40
#define SJ_WAKE_HEAVY_MS_DEFAULT         12
#define SJ_WAKE_DRAIN_CAP_MS_DEFAULT     20
#endif

