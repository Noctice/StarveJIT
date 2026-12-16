/*
** StarveJIT Win64 DST Unified C++ Engine Optimizations
** (dontstarve_dedicated_server_nullrenderer_x64.exe & dontstarve_steam_x64.exe
**  — Build 765779, PE64/MSVC)
**
** Dual-profile engine verified against Build 765779:
**   Server: TimeDateStamp 0x6b0f53a4, SizeOfImage 0x006d4000, Entry 0x0043a0ac
**   Client: TimeDateStamp 0x6b0f537a, SizeOfImage 0x00773000, Entry 0x004acb7c
**
** Every target RVA, prologue byte sequence, vtable slot, and .data function
** pointer is verified before modifying a single byte. Any mismatch logs a
** warning and cleanly skips that optimization without crashing.
*/

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <emmintrin.h>
#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "luajit.h"
#include "lj_obj.h"
#include "lj_tab.h"
#include "../../inject/sj_dst_guid.h"
#include "lj_gc.h"
#include "../sj_dst_opt_win64_server.h"
#include "../sj_dst_win64_rvas.h"

#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
#define SJ_SRV_API
#else
#define SJ_SRV_API static __attribute__((unused))
#endif

/* =========================================================================
** Verified Build 765779 MSVC x64 Struct Layouts & Compile-Time Proofs
** ========================================================================= */

#ifndef STARVEJIT_WIN64_SRV_UNIT_TEST
typedef struct SjMsvcPtrVec {
  void  *alloc_proxy; /* +0x00 (Klei stateful allocator) */
  void **begin;       /* +0x08 */
  void **end;         /* +0x10 */
  void **cap;         /* +0x18 */
} SjMsvcPtrVec;

typedef struct SjMsvcSpatialCell {
  int32_t      cx;    /* +0x00 */
  int32_t      cz;    /* +0x04 */
  SjMsvcPtrVec ents;  /* +0x08..+0x27 */
} SjMsvcSpatialCell;

/* Win64 LLP64 zlib 1.2.3 z_stream (uLong = 4B -> 88 bytes = 0x58).
   Verified in inflateInit2_ @ 0x26f502: `cmp r9d, 0x58`. */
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

/* Opt 17: Bullet Step Pipeline Fast structs */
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

typedef struct SjWinZipEntry {
  uint32_t hash;
  uint32_t local_hdr_off;
  uint32_t comp_size;
  uint32_t uncomp_size;
  uint16_t method;
  uint16_t name_len;
  uint32_t name_off;
} SjWinZipEntry;

typedef struct SjWinZipIndex {
  const uint8_t *base;
  size_t         size;
  SjWinZipEntry *slots;
  uint32_t       cap;
  uint32_t       mask;
  uint32_t       count;
} SjWinZipIndex;

/* MSVC cAnimManager sorted vector entry layouts (verified @ 0x13f0a0, 0x13f260) */
typedef struct SjMsvcBuildEntry {
  uint32_t hash;      /* +0x00 */
  uint32_t pad04;     /* +0x04 */
  void    *debug_str; /* +0x08 */
  void    *build_ptr; /* +0x10 */
} SjMsvcBuildEntry;

typedef struct SjMsvcAnimEntry {
  uint32_t hash;                 /* +0x00 */
  uint32_t pad04;                /* +0x04 */
  void    *debug_str;            /* +0x08 */
  uint8_t  bank_anim_data[0x40]; /* +0x10..+0x4f */
} SjMsvcAnimEntry;

typedef struct SjMsvcBankEntry {
  uint32_t         hash;        /* +0x00 */
  uint32_t         pad04;       /* +0x04 */
  void            *debug_str;   /* +0x08 */
  void            *alloc_proxy; /* +0x10 */
  SjMsvcAnimEntry *anim_beg;    /* +0x18 */
  SjMsvcAnimEntry *anim_end;    /* +0x20 */
  SjMsvcAnimEntry *anim_cap;    /* +0x28 */
} SjMsvcBankEntry;

/* Opt 7 v2 & Opt 8 v5: SpatialHash 64-slot cell cache & FindEntities radix item */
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
#endif /* !STARVEJIT_WIN64_SRV_UNIT_TEST */

/* Klei HashedString (16 bytes on Win64 MSVC) */
typedef struct SjMsvcHashedString {
  uint32_t    hash;      /* +0x00 */
  uint32_t    pad04;     /* +0x04 */
  const char *debug_str; /* +0x08 */
} SjMsvcHashedString;

typedef struct SjSrvBtPair {
  void *p0;
  void *p1;
  void *algorithm;
  void *internal_info1;
} SjSrvBtPair;

typedef struct SjSrvBtHashedCache {
  void       **vtable;     /* +0x00 */
  int32_t      pad08;      /* +0x08 */
  int32_t      m_size;     /* +0x0c */
  int32_t      m_capacity; /* +0x10 */
  int32_t      pad14;      /* +0x14 */
  SjSrvBtPair *m_data;     /* +0x18 */
} SjSrvBtHashedCache;

/* MSVC Luna<T>::RegType (24 bytes; verified in Entity::Register @ 0x11a980) */
typedef int (*sj_luna_mfunc_fn)(void *obj, lua_State *L);
typedef struct SjLunaReg {
  const char       *name;  /* +0x00 */
  sj_luna_mfunc_fn  mfunc; /* +0x08 */
  lua_CFunction     sfunc; /* +0x10 */
} SjLunaReg;

/* MSVC cTagSet opaque storage (0x50 bytes; verified in SimProxy::FindEntities
   @ 0x1268dc..0x1268f6: stack offsets +0x90, +0xe0, +0x130). */
typedef struct SjMsvcTagSet {
  uint8_t  raw[0x30]; /* +0x00..+0x2f */
  uint32_t *data;     /* +0x30 */
  void     *alloc;    /* +0x38 */
  uint32_t  count;    /* +0x40 */
  uint32_t  cap;      /* +0x44 */
  uint64_t  pad48;    /* +0x48 */
} SjMsvcTagSet;

/* Compile-time ABI layout proofs */
_Static_assert(sizeof(SjMsvcPtrVec) == 32, "MSVC Klei std::vector must be 32B");
_Static_assert(sizeof(SjMsvcSpatialCell) == 40, "MSVC SpatialCell must be 40B");
_Static_assert(sizeof(SjZStreamWin64) == 0x58, "Win64 LLP64 z_stream must be 0x58B");
_Static_assert(offsetof(SjZStreamWin64, state) == 0x28, "z_stream::state must be +0x28");
_Static_assert(sizeof(SjSrvBtPair) == 32, "Bullet btBroadphasePair must be 32B");
_Static_assert(sizeof(SjLunaReg) == 24, "MSVC Luna::RegType must be 24B");
_Static_assert(sizeof(SjMsvcTagSet) == 0x50, "MSVC cTagSet must be 0x50B");
_Static_assert(sizeof(SjMsvcBuildEntry) == 0x18, "MSVC BuildEntry must be 24B");
_Static_assert(sizeof(SjMsvcAnimEntry) == 0x50, "MSVC AnimEntry must be 80B");
_Static_assert(sizeof(SjMsvcBankEntry) == 0x30, "MSVC BankEntry must be 48B");
_Static_assert(offsetof(SjMsvcBankEntry, anim_beg) == 0x18, "BankEntry::anim_beg +0x18");
_Static_assert(offsetof(SjMsvcBankEntry, anim_end) == 0x20, "BankEntry::anim_end +0x20");
_Static_assert(sizeof(SjMsvcHashedString) == 16, "MSVC HashedString must be 16B");

/* =========================================================================
** Dual-Profile RVA Table & Shared State / Safe Win64 Patching Infrastructure
** ========================================================================= */

#define SRV_TAG_HASH_PLATFORM_WALK    0x383225a1u

static const SjWin64EngineRvas *g_srv_rvas = &g_sj_win64_rvas_srv_765779;
static uintptr_t                g_srv_base = 0;
static int                      g_srv_verified = 0;
static sj_dst_opt_srv_log_fn    g_srv_log = NULL;
static sj_dst_opt_sim_gc_cb_fn  g_srv_sim_gc_client_cb = NULL;
static int                      g_srv_jit_reset_enabled = 0;
static int                      g_srv_bt_max_substeps_explicit = 0;
static int                      g_srv_client_vis_opt_enabled = 0;
static int                      g_srv_rm3_vismask_opt_enabled = 0;
static int                      g_srv_opt2_host_dirty = 0;
static int                      g_srv_opt6_getent_hooked = 0;
static int                      g_srv_opt31_deref_hooked = 0;

static inline int sj_srv_is_pure_client(void)
{
  const uint8_t *nm;
  if (!g_srv_rvas || !g_srv_rvas->is_client || !g_srv_base)
    return 0;
  nm = *(const uint8_t *const *)(g_srv_base + g_srv_rvas->g_netmgr);
  return (nm != NULL && nm[0x309] == 0u);
}

/* Matches cNetworkReplicaManager::RemoveReplicaFromAllMaps: three 64-slot
   OrderedList arrays at self+0x8a8, +0x12a8, +0x1ca8, stride 0x28, size +0x08. */
static inline int sj_srv_opt2_rm_has_any_entries(const void *self)
{
  const uint8_t *base;
  uint32_t i;
  if (!self)
    return 0;
  base = (const uint8_t *)self + 0x8a8;
  for (i = 0; i < 64u; i++, base += 0x28) {
    if (*(const uint32_t *)(base + 0x08) != 0u ||
        *(const uint32_t *)(base + 0xa00 + 0x08) != 0u ||
        *(const uint32_t *)(base + 0x1400 + 0x08) != 0u) {
      return 1;
    }
  }
  return 0;
}

static int sj_srv_env_is_disabled(const char *name)
{
  const char *v = getenv(name);
  return (v && strcmp(v, "0") == 0);
}

#define SJ_SRV_ISLAND_SIZE  65536U
#define SJ_SRV_DETOUR_SLOT  64U

static uint8_t *g_srv_island = NULL;
static size_t   g_srv_island_used = 0;
static size_t   g_srv_island_cap = 0;

static uint8_t *sj_srv_alloc_near_island(uintptr_t near_addr, size_t sz)
{
  SYSTEM_INFO si;
  uintptr_t gran, map_sz, off;
  const uintptr_t max_off = 0x60000000UL;

  GetSystemInfo(&si);
  gran = (uintptr_t)(si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000U);
  map_sz = (sz + gran - 1) & ~(gran - 1);

  for (off = gran; off <= max_off; off += gran) {
    uintptr_t candidates[2];
    int n = 0, k;
    candidates[n++] = (near_addr + off) & ~(gran - 1);
    if (near_addr > off + 0x100000UL)
      candidates[n++] = (near_addr - off) & ~(gran - 1);

    for (k = 0; k < n; k++) {
      MEMORY_BASIC_INFORMATION mbi;
      uintptr_t cand = candidates[k];
      void *mem;
      intptr_t diff;

      if (VirtualQuery((LPCVOID)cand, &mbi, sizeof(mbi)) == 0)
        continue;
      if (mbi.State != MEM_FREE || mbi.RegionSize < map_sz)
        continue;
      mem = VirtualAlloc((LPVOID)cand, map_sz,
                         MEM_RESERVE | MEM_COMMIT,
                         PAGE_EXECUTE_READWRITE);
      if (!mem)
        continue;
      diff = (intptr_t)((uintptr_t)mem - near_addr);
      if (diff >= -0x70000000LL && diff <= 0x70000000LL) {
        g_srv_island_cap = (size_t)map_sz;
        return (uint8_t *)mem;
      }
      VirtualFree(mem, 0, MEM_RELEASE);
    }
  }
  return NULL;
}

static int sj_srv_verify_bytes_masked(uintptr_t rva, const uint8_t *expected,
                                      const uint8_t *mask, size_t len,
                                      const char *name)
{
  const uint8_t *p = (const uint8_t *)(g_srv_base + rva);
  size_t i;
  for (i = 0; i < len; i++) {
    if ((!mask || mask[i]) && p[i] != expected[i]) {
      if (g_srv_log) {
        g_srv_log("SrvOpt skip %s: signature mismatch at rva=0x%llx+0x%zx "
                  "(got %02x %02x %02x %02x %02x %02x %02x %02x)",
                  name, (unsigned long long)rva, i,
                  p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]);
      }
      return 0;
    }
  }
  return 1;
}

static int sj_srv_verify_bytes(uintptr_t rva, const uint8_t *expected,
                               size_t len, const char *name)
{
  return sj_srv_verify_bytes_masked(rva, expected, NULL, len, name);
}

static int sj_srv_verify_vtable_slot(uintptr_t vtable_rva, size_t slot_idx,
                                     uintptr_t expected_fn_rva, const char *name)
{
  uintptr_t *slot = (uintptr_t *)(g_srv_base + vtable_rva) + slot_idx;
  uintptr_t expected = g_srv_base + expected_fn_rva;
  if (*slot != expected) {
    if (g_srv_log) {
      g_srv_log("SrvOpt skip %s: vtable[0x%llx][%zu] mismatch "
                "(expected 0x%llx got 0x%llx)",
                name, (unsigned long long)vtable_rva, slot_idx,
                (unsigned long long)expected, (unsigned long long)*slot);
    }
    return 0;
  }
  return 1;
}

static int sj_srv_patch_vtable_slot(uintptr_t vtable_rva, size_t slot_idx,
                                    uintptr_t expected_fn_rva, uintptr_t new_fn,
                                    uintptr_t *out_orig, const char *name)
{
  uintptr_t *slot = (uintptr_t *)(g_srv_base + vtable_rva) + slot_idx;
  uintptr_t expected = g_srv_base + expected_fn_rva;
  DWORD old_prot = 0;

  if (!sj_srv_verify_vtable_slot(vtable_rva, slot_idx, expected_fn_rva, name))
    return 0;
  if (!VirtualProtect(slot, sizeof(uintptr_t), PAGE_READWRITE, &old_prot)) {
    if (g_srv_log)
      g_srv_log("SrvOpt skip %s: VirtualProtect vtable failed (err=%lu)",
                name, (unsigned long)GetLastError());
    return 0;
  }
  *slot = new_fn;
  VirtualProtect(slot, sizeof(uintptr_t), old_prot, &old_prot);
  if (out_orig)
    *out_orig = expected;
  return 1;
}

static int sj_srv_patch_bytes_masked(uintptr_t rva, const uint8_t *expected,
                                     const uint8_t *mask, size_t verify_len,
                                     size_t patch_off,
                                     const uint8_t *patch_data, size_t patch_len,
                                     const char *name)
{
  uint8_t *site = (uint8_t *)(g_srv_base + rva);
  DWORD old_prot = 0;

  if (!sj_srv_verify_bytes_masked(rva, expected, mask, verify_len, name))
    return 0;
  if (!VirtualProtect(site + patch_off, patch_len, PAGE_EXECUTE_READWRITE, &old_prot)) {
    if (g_srv_log)
      g_srv_log("SrvOpt skip %s: VirtualProtect RWX failed (err=%lu)",
                name, (unsigned long)GetLastError());
    return 0;
  }
  memcpy(site + patch_off, patch_data, patch_len);
  FlushInstructionCache(GetCurrentProcess(), site + patch_off, patch_len);
  VirtualProtect(site + patch_off, patch_len, old_prot, &old_prot);
  return 1;
}

static int sj_srv_patch_bytes(uintptr_t rva, const uint8_t *expected,
                              size_t verify_len, size_t patch_off,
                              const uint8_t *patch_data, size_t patch_len,
                              const char *name)
{
  return sj_srv_patch_bytes_masked(rva, expected, NULL, verify_len, patch_off,
                                   patch_data, patch_len, name);
}

static int sj_srv_install_detour_masked(uintptr_t rva, const uint8_t *expected,
                                        const uint8_t *mask, size_t verify_len,
                                        size_t stolen_len,
                                        uintptr_t hook_fn, uintptr_t *out_orig,
                                        const char *name)
{
  uint8_t *site = (uint8_t *)(g_srv_base + rva);
  uint8_t *entry_stub;
  uint8_t *orig_stub;
  uintptr_t resume_addr;
  intptr_t rel;
  int32_t rel32;
  DWORD old_prot = 0;

  if (stolen_len < 5 || stolen_len > 16 || verify_len < stolen_len)
    return 0;
  if (!sj_srv_verify_bytes_masked(rva, expected, mask, verify_len, name))
    return 0;

  if (!g_srv_island) {
    g_srv_island = sj_srv_alloc_near_island(g_srv_base + g_srv_rvas->island_anchor,
                                            SJ_SRV_ISLAND_SIZE);
    if (!g_srv_island) {
      if (g_srv_log)
        g_srv_log("SrvOpt skip %s: VirtualAlloc near island failed", name);
      return 0;
    }
  }
  if (g_srv_island_used + SJ_SRV_DETOUR_SLOT > g_srv_island_cap) {
    if (g_srv_log)
      g_srv_log("SrvOpt skip %s: trampoline island exhausted", name);
    return 0;
  }

  entry_stub = g_srv_island + g_srv_island_used;
  orig_stub  = entry_stub + 16;
  rel = (intptr_t)(entry_stub - (site + 5));
  if (rel < INT32_MIN || rel > INT32_MAX) {
    if (g_srv_log)
      g_srv_log("SrvOpt skip %s: rel32 out of range", name);
    return 0;
  }
  rel32 = (int32_t)rel;

  /* Entry redirect: jmp qword ptr [rip+0]; <hook_fn> */
  entry_stub[0] = 0xff;
  entry_stub[1] = 0x25;
  entry_stub[2] = 0x00;
  entry_stub[3] = 0x00;
  entry_stub[4] = 0x00;
  entry_stub[5] = 0x00;
  memcpy(entry_stub + 6, &hook_fn, sizeof(hook_fn));
  entry_stub[14] = 0x90;
  entry_stub[15] = 0x90;

  /* Call-original trampoline: <stolen prologue> + abs jmp to site+stolen_len */
  memcpy(orig_stub, site, stolen_len);
  orig_stub[stolen_len + 0] = 0xff;
  orig_stub[stolen_len + 1] = 0x25;
  orig_stub[stolen_len + 2] = 0x00;
  orig_stub[stolen_len + 3] = 0x00;
  orig_stub[stolen_len + 4] = 0x00;
  orig_stub[stolen_len + 5] = 0x00;
  resume_addr = (uintptr_t)(site + stolen_len);
  memcpy(orig_stub + stolen_len + 6, &resume_addr, sizeof(resume_addr));

  FlushInstructionCache(GetCurrentProcess(), entry_stub, SJ_SRV_DETOUR_SLOT);
  if (out_orig)
    *out_orig = (uintptr_t)orig_stub;

  if (!VirtualProtect(site, stolen_len, PAGE_EXECUTE_READWRITE, &old_prot)) {
    if (g_srv_log)
      g_srv_log("SrvOpt skip %s: VirtualProtect RWX failed (err=%lu)",
                name, (unsigned long)GetLastError());
    if (out_orig) *out_orig = 0;
    return 0;
  }

  site[0] = 0xe9;
  memcpy(site + 1, &rel32, sizeof(rel32));
  if (stolen_len > 5)
    memset(site + 5, 0x90, stolen_len - 5);

  FlushInstructionCache(GetCurrentProcess(), site, stolen_len);
  VirtualProtect(site, stolen_len, old_prot, &old_prot);
  g_srv_island_used += SJ_SRV_DETOUR_SLOT;
  return 1;
}

static int sj_srv_install_detour(uintptr_t rva, const uint8_t *expected,
                                 size_t verify_len, size_t stolen_len,
                                 uintptr_t hook_fn, uintptr_t *out_orig,
                                 const char *name)
{
  return sj_srv_install_detour_masked(rva, expected, NULL, verify_len,
                                      stolen_len, hook_fn, out_orig, name);
}

static uint8_t *sj_srv_alloc_island_bytes(size_t nbytes)
{
  size_t aligned = (nbytes + 15u) & ~(size_t)15u;
  uint8_t *out;
  if (!g_srv_island) {
    g_srv_island = sj_srv_alloc_near_island(g_srv_base + g_srv_rvas->island_anchor,
                                            SJ_SRV_ISLAND_SIZE);
    if (!g_srv_island)
      return NULL;
  }
  if (g_srv_island_used + aligned > g_srv_island_cap)
    return NULL;
  out = g_srv_island + g_srv_island_used;
  g_srv_island_used += aligned;
  return out;
}

static int sj_srv_patch_call_rel32_to_stub(uintptr_t call_rva,
                                           const uint8_t expected5[5],
                                           const uint8_t *stub,
                                           const char *name)
{
  uint8_t *site = (uint8_t *)(g_srv_base + call_rva);
  intptr_t rel = (intptr_t)(stub - (site + 5));
  int32_t rel32;
  uint8_t patch[5];

  if (rel < INT32_MIN || rel > INT32_MAX) {
    if (g_srv_log)
      g_srv_log("SrvOpt skip %s: call rel32 out of range", name);
    return 0;
  }
  rel32 = (int32_t)rel;
  patch[0] = 0xe8;
  memcpy(patch + 1, &rel32, 4);
  return sj_srv_patch_bytes(call_rva, expected5, 5, 0, patch, 5, name);
}

#if defined(STARVEJIT) && LJ_GC64
static inline int32_t sj_srv_shape_find_slot(const SJShape *sh, const GCstr *key)
{
  uint32_t mask, idx;
  uint8_t ent;
  if (!sh || sh->nkeys == 0)
    return -1;
  mask = (uint32_t)sh->hash_mask;
  idx = key->sid & mask;
  while ((ent = sh->slot_hash[idx]) != 0) {
    uint32_t slot = (uint32_t)ent - 1u;
    if (sh->keys[slot] == key)
      return (int32_t)slot;
    idx = (idx + 1u) & mask;
  }
  return -1;
}
#endif

static inline cTValue *sj_srv_lj_tab_getstr_fast(const GCtab *t, const GCstr *key)
{
  const Node *n;
  uint64_t ktv;
  if (!t || !key) return NULL;
#if defined(STARVEJIT) && LJ_GC64
  if (!(t->sj_str_bloom & (1u << (key->sid & 31u))))
    return NULL;
  if (sj_tab_is_shaped(t)) {
    int32_t slot = sj_srv_shape_find_slot(sj_tab_shape(t), key);
    return (slot >= 0) ? &tvref(t->array)[slot] : NULL;
  }
#endif
  n = hashstr(t, key);
  ktv = ((uint64_t)LJ_TSTR << 47) | (uint64_t)(uintptr_t)key;
  do {
    if (n->key.u64 == ktv)
      return &n->val;
  } while ((n = nextnode(n)));
  return NULL;
}

static void sj_srv_seal_island(void)
{
  DWORD old_prot = 0;
  if (g_srv_island && g_srv_island_used > 0) {
    VirtualProtect(g_srv_island, g_srv_island_cap, PAGE_EXECUTE_READ, &old_prot);
    FlushInstructionCache(GetCurrentProcess(), g_srv_island, g_srv_island_used);
  }
}

