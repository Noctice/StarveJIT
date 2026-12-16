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
#include "sj_dst_guid.h"
#include "lj_gc.h"
#include "sj_dst_opt_win64_server.h"
#include "sj_dst_win64_rvas.h"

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

/* =========================================================================
** Opt 5: cEntityManager::PostUpdateComponents O(1) Filter + Noop Skip
** ========================================================================= */

static inline size_t sj_srv_pu_hash_idx(uintptr_t ptr, size_t mask)
{
  uint64_t h = (uint64_t)ptr * 11400714819323198485ULL;
  h ^= h >> 32;
  return (size_t)h & mask;
}

static void sj_srv_pu_build_filter(const SjMsvcPtrVec *filter,
                                   uintptr_t *stack_buf, size_t stack_cap,
                                   uintptr_t **out_ht, size_t *out_mask,
                                   int *out_heap, int *out_has_null,
                                   void ***out_fbegin, void ***out_fend,
                                   size_t *out_cnt)
{
  void **fb = filter->begin;
  void **fe = filter->end;
  size_t n = (fe > fb) ? (size_t)(fe - fb) : 0;
  size_t cap, mask, i;
  uintptr_t *ht;

  *out_fbegin = fb;
  *out_fend = fe;
  *out_cnt = n;
  *out_has_null = 0;

  if (n <= 4) {
    if (*out_heap) {
      free(*out_ht);
      *out_heap = 0;
    }
    *out_ht = NULL;
    *out_mask = 0;
    return;
  }

  cap = 16;
  while (cap < n * 2)
    cap <<= 1;

  if (cap <= stack_cap) {
    if (*out_heap) {
      free(*out_ht);
      *out_heap = 0;
    }
    ht = stack_buf;
    memset(ht, 0, cap * sizeof(uintptr_t));
  } else {
    if (*out_heap)
      free(*out_ht);
    ht = (uintptr_t *)calloc(cap, sizeof(uintptr_t));
    if (!ht) {
      *out_ht = NULL;
      *out_mask = 0;
      *out_heap = 0;
      return;
    }
    *out_heap = 1;
  }

  mask = cap - 1;
  for (i = 0; i < n; i++) {
    uintptr_t k = (uintptr_t)fb[i];
    size_t idx;
    if (k == 0) {
      *out_has_null = 1;
      continue;
    }
    idx = sj_srv_pu_hash_idx(k, mask);
    while (ht[idx] != 0 && ht[idx] != k)
      idx = (idx + 1) & mask;
    ht[idx] = k;
  }

  *out_ht = ht;
  *out_mask = mask;
}

/* Opt 30 (Opt 75B-2): O(K) Entity-Driven Filtered PostUpdateComponents Gate.
** When filter != NULL, fcnt is small relative to non-noop world pool size, and
** every non-noop pool is an unsplit SoundEmitter or Follower pool (pool[0x50]==0),
** iterate ONLY the fcnt entities in filter instead of walking 30,000 world comps! */
static int g_srv_pu_ent_driven_ok = 0;

SJ_SRV_API int sj_srv_pu_can_use_entity_driven(const uint8_t *const *pools_beg,
                                               const uint8_t *const *pools_end,
                                               size_t fcnt,
                                               const void *noop_fn,
                                               const void *se_vtbl,
                                               const void *fol_vtbl,
                                               const void *out_target_vtbls[2],
                                               int *out_n_targets)
{
  size_t total_non_noop = 0u;
  int n_targets = 0;
  const uint8_t *const *pit;

  if (out_n_targets) *out_n_targets = 0;
  if (!pools_beg || pools_beg >= pools_end || fcnt == 0u || !out_target_vtbls || !out_n_targets)
    return 0;

  for (pit = pools_beg; pit < pools_end; pit++) {
    const uint8_t *pool = *pit;
    void *const *it;
    void *const *end;
    const void *c0;
    const void *vt0;
    const void *fn0;
    int already = 0, ti;

    if (!pool) continue;
    if (pool[0x50] != 0u) {
      it  = *(void *const *const *)(pool + 0x30);
      end = *(void *const *const *)(pool + 0x38);
    } else {
      it  = *(void *const *const *)(pool + 0x10);
      end = *(void *const *const *)(pool + 0x18);
    }
    if (!it || it >= end)
      continue;
    c0 = *it;
    if (!c0) return 0;
    vt0 = *(const void *const *)c0;
    if (!vt0) return 0;
    fn0 = ((void *const *)vt0)[4]; /* +0x20: Component::PostUpdate */
    if (fn0 == noop_fn)
      continue;
    /* Only fast-path unsplit SoundEmitter / Follower pools (pool[0x50] == 0). */
    if (pool[0x50] != 0u)
      return 0;
    if (vt0 != se_vtbl && vt0 != fol_vtbl)
      return 0;
    total_non_noop += (size_t)(end - it);
    for (ti = 0; ti < n_targets; ti++) {
      if (out_target_vtbls[ti] == vt0) { already = 1; break; }
    }
    if (!already) {
      if (n_targets >= 2) return 0;
      out_target_vtbls[n_targets++] = vt0;
    }
  }
  if (n_targets == 0 || fcnt * 8u >= total_non_noop)
    return 0;
  *out_n_targets = n_targets;
  return 1;
}

static void sj_srv_post_update_components(void *mgr, const SjMsvcPtrVec *filter)
{
  typedef void (*post_update_fn)(void *comp);
  uint8_t *m = (uint8_t *)mgr;
  void *noop_fn = (void *)(g_srv_base + g_srv_rvas->core.comp_postupdate_noop);
  void **pool_it;
  uintptr_t stack_ht[256];
  uintptr_t *ht = NULL;
  size_t ht_mask = 0;
  int ht_heap = 0;
  int has_null = 0;
  void **fbegin = NULL;
  void **fend = NULL;
  size_t fcnt = 0;

  m[0x268] = 0;
  pool_it = *(void ***)(m + 0xa0);
  if (pool_it == *(void ***)(m + 0xa8)) {
    m[0x268] = 1;
    return;
  }

  if (filter) {
    /* Opt 30 (Opt 75B-2): O(K) entity-driven fast path when filter is small. */
    void **fb0 = filter->begin;
    void **fe0 = filter->end;
    size_t fn0 = (fe0 > fb0) ? (size_t)(fe0 - fb0) : 0u;
    if (fn0 == 0u) {
      m[0x268] = 1;
      return;
    }
    if (g_srv_pu_ent_driven_ok && fn0 <= 64u) {
      const void *se_vtbl  = (const void *)(g_srv_base + g_srv_rvas->core.vtbl_soundemitter);
      const void *fol_vtbl = (const void *)(g_srv_base + g_srv_rvas->core.vtbl_follower);
      const void *targets[2] = { NULL, NULL };
      int n_targets = 0;
      if (sj_srv_pu_can_use_entity_driven(
              *(const uint8_t *const *const *)(m + 0xa0),
              *(const uint8_t *const *const *)(m + 0xa8),
              fn0, noop_fn, se_vtbl, fol_vtbl, targets, &n_targets)) {
        int ti;
        fbegin = fb0;
        fend   = fe0;
        fcnt   = fn0;
        for (ti = 0; ti < n_targets && fcnt > 0u; ti++) {
          const void *tvtbl = targets[ti];
          post_update_fn pfn = (post_update_fn)((void *const *)tvtbl)[4];
          int is_fol = (tvtbl == fol_vtbl) ? 1 : 0;
          size_t fi;
          for (fi = 0u; fi < fcnt; fi++) {
            uint8_t *ent = (uint8_t *)fbegin[fi];
            size_t dj;
            int dup = 0;
            uint8_t *const *cb;
            uint8_t *const *ce;
            if (!ent || *(const uint32_t *)(ent + 0x08) == 0xffffffffu) continue;
            for (dj = 0u; dj < fi; dj++) {
              if (fbegin[dj] == (void *)ent) { dup = 1; break; }
            }
            if (dup) continue;
            cb = *(uint8_t *const *const *)(ent + 0x100);
            ce = *(uint8_t *const *const *)(ent + 0x108);
            for (; cb < ce; cb++) {
              uint8_t *comp = *cb;
              if (comp && *(const void *const *)comp == tvtbl) {
                /* Follower::PostUpdate (0x0aaaa0) early-outs if [comp+0x60]==NULL. */
                if (is_fol && *(const void *const *)(comp + 0x60) == NULL)
                  continue;
                pfn(comp);
                if (filter->begin != fbegin || filter->end != fend) {
                  fbegin = filter->begin;
                  fend   = filter->end;
                  fcnt   = (fend > fbegin) ? (size_t)(fend - fbegin) : 0u;
                  if (fcnt == 0u) break;
                }
              }
            }
            if (fcnt == 0u) break;
          }
        }
        m[0x268] = 1;
        return;
      }
    }

    sj_srv_pu_build_filter(filter, stack_ht, 256,
                           &ht, &ht_mask, &ht_heap, &has_null,
                           &fbegin, &fend, &fcnt);
    if (fcnt == 0) {
      m[0x268] = 1;
      return;
    }
  }

  for (; pool_it != *(void ***)(m + 0xa8); pool_it++) {
    uint8_t *pool = (uint8_t *)(*pool_it);
    void **it, **end;

    if (pool[0x50] != 0) {
      it  = *(void ***)(pool + 0x30);
      end = *(void ***)(pool + 0x38);
    } else {
      it  = *(void ***)(pool + 0x10);
      end = *(void ***)(pool + 0x18);
    }

    for (; it != end; it++) {
      uint8_t *comp = (uint8_t *)(*it);
      void *const *vtbl = *(void *const *const *)comp;
      void *fn = vtbl[4]; /* +0x20: Component::PostUpdate */

      if (fn == noop_fn)
        continue;

      if (filter) {
        uintptr_t ent = *(const uintptr_t *)(comp + 0x18);
        int found = 0;
        if (fcnt <= 4) {
          size_t k;
          for (k = 0; k < fcnt; k++) {
            if ((uintptr_t)fbegin[k] == ent) {
              found = 1;
              break;
            }
          }
        } else if (ht) {
          if (ent == 0) {
            found = has_null;
          } else {
            size_t idx = sj_srv_pu_hash_idx(ent, ht_mask);
            while (ht[idx] != 0) {
              if (ht[idx] == ent) {
                found = 1;
                break;
              }
              idx = (idx + 1) & ht_mask;
            }
          }
        } else {
          void **p;
          for (p = fbegin; p != fend; p++) {
            if ((uintptr_t)(*p) == ent) {
              found = 1;
              break;
            }
          }
        }
        if (!found)
          continue;
      }

      ((post_update_fn)fn)(comp);

      if (filter && (filter->begin != fbegin || filter->end != fend)) {
        sj_srv_pu_build_filter(filter, stack_ht, 256,
                               &ht, &ht_mask, &ht_heap, &has_null,
                               &fbegin, &fend, &fcnt);
        if (fcnt == 0)
          break;
      }
    }
    if (filter && fcnt == 0)
      break;
  }

  if (ht_heap)
    free(ht);
  m[0x268] = 1;
}

static int sj_srv_install_opt5_postupdate(void)
{
  static const uint8_t sig_pu[16] = {
    0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x74,
    0x24, 0x20, 0x41, 0x54, 0x48, 0x83, 0xec, 0x20
  };
  static const uint8_t sig_noop[8] = {
    0xc2, 0x00, 0x00, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc
  };
  static const uint8_t sig_se_pu[16] = {
    0x41, 0x56, 0x48, 0x81, 0xec, 0xb0, 0x00, 0x00,
    0x00, 0x4c, 0x8b, 0xf1, 0x48, 0x83, 0xc1, 0x40
  };
  static const uint8_t sig_fol_pu[16] = {
    0x40, 0x53, 0x48, 0x81, 0xec, 0xb0, 0x00, 0x00,
    0x00, 0x48, 0x83, 0x79, 0x60, 0x00, 0x48, 0x8b
  };
  uintptr_t orig = 0;

  if (!sj_srv_verify_bytes(g_srv_rvas->core.comp_postupdate_noop, sig_noop, sizeof(sig_noop),
                           "Component::PostUpdate_noop"))
    return 0;
  if (!sj_srv_env_is_disabled("STARVEJIT_DST_POSTUPD_ENT_OPT") &&
      sj_srv_verify_vtable_slot(g_srv_rvas->core.vtbl_soundemitter, 4, g_srv_rvas->core.fn_soundemitter_pu, "SoundEmitter::PostUpdate") &&
      sj_srv_verify_vtable_slot(g_srv_rvas->core.vtbl_follower, 4, g_srv_rvas->core.fn_follower_pu, "Follower::PostUpdate") &&
      sj_srv_verify_bytes(g_srv_rvas->core.fn_soundemitter_pu, sig_se_pu, sizeof(sig_se_pu), "SoundEmitter::PostUpdate_sig") &&
      sj_srv_verify_bytes(g_srv_rvas->core.fn_follower_pu, sig_fol_pu, sizeof(sig_fol_pu), "Follower::PostUpdate_sig")) {
    g_srv_pu_ent_driven_ok = 1;
  }
  return sj_srv_install_detour(g_srv_rvas->core.entmgr_postupdate, sig_pu, sizeof(sig_pu), 10,
                               (uintptr_t)sj_srv_post_update_components, &orig,
                               "cEntityManager::PostUpdateComponents");
}

/* =========================================================================
** Opt 6: cEntityManager::GetEntityByGUID Fast Binary Search (0x10f250)
** ========================================================================= */

SJ_SRV_API void *sj_srv_search_entity_vec(uint8_t *const *begin,
                                          uint8_t *const *end,
                                          uint32_t guid)
{
  size_t lo = 0;
  size_t hi = (end > begin) ? (size_t)(end - begin) : 0;

  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    uint32_t g = *(const uint32_t *)(begin[mid] + 0x08);
    if (g < guid)
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo < (size_t)(end - begin)) {
    uint8_t *ent = begin[lo];
    if (*(const uint32_t *)(ent + 0x08) == guid)
      return ent;
  }
  return NULL;
}

static void *sj_srv_get_entity_by_guid(const void *mgr, uint32_t guid)
{
  const uint8_t *m = (const uint8_t *)mgr;
  uint8_t *const *b1 = *(uint8_t *const *const *)(m + 0xe0);
  uint8_t *const *e1 = *(uint8_t *const *const *)(m + 0xe8);
  void *ent = sj_srv_search_entity_vec(b1, e1, guid);
  if (ent)
    return ent;
  {
    uint8_t *const *b2 = *(uint8_t *const *const *)(m + 0x120);
    uint8_t *const *e2 = *(uint8_t *const *const *)(m + 0x128);
    return sj_srv_search_entity_vec(b2, e2, guid);
  }
}

static int sj_srv_install_opt6_get_entity(void)
{
  static const uint8_t sig_getent[16] = {
    0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83,
    0xec, 0x20, 0x8b, 0xfa, 0x48, 0x8b, 0xf1, 0x4c
  };
  uintptr_t orig = 0;
  int ok = sj_srv_install_detour(g_srv_rvas->core.entmgr_get_by_guid, sig_getent, sizeof(sig_getent), 10,
                                 (uintptr_t)sj_srv_get_entity_by_guid, &orig,
                                 "cEntityManager::GetEntityByGUID");
  if (ok)
    g_srv_opt6_getent_hooked = 1;
  return ok;
}

/* =========================================================================
** Opt 7 & 8: Zero-Copy SpatialHash Circle Queries + SimProxy::FindEntities
** ========================================================================= */

SJ_SRV_API const SjMsvcSpatialCell *sj_srv_spatial_find_cell(
    const SjMsvcSpatialCell *begin,
    const SjMsvcSpatialCell *end,
    int32_t cx, int32_t cz)
{
  size_t lo = 0;
  size_t hi = (end > begin) ? (size_t)(end - begin) : 0;

  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    const SjMsvcSpatialCell *c = &begin[mid];
    if (c->cx < cx || (c->cx == cx && c->cz < cz))
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo < (size_t)(end - begin)) {
    const SjMsvcSpatialCell *c = &begin[lo];
    if (c->cx == cx && c->cz == cz)
      return c;
  }
  return NULL;
}

SJ_SRV_API int sj_srv_tagset_has_tag(const uint32_t *tags, uint32_t count,
                                     uint32_t hash)
{
  uint32_t lo = 0, hi = count;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    if (tags[mid] < hash)
      lo = mid + 1;
    else
      hi = mid;
  }
  return (lo < count && tags[lo] == hash) ? 1 : 0;
}

/* Opt 8 v4: Single-pass SSE2 register-resident tag matcher for FindEntities.
   Loads each 4-tag chunk of etags ONCE and compares against all pre-splatted
   must/cant/oneof tags in XMM registers. */
SJ_SRV_API int sj_srv_find_ent_match_tags_sse2(const uint32_t *etags, uint32_t ecnt,
                                               const uint32_t *must, uint32_t n_must,
                                               const uint32_t *cant, uint32_t n_cant,
                                               const uint32_t *oneof, uint32_t n_oneof)
{
  uint32_t i, j;
  uint32_t must_mask, oneof_hit;

  if (n_oneof > 0u && ecnt == 0u)
    return 0;
  if (n_must > ecnt)
    return 0;
  if (n_must == 0u && n_cant == 0u && n_oneof == 0u)
    return 1;
  if (ecnt == 0u)
    return 1;

  if (n_must <= 4u && n_cant <= 8u && n_oneof <= 4u) {
    __m128i vm[4], vc[8], vo[4];
    uint32_t want_must = (n_must > 0u) ? ((1u << n_must) - 1u) : 0u;
    must_mask = 0u;
    oneof_hit = (n_oneof == 0u) ? 1u : 0u;

    for (j = 0; j < n_must; j++)  vm[j] = _mm_set1_epi32((int)must[j]);
    for (j = 0; j < n_cant; j++)  vc[j] = _mm_set1_epi32((int)cant[j]);
    for (j = 0; j < n_oneof; j++) vo[j] = _mm_set1_epi32((int)oneof[j]);

    i = 0u;
    for (; i + 4u <= ecnt; i += 4u) {
      __m128i v = _mm_loadu_si128((const __m128i *)(const void *)(etags + i));
      if (n_cant > 0u) {
        __m128i acc = _mm_cmpeq_epi32(v, vc[0]);
        for (j = 1u; j < n_cant; j++)
          acc = _mm_or_si128(acc, _mm_cmpeq_epi32(v, vc[j]));
        if (_mm_movemask_epi8(acc) != 0)
          return 0;
      }
      if (must_mask != want_must) {
        for (j = 0; j < n_must; j++) {
          if ((must_mask & (1u << j)) == 0u &&
              _mm_movemask_epi8(_mm_cmpeq_epi32(v, vm[j])) != 0)
            must_mask |= (1u << j);
        }
      }
      if (!oneof_hit) {
        __m128i acc = _mm_cmpeq_epi32(v, vo[0]);
        for (j = 1u; j < n_oneof; j++)
          acc = _mm_or_si128(acc, _mm_cmpeq_epi32(v, vo[j]));
        if (_mm_movemask_epi8(acc) != 0)
          oneof_hit = 1u;
      }
    }
    for (; i < ecnt; i++) {
      uint32_t t = etags[i];
      for (j = 0; j < n_cant; j++) {
        if (t == cant[j])
          return 0;
      }
      if (must_mask != want_must) {
        for (j = 0; j < n_must; j++) {
          if (t == must[j])
            must_mask |= (1u << j);
        }
      }
      if (!oneof_hit) {
        for (j = 0; j < n_oneof; j++) {
          if (t == oneof[j]) {
            oneof_hit = 1u;
            break;
          }
        }
      }
    }
    return (must_mask == want_must && oneof_hit != 0u) ? 1 : 0;
  }

  for (j = 0; j < n_cant; j++) {
    if (sj_srv_tagset_has_tag(etags, ecnt, cant[j]))
      return 0;
  }
  for (j = 0; j < n_must; j++) {
    if (!sj_srv_tagset_has_tag(etags, ecnt, must[j]))
      return 0;
  }
  if (n_oneof > 0u) {
    for (j = 0; j < n_oneof; j++) {
      if (sj_srv_tagset_has_tag(etags, ecnt, oneof[j]))
        return 1;
    }
    return 0;
  }
  return 1;
}

typedef uint8_t (*srv_cell_circle_fn)(void *sh, const float *center2,
                                      float radius, float min_x,
                                      float min_z, float max_x, float max_z);
typedef uint8_t (*srv_spatial_vis_fn)(void *ctx, void *ent);
typedef void    (*srv_vec_insert_n_fn)(SjMsvcPtrVec *vec, void **pos,
                                       size_t count, void *const *val);

static srv_cell_circle_fn  g_srv_cell_circle_fn = NULL;
static srv_spatial_vis_fn  g_srv_spatial_vis_cached = NULL;
static srv_spatial_vis_fn  g_srv_spatial_vis_raw = NULL;
static srv_vec_insert_n_fn g_srv_vec_insert_n = NULL;

/* Opt 7 v2 (R29B Opt 72B-1): 64-slot direct-mapped (cx, cz) cell hash cache over
   sorted 40-byte SjMsvcSpatialCell array. Self-verifies (sh, beg, end, cell->cx/cz). */
static SjSrvShCellHt64 g_srv_sh_cell_ht64;

SJ_SRV_API const SjMsvcSpatialCell *sj_srv_sh_cell_ht64_find(SjSrvShCellHt64 *ht,
                                                             const void *sh,
                                                             const SjMsvcSpatialCell *beg,
                                                             const SjMsvcSpatialCell *end,
                                                             int32_t cx, int32_t cz)
{
  size_t n = (end > beg) ? (size_t)(end - beg) : 0u;
  const SjMsvcSpatialCell *c;
  uint32_t h;
  if (n == 0u)
    return NULL;
  h = (((uint32_t)cx * 2654435761u) ^ ((uint32_t)cz * 2246822519u));
  h = (h ^ (h >> 16)) & (SJ_SRV_SH_CELL_HT64_SIZE - 1u);
  if (ht) {
    const SjSrvShCellHt64Slot *sl = &ht->slots[h];
    if (sl->sh == sh && sl->beg == beg && sl->end == end &&
        sl->cx == cx && sl->cz == cz && sl->cell != NULL) {
      if (sl->cell >= beg && sl->cell < end &&
          sl->cell->cx == cx && sl->cell->cz == cz)
        return sl->cell;
    }
  }
  c = sj_srv_spatial_find_cell(beg, end, cx, cz);
  if (c && ht) {
    SjSrvShCellHt64Slot *sl = &ht->slots[h];
    sl->sh   = sh;
    sl->beg  = beg;
    sl->end  = end;
    sl->cell = c;
    sl->cx   = cx;
    sl->cz   = cz;
  }
  return c;
}

/* Opt 8 v5 (R30B Opt 73B): 4-pass 8-bit LSD radix sort with automatic
   trivial-byte pass-skip & -0.0f normalization (stable & IEEE-754 bit-exact
   for all non-negative dist2 >= 0.0f). */
static void sj_srv_find_ent_insertion_sort(SjSrvFindEntItem *a, size_t n)
{
  size_t i;
  for (i = 1u; i < n; i++) {
    SjSrvFindEntItem v = a[i];
    size_t j = i;
    while (j > 0u && a[j - 1u].dist2 > v.dist2) {
      a[j] = a[j - 1u];
      j--;
    }
    a[j] = v;
  }
}

SJ_SRV_API void sj_srv_find_ent_radix_sort(SjSrvFindEntItem *items, size_t n)
{
  uint32_t cnt[4][256];
  /* Sorting is a leaf operation: no Lua or host callbacks while borrowed.
     Keep this separate from query results, which survive Lua allocation. */
  static _Thread_local SjSrvFindEntItem radix_tmp[2048];
  SjSrvFindEntItem *tmp = radix_tmp;
  SjSrvFindEntItem *src = items;
  SjSrvFindEntItem *dst;
  int heap_tmp = 0;
  size_t i;
  int p;

  if (!items || n <= 1u)
    return;
  if (n <= 24u) {
    sj_srv_find_ent_insertion_sort(items, n);
    return;
  }
  if (n > sizeof(radix_tmp) / sizeof(radix_tmp[0])) {
    tmp = (SjSrvFindEntItem *)malloc(n * sizeof(SjSrvFindEntItem));
    if (!tmp) {
      sj_srv_find_ent_insertion_sort(items, n);
      return;
    }
    heap_tmp = 1;
  }

  memset(cnt, 0, sizeof(cnt));
  for (i = 0u; i < n; i++) {
    uint32_t k;
    memcpy(&k, &items[i].dist2, sizeof(k));
    if (k == 0x80000000u) k = 0u; /* normalize -0.0f -> +0.0f */
    cnt[0][k & 0xffu]++;
    cnt[1][(k >> 8) & 0xffu]++;
    cnt[2][(k >> 16) & 0xffu]++;
    cnt[3][(k >> 24) & 0xffu]++;
  }

  dst = tmp;
  for (p = 0; p < 4; p++) {
    uint32_t *c = cnt[p];
    uint32_t sum = 0u;
    int b, skip = 0;
    for (b = 0; b < 256; b++) {
      uint32_t v = c[b];
      if (v == (uint32_t)n) { skip = 1; break; }
      c[b] = sum;
      sum += v;
    }
    if (skip)
      continue;
    {
      unsigned shift = (unsigned)(p * 8);
      for (i = 0u; i < n; i++) {
        uint32_t k;
        memcpy(&k, &src[i].dist2, sizeof(k));
        if (k == 0x80000000u) k = 0u;
        dst[c[(k >> shift) & 0xffu]++] = src[i];
      }
      {
        SjSrvFindEntItem *sw = src;
        src = dst;
        dst = sw;
      }
    }
  }

  if (src != items)
    memcpy(items, src, n * sizeof(SjSrvFindEntItem));
  if (heap_tmp)
    free(tmp);
}

/* =========================================================================
** Opt 26 (Opt 74D-2): 64-Bit Tag Bloom Filter + 64-Slot 32B Packed Per-Cell
**                     SoA Snapshot Cache for FindEntities v5
** ========================================================================= */
#define SJ_SRV_FE_CELL_SNAP_SLOTS   64u
#define SJ_SRV_FE_CELL_SNAP_MASK    (SJ_SRV_FE_CELL_SNAP_SLOTS - 1u)
#define SJ_SRV_FE_CELL_SNAP_MAX_ENT 2048u

typedef struct SjSrvFePackedEnt {
  float          x, y, z;
  uint32_t       guid;
  uint64_t       bloom64;
  const uint8_t *ent;
} SjSrvFePackedEnt;

typedef struct SjSrvFeCellSnapSlot {
  const SjMsvcSpatialCell *cell;
  void *const             *cell_begin;
  void *const             *cell_end;
  uint64_t                 epoch;
  uint32_t                 pos_epoch;
  uint32_t                 count;
  uint32_t                 cap;
  SjSrvFePackedEnt        *items;
} SjSrvFeCellSnapSlot;

static SjSrvFeCellSnapSlot g_srv_fe_cell_snaps[SJ_SRV_FE_CELL_SNAP_SLOTS];

/* Opt 29 (Opt 75B-1): Monotonic tag-bloom & 256-bucket per-cell position epochs */
SJ_SRV_API uint32_t sj_srv_fe_pos_bucket(int32_t cx, int32_t cz)
{
  return (((uint32_t)cx * 73856093u) ^ ((uint32_t)cz * 19349663u)) & 255u;
}

SJ_SRV_API uint64_t sj_srv_fe_get_added_bloom(void)
{
  return g_srv_fe_added_bloom;
}

SJ_SRV_API uint64_t sj_srv_fe_get_cell_epoch(void)
{
  return g_srv_fe_cell_epoch;
}

SJ_SRV_API uint32_t sj_srv_fe_get_pos_epoch(int32_t cx, int32_t cz)
{
  return g_srv_fe_pos_epoch[sj_srv_fe_pos_bucket(cx, cz)];
}

SJ_SRV_API void sj_srv_fe_cell_snap_invalidate(void)
{
  uint32_t i;
  g_srv_fe_cell_epoch++;
  g_srv_fe_added_bloom = 0ULL;
  for (i = 0u; i < SJ_SRV_FE_CELL_SNAP_SLOTS; i++) {
    g_srv_fe_cell_snaps[i].cell       = NULL;
    g_srv_fe_cell_snaps[i].cell_begin = NULL;
    g_srv_fe_cell_snaps[i].cell_end   = NULL;
    g_srv_fe_cell_snaps[i].epoch      = 0ULL;
    g_srv_fe_cell_snaps[i].pos_epoch  = 0u;
    g_srv_fe_cell_snaps[i].count      = 0u;
  }
}

SJ_SRV_API uint64_t sj_srv_fe_tag_bloom_hash(uint32_t tag)
{
  uint32_t h1 = tag * 0x9e3779b1u;
  uint32_t h2 = (tag ^ (tag >> 16)) * 0x85ebca6bu;
  return (1ULL << (h1 >> 26)) | (1ULL << (h2 >> 26));
}

SJ_SRV_API void sj_srv_fe_on_add_tag(uint32_t tag_hash)
{
  g_srv_fe_added_bloom |= sj_srv_fe_tag_bloom_hash(tag_hash);
  if (__builtin_popcountll(g_srv_fe_added_bloom) >= 8) {
    g_srv_fe_cell_epoch++;
    g_srv_fe_added_bloom = 0ULL;
  }
}

SJ_SRV_API void sj_srv_fe_on_remove_tag(void)
{
  /* Monotonic bloom invariant (Opt 75B-1): bloom64 remains a conservative
     superset of live tags; exact etags check guarantees 0 FP and 0 FN. */
}

SJ_SRV_API void sj_srv_fe_on_pos_change(float old_x, float old_z,
                                        float new_x, float new_z, float cell_sz)
{
  float fx0, fz0, fx1, fz1;
  int32_t cx0, cz0, cx1, cz1;
  if (!(cell_sz > 0.0f)) {
    g_srv_fe_cell_epoch++;
    g_srv_fe_added_bloom = 0ULL;
    return;
  }
  fx0 = old_x / cell_sz; fz0 = old_z / cell_sz;
  fx1 = new_x / cell_sz; fz1 = new_z / cell_sz;
  cx0 = (int32_t)fx0; if ((float)cx0 > fx0) cx0--;
  cz0 = (int32_t)fz0; if ((float)cz0 > fz0) cz0--;
  cx1 = (int32_t)fx1; if ((float)cx1 > fx1) cx1--;
  cz1 = (int32_t)fz1; if ((float)cz1 > fz1) cz1--;
  g_srv_fe_pos_epoch[sj_srv_fe_pos_bucket(cx0, cz0)]++;
  if (cx1 != cx0 || cz1 != cz0)
    g_srv_fe_pos_epoch[sj_srv_fe_pos_bucket(cx1, cz1)]++;
}

SJ_SRV_API uint64_t sj_srv_fe_tags_bloom_mask(const uint32_t *tags, uint32_t n)
{
  uint64_t m = 0ULL;
  uint32_t i;
  if (!tags)
    return 0ULL;
  for (i = 0u; i < n; i++)
    m |= sj_srv_fe_tag_bloom_hash(tags[i]);
  return m;
}

SJ_SRV_API int sj_srv_fe_bloom_may_match(uint64_t ent_bloom,
                                         uint64_t must_mask,
                                         uint64_t oneof_mask,
                                         uint32_t n_oneof)
{
  if ((ent_bloom & must_mask) != must_mask)
    return 0;
  if (n_oneof == 1u) {
    if ((ent_bloom & oneof_mask) != oneof_mask)
      return 0;
  } else if (n_oneof > 1u) {
    if ((ent_bloom & oneof_mask) == 0ULL)
      return 0;
  }
  return 1;
}

static const SjMsvcSpatialCell *sj_srv_spatial_lower_bound(const SjMsvcSpatialCell *beg,
                                                           const SjMsvcSpatialCell *end,
                                                           int32_t cx, int32_t cz)
{
  size_t lo = 0u, hi = (end > beg) ? (size_t)(end - beg) : 0u;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    const SjMsvcSpatialCell *c = &beg[mid];
    if (c->cx < cx || (c->cx == cx && c->cz < cz))
      lo = mid + 1u;
    else
      hi = mid;
  }
  return beg + lo;
}

SJ_SRV_API size_t sj_srv_fe_scan_cells_raw(const SjMsvcSpatialCell *cells_beg,
                                           const SjMsvcSpatialCell *cells_end,
                                           float cell_sz,
                                           float qx, float qy, float qz, float r,
                                           const uint32_t *must, uint32_t n_must,
                                           const uint32_t *cant, uint32_t n_cant,
                                           const uint32_t *oneof, uint32_t n_oneof,
                                           SjSrvFindEntItem *out_items,
                                           size_t max_items)
{
  float f_x0, f_z0, f_x1, f_z1, r2;
  int32_t min_cx, min_cz, max_cx, max_cz, cx;
  int check_circle;
  const SjMsvcSpatialCell *cur_beg = cells_beg;
  size_t total = 0u;
  int use_snap =
#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
      1;
#else
      g_srv_fe_inval_hooks_ok ? 1 : 0;
#endif
  uint64_t must_mask = 0ULL, oneof_mask = 0ULL, cant_mask = 0ULL;
  int has_must_or_oneof = (n_must != 0u || n_oneof != 0u) ? 1 : 0;

  if (!cells_beg || cells_beg >= cells_end || !(cell_sz > 0.0f) || !(r >= 0.0f) ||
      !isfinite(cell_sz) || !isfinite(r) ||
      !isfinite(qx) || !isfinite(qy) || !isfinite(qz))
    return 0u;

  f_x0 = (qx - r) / cell_sz;
  f_z0 = (qz - r) / cell_sz;
  f_x1 = (qx + r) / cell_sz;
  f_z1 = (qz + r) / cell_sz;
  /* 2A-09: Reject non-finite or out-of-int32-range cell bounds before (int32_t) cast. */
  if (!isfinite(f_x0) || !isfinite(f_z0) || !isfinite(f_x1) || !isfinite(f_z1) ||
      f_x0 < -2147483520.0f || f_x1 > 2147483520.0f ||
      f_z0 < -2147483520.0f || f_z1 > 2147483520.0f)
    return 0u;
  min_cx = (int32_t)f_x0; if ((float)min_cx > f_x0) min_cx--;
  min_cz = (int32_t)f_z0; if ((float)min_cz > f_z0) min_cz--;
  max_cx = (int32_t)f_x1; if ((float)max_cx > f_x1) max_cx--;
  max_cz = (int32_t)f_z1; if ((float)max_cz > f_z1) max_cz--;

  if (min_cx > max_cx || min_cz > max_cz)
    return 0u;

  r2 = r * r;
  check_circle = (cell_sz <= 2.0f * r) ? 1 : 0;
  if (use_snap) {
    if (g_srv_fe_last_cell_sz != cell_sz) {
      g_srv_fe_last_cell_sz = cell_sz;
      g_srv_fe_cell_epoch++;
      g_srv_fe_added_bloom = 0ULL;
    }
    if (n_must > 0u)  must_mask  = sj_srv_fe_tags_bloom_mask(must, n_must);
    if (n_oneof > 0u) oneof_mask = sj_srv_fe_tags_bloom_mask(oneof, n_oneof);
    if (n_cant > 0u)  cant_mask  = sj_srv_fe_tags_bloom_mask(cant, n_cant);
  }

  for (cx = min_cx; cx <= max_cx; cx++) {
    const SjMsvcSpatialCell *cell = sj_srv_spatial_lower_bound(cur_beg, cells_end, cx, min_cz);
    if (cell >= cells_end)
      break;
    cur_beg = cell;
    if (cell->cx > max_cx)
      break;
    if (cell->cx > cx) {
      cx = cell->cx - 1;
      continue;
    }
    for (; cell < cells_end && cell->cx == cx && cell->cz <= max_cz; cell++) {
      void *const *ebeg;
      void *const *eend;
      if (check_circle) {
        float x0 = (float)cx * cell_sz;
        float x1 = x0 + cell_sz;
        float z0 = (float)cell->cz * cell_sz;
        float z1 = z0 + cell_sz;
        if (!((qx >= x0 && qx < x1) || (qz >= z0 && qz < z1))) {
          float px = (qx < x0) ? x0 : ((qx > x1) ? x1 : qx);
          float pz = (qz < z0) ? z0 : ((qz > z1) ? z1 : qz);
          float dx = qx - px;
          float dz = qz - pz;
          if (!(dx * dx + dz * dz <= r2))
            continue;
        }
      }
      ebeg = cell->ents.begin;
      eend = cell->ents.end;
      if (use_snap && eend > ebeg) {
        size_t cnt_sz = (size_t)(eend - ebeg);
        if (cnt_sz >= 8u && cnt_sz <= SJ_SRV_FE_CELL_SNAP_MAX_ENT) {
          uint32_t cnt = (uint32_t)cnt_sz;
          uint32_t pbucket = sj_srv_fe_pos_bucket(cell->cx, cell->cz);
          uint32_t cur_pepoch = g_srv_fe_pos_epoch[pbucket];
          uintptr_t cu = (uintptr_t)cell;
          SjSrvFeCellSnapSlot *sl =
              &g_srv_fe_cell_snaps[((cu >> 5) ^ (cu >> 11)) & SJ_SRV_FE_CELL_SNAP_MASK];
          if (sl->cell == cell && sl->cell_begin == ebeg && sl->cell_end == eend &&
              sl->epoch == g_srv_fe_cell_epoch && sl->pos_epoch == cur_pepoch &&
              sl->count == cnt && sl->items) {
            const SjSrvFePackedEnt *pitems = sl->items;
            uint64_t added_b = g_srv_fe_added_bloom;
            uint32_t pi;
            for (pi = 0u; pi < cnt; pi++) {
              const SjSrvFePackedEnt *pe = &pitems[pi];
              float dx = qx - pe->x;
              float dy = qy - pe->y;
              float dz = qz - pe->z;
              float d2 = dx * dx + dy * dy + dz * dz;
              uint64_t eff_bloom;
              if (!(d2 <= r2))
                continue;
              eff_bloom = pe->bloom64 | added_b;
              if (has_must_or_oneof &&
                  !sj_srv_fe_bloom_may_match(eff_bloom, must_mask, oneof_mask, n_oneof))
                continue;
              {
                const uint8_t *ent = pe->ent;
                if (ent[0x20c] != 0u)
                  continue;
                if (has_must_or_oneof || (n_cant != 0u && (eff_bloom & cant_mask) != 0ULL)) {
                  const SjMsvcTagSet *ets = (const SjMsvcTagSet *)(ent + 0x150);
                  uint32_t n_cant_eff = ((eff_bloom & cant_mask) == 0ULL) ? 0u : n_cant;
                  if (!sj_srv_find_ent_match_tags_sse2(ets->data, ets->count,
                                                       must, n_must, cant, n_cant_eff,
                                                       oneof, n_oneof))
                    continue;
                }
                if (total < max_items) {
                  out_items[total].dist2 = d2;
                  out_items[total].guid = pe->guid;
                }
                total++;
              }
            }
            continue;
          }
          if (cnt > sl->cap) {
            uint32_t ncap = (cnt + 31u) & ~31u;
            SjSrvFePackedEnt *ni = (SjSrvFePackedEnt *)realloc(
                sl->items, (size_t)ncap * sizeof(SjSrvFePackedEnt));
            if (ni) {
              sl->items = ni;
              sl->cap = ncap;
            }
          }
          if (sl->items && cnt <= sl->cap) {
            SjSrvFePackedEnt *pitems = sl->items;
            uint32_t pi;
            for (pi = 0u; pi < cnt; pi++) {
              const uint8_t *ent = (const uint8_t *)ebeg[pi];
              const SjMsvcTagSet *ets = (const SjMsvcTagSet *)(ent + 0x150);
              float ex = *(const float *)(ent + 0x200);
              float ey = *(const float *)(ent + 0x204);
              float ez = *(const float *)(ent + 0x208);
              uint32_t eguid = *(const uint32_t *)(ent + 0x08);
              uint64_t bloom = sj_srv_fe_tags_bloom_mask(ets->data, ets->count);
              if (pi + 4u < cnt) {
                const uint8_t *e4 = (const uint8_t *)ebeg[pi + 4u];
                __builtin_prefetch(e4 + 0x200, 0, 1);
                __builtin_prefetch(e4 + 0x150, 0, 1);
              }
              pitems[pi].x = ex;
              pitems[pi].y = ey;
              pitems[pi].z = ez;
              pitems[pi].guid = eguid;
              pitems[pi].bloom64 = bloom;
              pitems[pi].ent = ent;
              if (ent[0x20c] == 0u) {
                float dx = qx - ex;
                float dy = qy - ey;
                float dz = qz - ez;
                float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 <= r2) {
                  if (!has_must_or_oneof ||
                      sj_srv_fe_bloom_may_match(bloom, must_mask, oneof_mask, n_oneof)) {
                    int matched = 1;
                    if (has_must_or_oneof || (n_cant != 0u && (bloom & cant_mask) != 0ULL)) {
                      uint32_t n_cant_eff = ((bloom & cant_mask) == 0ULL) ? 0u : n_cant;
                      matched = sj_srv_find_ent_match_tags_sse2(
                          ets->data, ets->count, must, n_must, cant, n_cant_eff, oneof, n_oneof);
                    }
                    if (matched) {
                      if (total < max_items) {
                        out_items[total].dist2 = d2;
                        out_items[total].guid = eguid;
                      }
                      total++;
                    }
                  }
                }
              }
            }
            sl->cell = cell;
            sl->cell_begin = ebeg;
            sl->cell_end = eend;
            sl->epoch = g_srv_fe_cell_epoch;
            sl->pos_epoch = cur_pepoch;
            sl->count = cnt;
            continue;
          }
        }
      }
      {
        void *const *it;
        for (it = ebeg; it < eend; it++) {
          const uint8_t *ent = (const uint8_t *)(*it);
          float dx, dy, dz, d2;
          const SjMsvcTagSet *ets;
          if (ent[0x20c] != 0u)
            continue;
          dx = qx - *(const float *)(ent + 0x200);
          dy = qy - *(const float *)(ent + 0x204);
          dz = qz - *(const float *)(ent + 0x208);
          d2 = dx * dx + dy * dy + dz * dz;
          if (!(d2 <= r2))
            continue;
          ets = (const SjMsvcTagSet *)(ent + 0x150);
          if (!sj_srv_find_ent_match_tags_sse2(ets->data, ets->count,
                                               must, n_must, cant, n_cant,
                                               oneof, n_oneof))
            continue;
          if (total < max_items) {
            out_items[total].dist2 = d2;
            out_items[total].guid = *(const uint32_t *)(ent + 0x08);
          }
          total++;
        }
      }
    }
  }
  return total;
}

static void sj_srv_spatial_query_impl(void *sh, const float *center2,
                                      float radius, void *ctx,
                                      srv_spatial_vis_fn visitor)
{
  const uint8_t *s = (const uint8_t *)sh;
  float cell_sz, cx0, cz0, f_x0, f_z0, f_x1, f_z1;
  int32_t min_cx, min_cz, max_cx, max_cz;
  int skip_circle_test;
  int use_sse2_vis;
  SjMsvcPtrVec *results = NULL;
  const uint32_t *must_d = NULL, *cant_d = NULL, *oneof_d = NULL;
  uint32_t must_n = 0u, cant_n = 0u, oneof_n = 0u;
  float px = 0.0f, py = 0.0f, pz = 0.0f, r2 = 0.0f;
  int32_t ix, iz;

  if (!s || !center2)
    return;
  cell_sz = *(const float *)(s + 0x38);
  cx0 = center2[0];
  cz0 = center2[1];
  /* 2A-09: Finite/NaN entry guard and representable int32 bounds check before cast. */
  if (!(cell_sz > 0.0f) || !(radius >= 0.0f) ||
      !isfinite(cell_sz) || !isfinite(radius) ||
      !(cx0 == cx0 && cz0 == cz0) || !isfinite(cx0) || !isfinite(cz0))
    return;
  f_x0 = floorf((cx0 - radius) / cell_sz);
  f_z0 = floorf((cz0 - radius) / cell_sz);
  f_x1 = floorf((cx0 + radius) / cell_sz);
  f_z1 = floorf((cz0 + radius) / cell_sz);
  if (!isfinite(f_x0) || !isfinite(f_z0) || !isfinite(f_x1) || !isfinite(f_z1) ||
      f_x0 < -2147483520.0f || f_x1 > 2147483520.0f ||
      f_z0 < -2147483520.0f || f_z1 > 2147483520.0f)
    return;
  min_cx = (int32_t)f_x0;
  min_cz = (int32_t)f_z0;
  max_cx = (int32_t)f_x1;
  max_cz = (int32_t)f_z1;
  if (min_cx > max_cx || min_cz > max_cz)
    return;
  skip_circle_test = (cell_sz > radius * 2.0f);
  use_sse2_vis = (g_srv_vec_insert_n != NULL && ctx != NULL);

  if (use_sse2_vis) {
    const uint8_t *c = (const uint8_t *)ctx;
    const SjMsvcTagSet *ts_must  = *(const SjMsvcTagSet *const *)(c + 0x08);
    const SjMsvcTagSet *ts_oneof = *(const SjMsvcTagSet *const *)(c + 0x10);
    const SjMsvcTagSet *ts_cant  = *(const SjMsvcTagSet *const *)(c + 0x18);
    const float *pos = *(const float *const *)(c + 0x28);
    results = *(SjMsvcPtrVec *const *)(c + 0x00);
    r2 = *(const float *)(c + 0x20);
    if (results && pos) {
      px = pos[0]; py = pos[1]; pz = pos[2];
      if (ts_must  && ts_must->count  > 0u) { must_d  = ts_must->data;  must_n  = ts_must->count; }
      if (ts_cant  && ts_cant->count  > 0u) { cant_d  = ts_cant->data;  cant_n  = ts_cant->count; }
      if (ts_oneof && ts_oneof->count > 0u) { oneof_d = ts_oneof->data; oneof_n = ts_oneof->count; }
    } else {
      use_sse2_vis = 0;
    }
  }

  for (ix = min_cx; ix <= max_cx; ix++) {
    for (iz = min_cz; iz <= max_cz; iz++) {
      const SjMsvcSpatialCell *cbegin;
      const SjMsvcSpatialCell *cend;
      const SjMsvcSpatialCell *cell;

      if (!skip_circle_test) {
        float x0 = (float)ix * cell_sz;
        float z0 = (float)iz * cell_sz;
        if (!g_srv_cell_circle_fn(sh, center2, radius, x0, z0, x0 + cell_sz, z0 + cell_sz))
          continue;
      }

      cbegin = *(const SjMsvcSpatialCell *const *)(s + 0x08);
      cend   = *(const SjMsvcSpatialCell *const *)(s + 0x10);
      cell = sj_srv_sh_cell_ht64_find(&g_srv_sh_cell_ht64, sh, cbegin, cend, ix, iz);
      if (!cell)
        continue;

      /* Zero-copy direct iteration over cell->ents + Opt 8 v4 inline SSE2 tag matcher
         (eliminates per-cell std::vector copy AND per-entity visitor/HasTag calls). */
      if (use_sse2_vis) {
        void **it  = cell->ents.begin;
        void **end = cell->ents.end;
        for (; it != end; it++) {
          void *ent_p = *it;
          const uint8_t *ent = (const uint8_t *)ent_p;
          float dx, dy, dz, d2;
          const SjMsvcTagSet *ets;
          if (ent[0x20c] != 0u)
            continue;
          dx = px - *(const float *)(ent + 0x200);
          dy = py - *(const float *)(ent + 0x204);
          dz = pz - *(const float *)(ent + 0x208);
          d2 = dx * dx + dy * dy + dz * dz;
          if (!(d2 <= r2))
            continue;
          ets = (const SjMsvcTagSet *)(ent + 0x150);
          if (!sj_srv_find_ent_match_tags_sse2(ets->data, ets->count,
                                               must_d, must_n,
                                               cant_d, cant_n,
                                               oneof_d, oneof_n))
            continue;
          if (results->end < results->cap) {
            *results->end++ = ent_p;
          } else {
            g_srv_vec_insert_n(results, results->end, 1u, &ent_p);
          }
        }
      } else {
        void **it  = cell->ents.begin;
        void **end = cell->ents.end;
        for (; it != end; it++) {
          if (!visitor(ctx, *it))
            return;
        }
      }
    }
  }
}

static void sj_srv_spatial_query_cached(void *sh, const float *center2,
                                        float radius, void *ctx)
{
  sj_srv_spatial_query_impl(sh, center2, radius, ctx, g_srv_spatial_vis_cached);
}

static void sj_srv_spatial_query_raw(void *sh, const float *center2,
                                     float radius, void *ctx)
{
  sj_srv_spatial_query_impl(sh, center2, radius, ctx, g_srv_spatial_vis_raw);
}

/* Opt 8: SimProxy::FindEntities fast path (eliminates Klei's dead 2nd query
   0x1159c0 + uses starvejit_table_gather_ints for O(N) C-side table build). */
typedef struct SjHashedStr {
  uint32_t hash;
  uint32_t pad;
  void    *str_ptr;
} SjHashedStr;

typedef void    (*srv_tagset_ctor_fn)(SjMsvcTagSet *ts);
typedef void    (*srv_tagset_dtor_fn)(SjMsvcTagSet *ts);
typedef uint8_t (*srv_tagset_has_fn)(const SjMsvcTagSet *ts, const SjHashedStr *hs);
typedef void    (*srv_tagset_add_fn)(SjMsvcTagSet *ts, const SjHashedStr *hs);
typedef void    (*srv_parse_tags_fn)(lua_State *L, SjMsvcTagSet *ts);
typedef void    (*srv_vec_reserve_fn)(SjMsvcPtrVec *vec, size_t cap);
typedef void    (*srv_klei_free_fn)(void *ptr);
typedef void    (*srv_entmgr_find_fn)(void *em, const float *pos, float radius,
                                      const SjMsvcTagSet *must,
                                      const SjMsvcTagSet *cant,
                                      const SjMsvcTagSet *oneof,
                                      SjMsvcPtrVec *out_vec);

static srv_tagset_ctor_fn g_srv_tagset_ctor = NULL;
static srv_tagset_dtor_fn g_srv_tagset_dtor = NULL;
static srv_tagset_has_fn  g_srv_tagset_has  = NULL;
static srv_tagset_add_fn  g_srv_tagset_add  = NULL;
static srv_parse_tags_fn  g_srv_parse_tags  = NULL;
static srv_vec_reserve_fn g_srv_vec_reserve = NULL;
static srv_klei_free_fn   g_srv_klei_free   = NULL;
static srv_entmgr_find_fn g_srv_entmgr_find = NULL;

/* Keep only registry indices. Resolve against the calling thread's globals
   on every access, including after a mod replaces Ents or its metatable. */
static global_State *g_srv_lua_cache_g = NULL;
static int g_srv_ents_key_ref = LUA_NOREF;
static int g_srv_entity_lo_ref = LUA_NOREF; /* net_entity:set(inst) */
static int g_srv_entity_hi_ref = LUA_NOREF; /* Sim:CreateEntity */
static int g_srv_ent_mt_ref = LUA_NOREF;
static int g_srv_spawn_prefab_ok = 0;

/* Opt 8 v5 + Opt 26 + Opt 27 + A-08/A-09: Fast Lua tag-table extractor
   (zero Lua C-API). Visits array[0..asize-1], continues past nil holes
   (matching lua_next/ParseTagTable), and deduplicates tag hashes once per
   query so duplicate musttags never falsely reject entities with fewer tags.
   Returns >= 0 tag count if parsed directly (metatable-free pure-string array
   or nil), or -1 to fall back cleanly to stock ParseTagTable. */
static int sj_srv_fe_parse_tag_tv(const TValue *tv, uint32_t *out, int max_n)
{
  const GCtab *t;
  uint32_t asz, i;
  int cnt = 0;

  if (tvisnil(tv))
    return 0;
  if (!tvistab(tv))
    return -1;
  t = tabV(tv);
#if defined(STARVEJIT) && LJ_GC64
  if (tabref(t->metatable) != NULL || t->hmask > 0u || sj_tab_is_shaped(t) ||
      !tvisnil(&noderef(t->node)[0].val))
    return -1;
#else
  if (tabref(t->metatable) != NULL || t->hmask > 0u ||
      !tvisnil(&noderef(t->node)[0].val))
    return -1;
#endif
  asz = t->asize;
  for (i = 0u; i < asz; i++) {
    cTValue *v = arrayslot(t, i);
    if (tvisnil(v))
      continue;
    if (!tvisstr(v))
      return -1;
    {
      const GCstr *s = strV(v);
      uint32_t h = sj_srv_gcstr_klei_hash(s);
      int j, dup = 0;
      for (j = 0; j < cnt; j++) {
        if (out[j] == h) {
          dup = 1;
          break;
        }
      }
      if (!dup) {
        if (cnt >= max_n)
          return -1;
        out[cnt++] = h;
      }
    }
  }
  return cnt;
}

static int sj_srv_sim_find_entities_impl(void *sim_proxy, lua_State *L, int arg_base)
{
  TValue *base = L->base;
  int nargs = (int)(L->top - base) - arg_base;
  void *sim = sim_proxy ? *(void **)sim_proxy : NULL;
  void *em  = sim ? *(void **)((uint8_t *)sim + 0x78) : NULL;

  /* Fast zero-alloc FindEntities v5 path: direct TValue coords + tag tables +
     column-wise SpatialHash scan (64-bit Bloom + 64-slot packed snapshot cache) +
     LSD radix sort + 8-ahead prefetched direct Ents gather! */
  if (em && nargs >= 4 && nargs <= 7 &&
      tvisnumber(&base[arg_base + 0]) &&
      tvisnumber(&base[arg_base + 1]) &&
      tvisnumber(&base[arg_base + 2]) &&
      tvisnumber(&base[arg_base + 3])) {
    uint32_t must_b[32], cant_b[33], oneof_b[32];
    int n_must = 0, n_cant = 0, n_oneof = 0;
    int parse_ok = 1;
    if (nargs >= 5) {
      n_must = sj_srv_fe_parse_tag_tv(&base[arg_base + 4], must_b, 32);
      if (n_must < 0) parse_ok = 0;
    }
    if (parse_ok && nargs >= 6) {
      n_cant = sj_srv_fe_parse_tag_tv(&base[arg_base + 5], cant_b, 32);
      if (n_cant < 0) parse_ok = 0;
    }
    if (parse_ok && nargs >= 7) {
      n_oneof = sj_srv_fe_parse_tag_tv(&base[arg_base + 6], oneof_b, 32);
      if (n_oneof < 0) parse_ok = 0;
    }
    if (parse_ok) {
      const uint8_t *sh = *(const uint8_t *const *)((const uint8_t *)em + 0x208);
      if (sh) {
        float qx = (float)numberVnum(&base[arg_base + 0]);
        float qy = (float)numberVnum(&base[arg_base + 1]);
        float qz = (float)numberVnum(&base[arg_base + 2]);
        float rad = (float)numberVnum(&base[arg_base + 3]);
        const SjMsvcSpatialCell *cbeg = *(const SjMsvcSpatialCell *const *)(sh + 0x08);
        const SjMsvcSpatialCell *cend = *(const SjMsvcSpatialCell *const *)(sh + 0x10);
        float cell_sz = *(const float *)(sh + 0x38);
        int has_cls = 0, k;
        for (k = 0; k < n_must; k++)  if (must_b[k]  == 0x321a0c13u) { has_cls = 1; break; }
        for (k = 0; !has_cls && k < n_oneof; k++) if (oneof_b[k] == 0x321a0c13u) { has_cls = 1; break; }
        if (!has_cls)
          cant_b[n_cant++] = 0x321a0c13u;

        {
          SjSrvFindEntItem stack_items[SJ_SRV_FE_CELL_SNAP_MAX_ENT];
          SjSrvFindEntItem *items = stack_items;
          size_t cap = sizeof(stack_items) / sizeof(stack_items[0]);
          size_t n = sj_srv_fe_scan_cells_raw(cbeg, cend, cell_sz, qx, qy, qz, rad,
                                              n_must  ? must_b  : NULL, (uint32_t)n_must,
                                              n_cant  ? cant_b  : NULL, (uint32_t)n_cant,
                                              n_oneof ? oneof_b : NULL, (uint32_t)n_oneof,
                                              items, cap);
          if (n > cap) {
            items = (SjSrvFindEntItem *)malloc(n * sizeof(SjSrvFindEntItem));
            if (items) {
              cap = n;
              n = sj_srv_fe_scan_cells_raw(cbeg, cend, cell_sz, qx, qy, qz, rad,
                                           n_must  ? must_b  : NULL, (uint32_t)n_must,
                                           n_cant  ? cant_b  : NULL, (uint32_t)n_cant,
                                           n_oneof ? oneof_b : NULL, (uint32_t)n_oneof,
                                           items, cap);
              if (n > cap) {
                free(items);
                goto engine_scan;
              }
            } else {
              goto engine_scan;
            }
          }

          if (n > 1u)
            sj_srv_find_ent_radix_sort(items, n);

          {
            global_State *g = G(L);
            const GCtab *et;
            int built = 0;
            if (n == 0u) {
              lua_createtable(L, 0, 0);
              built = 1;
            } else if (g_srv_lua_cache_g == g && n <= 65536u &&
                       (et = sj_current_plain_ents(L, g_srv_ents_key_ref)) != NULL) {
              sj_guid_new_result(L, et, (int)n);
              {
                GCtab *out_t = tabV(L->top - 1);
                if (out_t && out_t->asize > (uint32_t)n && !isblack(obj2gco(out_t))) {
                  TValue *arr = tvref(out_t->array);
                  size_t i;
                  for (i = 0u; i < n; i++) {
                    uint32_t guid = items[i].guid;
                    cTValue *value = sj_lj_tab_getu32_fast(et, guid);
                    if (value)
                      arr[i + 1u].u64 = value->u64;
                    else
                      setnilV(&arr[i + 1u]);
                  }
                  built = 1;
                } else {
                  lua_pop(L, 1);
                }
              }
            }
            if (!built) {
              int ents_idx;
              size_t i;
              lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
              ents_idx = lua_gettop(L);
              lua_createtable(L, (int)n, 0);
              for (i = 0u; i < n; i++) {
                uint32_t guid = items[i].guid;
                if (guid <= (uint32_t)INT32_MAX) {
                  lua_rawgeti(L, ents_idx, (int)guid);
                } else {
                  lua_pushnumber(L, (lua_Number)guid);
                  lua_rawget(L, ents_idx);
                }
                lua_rawseti(L, -2, (int)(i + 1u));
              }
              lua_remove(L, ents_idx);
            }
          }
          if (items != stack_items)
            free(items);
          if (arg_base != 0) {
            /* Zero-stack-shift return for Luna<SimProxy>::thunk! */
            TValue *res_tv = L->top - 1;
            L->base[0].u64 = res_tv->u64;
            L->top = L->base + 1;
          }
          return 1;
        }
      }
    }
  }

engine_scan:
  /* If invoked from Luna thunk with non-fast args, fall back cleanly to stock shift path. */
  if (arg_base != 0)
    return -1;

  {
    SjMsvcTagSet must_ts, cant_ts, oneof_ts;
    SjMsvcPtrVec results;
    float pos[3];
    float radius;
    SjHashedStr inlimbo_hs;

    g_srv_tagset_ctor(&must_ts);
    g_srv_tagset_ctor(&cant_ts);
    g_srv_tagset_ctor(&oneof_ts);

    pos[2] = (float)luaL_checknumber(L, 3);
    pos[1] = (float)luaL_checknumber(L, 2);
    pos[0] = (float)luaL_checknumber(L, 1);
    radius = (float)luaL_checknumber(L, 4);

    if (nargs >= 5) {
      lua_pushvalue(L, 5);
      g_srv_parse_tags(L, &must_ts);
    }
    if (nargs >= 6) {
      lua_pushvalue(L, 6);
      g_srv_parse_tags(L, &cant_ts);
    }
    if (nargs >= 7) {
      lua_pushvalue(L, 7);
      g_srv_parse_tags(L, &oneof_ts);
    }

    inlimbo_hs.hash = 0x321a0c13U;
    inlimbo_hs.pad = 0;
    inlimbo_hs.str_ptr = NULL;
    if (!g_srv_tagset_has(&must_ts, &inlimbo_hs) &&
        !g_srv_tagset_has(&oneof_ts, &inlimbo_hs)) {
      g_srv_tagset_add(&cant_ts, &inlimbo_hs);
    }

    memset(&results, 0, sizeof(results));
    g_srv_vec_reserve(&results, 20);

    g_srv_entmgr_find(em, pos, radius,
                      must_ts.count  > 0 ? &must_ts  : NULL,
                      cant_ts.count  > 0 ? &cant_ts  : NULL,
                      oneof_ts.count > 0 ? &oneof_ts : NULL,
                      &results);

    {
      size_t n = (results.end > results.begin) ? (size_t)(results.end - results.begin) : 0;
      int ents_idx;
      const GCtab *et;
      global_State *g = G(L);

      if (n == 0u) {
        lua_createtable(L, 0, 0);
        goto cleanup_fallback;
      }

      if (g_srv_lua_cache_g == g && n <= 65536u &&
          (et = sj_current_plain_ents(L, g_srv_ents_key_ref)) != NULL) {
        sj_guid_new_result(L, et, (int)n);
        {
          GCtab *out_t = tabV(L->top - 1);
          if (out_t && out_t->asize > (uint32_t)n && !isblack(obj2gco(out_t))) {
            TValue *arr = tvref(out_t->array);
            size_t i;
            for (i = 0u; i < n; i++) {
              const uint8_t *ent = (const uint8_t *)results.begin[i];
              uint32_t guid = *(const uint32_t *)(ent + 0x08);
              if (i + 8u < n)
                __builtin_prefetch(results.begin[i + 8u], 0, 1);
              cTValue *value = sj_lj_tab_getu32_fast(et, guid);
              if (value)
                arr[i + 1u].u64 = value->u64;
              else
                setnilV(&arr[i + 1u]);
            }
            goto cleanup_fallback;
          }
          lua_pop(L, 1);
        }
      }

      lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
      ents_idx = lua_gettop(L);

#ifdef STARVEJIT_HAS_TABLE_HELPERS
      if (n > 0 && n <= 65536) {
        uint32_t stack_guids[256];
        uint32_t *guids = (n <= 256) ? stack_guids
                                     : (uint32_t *)malloc(n * sizeof(uint32_t));
        if (guids) {
          size_t i;
          for (i = 0; i < n; i++) {
            const uint8_t *ent = (const uint8_t *)results.begin[i];
            guids[i] = *(const uint32_t *)(ent + 0x08);
          }
          starvejit_table_gather_ints(L, ents_idx, guids, (int)n);
          if (guids != stack_guids)
            free(guids);
          lua_remove(L, ents_idx);
          goto cleanup_fallback;
        }
      }
#endif
      {
        size_t i;
        lua_createtable(L, (int)n, 0);
        for (i = 0; i < n; i++) {
          const uint8_t *ent = (const uint8_t *)results.begin[i];
          uint32_t guid = *(const uint32_t *)(ent + 0x08);
          if (guid <= (uint32_t)INT32_MAX) {
            lua_rawgeti(L, ents_idx, (int)guid);
          } else {
            lua_pushnumber(L, (lua_Number)guid);
            lua_rawget(L, ents_idx);
          }
          lua_rawseti(L, -2, (int)(i + 1));
        }
        lua_remove(L, ents_idx);
      }
    }

cleanup_fallback:
    if (results.begin)
      g_srv_klei_free(results.begin);
    g_srv_tagset_dtor(&oneof_ts);
    g_srv_tagset_dtor(&cant_ts);
    g_srv_tagset_dtor(&must_ts);
    return 1;
  }
}

static int sj_srv_sim_find_entities_fast(void *sim_proxy, lua_State *L)
{
  return sj_srv_sim_find_entities_impl(sim_proxy, L, 0);
}

#ifdef STARVEJIT_HAS_DIRECT_TAB_RET
/* Item #9b: Direct-Bridge SJ_DRET_TAB leaf for Win64 Sim:FindEntities. */
static void *sj_srv_dir_sim_find_entities(void *sim_proxy, lua_State *L,
                                          double x, double y, double z, double rad_d,
                                          void *must_tab, void *cant_tab, void *oneof_tab)
{
  void *sim, *em;
  const uint8_t *sh;
  const GCtab *et;
  float qx, qy, qz, rad, cell_sz;
  uint32_t must_b[32], cant_b[33], oneof_b[32];
  int n_must = 0, n_cant = 0, n_oneof = 0;
  int has_cls = 0, k;
  SjSrvFindEntItem stack_items[SJ_SRV_FE_CELL_SNAP_MAX_ENT];
  SjSrvFindEntItem *items = stack_items;
  size_t cap = sizeof(stack_items) / sizeof(stack_items[0]);
  size_t n;
  GCtab *out_t;

  if (!sim_proxy || !L)
    return NULL;
  sim = *(void **)sim_proxy;
  em  = sim ? *(void **)((uint8_t *)sim + 0x78) : NULL;
  sh  = em  ? *(const uint8_t *const *)((const uint8_t *)em + 0x208) : NULL;
  if (!sh)
    return NULL;

  qx  = (float)x;
  qy  = (float)y;
  qz  = (float)z;
  rad = (float)rad_d;
  cell_sz = *(const float *)(sh + 0x38);
  if (!(cell_sz > 0.0f) || !(rad >= 0.0f) ||
      !(fabsf(qx) < 1e20f && fabsf(qy) < 1e20f && fabsf(qz) < 1e20f && rad < 1e20f))
    return NULL;

  if (must_tab) {
    TValue tv;
    settabV(L, &tv, (GCtab *)must_tab);
    n_must = sj_srv_fe_parse_tag_tv(&tv, must_b, 32);
    if (n_must < 0)
      return NULL;
  }
  if (cant_tab) {
    TValue tv;
    settabV(L, &tv, (GCtab *)cant_tab);
    n_cant = sj_srv_fe_parse_tag_tv(&tv, cant_b, 32);
    if (n_cant < 0)
      return NULL;
  }
  if (oneof_tab) {
    TValue tv;
    settabV(L, &tv, (GCtab *)oneof_tab);
    n_oneof = sj_srv_fe_parse_tag_tv(&tv, oneof_b, 32);
    if (n_oneof < 0)
      return NULL;
  }

  if (g_srv_lua_cache_g != G(L))
    return NULL;
  et = sj_current_plain_ents(L, g_srv_ents_key_ref);
  if (!et)
    return NULL;

  for (k = 0; k < n_must; k++)
    if (must_b[k] == 0x321a0c13u) { has_cls = 1; break; }
  for (k = 0; !has_cls && k < n_oneof; k++)
    if (oneof_b[k] == 0x321a0c13u) { has_cls = 1; break; }
  if (!has_cls)
    cant_b[n_cant++] = 0x321a0c13u;

  {
    const SjMsvcSpatialCell *cbeg = *(const SjMsvcSpatialCell *const *)(sh + 0x08);
    const SjMsvcSpatialCell *cend = *(const SjMsvcSpatialCell *const *)(sh + 0x10);
    n = sj_srv_fe_scan_cells_raw(cbeg, cend, cell_sz, qx, qy, qz, rad,
                                 n_must  ? must_b  : NULL, (uint32_t)n_must,
                                 n_cant  ? cant_b  : NULL, (uint32_t)n_cant,
                                 n_oneof ? oneof_b : NULL, (uint32_t)n_oneof,
                                 items, cap);
    if (n > cap) {
      items = (SjSrvFindEntItem *)malloc(n * sizeof(SjSrvFindEntItem));
      if (!items)
        return NULL;
      cap = n;
      n = sj_srv_fe_scan_cells_raw(cbeg, cend, cell_sz, qx, qy, qz, rad,
                                   n_must  ? must_b  : NULL, (uint32_t)n_must,
                                   n_cant  ? cant_b  : NULL, (uint32_t)n_cant,
                                   n_oneof ? oneof_b : NULL, (uint32_t)n_oneof,
                                   items, cap);
      if (n > cap) {
        free(items);
        return NULL;
      }
    }
  }

  if (n == 0u) {
    if (items != stack_items) free(items);
    return starvejit_tab_new_array_nothrow(L, 0u);
  }

  if (n > 65536u) {
    if (items != stack_items) free(items);
    return NULL;
  }

  if (n > 1u)
    sj_srv_find_ent_radix_sort(items, n);

  out_t = (GCtab *)starvejit_tab_new_array_nothrow(L, (uint32_t)n);
  if (!out_t || out_t->asize <= (uint32_t)n) {
    if (items != stack_items) free(items);
    return NULL;
  }

  {
    TValue *arr = tvref(out_t->array);
    size_t i;
    for (i = 0u; i < n; i++) {
      cTValue *value = sj_lj_tab_getu32_fast(et, items[i].guid);
      if (value)
        arr[i + 1u].u64 = value->u64;
      else
        setnilV(&arr[i + 1u]);
    }
  }

  if (items != stack_items)
    free(items);
  return (void *)out_t;
}

static int g_srv_direct_findent_ok = 0;
static int g_srv_direct_findent_reg_ok = 0;
static void *sj_srv_dir_sim_find_entities_reg(void *sim_proxy, lua_State *L,
                                              double x, double y, double z,
                                              double rad_d, double reg_d);
#endif

/* Build 765779 has several QueryCircle template instantiations with the
 * same prologue. Only the FindEntities visitors use our tag/position context.
 * The client screen-picking version at 0x122040 calls a different visitor. */
static int sj_srv_query_visitor_matches(uintptr_t query, uintptr_t visitor)
{
  const uintptr_t call = query + 0x239;
  const uint8_t *p = (const uint8_t *)(g_srv_base + call);
  int32_t offset;
  memcpy(&offset, p + 1, sizeof(offset));
  if (p[0] == 0xe8 && call + 5 + offset == visitor) return 1;
  if (g_srv_log) g_srv_log("SrvOpt skip spatial query 0x%llx: unexpected visitor",
                           (unsigned long long)query);
  return 0;
}

static int sj_srv_install_opt7_8_spatial(int *out_sh, int *out_fe)
{
  static const uint8_t sig_sh[16] = {
    0x48, 0x8b, 0xc4, 0x48, 0x89, 0x50, 0x10, 0x53,
    0x55, 0x56, 0x57, 0x41, 0x55, 0x41, 0x56, 0x41
  };
  static const uint8_t sig_cc[8]    = {0x48, 0x83, 0xec, 0x38, 0xf3, 0x0f, 0x10, 0x22};
  static const uint8_t sig_vis[8]   = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74};
  static const uint8_t sig_fe[16]   = {
    0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x48,
    0x89, 0x68, 0x10, 0x48, 0x89, 0x70, 0x18, 0x48
  };
  static const uint8_t sig_tctor[8] = {0x33, 0xc0, 0x48, 0x89, 0x49, 0x30, 0x89, 0x41};
  static const uint8_t sig_tdtor[5] = {0x48, 0x8b, 0x49, 0x38, 0xe9};
  static const uint8_t sig_thas[8]  = {0x8b, 0x41, 0x40, 0x85, 0xc0, 0x74, 0x5a, 0x4c};
  static const uint8_t sig_tadd_srv[8] = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c};
  static const uint8_t sig_tadd_cli[8] = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c};
  const uint8_t *sig_tadd = g_srv_rvas->is_client ? sig_tadd_cli : sig_tadd_srv;
  static const uint8_t sig_parse[8] = {0x48, 0x89, 0x5c, 0x24, 0x18, 0x56, 0x48, 0x83};
  static const uint8_t sig_emfe[8]  = {0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x48};
  static const uint8_t sig_resv[8]  = {0x41, 0x54, 0x48, 0x83, 0xec, 0x40, 0x48, 0xc7};
  static const uint8_t sig_vinsn[8] = {0x48, 0x89, 0x54, 0x24, 0x10, 0x56, 0x57, 0x41};
  static const uint8_t sig_free[6]  = {0x48, 0x8b, 0xd1, 0x33, 0xc9, 0xe9};
  int sh_ok = 0, fe_ok = 0;
  int tdtor_ok = 0;

  /* Opt 7: SpatialHash::QueryCircle (both cached & raw visitors) */
  if (sj_srv_query_visitor_matches(g_srv_rvas->spatial.query_cached, g_srv_rvas->spatial.vis_cached) &&
      sj_srv_query_visitor_matches(g_srv_rvas->spatial.query_raw, g_srv_rvas->spatial.vis_raw) &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.cell_circle, sig_cc, sizeof(sig_cc), "Spatial::CellCircle") &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.vis_cached, sig_vis, sizeof(sig_vis), "Spatial::VisCached") &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.vis_raw, sig_vis, sizeof(sig_vis), "Spatial::VisRaw")) {
    uintptr_t o1 = 0, o2 = 0;
    g_srv_cell_circle_fn     = (srv_cell_circle_fn)(g_srv_base + g_srv_rvas->spatial.cell_circle);
    g_srv_spatial_vis_cached = (srv_spatial_vis_fn)(g_srv_base + g_srv_rvas->spatial.vis_cached);
    g_srv_spatial_vis_raw    = (srv_spatial_vis_fn)(g_srv_base + g_srv_rvas->spatial.vis_raw);
    if (sj_srv_verify_bytes(g_srv_rvas->spatial.vec_insert_n, sig_vinsn, sizeof(sig_vinsn), "Spatial::VecInsertN"))
      g_srv_vec_insert_n = (srv_vec_insert_n_fn)(g_srv_base + g_srv_rvas->spatial.vec_insert_n);
    int q1 = sj_srv_install_detour(g_srv_rvas->spatial.query_cached, sig_sh, sizeof(sig_sh), 11,
                                   (uintptr_t)sj_srv_spatial_query_cached, &o1,
                                   "SpatialHash::QueryCached");
    int q2 = sj_srv_install_detour(g_srv_rvas->spatial.query_raw, sig_sh, sizeof(sig_sh), 11,
                                   (uintptr_t)sj_srv_spatial_query_raw, &o2,
                                   "SpatialHash::QueryRaw");
    sh_ok = (q1 && q2);
  }

  /* Opt 8: SimProxy::FindEntities fast path */
  if (sj_srv_verify_bytes(g_srv_rvas->spatial.tagset_dtor, sig_tdtor, sizeof(sig_tdtor), "cTagSet::dtor")) {
    int32_t jmp_rel = 0;
    uintptr_t jmp_tgt;
    memcpy(&jmp_rel, (const uint8_t *)(g_srv_base + g_srv_rvas->spatial.tagset_dtor) + 5, 4);
    jmp_tgt = (uintptr_t)((intptr_t)(g_srv_rvas->spatial.tagset_dtor + 9) + (intptr_t)jmp_rel);
    if (jmp_tgt == g_srv_rvas->spatial.klei_free) {
      tdtor_ok = 1;
    } else if (g_srv_log) {
      g_srv_log("SrvOpt skip cTagSet::dtor: jmp target mismatch (got 0x%llx exp 0x%llx)",
                (unsigned long long)jmp_tgt, (unsigned long long)g_srv_rvas->spatial.klei_free);
    }
  }
  if (sj_srv_verify_bytes(g_srv_rvas->spatial.tagset_ctor, sig_tctor, sizeof(sig_tctor), "cTagSet::ctor") &&
      tdtor_ok &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.tagset_has_tag, sig_thas, sizeof(sig_thas), "cTagSet::HasTag") &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.tagset_add_tag, sig_tadd, 8, "cTagSet::AddTag") &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.parse_tag_table, sig_parse, sizeof(sig_parse), "ParseTagTable") &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.em_find_entities, sig_emfe, sizeof(sig_emfe), "EntMgr::FindEnts") &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.vec_reserve, sig_resv, sizeof(sig_resv), "VecReserve") &&
      sj_srv_verify_bytes(g_srv_rvas->spatial.klei_free, sig_free, sizeof(sig_free), "KleiFree")) {
    uintptr_t o_fe = 0;
    g_srv_tagset_ctor = (srv_tagset_ctor_fn)(g_srv_base + g_srv_rvas->spatial.tagset_ctor);
    g_srv_tagset_dtor = (srv_tagset_dtor_fn)(g_srv_base + g_srv_rvas->spatial.tagset_dtor);
    g_srv_tagset_has  = (srv_tagset_has_fn)(g_srv_base + g_srv_rvas->spatial.tagset_has_tag);
    g_srv_tagset_add  = (srv_tagset_add_fn)(g_srv_base + g_srv_rvas->spatial.tagset_add_tag);
    g_srv_parse_tags  = (srv_parse_tags_fn)(g_srv_base + g_srv_rvas->spatial.parse_tag_table);
    g_srv_entmgr_find = (srv_entmgr_find_fn)(g_srv_base + g_srv_rvas->spatial.em_find_entities);
    g_srv_vec_reserve = (srv_vec_reserve_fn)(g_srv_base + g_srv_rvas->spatial.vec_reserve);
    g_srv_klei_free   = (srv_klei_free_fn)(g_srv_base + g_srv_rvas->spatial.klei_free);
    fe_ok = sj_srv_install_detour(g_srv_rvas->spatial.sim_find_entities, sig_fe, sizeof(sig_fe), 11,
                                  (uintptr_t)sj_srv_sim_find_entities_fast, &o_fe,
                                  "SimProxy::FindEntities");
  }

  *out_sh = sh_ok;
  *out_fe = fe_ok;
  return (sh_ok || fe_ok);
}

/* =========================================================================
** Opt 9 v3: Zero-Lua-API Luna<T>::thunk Cached-MT-Node* Dispatch (33 Server
**           Proxy & net_* Classes, Coroutine/ABA-Safe + Zero-Stack-Shift
**           Entity & net_entity Inline Fast Paths)
** ========================================================================= */

#define SJ_SRV_LUNA_NCLASSES 33

static inline uint8_t *sj_srv_ent_resolve(void *proxy);
static inline void     sj_srv_nv_mark_dirty(void *nv);

SJ_SRV_API int sj_srv_luna_cached_mt_valid(const void *reg_tab,
                                           const void *cached_reg_tab,
                                           uint32_t reg_hmask,
                                           uint32_t cached_reg_hmask,
                                           const void *cached_node,
                                           const void *node_key_str,
                                           const void *cn_str,
                                           int node_val_istab,
                                           const void *node_val_tab,
                                           const void *mt)
{
  if (!reg_tab || reg_tab != cached_reg_tab)
    return 0;
  if (reg_hmask != cached_reg_hmask)
    return 0;
  if (!cached_node || !cn_str || node_key_str != cn_str)
    return 0;
  if (!node_val_istab || !mt || node_val_tab != mt)
    return 0;
  return 1;
}

typedef struct SjSrvLunaSlot {
  const char    *class_name;
  uintptr_t      thunk_rva;
  uintptr_t      tag_rva;
  lua_CFunction  orig_thunk;
  global_State  *cached_g;
  const GCtab   *cached_reg_tab;
  const Node    *cached_reg_node;
  uint32_t       cached_reg_hmask;
  uint32_t       cached_node_idx;
  const GCstr   *cached_cn_str;
  const GCtab   *cached_mt;
} SjSrvLunaSlot;

static SjSrvLunaSlot g_srv_luna[SJ_SRV_LUNA_NCLASSES];

typedef struct SjSrvLunaFastRegs {
  uintptr_t ent_is_valid;
  uintptr_t ent_has_tag;
  uintptr_t ent_has_any_tag;
  uintptr_t ent_has_all_tags;
  uintptr_t ent_get_parent;
  uintptr_t ent_get_platform;
  uintptr_t ent_retire;
  uintptr_t phys_set_cmask;
  uintptr_t anim_set_addcol;
  uintptr_t anim_set_multcol;
  uintptr_t anim_ovr_multcol;
  uintptr_t sim_create_ent;
  uintptr_t sim_spawn_prefab;
  uintptr_t sim_find_ents;
  uintptr_t nv_ent_value;
  uintptr_t nv_ent_set;
  uintptr_t nv_ent_set_local;
} SjSrvLunaFastRegs;

static SjSrvLunaFastRegs g_srv_luna_fast;

static void sj_srv_init_luna_tables(void)
{
  size_t i;
  const SjWin64EngineRvas *R = g_srv_rvas;
  memset(g_srv_luna, 0, sizeof(g_srv_luna));
  memset(&g_srv_luna_fast, 0, sizeof(g_srv_luna_fast));
  if (!R || !g_srv_base)
    return;
  for (i = 0; i < SJ_SRV_LUNA_NCLASSES; i++) {
    g_srv_luna[i].class_name = R->luna[i].class_name;
    g_srv_luna[i].thunk_rva  = R->luna[i].thunk_rva;
    g_srv_luna[i].tag_rva    = R->luna[i].tag_rva;
  }
  g_srv_luna_fast.ent_is_valid     = sj_win64_find_luna_reg_rva(g_srv_base, R->luna[SJ_WIN64_LUNA_ENTITY].reg_table_rva, "IsValid");
  g_srv_luna_fast.ent_has_tag      = sj_win64_find_luna_reg_rva(g_srv_base, R->luna[SJ_WIN64_LUNA_ENTITY].reg_table_rva, "HasTag");
  g_srv_luna_fast.ent_has_any_tag  = sj_win64_find_luna_reg_rva(g_srv_base, R->luna[SJ_WIN64_LUNA_ENTITY].reg_table_rva, "HasAnyTag");
  g_srv_luna_fast.ent_has_all_tags = sj_win64_find_luna_reg_rva(g_srv_base, R->luna[SJ_WIN64_LUNA_ENTITY].reg_table_rva, "HasAllTags");
  g_srv_luna_fast.ent_get_parent   = sj_win64_find_luna_reg_rva(g_srv_base, R->luna[SJ_WIN64_LUNA_ENTITY].reg_table_rva, "GetParent");
  g_srv_luna_fast.ent_get_platform = sj_win64_find_luna_reg_rva(g_srv_base, R->luna[SJ_WIN64_LUNA_ENTITY].reg_table_rva, "GetPlatform");
  g_srv_luna_fast.ent_retire       = sj_win64_find_luna_reg_rva(g_srv_base, R->luna[SJ_WIN64_LUNA_ENTITY].reg_table_rva, "Retire");
  g_srv_luna_fast.phys_set_cmask   = sj_win64_find_luna_reg_rva(g_srv_base, R->luna[SJ_WIN64_LUNA_PHYSICS].reg_table_rva, "SetCollisionMask");
  g_srv_luna_fast.anim_set_addcol  = sj_win64_find_luna_reg_rva(g_srv_base, R->luna[SJ_WIN64_LUNA_ANIMSTATE].reg_table_rva, "SetAddColour");
  g_srv_luna_fast.anim_set_multcol = sj_win64_find_luna_reg_rva(g_srv_base, R->luna[SJ_WIN64_LUNA_ANIMSTATE].reg_table_rva, "SetMultColour");
  g_srv_luna_fast.anim_ovr_multcol = sj_win64_find_luna_reg_rva(g_srv_base, R->luna[SJ_WIN64_LUNA_ANIMSTATE].reg_table_rva, "OverrideMultColour");
  g_srv_luna_fast.sim_create_ent   = sj_win64_find_luna_reg_rva(g_srv_base, R->luna[SJ_WIN64_LUNA_SIM].reg_table_rva, "CreateEntity");
  g_srv_luna_fast.sim_spawn_prefab = sj_win64_find_luna_reg_rva(g_srv_base, R->luna[SJ_WIN64_LUNA_SIM].reg_table_rva, "SpawnPrefab");
  g_srv_luna_fast.sim_find_ents    = sj_win64_find_luna_reg_rva(g_srv_base, R->luna[SJ_WIN64_LUNA_SIM].reg_table_rva, "FindEntities");
  g_srv_luna_fast.nv_ent_value     = sj_win64_find_luna_reg_rva(g_srv_base, R->luna[SJ_WIN64_LUNA_NV_ENTITY].reg_table_rva, "value");
  g_srv_luna_fast.nv_ent_set       = sj_win64_find_luna_reg_rva(g_srv_base, R->luna[SJ_WIN64_LUNA_NV_ENTITY].reg_table_rva, "set");
  g_srv_luna_fast.nv_ent_set_local = sj_win64_find_luna_reg_rva(g_srv_base, R->luna[SJ_WIN64_LUNA_NV_ENTITY].reg_table_rva, "set_local");
}

static void sj_srv_rm3_preser_on_reset(void);
static void sj_srv_pw_ro_reset(void);
static void sj_srv_pw_ro_reset_if_g(global_State *g);

static void sj_srv_purge_lua_caches(void)
{
  int i;
  for (i = 0; i < SJ_SRV_LUNA_NCLASSES; i++) {
    g_srv_luna[i].cached_g         = NULL;
    g_srv_luna[i].cached_reg_tab   = NULL;
    g_srv_luna[i].cached_reg_node  = NULL;
    g_srv_luna[i].cached_reg_hmask = 0u;
    g_srv_luna[i].cached_node_idx  = 0u;
    g_srv_luna[i].cached_cn_str    = NULL;
    g_srv_luna[i].cached_mt        = NULL;
  }
  g_srv_lua_cache_g   = NULL;
  g_srv_ents_key_ref = LUA_NOREF;
  g_srv_entity_lo_ref = LUA_NOREF;
  g_srv_entity_hi_ref = LUA_NOREF;
  g_srv_ent_mt_ref    = LUA_NOREF;
  sj_srv_pw_ro_reset();
  sj_srv_fe_cell_snap_invalidate();
  sj_srv_rm3_preser_on_reset();
}

/* Opt 9 v4 (R29B Opt 72C): SimProxy::SpawnPrefab nil-tail arg validator +
   zero-stack-shift Luna<SimProxy>::thunk fast path. */
SJ_SRV_API int sj_srv_sim_spawnprefab_args_ok(int nargs, int arg0_is_str,
                                              int tail_all_nil, int sim_state)
{
  if (sim_state == 2)
    return 0; /* Shutting down -> return nil (handled separately). */
  if (nargs < 1 || nargs > 5 || !arg0_is_str)
    return 0;
  if (nargs > 1 && !tail_all_nil)
    return 0;
  return 1;
}

static int sj_srv_sim_rethrow_lua_err(lua_State *L)
{
  return lua_error(L);
}

static int sj_srv_sim_spawn_prefab_luna(void *sim_proxy, lua_State *L)
{
  typedef void *(*em_get_guid_fn)(void *em, uint32_t guid);
  typedef void (*ent_on_spawn_fn)(void *ent);
  typedef void (*nm_ref_fn)(void *nm, void *netcomp);
  uint8_t *sim, *sim_state;
  TValue *base, *top;
  int nargs, k, tail_nil = 1, state_val;

  if (!g_srv_spawn_prefab_ok || !sim_proxy || !L)
    return -1;
  sim = *(uint8_t *const *)sim_proxy;
  if (!sim)
    return -1;
  sim_state = *(uint8_t *const *)(sim + 0xb8);
  if (!sim_state)
    return -1;
  state_val = *(const int32_t *)(sim_state + 0x20);
  base = L->base;
  top  = L->top;
  if (state_val == 2) {
    setnilV(base);
    L->top = base + 1;
    return 1;
  }
  if (L != *(lua_State *const *)(sim + 0xb0))
    return -1;
  nargs = (int)(top - base) - 1;
  if (nargs < 1 || nargs > 5 || !tvisstr(&base[1]))
    return -1;
  for (k = 2; k <= nargs; k++) {
    if (!tvisnil(&base[k])) {
      tail_nil = 0;
      break;
    }
  }
  if (!sj_srv_sim_spawnprefab_args_ok(nargs, 1, tail_nil, state_val))
    return -1;

  {
    int err_ref = *(const int32_t *)(sim + 0x1a4);
    int rc;
    uint32_t guid;
    uint8_t *em, *ent, *nm;
    /* Resolve the live Lua closure on every spawn. A registry reference
       cannot detect a mod replacing this global after warmup. */
    L->top = base + 2;
    lua_rawgeti(L, LUA_REGISTRYINDEX, err_ref);
    lua_getfield(L, LUA_GLOBALSINDEX, "SpawnPrefabFromSim");
    lua_pushvalue(L, 2);
    rc = lua_pcall(L, 1, 1, 3);
    if (__builtin_expect(rc == 0, 1)) {
      TValue *res = L->top - 1;
      if (tvisnum(res))
        guid = (uint32_t)(int64_t)numV(res);
      else if (tvisint(res))
        guid = (uint32_t)intV(res);
      else
        guid = (uint32_t)luaL_checkinteger(L, -1);
      L->top = L->base + 2;
    } else {
      lua_remove(L, 3);
      lua_pushcfunction(L, sj_srv_sim_rethrow_lua_err);
      lua_insert(L, -2);
      (void)lua_pcall(L, 1, 0, 0);
      L->top = L->base;
      setnilV(L->base);
      L->top = L->base + 1;
      return 1;
    }

    em = *(uint8_t **)(sim + 0x78);
    ent = em ? (uint8_t *)((em_get_guid_fn)(g_srv_base + g_srv_rvas->core.entmgr_get_by_guid))(em, guid)
             : NULL;
    if (ent) {
      ((ent_on_spawn_fn)(g_srv_base + g_srv_rvas->direct.fn_ent_on_spawned))(ent);
      nm = *(uint8_t **)(g_srv_base + g_srv_rvas->g_netmgr);
      if (nm && nm[0x309] != 0u) {
        uint8_t *nc = *(uint8_t **)(ent + 0x1d0);
        if (nc && *(void *const *)(nc + 0x68) == NULL)
          ((nm_ref_fn)(g_srv_base + g_srv_rvas->direct.fn_nm_reference))(nm, nc);
      }
      base = L->base;
      setnumV(base, (double)(*(const uint32_t *)(ent + 0x08)));
      L->top = base + 1;
      return 1;
    }
    base = L->base;
    setnilV(base);
    L->top = base + 1;
    return 1;
  }
}

void sj_dst_opt_win64_server_on_lua_close(lua_State *L)
{
  if (g_srv_rvas && g_srv_rvas->is_client && g_srv_base && !sj_srv_is_pure_client())
    g_srv_opt2_host_dirty = 1;
  if (!L || G(L) == g_srv_lua_cache_g) {
    sj_srv_purge_lua_caches();
    return;
  }
  {
    global_State *g = G(L);
    int i;
    for (i = 0; i < SJ_SRV_LUNA_NCLASSES; i++) {
      if (g_srv_luna[i].cached_g == g) {
        g_srv_luna[i].cached_g         = NULL;
        g_srv_luna[i].cached_reg_tab   = NULL;
        g_srv_luna[i].cached_reg_node  = NULL;
        g_srv_luna[i].cached_reg_hmask = 0u;
        g_srv_luna[i].cached_node_idx  = 0u;
        g_srv_luna[i].cached_cn_str    = NULL;
        g_srv_luna[i].cached_mt        = NULL;
      }
    }
    sj_srv_pw_ro_reset_if_g(g);
  }
  sj_srv_fe_cell_snap_invalidate();
  sj_srv_rm3_preser_on_reset();
}

static void sj_srv_warm_lua_caches(lua_State *L)
{
  global_State *g = G(L);
  if (g_srv_lua_cache_g != g) {
    sj_srv_purge_lua_caches();
    g_srv_lua_cache_g = g;
  }
  if (g_srv_ents_key_ref == LUA_NOREF) {
    lua_pushliteral(L, "Ents");
    g_srv_ents_key_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  if (g_srv_entity_lo_ref == LUA_NOREF) {
    lua_pushliteral(L, "entity");
    g_srv_entity_lo_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  if (g_srv_entity_hi_ref == LUA_NOREF) {
    lua_pushliteral(L, "Entity");
    g_srv_entity_hi_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  if (g_srv_ent_mt_ref == LUA_NOREF) {
    lua_pushliteral(L, "Entity");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (tvistab(L->top - 1))
      g_srv_ent_mt_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    else
      lua_pop(L, 1);
  }
}

static inline int sj_srv_luna_mt_matches(lua_State *L, SjSrvLunaSlot *slot,
                                         const GCtab *mt)
{
  global_State *g = G(L);
  const TValue *reg_tv;
  const GCtab *reg_tab;
  const Node *reg_node;

  if (!mt) return 0;
  reg_tv = registry(L);
  if (!tvistab(reg_tv)) return 0;
  reg_tab = tabV(reg_tv);
  reg_node = noderef(reg_tab->node);

  /* O(1) mutation/rehash-safe cached registry Node check (P0-2 UAF-safe):
     MUST validate reg_tab, reg_node base, hmask, and cached_node_idx BEFORE
     indexing reg_node[idx] or reading cn->key / cn->val! */
  if (__builtin_expect(slot->cached_g == g && slot->cached_reg_node != NULL, 1)) {
    uint32_t hmask = reg_tab->hmask;
    uint32_t idx = slot->cached_node_idx;
    if (__builtin_expect(slot->cached_reg_tab == reg_tab &&
                         slot->cached_reg_node == reg_node &&
                         slot->cached_reg_hmask == hmask &&
                         idx <= hmask, 1)) {
      const Node *cn = &reg_node[idx];
      uint64_t exp_key = ((uint64_t)LJ_TSTR << 47) | (uint64_t)(uintptr_t)slot->cached_cn_str;
      uint64_t exp_val = ((uint64_t)LJ_TTAB << 47) | (uint64_t)(uintptr_t)mt;
      if (__builtin_expect(slot->cached_mt == mt &&
                           slot->cached_cn_str != NULL &&
                           cn->key.u64 == exp_key &&
                           cn->val.u64 == exp_val, 1))
        return 1;
    }
  }

  /* Slow path: pin class_name GCstr once per global_State and probe registry. */
  if (slot->cached_g != g || !slot->cached_cn_str) {
    slot->cached_g         = g;
    slot->cached_reg_tab   = NULL;
    slot->cached_reg_node  = NULL;
    slot->cached_reg_hmask = 0u;
    slot->cached_node_idx  = 0u;
    slot->cached_cn_str    = NULL;
    slot->cached_mt        = NULL;
    lua_pushstring(L, slot->class_name);
    if (tvisstr(L->top - 1)) {
      slot->cached_cn_str = strV(L->top - 1);
      (void)luaL_ref(L, LUA_REGISTRYINDEX);
    } else {
      lua_pop(L, 1);
      return 0;
    }
    /* Re-read registry after luaL_ref in case registry rehashed. */
    reg_tv = registry(L);
    if (!tvistab(reg_tv)) return 0;
    reg_tab = tabV(reg_tv);
    reg_node = noderef(reg_tab->node);
  }
  {
    const Node *n = hashstr(reg_tab, slot->cached_cn_str);
    uint64_t ktv = ((uint64_t)LJ_TSTR << 47) | (uint64_t)(uintptr_t)slot->cached_cn_str;
    do {
      if (n->key.u64 == ktv) {
        if (tvistab(&n->val)) {
          const GCtab *found_mt = tabV(&n->val);
          uint32_t nidx = (uint32_t)(n - reg_node);
          if (n >= reg_node && nidx <= reg_tab->hmask) {
            slot->cached_reg_tab   = reg_tab;
            slot->cached_reg_node  = reg_node;
            slot->cached_reg_hmask = reg_tab->hmask;
            slot->cached_node_idx  = nidx;
            slot->cached_mt        = found_mt;
          } else {
            slot->cached_reg_node  = NULL;
          }
          return (found_mt == mt) ? 1 : 0;
        }
        return 0;
      }
    } while ((n = nextnode(n)));
  }
  return 0;
}

static inline uint8_t sj_srv_clamp_col_u8(float v)
{
  float t = v * 255.0f + 0.5f;
  if (!(255.0f > t)) t = 255.0f;
  if (!(t > 0.0f)) t = 0.0f;
  return (uint8_t)(int32_t)t;
}

SJ_SRV_API uint32_t sj_srv_pack_rgba_f4(float r, float g, float b, float a)
{
  return (uint32_t)sj_srv_clamp_col_u8(r) |
         ((uint32_t)sj_srv_clamp_col_u8(g) << 8) |
         ((uint32_t)sj_srv_clamp_col_u8(b) << 16) |
         ((uint32_t)sj_srv_clamp_col_u8(a) << 24);
}

static int g_srv_anim_col_verified = 0;

static inline uint8_t *sj_srv_comp_resolve(void *proxy);

static int sj_srv_luna_thunk_dispatch(lua_State *L, int idx)
{
  SjSrvLunaSlot *slot = &g_srv_luna[idx];
  global_State *g = G(L);
  TValue *base = L->base;
  TValue *top  = L->top;

  if (top > base && tvisudata(base)) {
    GCudata *ud = udataV(base);
    const GCtab *mt = tabref(ud->metatable);
    if (mt && ud->len >= 0x18u && sj_srv_luna_mt_matches(L, slot, mt)) {
      const uint8_t *payload = (const uint8_t *)uddata(ud);
      const void *tag = *(void *const *)(payload + 0x08);
      void *obj = *(void *const *)(payload + 0x00);
      if (tag == (const void *)(g_srv_base + slot->tag_rva) && obj != NULL) {
        GCfunc *fn = curr_func(L);
        if (!isluafunc(fn) && fn->c.nupvalues >= 1u &&
            tvislightud(&fn->c.upvalue[0])) {
          const SjLunaReg *reg = (const SjLunaReg *)lightudV(g, &fn->c.upvalue[0]);
          if (reg && reg->mfunc) {
            uintptr_t reg_rva = (uintptr_t)reg - g_srv_base;

            /* Opt 9 v3: Zero-stack-shift Entity (idx==0) inline fast paths. */
            if (idx == 0) {
              if (reg_rva == g_srv_luna_fast.ent_is_valid) {
                uint8_t *ent = sj_srv_ent_resolve(obj);
                /* Match Win64 cEntityProxy::IsValid: must also check mRetired (ent[0x20c] == 0). */
                setboolV(base, (ent != NULL && ent[0x20c] == 0u) ? 1 : 0);
                L->top = base + 1;
                return 1;
              } else if (reg_rva == g_srv_luna_fast.ent_has_tag &&
                         top == base + 2 && tvisstr(&base[1])) {
                uint8_t *ent = sj_srv_ent_resolve(obj);
                int has = 0;
                if (ent) {
                  const SjMsvcTagSet *ts = (const SjMsvcTagSet *)(ent + 0x150);
                  if (ts->count > 0u) {
                    const GCstr *s = strV(&base[1]);
                    has = sj_srv_tagset_has_tag(ts->data, ts->count,
                                                sj_srv_gcstr_klei_hash(s));
                  }
                }
                setboolV(base, has);
                L->top = base + 1;
                return 1;
              } else if (reg_rva == g_srv_luna_fast.ent_has_any_tag ||
                         reg_rva == g_srv_luna_fast.ent_has_all_tags) {
                int is_all = (reg_rva == g_srv_luna_fast.ent_has_all_tags);
                int nargs = (int)(top - base) - 1;
                if (nargs >= 1) {
                  uint8_t *ent = sj_srv_ent_resolve(obj);
                  if (!ent) {
                    setboolV(base, 0);
                    L->top = base + 1;
                    return 1;
                  }
                  {
                    const SjMsvcTagSet *ts = (const SjMsvcTagSet *)(ent + 0x150);
                    if (nargs == 1 && tvistab(&base[1])) {
                      const GCtab *t = tabV(&base[1]);
#if defined(STARVEJIT) && LJ_GC64
                      if (tabref(t->metatable) == NULL && t->hmask == 0u && !sj_tab_is_shaped(t)) {
#else
                      if (tabref(t->metatable) == NULL && t->hmask == 0u) {
#endif
                        uint32_t asz = t->asize, ti;
                        int ok_tbl = 1, res = is_all ? 1 : 0;
                        for (ti = 1u; ti < asz; ti++) {
                          cTValue *v = arrayslot(t, ti);
                          if (tvisnil(v)) break;
                          if (!tvisstr(v)) { ok_tbl = 0; break; }
                          {
                            const GCstr *s = strV(v);
                            int hit = (ts->count > 0u &&
                                       sj_srv_tagset_has_tag(ts->data, ts->count,
                                           sj_srv_gcstr_klei_hash(s)));
                            if (!is_all && hit) { res = 1; break; }
                            if (is_all && !hit) { res = 0; break; }
                          }
                        }
                        if (ok_tbl) {
                          setboolV(base, res);
                          L->top = base + 1;
                          return 1;
                        }
                      }
                    } else {
                      int k, ok_args = 1, res = is_all ? 1 : 0;
                      for (k = 1; k <= nargs; k++) {
                        if (!tvisstr(&base[k])) { ok_args = 0; break; }
                        {
                          const GCstr *s = strV(&base[k]);
                          int hit = (ts->count > 0u &&
                                     sj_srv_tagset_has_tag(ts->data, ts->count,
                                         sj_srv_gcstr_klei_hash(s)));
                          if (!is_all && hit) { res = 1; break; }
                          if (is_all && !hit) { res = 0; break; }
                        }
                      }
                      if (ok_args) {
                        setboolV(base, res);
                        L->top = base + 1;
                        return 1;
                      }
                    }
                  }
                }
              } else if ((reg_rva == g_srv_luna_fast.ent_get_parent ||
                          reg_rva == g_srv_luna_fast.ent_get_platform) && top == base + 1) {
                /* Opt 32 (Wave 12): Zero-stack-shift Entity:GetParent / GetPlatform via cached Ents. */
                uint8_t *ent = sj_srv_ent_resolve(obj);
                if (!ent) {
                  L->top = base;
                  return 0;
                }
                {
                  const uint8_t *target = *(const uint8_t *const *)(ent +
                      (reg_rva == g_srv_luna_fast.ent_get_parent ? 0xa0u : 0xc8u));
                  if (!target) {
                    setnilV(base);
                    L->top = base + 1;
                    return 1;
                  }
                  if (__builtin_expect(g_srv_lua_cache_g != g || g_srv_ents_key_ref == LUA_NOREF, 0))
                    sj_srv_warm_lua_caches(L);
                  const GCtab *ents = sj_current_plain_ents(L, g_srv_ents_key_ref);
                  if (ents) {
                    uint32_t tguid = *(const uint32_t *)(target + 0x08);
                    cTValue *tv = sj_lj_tab_getu32_fast(ents, tguid);
                    if (tv)
                      copyTV(L, base, tv);
                    else
                      setnilV(base);
                    L->top = base + 1;
                    return 1;
                  }
                }
              } else if (reg_rva == g_srv_luna_fast.ent_retire && top >= base + 1) {
                typedef void (*ent_retire_fn)(void *ent);
                uint8_t *ent = sj_srv_ent_resolve(obj);
                if (ent) {
                  /* STARVEJIT-2R: Klei increments sim->current_tick (+0x80) only AFTER
                     cEntityManager::PostUpdate returns, so OnEntitySleep/Wake during
                     PostUpdate can call Retire() on a same-tick-freed proxy whose
                     cached_tick == sim_gen. Always verify ent->mGUID (+0x08) ==
                     proxy->expected_guid (+0x10) before calling cEntity::Retire. */
                  if (*(const uint32_t *)(ent + 0x08) !=
                      *(const uint32_t *)((const uint8_t *)obj + 0x10)) {
                    *(void **)obj = NULL;
                  } else {
                    const uint8_t *sim = *(const uint8_t *const *)((const uint8_t *)obj + 0x08);
                    const uint8_t *st = sim ? *(const uint8_t *const *)(sim + 0xb8) : NULL;
                    if (st && *(const int32_t *)(st + 0x20) != 2)
                      ((ent_retire_fn)(g_srv_base + g_srv_rvas->direct.fn_ent_retire))(ent);
                  }
                }
                /* Pop after fn_ent_retire using live L->base (stack-reallocation safe,
                   keeps self userdata rooted across Lua re-entry). */
                L->top = L->base;
                return 0;
              }
            } else if (idx == 2 && reg_rva == g_srv_luna_fast.phys_set_cmask) {
              /* Opt 27 (Opt 74D-1): Zero-stack-shift Physics:SetCollisionMask in Luna thunk. */
              typedef void (*phys_setmask_c_fn)(void *comp, uint16_t mask);
              uint8_t *comp = sj_srv_comp_resolve(obj);
              if (comp) {
                uint32_t mask = 0u;
                const TValue *p;
                int all_num = 1;
                for (p = base + 1; p < top; p++) {
                  if (!tvisnumber(p)) {
                    all_num = 0;
                    break;
                  }
                  mask |= (uint32_t)(int64_t)numberVnum(p);
                }
                if (all_num) {
                  ((phys_setmask_c_fn)(g_srv_base + g_srv_rvas->bullet.phys_set_cmask_cpp))(comp, (uint16_t)mask);
                  L->top = base;
                  return 0;
                }
              }
            } else if (idx == 3 && g_srv_anim_col_verified) {
              /* Opt 32 (Wave 12): Zero-stack-shift AnimState colour fast-paths with RGBA dedup! */
              if ((reg_rva == g_srv_luna_fast.anim_set_addcol ||
                   reg_rva == g_srv_luna_fast.anim_set_multcol) &&
                  top == base + 5 &&
                  tvisnumber(&base[1]) && tvisnumber(&base[2]) &&
                  tvisnumber(&base[3]) && tvisnumber(&base[4])) {
                typedef void (*anim_setcol_fn)(void *comp, uint32_t rgba);
                uint8_t *comp = sj_srv_comp_resolve(obj);
                if (comp) {
                  uint32_t rgba = sj_srv_pack_rgba_f4(
                      (float)numberVnum(&base[1]), (float)numberVnum(&base[2]),
                      (float)numberVnum(&base[3]), (float)numberVnum(&base[4]));
                  if (reg_rva == g_srv_luna_fast.anim_set_addcol) {
                    if (*(const uint32_t *)(comp + 0xac) != rgba)
                      ((anim_setcol_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_set_addcol))(comp, rgba);
                  } else {
                    if (*(const uint32_t *)(comp + 0xb0) != rgba)
                      ((anim_setcol_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_set_multcol))(comp, rgba);
                  }
                }
                L->top = base;
                return 0;
              } else if (reg_rva == g_srv_luna_fast.anim_ovr_multcol) {
                typedef void (*anim_ovrcol_fn)(void *comp, const uint32_t *rgba_or_null);
                if (top == base + 1 || (top >= base + 2 && tvisnil(&base[1]))) {
                  uint8_t *comp = sj_srv_comp_resolve(obj);
                  if (comp && (comp[0xe0] & 0x02u) != 0u)
                    ((anim_ovrcol_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_ovr_multcol))(comp, NULL);
                  L->top = base;
                  return 0;
                } else if (top == base + 5 &&
                           tvisnumber(&base[1]) && tvisnumber(&base[2]) &&
                           tvisnumber(&base[3]) && tvisnumber(&base[4])) {
                  uint8_t *comp = sj_srv_comp_resolve(obj);
                  if (comp) {
                    uint32_t rgba = sj_srv_pack_rgba_f4(
                        (float)numberVnum(&base[1]), (float)numberVnum(&base[2]),
                        (float)numberVnum(&base[3]), (float)numberVnum(&base[4]));
                    if ((comp[0xe0] & 0x02u) == 0u || *(const uint32_t *)(comp + 0xc0) != rgba)
                      ((anim_ovrcol_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_ovr_multcol))(comp, &rgba);
                  }
                  L->top = base;
                  return 0;
                }
              }
            } else if (idx == 6) {
              if (reg_rva == g_srv_luna_fast.sim_create_ent) {
                /* Warm Ents/"Entity"/mt_ref caches once per lua_State for Sim:CreateEntity Direct-Bridge. */
                if (__builtin_expect(g_srv_lua_cache_g != g || g_srv_ents_key_ref == LUA_NOREF ||
                                     g_srv_ent_mt_ref == LUA_NOREF, 0))
                  sj_srv_warm_lua_caches(L);
              } else if (reg_rva == g_srv_luna_fast.sim_spawn_prefab) {
                int r_sp = sj_srv_sim_spawn_prefab_luna(obj, L);
                if (r_sp >= 0)
                  return r_sp;
              } else if (reg_rva == g_srv_luna_fast.sim_find_ents && g_srv_entmgr_find != NULL) {
                /* Opt 27 (Opt 74D-1): Zero-stack-shift SimProxy:FindEntities in Luna thunk. */
                int r_fe = sj_srv_sim_find_entities_impl(obj, L, 1);
                if (r_fe >= 0)
                  return r_fe;
              }
            } else if (idx == 27 &&
                       *(const uintptr_t *)obj == (g_srv_base + g_srv_rvas->luna[SJ_WIN64_LUNA_NV_ENTITY].vtbl_rva)) {
              /* Opt 9 v3: Zero-stack-shift net_entity (idx==27) value / set / set_local fast paths. */
              uint8_t *nv = (uint8_t *)obj;
              if (reg_rva == g_srv_luna_fast.nv_ent_value && top == base + 1) {
                uint64_t nid = *(const uint64_t *)(nv + 0x40);
                if (nid == UINT64_MAX) {
                  setnilV(base);
                  L->top = base + 1;
                  return 1;
                }
                if (__builtin_expect(g_srv_lua_cache_g != g || g_srv_ents_key_ref == LUA_NOREF, 0))
                  sj_srv_warm_lua_caches(L);
                const GCtab *ents = sj_current_plain_ents(L, g_srv_ents_key_ref);
                if (ents) {
                  typedef void *(*nm_get_ent_fn)(void *nm, uint64_t netid);
                  void *nm = *(void *const *)(g_srv_base + g_srv_rvas->g_netmgr);
                  uint8_t *ent = nm
                      ? (uint8_t *)((nm_get_ent_fn)(g_srv_base + g_srv_rvas->nv.nm_get_ent_by_netid))(nm, nid)
                      : NULL;
                  if (!ent) {
                    setnilV(base);
                  } else {
                    uint32_t guid = *(const uint32_t *)(ent + 0x08);
                    cTValue *tv = sj_lj_tab_getu32_fast(ents, guid);
                    if (tv && !tvisnil(tv))
                      base[0].u64 = tv->u64;
                    else
                      setnilV(base);
                  }
                  L->top = base + 1;
                  return 1;
                }
              } else if (reg_rva == g_srv_luna_fast.nv_ent_set ||
                         reg_rva == g_srv_luna_fast.nv_ent_set_local) {
                uint64_t nid = UINT64_MAX;
                int resolved = 0;
                if (top == base + 1 || tvisnil(&base[1])) {
                  nid = UINT64_MAX;
                  resolved = 1;
                } else if (tvistab(&base[1])) {
                  if (__builtin_expect(g_srv_lua_cache_g != g || g_srv_entity_lo_ref == LUA_NOREF, 0))
                    sj_srv_warm_lua_caches(L);
                  GCstr *key = sj_binding_key(L, g_srv_entity_lo_ref, "entity");
                  if (key) {
                    cTValue *etv = sj_srv_lj_tab_getstr_fast(tabV(&base[1]), key);
                    if (etv && tvisudata(etv)) {
                      GCudata *eud = udataV(etv);
                      if (eud->len >= 0x18u) {
                        const uint8_t *eraw = (const uint8_t *)uddata(eud);
                        if (*(const void *const *)(eraw + 0x08) ==
                            (const void *)(g_srv_base + g_srv_rvas->luna[SJ_WIN64_LUNA_ENTITY].tag_rva)) {
                          void *eproxy = *(void *const *)(eraw + 0x00);
                          if (eproxy) {
                            uint8_t *ent = sj_srv_ent_resolve(eproxy);
                            if (ent) {
                              const uint8_t *nc = *(const uint8_t *const *)(ent + 0x1d0);
                              if (nc)
                                nid = *(const uint64_t *)(nc + 0x28);
                            }
                            resolved = 1;
                          }
                        }
                      }
                    }
                  }
                }
                if (resolved) {
                  if (reg_rva == g_srv_luna_fast.nv_ent_set) {
                    if (*(const uint64_t *)(nv + 0x40) != nid) {
                      *(uint64_t *)(nv + 0x40) = nid;
                      sj_srv_nv_mark_dirty(nv);
                    } else if (nv[0x08] & 0x04u) {
                      sj_srv_nv_mark_dirty(nv);
                    }
                  } else {
                    *(uint64_t *)(nv + 0x40) = nid;
                    if (nv[0x08] != 0x0bu)
                      nv[0x08] |= 0x0cu;
                  }
                  L->top = base;
                  return 0;
                }
              }
            }

            {
              TValue *p = base;
              TValue *end = top - 1;
              while (p < end) {
                *p = *(p + 1);
                p++;
              }
              L->top = end;
              return reg->mfunc(obj, L);
            }
          }
        }
      }
    }
  }
  return slot->orig_thunk(L);
}

#define SJ_DEF_SRV_LUNA_THUNK(N) \
  static int sj_srv_luna_thunk_##N(lua_State *L) { return sj_srv_luna_thunk_dispatch(L, N); }
SJ_DEF_SRV_LUNA_THUNK(0)  SJ_DEF_SRV_LUNA_THUNK(1)  SJ_DEF_SRV_LUNA_THUNK(2)  SJ_DEF_SRV_LUNA_THUNK(3)
SJ_DEF_SRV_LUNA_THUNK(4)  SJ_DEF_SRV_LUNA_THUNK(5)  SJ_DEF_SRV_LUNA_THUNK(6)  SJ_DEF_SRV_LUNA_THUNK(7)
SJ_DEF_SRV_LUNA_THUNK(8)  SJ_DEF_SRV_LUNA_THUNK(9)  SJ_DEF_SRV_LUNA_THUNK(10) SJ_DEF_SRV_LUNA_THUNK(11)
SJ_DEF_SRV_LUNA_THUNK(12) SJ_DEF_SRV_LUNA_THUNK(13) SJ_DEF_SRV_LUNA_THUNK(14) SJ_DEF_SRV_LUNA_THUNK(15)
SJ_DEF_SRV_LUNA_THUNK(16) SJ_DEF_SRV_LUNA_THUNK(17) SJ_DEF_SRV_LUNA_THUNK(18) SJ_DEF_SRV_LUNA_THUNK(19)
SJ_DEF_SRV_LUNA_THUNK(20) SJ_DEF_SRV_LUNA_THUNK(21) SJ_DEF_SRV_LUNA_THUNK(22) SJ_DEF_SRV_LUNA_THUNK(23)
SJ_DEF_SRV_LUNA_THUNK(24) SJ_DEF_SRV_LUNA_THUNK(25) SJ_DEF_SRV_LUNA_THUNK(26) SJ_DEF_SRV_LUNA_THUNK(27)
SJ_DEF_SRV_LUNA_THUNK(28) SJ_DEF_SRV_LUNA_THUNK(29) SJ_DEF_SRV_LUNA_THUNK(30) SJ_DEF_SRV_LUNA_THUNK(31)
SJ_DEF_SRV_LUNA_THUNK(32)
#undef SJ_DEF_SRV_LUNA_THUNK

static int sj_srv_install_opt9_luna_thunks(void)
{
  static const uint8_t sig_thunk[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83,
    0xec, 0x20, 0xba, 0x01, 0x00, 0x00, 0x00, 0x48
  };
  static const lua_CFunction hooks[SJ_SRV_LUNA_NCLASSES] = {
    sj_srv_luna_thunk_0,  sj_srv_luna_thunk_1,  sj_srv_luna_thunk_2,
    sj_srv_luna_thunk_3,  sj_srv_luna_thunk_4,  sj_srv_luna_thunk_5,
    sj_srv_luna_thunk_6,  sj_srv_luna_thunk_7,  sj_srv_luna_thunk_8,
    sj_srv_luna_thunk_9,  sj_srv_luna_thunk_10, sj_srv_luna_thunk_11,
    sj_srv_luna_thunk_12, sj_srv_luna_thunk_13, sj_srv_luna_thunk_14,
    sj_srv_luna_thunk_15, sj_srv_luna_thunk_16, sj_srv_luna_thunk_17,
    sj_srv_luna_thunk_18, sj_srv_luna_thunk_19, sj_srv_luna_thunk_20,
    sj_srv_luna_thunk_21, sj_srv_luna_thunk_22, sj_srv_luna_thunk_23,
    sj_srv_luna_thunk_24, sj_srv_luna_thunk_25, sj_srv_luna_thunk_26,
    sj_srv_luna_thunk_27, sj_srv_luna_thunk_28, sj_srv_luna_thunk_29,
    sj_srv_luna_thunk_30, sj_srv_luna_thunk_31, sj_srv_luna_thunk_32
  };
  static const uint8_t sig_addcol[16] = {
    0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b,
    0xd9, 0x39, 0x91, 0xac, 0x00, 0x00, 0x00, 0x74
  };
  static const uint8_t sig_multcol[16] = {
    0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b,
    0xd9, 0x39, 0x91, 0xb0, 0x00, 0x00, 0x00, 0x74
  };
  static const uint8_t sig_ovrcol[16] = {
    0x48, 0x83, 0xec, 0x28, 0x48, 0x85, 0xd2, 0x74,
    0x34, 0x44, 0x0f, 0xb6, 0x81, 0xe0, 0x00, 0x00
  };
  int installed = 0, i;

  if (sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_set_addcol, sig_addcol, sizeof(sig_addcol), "cAnimState::SetAddColour") &&
      sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_set_multcol, sig_multcol, sizeof(sig_multcol), "cAnimState::SetMultColour") &&
      sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_ovr_multcol, sig_ovrcol, sizeof(sig_ovrcol), "cAnimState::OverrideMultColour"))
    g_srv_anim_col_verified = 1;

  for (i = 0; i < SJ_SRV_LUNA_NCLASSES; i++) {
    uintptr_t orig = 0;
    if (sj_srv_install_detour(g_srv_luna[i].thunk_rva, sig_thunk, sizeof(sig_thunk), 10,
                              (uintptr_t)hooks[i], &orig, g_srv_luna[i].class_name)) {
      g_srv_luna[i].orig_thunk = (lua_CFunction)orig;
      installed++;
    }
  }
  return installed;
}

/* =========================================================================
** Opt 10: Win64 Direct-Bridge (35 Verified Zero-Lua-Reentry C++ Leaves)
** ========================================================================= */

/* Refresh EntityProxy cached entity pointer using cSimulation+0x80 generation. */
static inline uint8_t *sj_srv_ent_resolve(void *proxy)
{
  uint8_t *p = (uint8_t *)proxy;
  uint8_t *sim = *(uint8_t **)(p + 0x08);
  if (sim) {
    uint32_t sim_gen = *(const uint32_t *)(sim + 0x80);
    uint32_t cached_gen = *(const uint32_t *)(p + 0x14);
    if (sim_gen > cached_gen) {
      uint8_t *ent = *(uint8_t **)(p + 0x00);
      if (ent) {
        uint32_t expected_guid = *(const uint32_t *)(p + 0x10);
        if (*(const uint32_t *)(ent + 0x08) != expected_guid)
          *(void **)(p + 0x00) = NULL;
      }
      *(uint32_t *)(p + 0x14) = sim_gen;
    }
  }
  return *(uint8_t **)(p + 0x00);
}

/* Refresh cComponentProxy cached component pointer (mirrors 0x061730 without
   logging; returns NULL on invalid so caller returns -1 for clean deopt). */
static inline uint8_t *sj_srv_comp_resolve(void *proxy)
{
  uint8_t *p = (uint8_t *)proxy;
  uint8_t *comp = *(uint8_t **)(p + 0x08);
  if (comp) {
    uint8_t *sim = *(uint8_t **)(p + 0x10);
    if (sim) {
      uint32_t sim_gen = *(const uint32_t *)(sim + 0x80);
      uint32_t cached_gen = *(const uint32_t *)(p + 0x1c);
      if (sim_gen > cached_gen) {
        uint8_t *ent = *(uint8_t **)(comp + 0x18);
        uint32_t expected_guid = *(const uint32_t *)(p + 0x18);
        if (!ent || *(const uint32_t *)(ent + 0x08) != expected_guid) {
          *(void **)(p + 0x08) = NULL;
          comp = NULL;
        }
        *(uint32_t *)(p + 0x1c) = sim_gen;
      }
    }
  }
  return comp;
}

/* --- Entity leaves (6) --- */
SJ_SRV_API int32_t sj_srv_dir_ent_get_guid(void *proxy, double *out)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (!ent)
    return 0; /* nil */
  out[0] = (double)(*(const uint32_t *)(ent + 0x08));
  return 1;
}

SJ_SRV_API int32_t sj_srv_dir_ent_is_valid(void *proxy)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  return (ent != NULL && ent[0x20c] == 0) ? 1 : 0;
}

SJ_SRV_API int32_t sj_srv_dir_ent_is_awake(void *proxy)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  return (ent != NULL && ent[0x1c4] == 0) ? 1 : 0;
}

static int32_t sj_srv_dir_ent_is_visible(void *proxy)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (!ent)
    return -1; /* stock returns 0 values (nil), deopt to preserve */
  return (ent[0x128] != 0) ? 1 : 0;
}

SJ_SRV_API int32_t sj_srv_dir_ent_has_tag(void *proxy, uint32_t hash)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  const uint8_t *ts;
  uint32_t cnt;
  const uint32_t *data;
  if (!ent)
    return 0;
  ts = ent + 0x150;
  cnt = *(const uint32_t *)(ts + 0x40);
  if (cnt == 0)
    return 0;
  data = *(const uint32_t *const *)(ts + 0x30);
  return sj_srv_tagset_has_tag(data, cnt, hash);
}

SJ_SRV_API int32_t sj_srv_dir_ent_set_in_limbo(void *proxy, int32_t val)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent)
    ent[0x1c8] = (val != 0) ? 1 : 0;
  return 0;
}

/* --- Transform leaves (5) --- */
static int32_t sj_srv_dir_tr_get_wpos(void *proxy, double *out3)
{
  typedef const float *(*cnode_pos_fn)(void *node);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  void *node;
  void *const *vtbl;
  const float *v;
  if (!comp) return -1;
  node = comp + 0x20;
  vtbl = *(void *const *const *)node;
  v = ((cnode_pos_fn)vtbl[7])(node); /* +0x38: GetWorldPosition */
  out3[0] = (double)v[0];
  out3[1] = (double)v[1];
  out3[2] = (double)v[2];
  return 0;
}

static int32_t sj_srv_dir_tr_get_lpos(void *proxy, double *out3)
{
  typedef const float *(*cnode_pos_fn)(void *node);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  void *node;
  void *const *vtbl;
  const float *v;
  if (!comp) return -1;
  node = comp + 0x20;
  vtbl = *(void *const *const *)node;
  v = ((cnode_pos_fn)vtbl[6])(node); /* +0x30: GetLocalPosition */
  out3[0] = (double)v[0];
  out3[1] = (double)v[1];
  out3[2] = (double)v[2];
  return 0;
}

SJ_SRV_API int32_t sj_srv_dir_tr_get_scale(void *proxy, double *out3)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out3[0] = (double)(*(const float *)(comp + 0x70));
  out3[1] = (double)(*(const float *)(comp + 0x74));
  out3[2] = (double)(*(const float *)(comp + 0x78));
  return 0;
}

static int32_t sj_srv_dir_tr_get_rot(void *proxy, double *out)
{
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float deg2rad;
  if (!comp) return -1;
  deg2rad = *(const float *)(g_srv_base + g_srv_rvas->direct.const_deg2rad);
  out[0] = (double)(*(const float *)(comp + 0x88) / deg2rad);
  return 1;
}

static int32_t sj_srv_dir_tr_update(void *proxy)
{
  typedef void (*tr_upd_fn)(void *comp);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((tr_upd_fn)(g_srv_base + g_srv_rvas->direct.fn_tr_update))(comp);
  return 0;
}

/* --- Physics leaves (8) --- */
SJ_SRV_API int32_t sj_srv_dir_phys_get_radius(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x30));
  return 1;
}

static int32_t sj_srv_dir_phys_get_mass(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x34));
  return 1;
}

static int32_t sj_srv_dir_phys_is_active(void *proxy)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  return (comp[0xa4] != 0) ? 1 : 0;
}

static int32_t sj_srv_dir_phys_get_cmask(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const int16_t *)(comp + 0xac));
  return 1;
}

static int32_t sj_srv_dir_phys_get_cgroup(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const int16_t *)(comp + 0xb0));
  return 1;
}

SJ_SRV_API int32_t sj_srv_dir_phys_get_motor_vel(void *proxy, double *out3)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out3[0] = (double)(*(const float *)(comp + 0x54));
  out3[1] = (double)(*(const float *)(comp + 0x58));
  out3[2] = (double)(*(const float *)(comp + 0x5c));
  return 0;
}

static int32_t sj_srv_dir_phys_get_vel(void *proxy, double *out3)
{
  typedef float *(*phys_getvel_fn)(void *comp, float out[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float v[3];
  if (!comp) return -1;
  ((phys_getvel_fn)(g_srv_base + g_srv_rvas->direct.fn_phys_get_vel))(comp, v);
  out3[0] = (double)v[0];
  out3[1] = (double)v[1];
  out3[2] = (double)v[2];
  return 0;
}

static int32_t sj_srv_dir_phys_get_motor_speed(void *proxy, double *out)
{
  typedef float (*phys_mspeed_fn)(void *comp);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((phys_mspeed_fn)(g_srv_base + g_srv_rvas->direct.fn_phys_get_mspeed))(comp);
  return 1;
}

/* --- AnimState leaves (9) --- */
SJ_SRV_API int32_t sj_srv_dir_anim_is_cur(void *proxy, uint32_t hash)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  return (*(const uint32_t *)(comp + 0x30) == hash) ? 1 : 0;
}

SJ_SRV_API int32_t sj_srv_dir_anim_get_facing(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const int32_t *)(comp + 0x118));
  return 1;
}

static int32_t sj_srv_dir_anim_done(void *proxy)
{
  typedef uint8_t (*anim_done_fn)(void *comp);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  return ((anim_done_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_done))(comp) ? 1 : 0;
}

static int32_t sj_srv_dir_anim_get_len(void *proxy, double *out)
{
  typedef float (*anim_len_fn)(void *comp);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((anim_len_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_get_len))(comp);
  return 1;
}

static int32_t sj_srv_dir_anim_get_time(void *proxy, double *out)
{
  typedef float (*anim_time_fn)(void *comp);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((anim_time_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_get_time))(comp);
  return 1;
}

static int32_t sj_srv_dir_anim_get_nframes(void *proxy, double *out)
{
  typedef uint32_t (*anim_nfr_fn)(void *comp);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((anim_nfr_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_get_nframes))(comp);
  return 1;
}

static int32_t sj_srv_dir_anim_get_frame(void *proxy, double *out)
{
  typedef uint32_t (*anim_fr_fn)(void *comp);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint32_t fr, sentinel;
  if (!comp) return -1;
  fr = ((anim_fr_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_get_frame))(comp);
  sentinel = *(const uint32_t *)(g_srv_base + g_srv_rvas->direct.const_anim_noframe);
  if (fr == sentinel)
    return 0; /* nil */
  out[0] = (double)fr;
  return 1;
}

static int32_t sj_srv_dir_anim_set_dtmult(void *proxy, double mult)
{
  typedef void (*anim_dt_fn)(void *comp, float v);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((anim_dt_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_set_dtmult))(comp, (float)mult);
  return 0;
}

static int32_t sj_srv_dir_anim_set_raytest(void *proxy, int32_t flag)
{
  typedef void (*anim_rt_fn)(void *comp, uint8_t v);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((anim_rt_fn)(g_srv_base + g_srv_rvas->direct.fn_anim_set_raytest))(comp, flag ? 1 : 0);
  return 0;
}

/* --- Network leaf (1) --- */
static int32_t sj_srv_dir_net_get_netid(void *proxy, double *out)
{
  typedef uint64_t (*net_id_fn)(void *rep);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  void *rep;
  void *const *vtbl;
  if (!comp) return -1;
  rep = comp + 0x20;
  vtbl = *(void *const *const *)rep;
  out[0] = (double)((net_id_fn)vtbl[3])(rep); /* +0x18 */
  return 1;
}

/* --- Map leaves (2) --- */
static double sj_srv_dir_map_get_tile(void *proxy, double x, double y, double z)
{
  typedef uint16_t (*map_tile_fn)(void *comp, const float pos[3]);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  if (!comp || !*(void *const *)(comp + 0x1a0))
    return 0.0;
  pos[0] = (float)x;
  pos[1] = (float)y;
  pos[2] = (float)z;
  return (double)((map_tile_fn)(g_srv_base + g_srv_rvas->direct.fn_map_get_tile))(comp, pos);
}

static int32_t sj_srv_dir_map_is_vground(void *proxy, double x, double y, double z)
{
  typedef uint8_t (*map_vg_fn)(void *comp, const float pos[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float pos[3];
  if (!comp) return -1;
  pos[0] = (float)x;
  pos[1] = (float)y;
  pos[2] = (float)z;
  return ((map_vg_fn)(g_srv_base + g_srv_rvas->direct.fn_map_is_vground))(comp, pos) ? 1 : 0;
}

/* --- Sim leaves (4) --- */
static int32_t sj_srv_dir_sim_get_tick(void *proxy, double *out)
{
  uint8_t *sim = *(uint8_t **)proxy;
  if (!sim) return -1;
  out[0] = (double)(*(const uint32_t *)(sim + 0x90));
  return 1;
}

static int32_t sj_srv_dir_sim_get_step(void *proxy, double *out)
{
  uint8_t *sim = *(uint8_t **)proxy;
  if (!sim) return -1;
  out[0] = (double)(*(const uint32_t *)(sim + 0x80));
  return 1;
}

static int32_t sj_srv_dir_sim_get_ticktime(void *proxy, double *out)
{
  (void)proxy;
  out[0] = *(const double *)(g_srv_base + g_srv_rvas->direct.const_ticktime);
  return 1;
}

static int32_t sj_srv_dir_sim_get_nents(void *proxy, double *out)
{
  uint8_t *sim = *(uint8_t **)proxy;
  uint8_t *em;
  uintptr_t b, e;
  if (!sim) return -1;
  em = *(uint8_t **)(sim + 0x78);
  if (!em) return -1;
  b = *(const uintptr_t *)(em + 0xe0);
  e = *(const uintptr_t *)(em + 0xe8);
  out[0] = (double)((uint32_t)((e - b) >> 3));
  return 1;
}

/* --- Opt 64A / Opt 61B: Mandatory zero-Lua-reentry safety kernels --- */
typedef void (*sj_srv_phys_upd_act_fn)(void *comp, uint8_t notify_lua);
static sj_srv_phys_upd_act_fn g_orig_srv_phys_update_active = NULL;
static int g_srv_phys_update_active_hooked = 0;
static int g_srv_phys_suppress_wake_lua    = 0;
static int g_srv_phys_in_direct_bridge     = 0;

/* Pinned read-only GC pointers populated outside Direct-Bridge (in
   sj_srv_phys_update_active_hook on normal engine/Lua wakes) so Direct-Bridge
   Physics helpers can prove OnPhysicsWake is a literal no-op with ZERO Lua
   C-API calls and ZERO writes to L! All pinned objects are rooted in
   LUA_REGISTRYINDEX (ABA-proof) and cleared on lua_close / state switch. */
static lua_State    *g_srv_pw_ro_L          = NULL;
static global_State *g_srv_pw_ro_g          = NULL;
static const GCtab  *g_srv_pw_ro_ents       = NULL;
static const GCstr  *g_srv_pw_ro_str_ents   = NULL;
static const GCstr  *g_srv_pw_ro_str_onpw   = NULL;
static const GCstr  *g_srv_pw_ro_str_comps  = NULL;
static const GCstr  *g_srv_pw_ro_str_index  = NULL;
static const GCstr  *g_srv_pw_ro_str_under  = NULL;
static const void   *g_srv_pw_ro_stock_fn   = NULL;
static const void   *g_srv_pw_ro_class_idx  = NULL;
static int           g_srv_pw_ro_stock_bad  = 0;
static int           g_srv_pw_ro_cidx_tries = 0;

static void sj_srv_pw_ro_reset(void)
{
  g_srv_pw_ro_L          = NULL;
  g_srv_pw_ro_g          = NULL;
  g_srv_pw_ro_ents       = NULL;
  g_srv_pw_ro_str_ents   = NULL;
  g_srv_pw_ro_str_onpw   = NULL;
  g_srv_pw_ro_str_comps  = NULL;
  g_srv_pw_ro_str_index  = NULL;
  g_srv_pw_ro_str_under  = NULL;
  g_srv_pw_ro_stock_fn   = NULL;
  g_srv_pw_ro_class_idx  = NULL;
  g_srv_pw_ro_stock_bad  = 0;
  g_srv_pw_ro_cidx_tries = 0;
}

static void sj_srv_pw_ro_reset_if_g(global_State *g)
{
  if (g_srv_pw_ro_g == g)
    sj_srv_pw_ro_reset();
}

/* Exact Win64 Build 765779 active-state predicate matching
   cPhysicsComponent::UpdateActiveState (srv 0x09a040 / cli 0x0a5850, +0x1d..+0x52). */
SJ_SRV_API int sj_srv_phys_should_be_active(const uint8_t *phys)
{
  const uint8_t *ent;
  if (!phys || phys[0xa4] == 0)
    return 0;
  ent = *(const uint8_t *const *)(phys + 0x18);
  if (!ent)
    return 0;
  if (*(const uint16_t *)(phys + 0xa6) == 0 &&
      ent[0x1c4] != 0 &&
      phys[0xa5] == 0)
    return 0;
  if (*(void *const *)(ent + 0xa0) != NULL)
    return 0;
  return 1;
}

/* Exact Win64 Build 765779 Bullet membership check: btRigidBody::m_broadphaseHandle
   is at body + 0xc8 on MSVC x64 (srv 0x09a040 / cli 0x0a5850, +0x54/+0x81). */
SJ_SRV_API int sj_srv_phys_is_in_world_now(const uint8_t *phys)
{
  const uint8_t *body;
  if (!phys)
    return 0;
  body = *(const uint8_t *const *)(phys + 0x78);
  if (!body)
    return 0;
  return (*(void *const *)(body + 0xc8) != NULL) ? 1 : 0;
}

/* Opt 64A / Opt 61B: Exact zero-Lua-reentry decision kernel for Direct-Bridge
   Physics methods that call UpdateActiveState (SetShape / SetActive /
   SetDontRemoveOnSleep).
   Returns:
      0 -> zero Lua callback possible; run directly on IR_CALLXS
      1 -> wake transition with OnPhysicsWake proven no-op; suppress notify_lua
     -1 -> deopt cleanly to Lua C-call so OnPhysicsWake/OnPhysicsSleep runs */
SJ_SRV_API int sj_srv_phys_direct_action_decide(int has_body, int in_world,
                                                int want_after, int notify_lua,
                                                int wake_skip_proven)
{
  if (!has_body)
    return 0; /* UpdateActiveState returns immediately at +0x17. */
  if (want_after) {
    if (in_world)
      return 0; /* Already active -> UpdateActiveState returns at +0x5c. */
    if (!notify_lua)
      return 0; /* notify_lua == 0 -> no Lua call. */
    if (wake_skip_proven)
      return 1; /* OnPhysicsWake proven no-op -> suppress notify_lua! */
    return -1;  /* Fall back to Lua C-call so OnPhysicsWake runs synchronously. */
  } else {
    if (!in_world)
      return 0; /* Already inactive -> UpdateActiveState returns at +0x89. */
    if (!notify_lua)
      return 0; /* notify_lua == 0 -> no Lua call. */
    return -1;  /* Sleep transition -> fall back to Lua C-call for OnPhysicsSleep. */
  }
}

/* Opt 62A: Bounded read-only __index metatable-chain step decision kernel. */
SJ_SRV_API int sj_srv_pw_ro_chain_decide_step(int has_key, int has_mt, int idx_kind,
                                              int depth, int max_depth)
{
  if (has_key)
    return 0; /* Key present -> callback may be defined -> fallback! */
  if (!has_mt)
    return 1; /* No metatable -> guaranteed nil! */
  if (idx_kind == 0)
    return 1; /* Metatable has NO __index (e.g. Class mt = {__call=...}) -> nil! */
  if (depth + 1 >= max_depth)
    return 0; /* Cycle or deep chain -> cannot prove -> fallback! */
  if (idx_kind == 1)
    return 2; /* Follow table __index. */
  if (idx_kind == 2)
    return 3; /* Follow Class(props) __index closure (check "_" + advance to mt). */
  return 0;   /* Unknown __index function/value -> fallback! */
}

static inline int sj_srv_pw_ro_tab_has_key(const GCtab *t, const GCstr *key)
{
  cTValue *tv = sj_srv_lj_tab_getstr_fast(t, key);
  return (tv != NULL && !tvisnil(tv)) ? 1 : 0;
}

/* Bounded read-only __index chain walker matching LuaJIT lj_meta_tget +
   scripts/class.lua:__index (line 28). Returns 1 ONLY when proven that
   t[key] == nil with ZERO Lua API calls and ZERO mutations to L! */
static int sj_srv_pw_ro_chain_lacks_key(const GCtab *t, const GCstr *key, int max_depth)
{
  const GCtab *cur = t;
  int depth;
  if (!cur)
    return 1;
  for (depth = 0; depth < max_depth; depth++) {
    int has_key = sj_srv_pw_ro_tab_has_key(cur, key);
    const GCtab *mt = tabref(cur->metatable);
    cTValue *idx_tv = NULL;
    int idx_kind = 0;
    int step;
    if (mt) {
      if (!g_srv_pw_ro_str_index)
        return 0;
      idx_tv = sj_srv_lj_tab_getstr_fast(mt, g_srv_pw_ro_str_index);
      if (!idx_tv || tvisnil(idx_tv))
        idx_kind = 0;
      else if (tvistab(idx_tv))
        idx_kind = 1;
      else if (tvisfunc(idx_tv) && g_srv_pw_ro_class_idx != NULL &&
               (const void *)funcV(idx_tv) == g_srv_pw_ro_class_idx)
        idx_kind = 2;
      else
        idx_kind = 3;
    }
    step = sj_srv_pw_ro_chain_decide_step(has_key, mt != NULL, idx_kind, depth, max_depth);
    if (step == 1)
      return 1;
    if (step == 0)
      return 0;
    if (step == 2) {
      cur = tabV(idx_tv);
    } else { /* step == 3: Class(props) __index closure: check "_" then getmetatable(cur) */
      cTValue *utv;
      const GCtab *ut;
      if (!g_srv_pw_ro_str_under)
        return 0;
      utv = sj_srv_lj_tab_getstr_fast(cur, g_srv_pw_ro_str_under);
      if (!utv || !tvistab(utv))
        return 0; /* Missing/non-table "_" would error in __index -> fallback */
      /* 2A-06: Plain-table check avoids infinite recursion on cyclic rawset(comp, "_", comp). */
      ut = tabV(utv);
      if (tabref(ut->metatable) != NULL || sj_srv_pw_ro_tab_has_key(ut, key))
        return 0;
      cur = mt;
    }
  }
  return 0;
}

/* 100% READ-ONLY proof that scripts/mainfunctions.lua:OnPhysicsWake(guid) is a
   literal no-op. Zero Lua C-API calls, zero stack/GC mutations, 100% mod-safe
   (dynamically re-verifies _G.OnPhysicsWake == stock_fn and _G.Ents == ents). */
static int sj_srv_phys_can_skip_wake_readonly(const uint8_t *comp)
{
  const uint8_t *ent, *sim;
  lua_State *L;
  uint32_t guid;
  const GCtab *env, *inst, *comps;
  cTValue *tv;

  if (!comp || !g_srv_pw_ro_L || g_srv_pw_ro_stock_bad ||
      !g_srv_pw_ro_ents || !g_srv_pw_ro_str_onpw ||
      !g_srv_pw_ro_str_comps || !g_srv_pw_ro_stock_fn)
    return 0;
  ent = *(const uint8_t *const *)(comp + 0x18);
  if (!ent) return 0;
  sim = *(const uint8_t *const *)(ent + 0xf0);
  if (!sim) return 0;
  L = *(lua_State *const *)(sim + 0xb0);
  if (L != g_srv_pw_ro_L)
    return 0;

  env = tabref(L->env);
  if (!env) return 0;
  tv = sj_srv_lj_tab_getstr_fast(env, g_srv_pw_ro_str_onpw);
  if (!tv || !tvisfunc(tv) || (const void *)funcV(tv) != g_srv_pw_ro_stock_fn)
    return 0;
  if (g_srv_pw_ro_str_ents) {
    cTValue *etv = sj_srv_lj_tab_getstr_fast(env, g_srv_pw_ro_str_ents);
    if (!etv || !tvistab(etv) || tabV(etv) != g_srv_pw_ro_ents)
      return 0;
  }
  if (tabref(g_srv_pw_ro_ents->metatable) != NULL)
    return 0;

  guid = *(const uint32_t *)(ent + 0x08);
  tv = sj_lj_tab_getu32_fast(g_srv_pw_ro_ents, guid);
  if (!tv || tvisnil(tv))
    return 1; /* Ents[guid] == nil -> OnPhysicsWake is a no-op! */
  if (!tvistab(tv))
    return 0;
  inst = tabV(tv);
  if (!sj_srv_pw_ro_chain_lacks_key(inst, g_srv_pw_ro_str_onpw, 6))
    return 0;

  tv = sj_srv_lj_tab_getstr_fast(inst, g_srv_pw_ro_str_comps);
  if (!tv || !tvistab(tv))
    return 0;
  comps = tabV(tv);
  if (tabref(comps->metatable) != NULL)
    return 0;

  /* Single-pass scan over inst.components */
  {
    uint32_t i;
#if defined(STARVEJIT) && LJ_GC64
    if (sj_tab_is_shaped(comps)) {
      const SJShape *sh = sj_tab_shape(comps);
      const TValue *slots = tvref(comps->array);
      uint32_t nk = (uint32_t)sh->nkeys;
      for (i = 0; i < nk; i++) {
        if (!tvisnil(&slots[i])) {
          if (!tvistab(&slots[i]) ||
              !sj_srv_pw_ro_chain_lacks_key(tabV(&slots[i]), g_srv_pw_ro_str_onpw, 6))
            return 0;
        }
      }
    } else
#endif
    {
      uint32_t asz = comps->asize, hm = comps->hmask;
      if (asz > 0) {
        const TValue *arr = tvref(comps->array);
        for (i = 0; i < asz; i++) {
          if (!tvisnil(&arr[i])) {
            if (!tvistab(&arr[i]) ||
                !sj_srv_pw_ro_chain_lacks_key(tabV(&arr[i]), g_srv_pw_ro_str_onpw, 6))
              return 0;
          }
        }
      }
      if (hm > 0) {
        const Node *nd = noderef(comps->node);
        for (i = 0; i <= hm; i++) {
          if (!tvisnil(&nd[i].val)) {
            if (!tvistab(&nd[i].val) ||
                !sj_srv_pw_ro_chain_lacks_key(tabV(&nd[i].val), g_srv_pw_ro_str_onpw, 6))
              return 0;
          }
        }
      } else {
        const Node *nd = noderef(comps->node);
        if (!tvisnil(&nd[0].val)) {
          if (!tvistab(&nd[0].val) ||
              !sj_srv_pw_ro_chain_lacks_key(tabV(&nd[0].val), g_srv_pw_ro_str_onpw, 6))
            return 0;
        }
      }
    }
  }
  return 1;
}

static int sj_srv_pw_ent_has_func_index_ro(uint32_t guid)
{
  cTValue *tv;
  const GCtab *inst, *comps;
  uint32_t i, asz, hm;
  if (!g_srv_pw_ro_ents || !g_srv_pw_ro_str_comps || !g_srv_pw_ro_str_index)
    return 0;
  if (tabref(g_srv_pw_ro_ents->metatable) != NULL)
    return 0;
  tv = sj_lj_tab_getu32_fast(g_srv_pw_ro_ents, guid);
  if (!tv || !tvistab(tv)) return 0;
  inst = tabV(tv);
  tv = sj_srv_lj_tab_getstr_fast(inst, g_srv_pw_ro_str_comps);
  if (!tv || !tvistab(tv)) return 0;
  comps = tabV(tv);
  if (tabref(comps->metatable) != NULL) return 0;
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(comps)) {
    const SJShape *sh = sj_tab_shape(comps);
    const TValue *slots = tvref(comps->array);
    uint32_t nk = (uint32_t)sh->nkeys;
    for (i = 0; i < nk; i++) {
      if (tvistab(&slots[i])) {
        const GCtab *mt = tabref(tabV(&slots[i])->metatable);
        if (mt) {
          cTValue *itv = sj_srv_lj_tab_getstr_fast(mt, g_srv_pw_ro_str_index);
          if (itv && tvisfunc(itv)) return 1;
        }
      }
    }
    return 0;
  }
#endif
  asz = comps->asize;
  if (asz > 0) {
    const TValue *arr = tvref(comps->array);
    for (i = 0; i < asz; i++) {
      if (tvistab(&arr[i])) {
        const GCtab *mt = tabref(tabV(&arr[i])->metatable);
        if (mt) {
          cTValue *itv = sj_srv_lj_tab_getstr_fast(mt, g_srv_pw_ro_str_index);
          if (itv && tvisfunc(itv)) return 1;
        }
      }
    }
  }
  hm = comps->hmask;
  {
    const Node *nd = noderef(comps->node);
    for (i = 0; i <= hm; i++) {
      if (tvistab(&nd[i].val)) {
        const GCtab *mt = tabref(tabV(&nd[i].val)->metatable);
        if (mt) {
          cTValue *itv = sj_srv_lj_tab_getstr_fast(mt, g_srv_pw_ro_str_index);
          if (itv && tvisfunc(itv)) return 1;
        }
      }
    }
  }
  return 0;
}

/* Exact normalized DST stock script path check (A-05). */
static int sj_srv_source_is_stock_script(const char *src, const char *rel_path)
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

static void sj_srv_pw_discover_class_index(lua_State *L, uint32_t guid)
{
  int base_top;
  int comp_checked = 0;

  if (!L || !g_srv_pw_ro_ents || g_srv_pw_ro_class_idx != NULL)
    return;
  if (g_srv_pw_ro_cidx_tries >= 64)
    return;
  g_srv_pw_ro_cidx_tries++;
  if (!lua_checkstack(L, 10))
    return;
  base_top = lua_gettop(L);

  lua_pushliteral(L, "Ents");
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (!lua_istable(L, -1)) {
    lua_settop(L, base_top);
    return;
  }
  if (guid <= (uint32_t)INT32_MAX) {
    lua_rawgeti(L, -1, (int)guid);
  } else {
    lua_pushnumber(L, (lua_Number)guid);
    lua_rawget(L, -2);
  }
  if (!lua_istable(L, -1)) {
    lua_settop(L, base_top);
    return;
  }
  lua_pushliteral(L, "components");
  lua_rawget(L, -2);
  if (!lua_istable(L, -1)) {
    lua_settop(L, base_top);
    return;
  }
  lua_pushnil(L);
  while (comp_checked < 32 && lua_next(L, -2) != 0) {
    comp_checked++;
    if (lua_istable(L, -1) && lua_getmetatable(L, -1)) {
      lua_pushliteral(L, "__index");
      lua_rawget(L, -2);
      if (lua_isfunction(L, -1) && tvisfunc(L->top - 1)) {
        const void *fn_ptr = (const void *)funcV(L->top - 1);
        lua_Debug ar;
        memset(&ar, 0, sizeof(ar));
        lua_pushvalue(L, -1);
        if (lua_getinfo(L, ">S", &ar) &&
            sj_srv_source_is_stock_script(ar.source, "scripts/class.lua") &&
            ar.linedefined == 28) {
          g_srv_pw_ro_class_idx = fn_ptr;
          lua_pushvalue(L, -1);
          (void)luaL_ref(L, LUA_REGISTRYINDEX);
          lua_settop(L, base_top);
          return;
        }
      }
      lua_pop(L, 2); /* __index + mt */
    }
    lua_pop(L, 1); /* value; keep key for lua_next */
  }
  lua_settop(L, base_top);
}

/* Called ONLY outside Direct-Bridge (from sj_srv_phys_update_active_hook right
   before stock UpdateActiveState invokes lua_getfield("OnPhysicsWake")). */
static void sj_srv_pw_ro_try_init(lua_State *L, uint32_t guid)
{
  int top;
  const void *stock_fn = NULL;
  const GCtab *ents_t = NULL;

  if (!L)
    return;
  if (g_srv_pw_ro_L == L) {
    if (!g_srv_pw_ro_stock_bad && g_srv_pw_ro_class_idx == NULL &&
        g_srv_pw_ro_cidx_tries < 64 && sj_srv_pw_ent_has_func_index_ro(guid)) {
      sj_srv_pw_discover_class_index(L, guid);
    }
    return;
  }

  sj_srv_pw_ro_reset();
  if (!lua_checkstack(L, 10))
    return;
  top = lua_gettop(L);

  /* Raw global lookups avoid strict.lua __index errors during early bootstrap. */
  lua_pushliteral(L, "OnPhysicsWake");
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (!lua_isfunction(L, -1) || !tvisfunc(L->top - 1)) {
    lua_settop(L, top);
    return;
  }
  stock_fn = (const void *)funcV(L->top - 1);
  {
    lua_Debug ar;
    memset(&ar, 0, sizeof(ar));
    lua_pushvalue(L, -1);
    if (!lua_getinfo(L, ">S", &ar) ||
        !sj_srv_source_is_stock_script(ar.source, "scripts/mainfunctions.lua")) {
      /* Mod replaced _G.OnPhysicsWake -> never skip on this L. */
      g_srv_pw_ro_L = L;
      g_srv_pw_ro_g = G(L);
      g_srv_pw_ro_stock_bad = 1;
      lua_settop(L, top);
      return;
    }
  }

  lua_pushliteral(L, "Ents");
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (!tvistab(L->top - 1)) {
    lua_settop(L, top);
    return;
  }
  ents_t = tabV(L->top - 1);
  if (tabref(ents_t->metatable) != NULL) {
    lua_settop(L, top);
    return;
  }

  /* Pin Ents + stock OnPhysicsWake closure + interned keys in LUA_REGISTRYINDEX
     so GC can never collect or reuse their pointers while L is alive. */
  (void)luaL_ref(L, LUA_REGISTRYINDEX); /* pops Ents */
  (void)luaL_ref(L, LUA_REGISTRYINDEX); /* pops OnPhysicsWake */

  lua_pushliteral(L, "Ents");
  g_srv_pw_ro_str_ents = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
  (void)luaL_ref(L, LUA_REGISTRYINDEX);

  lua_pushliteral(L, "OnPhysicsWake");
  g_srv_pw_ro_str_onpw = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
  (void)luaL_ref(L, LUA_REGISTRYINDEX);

  lua_pushliteral(L, "components");
  g_srv_pw_ro_str_comps = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
  (void)luaL_ref(L, LUA_REGISTRYINDEX);

  lua_pushliteral(L, "__index");
  g_srv_pw_ro_str_index = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
  (void)luaL_ref(L, LUA_REGISTRYINDEX);

  lua_pushliteral(L, "_");
  g_srv_pw_ro_str_under = tvisstr(L->top - 1) ? strV(L->top - 1) : NULL;
  (void)luaL_ref(L, LUA_REGISTRYINDEX);

  g_srv_pw_ro_ents      = ents_t;
  g_srv_pw_ro_stock_fn  = stock_fn;
  g_srv_pw_ro_stock_bad = 0;
  g_srv_pw_ro_L         = L;
  g_srv_pw_ro_g         = G(L);

  lua_settop(L, top);

  if (sj_srv_pw_ent_has_func_index_ro(guid))
    sj_srv_pw_discover_class_index(L, guid);
}

/* Detour on cPhysicsComponent::UpdateActiveState (srv 0x09a040 / cli 0x0a5850):
   1. When g_srv_phys_suppress_wake_lua == 1 (called from guarded Direct-Bridge
      SetActive/SetDontRemoveOnSleep/SetShape after zero-Lua-API proof), passes
      notify_lua = 0 to original so zero Lua re-entry occurs inside IR_CALLXS.
   2. On normal (non-Direct-Bridge) wakes, lazily pins read-only GC pointers once
      per lua_State and fast-skips proven no-op OnPhysicsWake calls (Opt 20A). */
static void sj_srv_phys_update_active_hook(void *comp, uint8_t notify_lua)
{
  const uint8_t *p = (const uint8_t *)comp;
  const uint8_t *body;
  int in_bullet, want;

  if (!p) {
    g_orig_srv_phys_update_active(comp, notify_lua);
    return;
  }
  body = *(const uint8_t *const *)(p + 0x78);
  if (!body)
    return;

  in_bullet = (*(void *const *)(body + 0xc8) != NULL);
  want      = sj_srv_phys_should_be_active(p);

  if (want) {
    if (in_bullet)
      return;
    if (notify_lua) {
      if (g_srv_phys_suppress_wake_lua) {
        notify_lua = 0u;
      } else if (!g_srv_phys_in_direct_bridge) {
        const uint8_t *ent = *(const uint8_t *const *)(p + 0x18);
        if (ent) {
          const uint8_t *sim = *(const uint8_t *const *)(ent + 0xf0);
          lua_State *L = sim ? *(lua_State *const *)(sim + 0xb0) : NULL;
          if (L) {
            uint32_t guid = *(const uint32_t *)(ent + 0x08);
            if (!luaSJ_in_jit(L))
              sj_srv_pw_ro_try_init(L, guid);
            if (sj_srv_phys_can_skip_wake_readonly(p))
              notify_lua = 0u;
          }
        }
      }
    }
    g_orig_srv_phys_update_active(comp, notify_lua);
  } else {
    if (!in_bullet)
      return;
    g_orig_srv_phys_update_active(comp, notify_lua);
  }
}

static int sj_srv_install_phys_update_active(void)
{
  /* Exact 23B prologue of cPhysicsComponent::UpdateActiveState (srv 0x09a040 /
     cli 0x0a5850): mov [rsp+8],rbx (5B); push rdi; sub rsp,0x20; mov rdi,rcx;
     mov rcx,[rcx+0x78]; movzx ebx,dl; test rcx,rcx. Stolen prefix = 5B (0 RIP-rel). */
  static const uint8_t sig_phys_upd_act[23] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83,
    0xec, 0x20, 0x48, 0x8b, 0xf9, 0x48, 0x8b, 0x49,
    0x78, 0x0f, 0xb6, 0xda, 0x48, 0x85, 0xc9
  };
  uintptr_t orig_upd = 0;

  if (!sj_srv_install_detour(g_srv_rvas->bullet.phys_update_active,
                             sig_phys_upd_act, sizeof(sig_phys_upd_act), 5,
                             (uintptr_t)sj_srv_phys_update_active_hook,
                             &orig_upd, "cPhys::UpdateActiveState")) {
    return 0;
  }
  g_orig_srv_phys_update_active = (sj_srv_phys_upd_act_fn)orig_upd;
  g_srv_phys_update_active_hooked = 1;
  return 1;
}

SJ_SRV_API int sj_srv_dir_setpos_is_leaf_safe(int ent_registered, int em_sleep_on,
                                              int has_parent, float dx, float dy, float dz,
                                              int has_phys, int phys_in_bullet,
                                              int phys_want_active, int phys_body_flag0)
{
  if (ent_registered && em_sleep_on) {
    float dsq;
    if (has_parent)
      return 0;
    dsq = dx * dx + dy * dy + dz * dz;
    if (!(dsq <= 1.0f))
      return 0; /* > 1.0f or NaN -> could invoke OnEntityWake/OnEntitySleep */
  }
  if (has_phys && phys_in_bullet && !phys_want_active && phys_body_flag0)
    return 0; /* CheckActive -> OnPhysicsSleep */
  return 1;
}

SJ_SRV_API int sj_srv_phys_vel_is_leaf_safe(int has_waker, int waker_enabled)
{
  return (!has_waker || !waker_enabled) ? 1 : 0;
}

static inline int sj_srv_phys_vel_safe(const uint8_t *phys)
{
  const uint8_t *waker = *(const uint8_t *const *)(phys + 0x20);
  return sj_srv_phys_vel_is_leaf_safe(waker != NULL, waker ? (waker[0x50] != 0) : 0);
}

SJ_SRV_API int sj_srv_dir_setpos_is_leaf_safe_v2(int ent_registered, int em_sleep_on,
                                                 int has_parent, int has_platform_children,
                                                 float dx, float dy, float dz,
                                                 int has_phys, int phys_in_bullet,
                                                 int phys_want_active, int phys_body_flag0)
{
  if (has_platform_children)
    return 0; /* UpdateEntityPosition -> platform children OffsetPosition -> OnPhysicsSleep */
  return sj_srv_dir_setpos_is_leaf_safe(ent_registered, em_sleep_on, has_parent,
                                        dx, dy, dz, has_phys, phys_in_bullet,
                                        phys_want_active, phys_body_flag0);
}

static inline int sj_srv_ent_subtree_has_plat_children(const uint8_t *ent)
{
  void *const *cbeg = *(void *const *const *)(ent + 0x88);
  void *const *cend = *(void *const *const *)(ent + 0x90);
  while (cbeg < cend) {
    const uint8_t *ch = (const uint8_t *)(*cbeg++);
    if (!ch) continue;
    /* UpdateEntityPosition helper (srv 0x117690 / cli 0x124730) recurses into
       mChildren (+0x88/+0x90) and loops each child's mPlatformChildren (+0xb0/+0xb8). */
    if (*(void *const *)(ch + 0xb0) != *(void *const *)(ch + 0xb8) ||
        *(void *const *)(ch + 0x88) != *(void *const *)(ch + 0x90))
      return 1;
  }
  return 0;
}

static inline int sj_srv_setpos_safe(const uint8_t *tr, const uint8_t *phys,
                                     float nx, float ny, float nz)
{
  const uint8_t *ent = tr ? *(const uint8_t *const *)(tr + 0x18) : NULL;
  const uint8_t *sim, *em;
  int ent_reg = 0, em_sleep = 0, has_parent = 0, has_plat_children = 0;
  float dx = 0.0f, dy = 0.0f, dz = 0.0f;
  int has_phys = 0, in_bullet = 0, want_active = 1, body_flag0 = 0;

  if (!ent) return 0;
  /* STARVEJIT-31: UpdateEntityPosition (srv 0x117810 / cli 0x1248b0) -> helper
     (srv 0x117690 / cli 0x124730) loops platform children [ent+0xb0..ent+0xb8]
     even when delta_sq <= 1.0f -> cPhysicsComponent::OffsetPosition ->
     UpdateActiveState -> lua_pcall("OnPhysicsSleep"). */
  if (*(void *const *)(ent + 0xb0) != *(void *const *)(ent + 0xb8))
    return 0;
  ent_reg = (ent[0x1c9] != 0);
  if (ent_reg && sj_srv_ent_subtree_has_plat_children(ent))
    has_plat_children = 1;
  sim = *(const uint8_t *const *)(ent + 0xf0);
  em  = sim ? *(const uint8_t *const *)(sim + 0x78) : NULL;
  em_sleep = em ? (em[0x268] != 0) : 1;
  has_parent = (*(void *const *)(ent + 0xa0) != NULL);
  /* STARVEJIT-63: cTransformComponent::SetPosition snapshots mWorldPos (+0x50..0x58),
     NOT mLocalPos (+0x38..0x40), before UpdateEntityPosition -> TrySleepEntity. */
  dx = nx - *(const float *)(tr + 0x50);
  dy = ny - *(const float *)(tr + 0x54);
  dz = nz - *(const float *)(tr + 0x58);

  if (phys) {
    const uint8_t *body = *(const uint8_t *const *)(phys + 0x78);
    has_phys = 1;
    if (body) {
      in_bullet = (*(void *const *)(body + 0xc8) != NULL);
      body_flag0 = ((body[0xe8] & 1u) != 0);
      want_active = (phys[0xa4] != 0) &&
                    ((*(const uint16_t *)(phys + 0xa6) != 0) ||
                     (ent[0x1c4] == 0) ||
                     (phys[0xa5] != 0)) &&
                    !has_parent;
    }
  }
  return sj_srv_dir_setpos_is_leaf_safe_v2(ent_reg, em_sleep, has_parent,
                                           has_plat_children, dx, dy, dz,
                                           has_phys, in_bullet, want_active, body_flag0);
}

/* v1.1.7 (Verifier #3): Mandatory leaf-C zero-Lua-reentry guard for
   Transform:SetRotation (srv 0x089930 / cli 0x094de0) and SetFacingModel
   (srv 0x08a140 / cli 0x095590 -> SetRotation).
   Three Lua re-entry paths exist inside cTransformComponent::SetRotation:
     1. ent->mPlatformChildren [ent+0xb0..ent+0xb8] non-empty ->
        cPhysicsComponent::OffsetPosition -> UpdateActiveState -> OnPhysicsSleep
     2. ent->mPlatformChildren [ent+0xb0..ent+0xb8] non-empty ->
        cTransformComponent::OffsetPosition -> UpdateEntityPosition -> OnEntityWake/Sleep
     3. ent's cPhysicsComponent (cached at tr+0x28) -> cPhysicsComponent::SetRotation ->
        WakePhysicsWaker (srv 0x09acb0 / cli 0x0a65d0) -> cPhysicsWaker -> OnPhysicsWake
        (only when phys->mWaker [phys+0x20] != NULL && waker->mEnabled [waker+0x50] != 0).
   Safe entities (empty mPlatformChildren and no enabled cPhysicsWaker) stay on
   the fast Direct-Bridge leaf path with zero FP overhead. */
SJ_SRV_API int sj_srv_dir_setrot_is_leaf_safe(int has_platform_children,
                                              int has_phys,
                                              int phys_vel_safe)
{
  if (has_platform_children)
    return 0;
  if (has_phys && !phys_vel_safe)
    return 0;
  return 1;
}

static inline int sj_srv_setrot_safe(const uint8_t *tr)
{
  const uint8_t *ent = tr ? *(const uint8_t *const *)(tr + 0x18) : NULL;
  const uint8_t *phys;
  int has_plat_children, has_phys, vel_safe;
  if (!ent) return 0;
  has_plat_children = (*(void *const *)(ent + 0xb0) != *(void *const *)(ent + 0xb8)) ? 1 : 0;
  phys = *(const uint8_t *const *)(tr + 0x28);
  has_phys = (phys != NULL) ? 1 : 0;
  vel_safe = phys ? sj_srv_phys_vel_safe(phys) : 1;
  return sj_srv_dir_setrot_is_leaf_safe(has_plat_children, has_phys, vel_safe);
}

/* --- Opt 16 shared scalar NetVar apply kernels --- */
SJ_SRV_API int sj_srv_nv_apply_f32(uint8_t *nv, float v, int is_local)
{
  if (is_local) {
    uint8_t fl = nv[0x08];
    *(float *)(nv + 0x40) = v;
    if (fl != 0x0bu)
      nv[0x08] = (uint8_t)(fl | 0x0cu);
    return 0;
  }
  if (*(float *)(nv + 0x40) != v) {
    *(float *)(nv + 0x40) = v;
    return 1;
  }
  return (nv[0x08] & 0x04u) ? 1 : 0;
}

SJ_SRV_API int sj_srv_nv_apply_u8(uint8_t *nv, uint8_t v, int is_local)
{
  if (is_local) {
    uint8_t fl = nv[0x08];
    nv[0x40] = v;
    if (fl != 0x0bu)
      nv[0x08] = (uint8_t)(fl | 0x0cu);
    return 0;
  }
  if (nv[0x40] != v) {
    nv[0x40] = v;
    return 1;
  }
  return (nv[0x08] & 0x04u) ? 1 : 0;
}

SJ_SRV_API int sj_srv_nv_apply_u16(uint8_t *nv, uint16_t v, int is_local)
{
  if (is_local) {
    uint8_t fl = nv[0x08];
    *(uint16_t *)(nv + 0x40) = v;
    if (fl != 0x0bu)
      nv[0x08] = (uint8_t)(fl | 0x0cu);
    return 0;
  }
  if (*(uint16_t *)(nv + 0x40) != v) {
    *(uint16_t *)(nv + 0x40) = v;
    return 1;
  }
  return (nv[0x08] & 0x04u) ? 1 : 0;
}

SJ_SRV_API int sj_srv_nv_apply_u32(uint8_t *nv, uint32_t v, int is_local)
{
  if (is_local) {
    uint8_t fl = nv[0x08];
    *(uint32_t *)(nv + 0x40) = v;
    if (fl != 0x0bu)
      nv[0x08] = (uint8_t)(fl | 0x0cu);
    return 0;
  }
  if (*(uint32_t *)(nv + 0x40) != v) {
    *(uint32_t *)(nv + 0x40) = v;
    return 1;
  }
  return (nv[0x08] & 0x04u) ? 1 : 0;
}

static inline void sj_srv_nv_mark_dirty(void *nv)
{
  typedef void (*nv_dirty_fn)(void *nv);
  ((nv_dirty_fn)(g_srv_base + g_srv_rvas->nv.mark_dirty))(nv);
}

/* --- Wave 2 Entity leaves (+9 -> 15) --- */
static int32_t sj_srv_dir_ent_show(void *proxy)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent) ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ent_set_vis))(ent, 1);
  return 0;
}

static int32_t sj_srv_dir_ent_hide(void *proxy)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent) ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ent_set_vis))(ent, 0);
  return 0;
}

static int32_t sj_srv_dir_ent_set_cansleep(void *proxy, int32_t val)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent) ent[0x1c6] = (val && ent[0x1cb] != 0) ? 1 : 0;
  return 0;
}

static int32_t sj_srv_dir_ent_set_clickable(void *proxy, int32_t val)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent) ent[0x1c7] = val ? 1 : 0;
  return 0;
}

static int32_t sj_srv_dir_ent_set_aabb(void *proxy, double hw, double hh)
{
  typedef void (*fn_t)(void *, float, float);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent) ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ent_set_aabb))(ent, (float)hw, (float)hh);
  return 0;
}

static int32_t sj_srv_dir_ent_set_prefab(void *proxy, const char *s)
{
  typedef void (*fn_t)(void *, const char *);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent && s) ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ent_set_prefab))(ent, s);
  return 0;
}

static int32_t sj_srv_dir_ent_set_pristine(void *proxy)
{
  typedef void (*fn_t)(void *);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent) ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ent_set_pristine))(ent);
  return 0;
}

static int32_t sj_srv_dir_ent_add_tag(void *proxy, const char *s)
{
  typedef void (*hs_fn)(SjMsvcHashedString *, const char *);
  typedef void (*add_fn)(void *, const SjMsvcHashedString *);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent && s) {
    SjMsvcHashedString hs;
    hs.hash = 0;
    hs.pad04 = 0;
    hs.debug_str = *(const char *const *)(g_srv_base + g_srv_rvas->direct.g_empty_debug_str);
    ((hs_fn)(g_srv_base + g_srv_rvas->direct.fn_hs_intern))(&hs, s);
    ((add_fn)(g_srv_base + g_srv_rvas->direct.fn_ent_add_tag))(ent, &hs);
  }
  return 0;
}

static int32_t sj_srv_dir_ent_remove_tag(void *proxy, uint32_t hash)
{
  typedef void (*rem_fn)(void *, const SjMsvcHashedString *);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent) {
    SjMsvcHashedString hs = { hash, 0, NULL };
    ((rem_fn)(g_srv_base + g_srv_rvas->direct.fn_ent_remove_tag))(ent, &hs);
  }
  return 0;
}

/* --- Wave 2 Transform leaves (+11 -> 16) --- */
static int32_t sj_srv_dir_tr_set_pos(void *proxy, double x, double y, double z)
{
  typedef void (*p_setpos_fn)(void *, const float[3], uint8_t);
  typedef void (*t_setpos_fn)(void *, const float[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t *phys;
  float pos[3];
  if (!comp) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  if (!isfinite(pos[0]) || !isfinite(pos[1]) || !isfinite(pos[2]))
    return -1; /* let stock log NaN/Inf warning */
  phys = *(uint8_t **)(comp + 0x28);
  if (!sj_srv_setpos_safe(comp, phys, pos[0], pos[1], pos[2]))
    return -1; /* Opt 64A: potential Lua wake/sleep callback -> deopt */
  if (phys)
    ((p_setpos_fn)(g_srv_base + g_srv_rvas->direct.fn_phys_set_pos))(phys, pos, 1);
  else
    ((t_setpos_fn)(g_srv_base + g_srv_rvas->direct.fn_tr_set_pos))(comp, pos);
  return 0;
}

static int32_t sj_srv_dir_tr_set_rot(void *proxy, double deg)
{
  typedef void (*fn_t)(void *, float, uint8_t, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  if (!sj_srv_setrot_safe(comp))
    return -1; /* v1.1.7: platform children or enabled cPhysicsWaker -> deopt */
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_tr_set_rot))(comp, (float)deg, 1, 1);
  return 0;
}

static int32_t sj_srv_dir_tr_set_scale(void *proxy, double x, double y, double z)
{
  typedef void (*fn_t)(void *, const float[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float s[3];
  if (!comp) return -1;
  s[0] = (float)x; s[1] = (float)y; s[2] = (float)z;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_tr_set_scale))(comp, s);
  return 0;
}

static int32_t sj_srv_dir_tr_get_facing(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const int32_t *)(comp + 0x190));
  return 1;
}

static int32_t sj_srv_dir_tr_get_facing_rot(void *proxy, double *out)
{
  typedef int32_t (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((fn_t)(g_srv_base + g_srv_rvas->direct.fn_tr_get_facingrot))(comp);
  return 1;
}

static int32_t sj_srv_dir_tr_set_facing_model(void *proxy, int32_t mode)
{
  typedef void (*fn_t)(void *, int32_t, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  /* Exact match to cTransformComponent::SetFacingModel (srv 0x08a140 / cli 0x095590):
     when is_override == 0 and mFacingModel (+0x194) == mode, it returns immediately. */
  if (*(const int32_t *)(comp + 0x194) == mode)
    return 0;
  if (!sj_srv_setrot_safe(comp))
    return -1; /* SetFacingModel calls SetRotation -> platform children / cPhysicsWaker */
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_tr_set_facingmodel))(comp, mode, 0);
  return 0;
}
static int32_t sj_srv_dir_tr_set_nofaced(void *p)    { return sj_srv_dir_tr_set_facing_model(p, 4); }
static int32_t sj_srv_dir_tr_set_twofaced(void *p)   { return sj_srv_dir_tr_set_facing_model(p, 0); }
static int32_t sj_srv_dir_tr_set_fourfaced(void *p)  { return sj_srv_dir_tr_set_facing_model(p, 1); }
static int32_t sj_srv_dir_tr_set_sixfaced(void *p)   { return sj_srv_dir_tr_set_facing_model(p, 2); }
static int32_t sj_srv_dir_tr_set_eightfaced(void *p) { return sj_srv_dir_tr_set_facing_model(p, 3); }

static int32_t sj_srv_dir_tr_clr_hist(void *proxy)
{
  typedef void (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_tr_clr_hist))(comp);
  return 0;
}

/* --- Wave 2 Physics leaves (+24 -> 32) --- */
static int32_t sj_srv_dir_phys_get_height(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x38));
  return 1;
}

static int32_t sj_srv_dir_phys_set_mvel(void *proxy, double x, double y, double z)
{
  typedef void (*fn_t)(void *, const float[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float v[3];
  if (!comp || !sj_srv_phys_vel_safe(comp)) return -1;
  v[0] = (float)x; v[1] = (float)y; v[2] = (float)z;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_mvel))(comp, v);
  return 0;
}

static int32_t sj_srv_dir_phys_set_mvelovr(void *proxy, double x, double y, double z)
{
  typedef void (*fn_t)(void *, const float[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float v[3];
  if (!comp || !sj_srv_phys_vel_safe(comp)) return -1;
  v[0] = (float)x; v[1] = (float)y; v[2] = (float)z;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_mvelovr))(comp, v);
  return 0;
}

static int32_t sj_srv_dir_phys_clr_mvelovr(void *proxy)
{
  typedef void (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp || !sj_srv_phys_vel_safe(comp)) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_clr_mvelovr))(comp);
  return 0;
}

static int32_t sj_srv_dir_phys_set_vel(void *proxy, double x, double y, double z)
{
  typedef void (*fn_t)(void *, const float[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float v[3];
  if (!comp || !sj_srv_phys_vel_safe(comp)) return -1;
  v[0] = (float)x; v[1] = (float)y; v[2] = (float)z;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_vel))(comp, v);
  return 0;
}

static int32_t sj_srv_dir_phys_stop(void *proxy)
{
  typedef void (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp || !sj_srv_phys_vel_safe(comp)) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_stop))(comp);
  return 0;
}

static int32_t sj_srv_dir_phys_set_damping(void *proxy, double d)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp || !sj_srv_phys_vel_safe(comp)) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_damp))(comp, (float)d);
  return 0;
}

static int32_t sj_srv_dir_phys_teleport(void *proxy, double x, double y, double z)
{
  typedef void (*setpos_fn)(void *, const float[3], uint8_t);
  typedef void (*clrh_fn)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t *tr;
  float pos[3];
  if (!comp) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  if (!isfinite(pos[0]) || !isfinite(pos[1]) || !isfinite(pos[2]))
    return -1; /* Opt 64A: let stock handle NaN/Inf safely */
  tr = *(uint8_t **)(comp + 0x28);
  if (!sj_srv_setpos_safe(tr, comp, pos[0], pos[1], pos[2]))
    return -1; /* Opt 64A */
  ((setpos_fn)(g_srv_base + g_srv_rvas->direct.fn_phys_set_pos))(comp, pos, 1);
  ((clrh_fn)(g_srv_base + g_srv_rvas->direct.fn_phys_clr_hist))(comp);
  return 0;
}

static int32_t sj_srv_dir_phys_set_cmask1(void *proxy, int32_t m)
{
  typedef void (*fn_t)(void *, uint16_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_cmask))(comp, (uint16_t)m);
  return 0;
}

static int32_t sj_srv_dir_phys_coll_with(void *proxy, int32_t m)
{
  typedef void (*fn_t)(void *, uint16_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_cmask))(
      comp, (uint16_t)(*(const uint16_t *)(comp + 0xac) | (uint16_t)m));
  return 0;
}

static int32_t sj_srv_dir_phys_clr_collwith(void *proxy, int32_t m)
{
  typedef void (*fn_t)(void *, uint16_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_cmask))(
      comp, (uint16_t)(*(const uint16_t *)(comp + 0xac) & (uint16_t)(~m)));
  return 0;
}

static int32_t sj_srv_dir_phys_clr_cmask(void *proxy)
{
  typedef void (*fn_t)(void *, uint16_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_cmask))(comp, 0);
  return 0;
}

static int32_t sj_srv_dir_phys_set_cgroup(void *proxy, int32_t g)
{
  typedef void (*fn_t)(void *, uint16_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_cgroup))(comp, (uint16_t)g);
  return 0;
}

static int32_t sj_srv_dir_phys_set_mass(void *proxy, double m)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_mass))(comp, (float)m);
  return 0;
}

static int32_t sj_srv_dir_phys_set_tmass0(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_tmass0))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_phys_set_collides(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_collides))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_phys_set_active(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t en = b ? 1u : 0u;
  int has_body, in_world, want_after, act;
  if (!comp) return -1;
  if (comp[0xa4] == en)
    return 0; /* Exact match to SetActive +0x04: unchanged active flag is a no-op! */
  has_body = (*(void *const *)(comp + 0x78) != NULL);
  if (!has_body) {
    ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_active))(comp, en);
    return 0;
  }
  if (!g_srv_phys_update_active_hooked)
    return -1;
  in_world = sj_srv_phys_is_in_world_now(comp);
  /* Predict want_after without mutating comp[0xa4] permanently. */
  {
    uint8_t saved = comp[0xa4];
    comp[0xa4] = en;
    want_after = sj_srv_phys_should_be_active(comp);
    comp[0xa4] = saved;
  }
  act = sj_srv_phys_direct_action_decide(1, in_world, want_after, 1,
                                         (want_after && !in_world)
                                             ? sj_srv_phys_can_skip_wake_readonly(comp)
                                             : 0);
  if (act < 0)
    return -1;
  g_srv_phys_in_direct_bridge = 1;
  if (act == 1) g_srv_phys_suppress_wake_lua = 1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_active))(comp, en);
  g_srv_phys_suppress_wake_lua = 0;
  g_srv_phys_in_direct_bridge = 0;
  return 0;
}

static int32_t sj_srv_dir_phys_set_dontrem(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t en = b ? 1u : 0u;
  int has_body, in_world, want_after, act;
  if (!comp) return -1;
  has_body = (*(void *const *)(comp + 0x78) != NULL);
  if (!has_body) {
    ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_dontrem))(comp, en);
    return 0;
  }
  if (!g_srv_phys_update_active_hooked)
    return -1;
  in_world = sj_srv_phys_is_in_world_now(comp);
  {
    uint8_t saved = comp[0xa5];
    comp[0xa5] = en;
    want_after = sj_srv_phys_should_be_active(comp);
    comp[0xa5] = saved;
  }
  act = sj_srv_phys_direct_action_decide(1, in_world, want_after, 1,
                                         (want_after && !in_world)
                                             ? sj_srv_phys_can_skip_wake_readonly(comp)
                                             : 0);
  if (act < 0)
    return -1;
  g_srv_phys_in_direct_bridge = 1;
  if (act == 1) g_srv_phys_suppress_wake_lua = 1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_dontrem))(comp, en);
  g_srv_phys_suppress_wake_lua = 0;
  g_srv_phys_in_direct_bridge = 0;
  return 0;
}

static int32_t sj_srv_dir_phys_set_frict(void *proxy, double f)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_frict))(comp, (float)f);
  return 0;
}

static int32_t sj_srv_dir_phys_set_restit(void *proxy, double r)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_restit))(comp, (float)r);
  return 0;
}

static int32_t sj_srv_dir_phys_clr_hist(void *proxy)
{
  typedef void (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_clr_hist))(comp);
  return 0;
}

/* Opt 64A / Opt 61B: Guarded Direct-Bridge for Physics::SetSphere/SetCapsule/
   SetCylinder (cPhysicsComponent::SetShape). Transitive disassembly proof on
   both Build 765779 Win64 EXEs: UpdateActiveState (srv 0x09a040 / cli 0x0a5850)
   is the ONLY Lua-reaching callee. Prove zero Lua re-entry BEFORE calling
   SetShape and suppress notify_lua only when OnPhysicsWake is proven a no-op! */
static int32_t sj_srv_dir_phys_set_shape_guarded(void *proxy, int32_t shape_type,
                                                 double r, double h)
{
  typedef void (*fn_t)(void *, int32_t, float, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  const uint8_t *old_body;
  int notify_lua, want_after, act;
  if (!comp || !g_srv_phys_update_active_hooked)
    return -1;
  old_body = *(const uint8_t *const *)(comp + 0x78);
  /* Exact match to SetShape (+0x163..+0x181):
     notify_lua = (old_body == NULL || old_body->m_broadphaseHandle != NULL). */
  notify_lua = (!old_body || *(void *const *)(old_body + 0xc8) != NULL) ? 1 : 0;
  want_after = sj_srv_phys_should_be_active(comp);
  /* Newly created btRigidBody has m_broadphaseHandle == NULL (in_world == 0). */
  act = sj_srv_phys_direct_action_decide(1, 0, want_after, notify_lua,
                                         (want_after && notify_lua)
                                             ? sj_srv_phys_can_skip_wake_readonly(comp)
                                             : 0);
  if (act < 0)
    return -1;
  g_srv_phys_in_direct_bridge = 1;
  if (act == 1) g_srv_phys_suppress_wake_lua = 1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_phys_set_shape))(
      comp, shape_type, (float)r, (float)h);
  g_srv_phys_suppress_wake_lua = 0;
  g_srv_phys_in_direct_bridge = 0;
  return 0;
}

static int32_t sj_srv_dir_phys_set_sphere(void *proxy, double r)
{
  return sj_srv_dir_phys_set_shape_guarded(proxy, 2, r, 0.0);
}

static int32_t sj_srv_dir_phys_set_capsule(void *proxy, double r, double h)
{
  return sj_srv_dir_phys_set_shape_guarded(proxy, 1, r, h);
}

static int32_t sj_srv_dir_phys_set_cylinder(void *proxy, double r, double h)
{
  return sj_srv_dir_phys_set_shape_guarded(proxy, 3, r, h);
}

/* --- Wave 2/4 AnimState leaves --- */
static int32_t sj_srv_dir_anim_play_r26(void *proxy, const char *anim, int32_t loop)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { 0, 0, NULL };
  if (!comp) return -1;
  hs.hash = sj_srv_strptr_klei_hash(anim);
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_play))(comp, &hs, loop ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_anim_push2(void *proxy, uint32_t hash, int32_t loop)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_push))(comp, &hs, loop ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_anim_set_build(void *proxy, uint32_t hash)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_build))(comp, &hs);
  return 0;
}

static int32_t sj_srv_dir_anim_build_has_sym(void *proxy, uint32_t hash)
{
  typedef uint8_t (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_buildhassym))(comp, &hs) ? 1 : 0;
}

static int32_t sj_srv_dir_anim_set_bank(void *proxy, uint32_t hash)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_bank))(comp, &hs);
  return 0;
}

static int32_t sj_srv_dir_anim_set_bank_play(void *proxy, uint32_t bank_h, uint32_t anim_h)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *, const SjMsvcHashedString *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hb = { bank_h, 0, NULL };
  SjMsvcHashedString ha = { anim_h, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_bankplay))(comp, &hb, &ha, 0);
  return 0;
}

static int32_t sj_srv_dir_anim_set_layer(void *proxy, int32_t layer)
{
  typedef void (*fn_t)(void *, int32_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_layer))(comp, layer);
  return 0;
}

static int32_t sj_srv_dir_anim_get_layer(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t *anim;
  if (!comp) return -1;
  anim = *(uint8_t **)(comp + 0xf0);
  if (!anim) return -1;
  out[0] = (double)(*(const int32_t *)(anim + 0x4c));
  return 1;
}

static int32_t sj_srv_dir_anim_set_scale(void *proxy, double sx, double sy)
{
  typedef void (*fn_t)(void *, const float[2]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float s[2];
  if (!comp) return -1;
  s[0] = (float)sx; s[1] = (float)sy;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_scale))(comp, s);
  return 0;
}

static int32_t sj_srv_dir_anim_set_dtest(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_dtest))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_anim_set_dwrite(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_dwrite))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_anim_set_dbias(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_dbias))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_anim_hide(void *proxy, uint32_t hash)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_hide))(comp, &hs);
  return 0;
}

static int32_t sj_srv_dir_anim_show(void *proxy, uint32_t hash)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_show))(comp, &hs);
  return 0;
}

static int32_t sj_srv_dir_anim_hide_sym(void *proxy, uint32_t hash)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_hide_sym))(comp, &hs);
  return 0;
}

static int32_t sj_srv_dir_anim_show_sym(void *proxy, uint32_t hash)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_show_sym))(comp, &hs);
  return 0;
}

static int32_t sj_srv_dir_anim_pause(void *proxy)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_paused))(comp, 1);
  return 0;
}

static int32_t sj_srv_dir_anim_resume(void *proxy)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_paused))(comp, 0);
  return 0;
}

static int32_t sj_srv_dir_anim_set_pct(void *proxy, uint32_t hash, double pct)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_pct))(comp, &hs, (float)pct);
  return 0;
}

static int32_t sj_srv_dir_anim_set_hue(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_hue))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_anim_set_sat(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_sat))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_anim_set_bri(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_bri))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_anim_set_time(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_time))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_anim_set_frame(void *proxy, int32_t f)
{
  typedef void (*fn_t)(void *, int32_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_frame))(comp, f);
  return 0;
}

static int32_t sj_srv_dir_anim_clr_allsym(void *proxy)
{
  typedef void (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_clr_allsym))(comp);
  return 0;
}

static int32_t sj_srv_dir_anim_clr_sym(void *proxy, uint32_t hash)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_clr_sym))(comp, &hs);
  return 0;
}

static int32_t sj_srv_dir_anim_set_finoff(void *proxy, int32_t v)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  if (v > 7) v = 7;
  if (v < -7) v = -7;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_finoff))(comp, (uint8_t)(int8_t)v);
  return 0;
}

static int32_t sj_srv_dir_anim_set_sortord(void *proxy, int32_t v)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  if (v > 3) v = 3;
  if (v < -3) v = -3;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_sortord))(comp, (uint8_t)(int8_t)v);
  return 0;
}

static int32_t sj_srv_dir_anim_get_sortord(void *proxy, double *out)
{
  typedef int8_t (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t *anim;
  void *const *vtbl;
  if (!comp) return -1;
  anim = *(uint8_t **)(comp + 0xf0);
  if (!anim) return -1;
  vtbl = *(void *const *const *)anim;
  out[0] = (double)((fn_t)vtbl[2])(anim); /* +0x10 */
  return 1;
}

static int32_t sj_srv_dir_anim_set_orient1(void *proxy, int32_t o)
{
  typedef void (*fn_t)(void *, int32_t, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_orient))(comp, o, 0.0f);
  return 0;
}

static int32_t sj_srv_dir_anim_clr_bloom(void *proxy)
{
  typedef void (*fn_t)(void *, const char *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_bloom))(comp, NULL);
  return 0;
}

static int32_t sj_srv_dir_anim_set_bloom(void *proxy, const char *s)
{
  typedef void (*fn_t)(void *, const char *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp || !s) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_bloom))(comp, s);
  return 0;
}

static int32_t sj_srv_dir_anim_set_haunted(void *proxy, int32_t b)
{
  /* Build 765779 cAnimStateComponent::SetHaunted (srv 0x091820 / cli 0x09cbd0)
     takes float in xmm1 (1.0f / 0.0f), NOT uint8_t in edx (Verifier #3 Check A). */
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_haunted))(comp, b ? 1.0f : 0.0f);
  return 0;
}

static int32_t sj_srv_dir_anim_set_lightovr(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_lightovr))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_anim_set_floatp(void *proxy, double a, double b, double c)
{
  typedef void (*fn_t)(void *, const float[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float v[3];
  if (!comp) return -1;
  v[0] = (float)a; v[1] = (float)b; v[2] = (float)c;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_floatp))(comp, v);
  return 0;
}

static int32_t sj_srv_dir_anim_use_ptfilt(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_use_ptfilt))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_anim_get_curhash(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const uint32_t *)(comp + 0x30));
  return 1;
}

static int32_t sj_srv_dir_anim_get_bankhash(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const uint32_t *)(comp + 0x40));
  return 1;
}

static int32_t sj_srv_dir_anim_make_fdirty(void *proxy)
{
  typedef void (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_make_fdirty))(comp);
  return 0;
}

/* --- Wave 2 Network (+1), Map (+1), Sim (+3), NetworkProxy (9) leaves --- */
static int32_t sj_srv_dir_net_get_age(void *proxy, double *out)
{
  typedef uint8_t *(*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t *cli;
  if (!comp) return -1;
  cli = ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_net_get_client))(comp);
  out[0] = cli ? (double)(*(const uint16_t *)(cli + 0x246)) : 0.0;
  return 1;
}

static double sj_srv_dir_map_get_tile_xy(void *proxy, int32_t tx, int32_t ty)
{
  typedef uint16_t (*fn_t)(void *, int32_t, int32_t);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return 0.0;
  return (double)((fn_t)(g_srv_base + g_srv_rvas->direct.fn_map_get_tile_xy))(comp, tx, ty);
}

static int32_t sj_srv_dir_sim_get_statick(void *proxy, double *out)
{
  uint8_t *sim = *(uint8_t **)proxy;
  if (!sim) return -1;
  out[0] = (double)(*(const uint32_t *)(sim + 0xa0));
  return 1;
}

static int32_t sj_srv_dir_sim_get_timescale(void *proxy, double *out)
{
  uint8_t *sim = *(uint8_t **)proxy;
  if (!sim) return -1;
  out[0] = (double)(*(const float *)(sim + 0x44));
  return 1;
}

static int32_t sj_srv_dir_sim_get_ambcol(void *proxy, double *out3)
{
  uint8_t *sim = *(uint8_t **)proxy;
  uint32_t rgba;
  if (!sim) return -1;
  rgba = *(const uint32_t *)(sim + 0x1cc);
  out3[0] = (double)(rgba & 0xffu);
  out3[1] = (double)((rgba >> 8) & 0xffu);
  out3[2] = (double)((rgba >> 16) & 0xffu);
  return 0;
}

static int32_t sj_srv_dir_np_is_server(void *proxy)
{
  const uint8_t *nm = *(const uint8_t *const *)(g_srv_base + g_srv_rvas->g_netmgr);
  (void)proxy;
  return (nm && nm[0x309] != 0) ? 1 : 0;
}

static int32_t sj_srv_dir_np_is_client(void *proxy)
{
  const uint8_t *nm = *(const uint8_t *const *)(g_srv_base + g_srv_rvas->g_netmgr);
  (void)proxy;
  return (nm && nm[0x308] != 0) ? 1 : 0;
}

static int32_t sj_srv_dir_np_const_true(void *proxy)
{
  (void)proxy;
  return 1;
}

static int32_t sj_srv_dir_np_const_false(void *proxy)
{
  (void)proxy;
  return 0;
}

static int32_t sj_srv_dir_np_client_is_hosting(void *proxy)
{
  const uint8_t *nm = *(const uint8_t *const *)(g_srv_base + g_srv_rvas->g_netmgr);
  (void)proxy;
  return (nm && *(void *const *)(nm + g_srv_rvas->np_is_hosting_off) != NULL) ? 1 : 0;
}

static inline const uint8_t *sj_srv_netmgr_listing(void)
{
  typedef const uint8_t *(*fn_t)(const void *);
  const void *nm = *(void *const *)(g_srv_base + g_srv_rvas->g_netmgr);
  if (!nm) return NULL;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_netmgr_listing))(nm);
}

static int32_t sj_srv_dir_np_get_pvp(void *proxy)
{
  const uint8_t *lst = sj_srv_netmgr_listing();
  (void)proxy;
  return (lst && lst[0x2de] != 0) ? 1 : 0;
}

static int32_t sj_srv_dir_np_get_srvded(void *proxy)
{
  const uint8_t *lst = sj_srv_netmgr_listing();
  (void)proxy;
  return (lst && lst[0x2dc] != 0) ? 1 : 0;
}

static int32_t sj_srv_dir_np_get_srvclihost(void *proxy)
{
  const uint8_t *lst = sj_srv_netmgr_listing();
  (void)proxy;
  return (lst && lst[0x2dd] != 0) ? 1 : 0;
}

static int32_t sj_srv_dir_np_get_maxplayers(void *proxy, double *out)
{
  const uint8_t *lst = sj_srv_netmgr_listing();
  (void)proxy;
  if (!lst) return -1;
  out[0] = (double)(*(const uint16_t *)(lst + 0x262));
  return 1;
}

/* --- Light (10), LightWatcher (4), DynamicShadow (2), MiniMapEntity (3), SoundEmitter (6), Follower (3) --- */
static int32_t sj_srv_dir_light_enable(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_light_enable))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_light_is_enabled(void *proxy)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  return (comp[0x34] != 0) ? 1 : 0;
}

static int32_t sj_srv_dir_light_set_rad(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_light_set_rad))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_light_get_rad(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x2c));
  return 1;
}

static int32_t sj_srv_dir_light_set_falloff(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_light_set_falloff))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_light_get_falloff(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x24));
  return 1;
}

static int32_t sj_srv_dir_light_set_intens(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_light_set_intens))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_light_get_intens(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)(*(const float *)(comp + 0x28));
  return 1;
}

static int32_t sj_srv_dir_light_set_colour(void *proxy, double r, double g, double b)
{
  typedef void (*col_ctor_fn)(uint32_t *, float, float, float, float);
  typedef void (*setcol_fn)(void *, const uint32_t *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint32_t col = 0;
  if (!comp) return -1;
  ((col_ctor_fn)(g_srv_base + g_srv_rvas->direct.fn_color4_ctor))(&col, (float)r, (float)g, (float)b, 1.0f);
  ((setcol_fn)(g_srv_base + g_srv_rvas->direct.fn_light_set_colour))(comp, &col);
  return 0;
}

static int32_t sj_srv_dir_light_en_climod(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_light_en_climod))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_lw_is_in_light(void *proxy)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  return (comp[0x20] != 0) ? 1 : 0;
}

static int32_t sj_srv_dir_lw_time_in_light(void *proxy, double *out)
{
  typedef float (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((fn_t)(g_srv_base + g_srv_rvas->direct.fn_lw_time_in_light))(comp);
  return 1;
}

static int32_t sj_srv_dir_lw_time_in_dark(void *proxy, double *out)
{
  typedef float (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((fn_t)(g_srv_base + g_srv_rvas->direct.fn_lw_time_in_dark))(comp);
  return 1;
}

static int32_t sj_srv_dir_ds_set_size(void *proxy, double w, double h)
{
  typedef void (*fn_t)(void *, float, float);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ds_set_size))(comp, (float)w, (float)h);
  return 0;
}

static int32_t sj_srv_dir_ds_enable(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ds_enable))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_mm_set_icon(void *proxy, const char *s)
{
  typedef void (*fn_t)(void *, const char *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp || !s) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_mm_set_icon))(comp, s);
  return 0;
}

static int32_t sj_srv_dir_mm_set_prio(void *proxy, int32_t p)
{
  typedef void (*fn_t)(void *, int32_t);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_mm_set_prio))(comp, p);
  return 0;
}

static int32_t sj_srv_dir_mm_set_enabled(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_mm_set_enabled))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_snd_kill(void *proxy, uint32_t hash)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_snd_kill))(comp, &hs);
  return 0;
}

static int32_t sj_srv_dir_snd_killall(void *proxy)
{
  typedef void (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_snd_killall))(comp);
  return 0;
}

static int32_t sj_srv_dir_snd_play_r27(void *proxy, const char *ev_str,
                                       const char *name_str)
{
  typedef void (*fn1_t)(void *, const char *, const void *, float, uint8_t);
  typedef void (*fn2_t)(void *, const SjMsvcHashedString *, const char *, float, uint8_t);
  typedef void (*hs_ctor_t)(SjMsvcHashedString *, const char *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp || !ev_str) return -1;
  if (!name_str || name_str[0] == '\0') {
    ((fn1_t)(g_srv_base + g_srv_rvas->direct.fn_snd_play1))(comp, ev_str, NULL, 1.0f, 0u);
  } else {
    SjMsvcHashedString hs = { 0, 0, NULL };
    ((hs_ctor_t)(g_srv_base + g_srv_rvas->direct.fn_hs_ctor))(&hs, name_str);
    ((fn2_t)(g_srv_base + g_srv_rvas->direct.fn_snd_play2))(comp, &hs, ev_str, 1.0f, 0u);
  }
  return 0;
}

static int32_t sj_srv_dir_snd_set_vol(void *proxy, uint32_t hash, double vol)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_snd_set_vol))(comp, &hs, (float)vol);
  return 0;
}

static int32_t sj_srv_dir_snd_playing(void *proxy, uint32_t hash)
{
  typedef uint8_t (*fn_t)(void *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { hash, 0, NULL };
  if (!comp) return -1;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_snd_playing))(comp, &hs) ? 1 : 0;
}

static int32_t sj_srv_dir_snd_set_mute(void *proxy, int32_t b)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_snd_set_mute))(comp, b ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_fol_set_offset(void *proxy, double x, double y, double z)
{
  typedef void (*fn_t)(void *, const float[3]);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float v[3];
  if (!comp) return -1;
  v[0] = (float)x; v[1] = (float)y; v[2] = (float)z;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_fol_set_offset))(comp, v);
  return 0;
}

static int32_t sj_srv_dir_fol_stop(void *proxy)
{
  /* STARVEJIT-N: Klei Follower:StopFollowing (srv 0x060d90 / cli 0x06bb80)
     invokes cFollowerComponent::FollowSymbol (srv 0x0aa4b0 / cli 0x0b5b20)
     with all 7 arguments: (comp, 0u, &empty_hs, Vector3::ZERO, 0u, 0u, 0u).
     empty_hs uses static "" so comp+0x28 never holds a dangling pointer. */
  typedef void (*fn_t)(void *, uint32_t, const SjMsvcHashedString *,
                       const float[3], uint8_t, uint8_t, uint16_t);
  static const SjMsvcHashedString empty_hs = { 0u, 0u, "" };
  static const float zero_vec3[3] = { 0.0f, 0.0f, 0.0f };
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_fol_stop))(
      comp, 0u, &empty_hs, zero_vec3, 0u, 0u, 0u);
  return 0;
}

static int32_t sj_srv_dir_fol_is_following(void *proxy)
{
  typedef uint8_t (*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_fol_is_following))(comp) ? 1 : 0;
}

/* --- Scalar NetVar Direct-Bridge leaves (10 classes x 3 = 30) --- */
SJ_SRV_API int32_t sj_srv_dir_nv_float_val(void *nv, double *out)
{
  out[0] = (double)(*(const float *)((const uint8_t *)nv + 0x40));
  return 1;
}
static int32_t sj_srv_dir_nv_float_set(void *nv, double v)
{
  if (sj_srv_nv_apply_f32((uint8_t *)nv, (float)v, 0))
    sj_srv_nv_mark_dirty(nv);
  return 0;
}
static int32_t sj_srv_dir_nv_float_set_local(void *nv, double v)
{
  sj_srv_nv_apply_f32((uint8_t *)nv, (float)v, 1);
  return 0;
}

SJ_SRV_API int32_t sj_srv_dir_nv_u8_val(void *nv, double *out)
{
  out[0] = (double)(*((const uint8_t *)nv + 0x40));
  return 1;
}
static int32_t sj_srv_dir_nv_u8_set(void *nv, int32_t v)
{
  if (sj_srv_nv_apply_u8((uint8_t *)nv, (uint8_t)v, 0))
    sj_srv_nv_mark_dirty(nv);
  return 0;
}
static int32_t sj_srv_dir_nv_u8_set_local(void *nv, int32_t v)
{
  sj_srv_nv_apply_u8((uint8_t *)nv, (uint8_t)v, 1);
  return 0;
}

static int32_t sj_srv_dir_nv_s16_val(void *nv, double *out)
{
  out[0] = (double)(*(const int16_t *)((const uint8_t *)nv + 0x40));
  return 1;
}
static int32_t sj_srv_dir_nv_u16_val(void *nv, double *out)
{
  out[0] = (double)(*(const uint16_t *)((const uint8_t *)nv + 0x40));
  return 1;
}
static int32_t sj_srv_dir_nv_u16_set(void *nv, int32_t v)
{
  if (sj_srv_nv_apply_u16((uint8_t *)nv, (uint16_t)v, 0))
    sj_srv_nv_mark_dirty(nv);
  return 0;
}
static int32_t sj_srv_dir_nv_u16_set_local(void *nv, int32_t v)
{
  sj_srv_nv_apply_u16((uint8_t *)nv, (uint16_t)v, 1);
  return 0;
}

static int32_t sj_srv_dir_nv_s32_val(void *nv, double *out)
{
  out[0] = (double)(*(const int32_t *)((const uint8_t *)nv + 0x40));
  return 1;
}
static int32_t sj_srv_dir_nv_u32_val(void *nv, double *out)
{
  out[0] = (double)(*(const uint32_t *)((const uint8_t *)nv + 0x40));
  return 1;
}
static int32_t sj_srv_dir_nv_u32_set(void *nv, double v)
{
  uint32_t u = (uint32_t)(int64_t)v;
  if (sj_srv_nv_apply_u32((uint8_t *)nv, u, 0))
    sj_srv_nv_mark_dirty(nv);
  return 0;
}
static int32_t sj_srv_dir_nv_u32_set_local(void *nv, double v)
{
  uint32_t u = (uint32_t)(int64_t)v;
  sj_srv_nv_apply_u32((uint8_t *)nv, u, 1);
  return 0;
}

SJ_SRV_API int32_t sj_srv_dir_nv_bool_val(void *nv)
{
  return (*((const uint8_t *)nv + 0x40) != 0) ? 1 : 0;
}
static int32_t sj_srv_dir_nv_bool_set(void *nv, int32_t v)
{
  if (sj_srv_nv_apply_u8((uint8_t *)nv, v ? 1 : 0, 0))
    sj_srv_nv_mark_dirty(nv);
  return 0;
}
static int32_t sj_srv_dir_nv_bool_set_local(void *nv, int32_t v)
{
  sj_srv_nv_apply_u8((uint8_t *)nv, v ? 1 : 0, 1);
  return 0;
}

static int32_t sj_srv_dir_nv_hash_set(void *nv, uint32_t h)
{
  uint8_t *p = (uint8_t *)nv;
  if (*(uint32_t *)(p + 0x40) != h) {
    *(uint32_t *)(p + 0x40) = h;
    *(void **)(p + 0x48) = NULL;
    sj_srv_nv_mark_dirty(nv);
  } else if (p[0x08] & 0x04u) {
    sj_srv_nv_mark_dirty(nv);
  }
  return 0;
}
static int32_t sj_srv_dir_nv_hash_set_local(void *nv, uint32_t h)
{
  uint8_t *p = (uint8_t *)nv;
  uint8_t fl = p[0x08];
  *(uint32_t *)(p + 0x40) = h;
  *(void **)(p + 0x48) = NULL;
  if (fl != 0x0bu)
    p[0x08] = (uint8_t)(fl | 0x0cu);
  return 0;
}

/* Wave 3 Direct-Bridge (+26 verified zero-Lua-reentry C++ leaf wrappers) */
static int32_t sj_srv_dir_lw_set_lthresh(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return 0;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_lw_set_lthresh))(comp, (float)v);
  return 0;
}
static int32_t sj_srv_dir_lw_set_dthresh(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return 0;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_lw_set_dthresh))(comp, (float)v);
  return 0;
}
static int32_t sj_srv_dir_lw_set_mthresh(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return 0;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_lw_set_mthresh))(comp, (float)v);
  return 0;
}
static int32_t sj_srv_dir_light_get_calcrad(void *proxy, double *out)
{
  const uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return 0;
  out[0] = (double)(*(const float *)(comp + 0x20));
  return 1;
}
static int32_t sj_srv_dir_light_get_colour(void *proxy, double *out3)
{
  const uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out3[0] = (double)((float)comp[0x30] / 255.0f);
  out3[1] = (double)((float)comp[0x31] / 255.0f);
  out3[2] = (double)((float)comp[0x32] / 255.0f);
  return 0;
}
static int32_t sj_srv_dir_light_get_dissr(void *proxy)
{
  const uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return 2;
  return (comp[0x35] != 0u) ? 1 : 0;
}
static int32_t sj_srv_dir_light_set_dissr(void *proxy, int32_t b)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t v = (uint8_t)(b ? 1u : 0u);
  if (!comp) return 0;
  /* Exact match 0x038060: if (comp[0x35] != v) { comp[0x38] ^= 0x40; comp[0x35] = v; } */
  if (comp[0x35] != v) {
    comp[0x38] ^= 0x40u;
    comp[0x35] = v;
  }
  return 0;
}
static int32_t sj_srv_dir_mm_set_canucache(void *proxy, int32_t b)
{
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  /* Exact match 0x066120 -> 0x038950 */
  comp[0x3e] = (uint8_t)(b ? 1u : 0u);
  return 0;
}
static int32_t sj_srv_dir_mm_set_isproxy(void *proxy, int32_t b)
{
  uint8_t *comp = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!comp) return -1;
  /* Exact match 0x066150 -> 0x038960 */
  comp[0x3f] = (uint8_t)(b ? 1u : 0u);
  return 0;
}
static int32_t sj_srv_dir_mm_set_alwoutvrs(void *proxy, int32_t b)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t v = (uint8_t)(b ? 1u : 0u);
  if (!comp) return 0;
  /* Exact match 0x066d50 -> 0x038970 */
  if (comp[0x3d] != v) {
    comp[0x3a] |= 0x20u;
    comp[0x3d] = v;
  }
  return 0;
}
static int32_t sj_srv_dir_mm_get_alwoutvrs(void *proxy)
{
  const uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return 2;
  return (comp[0x3d] != 0u) ? 1 : 0;
}
static int32_t sj_srv_dir_snd_overvolmult(void *proxy, double v)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return 0;
  /* Exact match 0x07cc40 -> 0x08bfa0 (MSVC offset 0x90) */
  *(float *)(comp + 0x90) = (float)v;
  return 0;
}
static int32_t sj_srv_dir_gc_on_creep(void *proxy, double x, double y, double z)
{
  typedef uint8_t (*fn_t)(void *, const float *);
  void *gc = *(void **)((uint8_t *)proxy + 0x08);
  float pos[3];
  if (!gc) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_gc_on_creep))(gc, pos) ? 1 : 0;
}
static int32_t sj_srv_dir_rm_is_on_road(void *proxy, double x, double y, double z)
{
  typedef uint8_t (*fn_t)(void *, const float *);
  void *rm = *(void **)((uint8_t *)proxy + 0x08);
  float pos[3];
  if (!rm) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_rm_is_on_road))(rm, pos) ? 1 : 0;
}
static int32_t sj_srv_dir_pf_has_wall(void *proxy, double x, double y, double z)
{
  typedef void (*w2t_fn)(void *, const float *, int32_t *);
  typedef uint8_t (*hw_fn)(void *, const int32_t *);
  void *pf = *(void **)((uint8_t *)proxy + 0x08);
  float pos[3];
  int32_t tile[2] = {0, 0};
  if (!pf) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  ((w2t_fn)(g_srv_base + g_srv_rvas->proxies.pf_world_to_tile))(pf, pos, tile);
  return ((hw_fn)(g_srv_base + g_srv_rvas->direct.fn_pf_has_wall))(pf, tile) ? 1 : 0;
}
static int32_t sj_srv_dir_pf_get_status(void *proxy, int32_t handle, double *out)
{
  typedef uint8_t (*fn_t)(void *, int32_t, int32_t *);
  void *pf = *(void **)((uint8_t *)proxy + 0x08);
  int32_t st = 2;
  if (!pf) return -1;
  if (!((fn_t)(g_srv_base + g_srv_rvas->direct.fn_pf_get_status))(pf, handle, &st))
    return 0;
  out[0] = (double)st;
  return 1;
}
static int32_t sj_srv_dir_pf_kill_search(void *proxy, int32_t handle)
{
  typedef void (*fn_t)(void *, int32_t);
  void *pf = *(void **)((uint8_t *)proxy + 0x08);
  if (!pf) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_pf_kill_search))(pf, handle);
  return 0;
}
static int32_t sj_srv_dir_map_is_notvalid(void *proxy, double x, double y, double z)
{
  typedef uint8_t (*fn_t)(void *, const float *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float pos[3];
  if (!comp) return 2;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_map_is_notvalid))(comp, pos) ? 1 : 0;
}
static double sj_srv_dir_map_get_nodeid_pt(void *proxy, double x, double y, double z)
{
  typedef uint16_t (*fn_t)(void *, const float *);
  void *map = *(void **)((uint8_t *)proxy + 0x08);
  float pos[3];
  if (!map) return 0.0;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  return (double)((fn_t)(g_srv_base + g_srv_rvas->direct.fn_map_get_nodeid_pt))(map, pos);
}
static double sj_srv_dir_map_get_tilenode(void *proxy, int32_t tx, int32_t ty)
{
  typedef uint16_t (*fn_t)(void *, int32_t, int32_t);
  void *map = *(void **)((uint8_t *)proxy + 0x08);
  if (!map) return 0.0;
  return (double)((fn_t)(g_srv_base + g_srv_rvas->direct.fn_map_get_tilenode))(map, tx, ty);
}
static double sj_srv_dir_map_get_island(void *proxy, double x, double y, double z)
{
  (void)proxy; (void)x; (void)y; (void)z;
  return 127.0; /* Exact match 0x06d9f0: lua_pushinteger(L, 0x7f) */
}
static int32_t sj_srv_dir_net_get_uflags(void *proxy, double *out)
{
  typedef const uint8_t *(*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  const uint8_t *ct;
  if (!comp) return 0;
  ct = ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_net_get_client))(comp);
  out[0] = ct ? (double)ct[0x244] : 0.0;
  return 1;
}
static int32_t sj_srv_dir_net_is_admin(void *proxy)
{
  typedef const uint8_t *(*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  const uint8_t *ct;
  if (!comp) return 2;
  ct = ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_net_get_client))(comp);
  return (ct && ct[0x248] != 0u) ? 1 : 0;
}
static int32_t sj_srv_dir_net_is_consec(void *proxy)
{
  typedef const uint8_t *(*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  const uint8_t *ct;
  if (!comp) return 2;
  ct = ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_net_get_client))(comp);
  return (ct && ct[0x350] != 0u) ? 1 : 0;
}
static int32_t sj_srv_dir_net_is_friends(void *proxy)
{
  typedef const uint8_t *(*fn_t)(void *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  const uint8_t *ct;
  if (!comp) return 2;
  ct = ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_net_get_client))(comp);
  return (ct && ct[0x351] != 0u) ? 1 : 0;
}
static int32_t sj_srv_dir_net_is_borrowed(void *proxy)
{
  if (!sj_srv_comp_resolve(proxy)) return 2;
  return 0; /* Exact match 0x080400: lua_pushboolean(L, 0) */
}

/* --- Wave 4 Direct-Bridge leaves (+13 -> 229 total) --- */
static int32_t sj_srv_dir_ent_has_any_tag_r26(void *proxy, const char *s1,
                                              const char *s2, const char *s3)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  const SjMsvcTagSet *ts;
  if (!ent) return 0;
  ts = (const SjMsvcTagSet *)(ent + 0x150);
  if (ts->count == 0u) return 0;
  if (sj_srv_tagset_has_tag(ts->data, ts->count, sj_srv_strptr_klei_hash(s1)))
    return 1;
  if (s2 && sj_srv_tagset_has_tag(ts->data, ts->count, sj_srv_strptr_klei_hash(s2)))
    return 1;
  if (s3 && sj_srv_tagset_has_tag(ts->data, ts->count, sj_srv_strptr_klei_hash(s3)))
    return 1;
  return 0;
}

static int32_t sj_srv_dir_ent_has_all_tags_r26(void *proxy, const char *s1,
                                               const char *s2, const char *s3)
{
  uint8_t *ent;
  const SjMsvcTagSet *ts;
  if (!s2 && s3) return -1; /* sparse nil arg -> safe fallback */
  ent = sj_srv_ent_resolve(proxy);
  if (!ent) return 0;
  ts = (const SjMsvcTagSet *)(ent + 0x150);
  if (ts->count == 0u) return 0;
  if (!sj_srv_tagset_has_tag(ts->data, ts->count, sj_srv_strptr_klei_hash(s1)))
    return 0;
  if (s2 && !sj_srv_tagset_has_tag(ts->data, ts->count, sj_srv_strptr_klei_hash(s2)))
    return 0;
  if (s3 && !sj_srv_tagset_has_tag(ts->data, ts->count, sj_srv_strptr_klei_hash(s3)))
    return 0;
  return 1;
}

static int32_t sj_srv_dir_tr_set_on_platform(void *proxy, int32_t on_plat)
{
  typedef void (*fn_t)(void *, uint8_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_tr_set_on_plat))(comp, on_plat ? 1 : 0);
  return 0;
}

static int32_t sj_srv_dir_phys_is_passable(void *proxy)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1; /* exact match 0x0773a0: invalid returns 0 Lua values */
  return 1;
}

static int32_t sj_srv_dir_phys_check_grid(void *proxy, double dx, double dz)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  (void)dx; (void)dz;
  if (!comp) return -1; /* exact match 0x0773a0 */
  return 1;
}

static int32_t sj_srv_dir_anim_get_inh_sort(void *proxy)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  const uint8_t *inner;
  if (!comp) return -1;
  inner = *(const uint8_t *const *)(comp + 0xf0);
  return inner[0x0a] ? 1 : 0;
}

static int32_t sj_srv_dir_anim_set_inh_sort(void *proxy, int32_t v)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  uint8_t *inner;
  if (!comp) return -1;
  inner = *(uint8_t **)(comp + 0xf0);
  inner[0x0a] = v ? 1u : 0u;
  return 0;
}

static int32_t sj_srv_dir_anim_get_hue(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((float)(*(const uint16_t *)(comp + 0xb4)) / 64800.0f);
  return 1;
}

static int32_t sj_srv_dir_anim_get_sat(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((float)(*(const uint16_t *)(comp + 0xb6)) / 255.0f);
  return 1;
}

static int32_t sj_srv_dir_anim_get_bri(void *proxy, double *out)
{
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  out[0] = (double)((float)(*(const uint16_t *)(comp + 0xb8)) / 255.0f);
  return 1;
}

static int32_t sj_srv_dir_anim_ovr_shade(void *proxy, double v)
{
  typedef void (*fn_t)(void *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (!comp) return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_ovr_shade))(comp, (float)v);
  return 0;
}

static int32_t sj_srv_dir_anim_set_erosion(void *proxy, double a, double b, double c)
{
  typedef void (*fn_t)(void *, const float *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float v[3];
  if (!comp) return -1;
  v[0] = (float)a; v[1] = (float)b; v[2] = (float)c;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_erosion))(comp, v);
  return 0;
}

static int32_t sj_srv_dir_anim_set_hat_off(void *proxy, double x, double y)
{
  typedef void (*fn_t)(void *, const float *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  float v[2];
  if (!comp) return -1;
  v[0] = (float)x; v[1] = (float)y;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_hat_off))(comp, v);
  return 0;
}

/* --- Wave 5 Direct-Bridge pure guard kernels & leaves (+7 -> 236 total) --- */
SJ_SRV_API int sj_srv_ent_retire_is_nonreentrant(const void *netcomp,
                                                 const void *ch_beg,
                                                 const void *ch_end,
                                                 const void *fl_beg,
                                                 const void *fl_end)
{
  if (netcomp != NULL) return 0;
  if (ch_beg != ch_end) return 0;
  if (fl_beg != fl_end) return 0;
  return 1;
}

SJ_SRV_API int sj_srv_setparent_decide(const void *ent, const void *cur_parent,
                                       const void *new_parent, uint8_t pre_flush_flag)
{
  if (!ent || cur_parent == new_parent)
    return 0; /* No-op (zero Lua possible). */
  if (pre_flush_flag == 0u || ent == new_parent)
    return -1; /* May trigger OnEntitySleep/Wake or cycle -> safe bailout. */
  return 1;
}

/* Opt 10 v6 (R29B Opt 72D-1): Post-flush Entity:SetParent safe direct-C++ decision kernel.
   Matches cEntity::SetParent (0x103c60) + cEntityManager::TrySleepEntity (0x10d430):
   - pre-flush (in_pending_add != 0): TrySleepEntity skipped -> zero Lua re-entry.
   - post-flush & in_spatial_hash == 0: TrySleepEntity returns on cmp [rdx+0x1c9],0 -> zero Lua.
   - post-flush & !can_sleep & !is_sleeping & !has_children: stays awake -> zero Lua re-entry. */
SJ_SRV_API int sj_srv_setparent_decide_v2(const void *ent, const void *cur_parent,
                                          const void *new_parent,
                                          uint8_t in_pending_add,
                                          uint8_t in_spatial_hash,
                                          uint8_t can_sleep,
                                          uint8_t is_sleeping,
                                          int has_children)
{
  if (!ent || cur_parent == new_parent)
    return 0;
  if (ent == new_parent)
    return -1;
  if (in_pending_add != 0u)
    return 1;
  if (in_spatial_hash == 0u)
    return 1;
  if (can_sleep == 0u && is_sleeping == 0u && !has_children)
    return 1;
  return -1;
}

#define SJ_SRV_COMP_TYPEID_PHYSICS_WAKER 0x248c82c7u

/* Verified on Build 765779 Win64 Server (0x101990 / 0x0baf20) & Client
   (0x10e780 / 0x0c57f0): cEntity::GetComponent<cPhysicsWaker>() binary-searches
   mComponents [ent+0x100..ent+0x108) sorted by vtable[+0x30] (slot 6) GetTypeId()
   against cPhysicsWaker::StaticTypeId() == 0x248c82c7u. */
static inline int sj_srv_ent_has_phys_waker(const uint8_t *ent)
{
  typedef uint32_t (*get_tid_fn)(void *);
  void *const *beg = *(void *const *const *)(ent + 0x100);
  void *const *end = *(void *const *const *)(ent + 0x108);
  size_t lo = 0, hi;
  if (!beg || !end || end <= beg)
    return 0;
  hi = (size_t)(end - beg);
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    void *c = beg[mid];
    uint32_t tid;
    if (!c) return 1;
    tid = ((get_tid_fn)(*(void *const *const *)c)[6])(c);
    if (tid < SJ_SRV_COMP_TYPEID_PHYSICS_WAKER)
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo < (size_t)(end - beg)) {
    void *c = beg[lo];
    if (!c) return 1;
    if (((get_tid_fn)(*(void *const *const *)c)[6])(c) == SJ_SRV_COMP_TYPEID_PHYSICS_WAKER)
      return 1;
  }
  return 0;
}

SJ_SRV_API int sj_srv_ent_retire_is_nonreentrant_v2(const void *netcomp,
                                                    const void *ch_beg,
                                                    const void *ch_end,
                                                    const void *fl_beg,
                                                    const void *fl_end,
                                                    int has_phys_waker)
{
  if (has_phys_waker) return 0;
  return sj_srv_ent_retire_is_nonreentrant(netcomp, ch_beg, ch_end, fl_beg, fl_end);
}

/* Opt 10 v7 (STARVEJIT-31): Complete zero-Lua-reentry decision kernel for
   Direct-Bridge Entity:SetParent (cEntity::SetParent srv 0x103c60 / cli 0x110a60).
   Fixes all 4 Lua re-entry misses:
   1. ent+0xc8 != NULL (mPlatform): SetParent calls SetPlatform(NULL) -> CheckEntitySleep -> Lua.
   2. ent+0xb0 != ent+0xb8 (mPlatformChildren): OnParentChanged -> UpdateEntityPosition -> OnPhysicsSleep.
   3. ent[0x20c] is mRetired (NOT in_pending_add): bail when retired != 0.
   4. ent[0x1c9] != 0 (in_spatial_hash): OnParentChanged -> UpdateEntityPosition & TrySleepEntity
      can fire OnEntityWake/OnEntitySleep when em[0x268] != 0, including when can_sleep==0 &&
      is_sleeping==0 if ent->spawn_tick (+0x12c) == sim->current_tick (+0x80) (cEntity::SetSleeping
      srv 0x100a80 / cli 0x10dcf0). */
SJ_SRV_API int sj_srv_setparent_decide_v3(const void *ent,
                                          const void *cur_parent,
                                          const void *new_parent,
                                          uint8_t is_retired,
                                          int has_platform,
                                          int has_platform_children,
                                          uint8_t in_spatial_hash,
                                          int em_sleep_on,
                                          uint8_t can_sleep,
                                          uint8_t is_sleeping,
                                          int has_children,
                                          int same_spawn_tick)
{
  if (!ent || cur_parent == new_parent)
    return 0; /* Exact no-op (zero Lua possible). */
  if (ent == new_parent)
    return -1; /* Cycle -> bail cleanly to stock. */
  if (is_retired != 0u)
    return -1; /* mRetired != 0 still runs SetPlatform / OnParentChanged -> bail. */
  if (has_platform || has_platform_children)
    return -1; /* SetPlatform(NULL) / UpdateEntityPosition platform children -> Lua. */
  if (in_spatial_hash == 0u)
    return 1; /* Not in SpatialHash (incl. all pre-flush entities): TrySleepEntity & UpdateEntityPosition return immediately. */
  if (has_children)
    return -1; /* Subtree recursion in UpdateEntityPosition / TrySleepEntity -> bail. */
  if (!em_sleep_on)
    return 1; /* em->sleep_enabled == 0 & no children/platform children -> zero Lua. */
  if (can_sleep == 0u && is_sleeping == 0u && !same_spawn_tick)
    return 1; /* SleepPred -> SetSleeping(0) early-returns (is_sleeping==0 && spawn_tick!=current_tick). */
  return -1;
}

SJ_SRV_API int sj_srv_createent_precheck(int has_ents_tab, int ents_has_mt,
                                         uint32_t next_guid, int can_setint,
                                         int has_mt_ref, int has_str_entity)
{
  if (!has_ents_tab || ents_has_mt || !has_mt_ref || !has_str_entity)
    return 0;
  if (next_guid > (uint32_t)INT32_MAX || !can_setint)
    return 0;
  return 1;
}

static int32_t sj_srv_dir_snd_set_param_r27(void *proxy, const char *name_str,
                                            const char *param_str, double val)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *, const char *, float);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString hs = { 0, 0, NULL };
  if (!comp || !name_str || !param_str) return -1;
  hs.hash = sj_srv_string_hash(name_str);
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_snd_setparam))(comp, &hs, param_str, (float)val);
  return 0;
}

static int32_t sj_srv_dir_anim_set_csbo_r27(void *proxy, const char *s1,
                                            const char *s2, const char *s3)
{
  typedef void (*fn_t)(void *, const SjMsvcHashedString *,
                       const SjMsvcHashedString *, const SjMsvcHashedString *);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  SjMsvcHashedString h1 = { 0, 0, NULL };
  SjMsvcHashedString h2 = { 0, 0, NULL };
  SjMsvcHashedString h3 = { 0, 0, NULL };
  if (!comp || !s1 || !s2 || !s3) return -1;
  h1.hash = sj_srv_string_hash(s1);
  h2.hash = sj_srv_string_hash(s2);
  h3.hash = sj_srv_string_hash(s3);
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_anim_set_csbo))(comp, &h1, &h2, &h3);
  return 0;
}

static int32_t sj_srv_dir_ent_retire_r27(void *proxy)
{
  typedef void (*fn_t)(void *ent);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  const uint8_t *sim, *st;
  if (!ent) return 0;
  /* STARVEJIT-2R: Always verify ent->mGUID (+0x08) == proxy->expected_guid (+0x10)
     to prevent same-tick PostUpdate stale-proxy double-free / slot-reuse retire. */
  if (*(const uint32_t *)(ent + 0x08) !=
      *(const uint32_t *)((const uint8_t *)proxy + 0x10)) {
    *(void **)proxy = NULL;
    return 0;
  }
  sim = *(const uint8_t *const *)((const uint8_t *)proxy + 0x08);
  st = sim ? *(const uint8_t *const *)(sim + 0xb8) : NULL;
  if (!st || *(const int32_t *)(st + 0x20) == 2)
    return 0; /* Exact match 0x118c38: state==2 skips cEntity::Retire */
  /* Strict soundness guard: cEntity::Retire (srv 0x101b10 / cli 0x10e900) can
     re-enter Lua via netcomp (+0x1d0), children (+0x88/+0x90), followers
     (+0xd8/+0xe0), or cPhysicsWaker::Disable -> DecWakeCount -> OnPhysicsSleep. */
  if (!sj_srv_ent_retire_is_nonreentrant(
          *(void *const *)(ent + 0x1d0),
          *(void *const *)(ent + 0x88), *(void *const *)(ent + 0x90),
          *(void *const *)(ent + 0xd8), *(void *const *)(ent + 0xe0)) ||
      sj_srv_ent_has_phys_waker(ent))
    return -1;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ent_retire))(ent);
  return 0;
}

static int32_t sj_srv_dir_ent_set_parent_r28(void *self_proxy, void *parent_proxy)
{
  typedef void (*fn_t)(void *ent, void *parent, uint8_t keep_world);
  uint8_t *ent = sj_srv_ent_resolve(self_proxy);
  uint8_t *parent_ent = NULL;
  const uint8_t *sim, *em;
  int has_platform, has_plat_children, has_children, em_sleep_on, same_spawn_tick, dec;
  if (!ent) return 0;
  if (parent_proxy != NULL) {
    parent_ent = sj_srv_ent_resolve(parent_proxy);
    if (!parent_ent)
      return 0; /* Invalid parent -> no-op */
  }
  sim = *(const uint8_t *const *)(ent + 0xf0);
  em  = sim ? *(const uint8_t *const *)(sim + 0x78) : NULL;
  has_platform      = (*(void *const *)(ent + 0xc8) != NULL) ? 1 : 0;
  has_plat_children = (*(void *const *)(ent + 0xb0) != *(void *const *)(ent + 0xb8)) ? 1 : 0;
  has_children      = (*(void *const *)(ent + 0x88) != *(void *const *)(ent + 0x90)) ? 1 : 0;
  em_sleep_on       = em ? (em[0x268] != 0u) : 1;
  same_spawn_tick   = (!sim || *(const uint32_t *)(ent + 0x12c) == *(const uint32_t *)(sim + 0x80)) ? 1 : 0;
  dec = sj_srv_setparent_decide_v3(ent, *(void *const *)(ent + 0xa0), parent_ent,
                                   ent[0x20c], has_platform, has_plat_children,
                                   ent[0x1c9], em_sleep_on, ent[0x1c6], ent[0x1c4],
                                   has_children, same_spawn_tick);
  if (dec <= 0)
    return dec; /* 0 = no-op, -1 = clean pre-mutation bailout */
  ((fn_t)(g_srv_base + g_srv_rvas->proxies.ent_set_parent_cpp))(ent, parent_ent, 0u);
  return 0;
}

/* --- Wave 6 Direct-Bridge Leaves (+7 verified zero-Lua-reentry -> 243 total) --- */
static int32_t sj_srv_dir_map_get_tile_center_w6(void *proxy, double x,
                                                 double z, double *out)
{
  typedef void (*fn_t)(void *map, const float pos[3], float out_xz[2]);
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3], res[2];
  if (!map) return -1;
  pos[0] = (float)x; pos[1] = 0.0f; pos[2] = (float)z;
  res[0] = 0.0f; res[1] = 0.0f;
  ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_map_get_tcenter3))(map, pos, res);
  out[0] = (double)res[0];
  out[1] = 0.0;
  out[2] = (double)res[1];
  return 0;
}

static int32_t sj_srv_dir_map_tile_visited_w6(void *proxy, double tx, double ty)
{
  typedef uint8_t (*fn_t)(void *map, int32_t x, int32_t y);
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  if (!map) return 0;
  /* Exact bounds check matching 0x06d8f3..0x06d919: (-1.0 < tx < 2147483647.0). */
  if (!(tx > -1.0 && tx < 2147483647.0 && ty > -1.0 && ty < 2147483647.0))
    return 0;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_map_tile_visited))(map, (int32_t)tx, (int32_t)ty) ? 1 : 0;
}

static int32_t sj_srv_dir_pf_has_hoppable_w6(void *proxy, double x, double y, double z)
{
  typedef void (*pos2cell_fn)(void *pf, const float pos[3], uint64_t *cell);
  typedef uint8_t (*cell_fn)(void *pf, const uint64_t *cell);
  uint8_t *pf = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  uint64_t cell = 0ULL;
  if (!pf) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  ((pos2cell_fn)(g_srv_base + g_srv_rvas->direct.fn_pf_pos_to_cell))(pf, pos, &cell);
  return ((cell_fn)(g_srv_base + g_srv_rvas->direct.fn_pf_has_hoppable))(pf, &cell) ? 1 : 0;
}

static int32_t sj_srv_dir_pf_add_wall_w6(void *proxy, double x, double y, double z)
{
  typedef void (*pos2cell_fn)(void *pf, const float pos[3], uint64_t *cell);
  typedef void (*wall_fn)(void *pf, const uint64_t *cell);
  uint8_t *pf = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  uint64_t cell = 0ULL;
  if (!pf) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  ((pos2cell_fn)(g_srv_base + g_srv_rvas->direct.fn_pf_pos_to_cell))(pf, pos, &cell);
  ((wall_fn)(g_srv_base + g_srv_rvas->direct.fn_pf_add_wall))(pf, &cell);
  return 0;
}

static int32_t sj_srv_dir_pf_rem_wall_w6(void *proxy, double x, double y, double z)
{
  typedef void (*pos2cell_fn)(void *pf, const float pos[3], uint64_t *cell);
  typedef void (*wall_fn)(void *pf, const uint64_t *cell);
  uint8_t *pf = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  uint64_t cell = 0ULL;
  if (!pf) return -1;
  pos[0] = (float)x; pos[1] = (float)y; pos[2] = (float)z;
  ((pos2cell_fn)(g_srv_base + g_srv_rvas->direct.fn_pf_pos_to_cell))(pf, pos, &cell);
  ((wall_fn)(g_srv_base + g_srv_rvas->direct.fn_pf_rem_wall))(pf, &cell);
  return 0;
}

static int32_t sj_srv_dir_ent_set_selected_w6(void *proxy, int32_t sel)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (ent)
    ent[0x129] = (sel != 0) ? 1u : 0u;
  return 0;
}

static int32_t sj_srv_dir_ent_can_predict_w6(void *proxy)
{
  typedef uint8_t (*fn_t)(void *ent);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  if (!ent) return 0;
  return ((fn_t)(g_srv_base + g_srv_rvas->direct.fn_ent_can_pred_mvmt))(ent) ? 1 : 0;
}

/* --- Opt 24 (Opt 74E-1): Wave 7 SJ_DRET_NUM2 Map Direct-Bridge Leaves (+2 -> 245 total) --- */
SJ_SRV_API void sj_srv_map_tile_coords_pack(float rx, float rz, double out[2])
{
  out[0] = (double)rx;
  out[1] = (double)rz;
}

SJ_SRV_API void sj_srv_map_tile_xy_pack(int32_t tx, int32_t ty, double out[2])
{
  out[0] = (double)tx;
  out[1] = (double)ty;
}

#ifdef STARVEJIT_HAS_R32_BRIDGE_HELPERS
static int32_t sj_srv_dir_map_get_tile_coords_w7(void *proxy, double x,
                                                 double z, double *out)
{
  /* Win64 MSVC sret ABI: (rcx=map, rdx=out_f2, r8=in_pos3) verified @ 0x06deb8! */
  typedef float *(*map_tcoords_fn)(void *map, float out2[2], const float pos[3]);
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3], res[2];
  if (!map) return -1;
  pos[0] = (float)x; pos[1] = 0.0f; pos[2] = (float)z;
  res[0] = 0.0f; res[1] = 0.0f;
  ((map_tcoords_fn)(g_srv_base + g_srv_rvas->direct.fn_map_get_tcoords))(map, res, pos);
  sj_srv_map_tile_coords_pack(res[0], res[1], out);
  return 0;
}

static int32_t sj_srv_dir_map_get_tile_xy_w7(void *proxy, double x,
                                             double z, double *out)
{
  typedef void (*map_txy_fn)(void *map, const float pos[3], int32_t *out_x, int32_t *out_y);
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  int32_t tx = 0, ty = 0;
  if (!map) return -1;
  pos[0] = (float)x; pos[1] = 0.0f; pos[2] = (float)z;
  ((map_txy_fn)(g_srv_base + g_srv_rvas->direct.fn_map_get_txy))(map, pos, &tx, &ty);
  sj_srv_map_tile_xy_pack(tx, ty, out);
  return 0;
}
#endif

/* --- Opt 32 (Wave 12): +6 Direct-Bridge Leaves (245 -> 251 total) --- */
SJ_SRV_API void sj_srv_map_size_pack(int32_t w, int32_t h, double out[2])
{
  out[0] = (double)w;
  out[1] = (double)h;
}

static double sj_srv_dir_sim_get_realtime_w8(void *proxy)
{
  typedef int32_t (*clock_fn_t)(void);
  (void)proxy;
  {
    clock_fn_t cfn = *(const clock_fn_t *)(g_srv_base + g_srv_rvas->direct.iat_clock);
    int32_t c = cfn();
    int32_t sec = (int32_t)((float)c / 1000.0f);
    return (double)(sec * 1000);
  }
}

static int32_t sj_srv_dir_phys_clr_local_cmask_w8(void *proxy)
{
  typedef void (*fn_t)(void *, uint16_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (comp) ((fn_t)(g_srv_base + g_srv_rvas->bullet.phys_set_collides_cpp))(comp, 0xffffu);
  return 0;
}

static int32_t sj_srv_dir_phys_set_local_cmask_w8(void *proxy, int32_t mask)
{
  typedef void (*fn_t)(void *, uint16_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  if (comp) ((fn_t)(g_srv_base + g_srv_rvas->bullet.phys_set_collides_cpp))(comp, (uint16_t)mask);
  return 0;
}

#ifdef STARVEJIT_HAS_R32_BRIDGE_HELPERS
static int32_t sj_srv_dir_pf_get_tile_idx_w8(void *proxy, double x,
                                             double z, double *out)
{
  typedef void (*pf_pos2cell_fn)(void *pf, const float pos[3], int32_t out2[2]);
  uint8_t *pf = *(uint8_t **)((uint8_t *)proxy + 0x08);
  float pos[3];
  int32_t res[2] = { 0, 0 };
  if (!pf) return -1;
  pos[0] = (float)x; pos[1] = 0.0f; pos[2] = (float)z;
  ((pf_pos2cell_fn)(g_srv_base + g_srv_rvas->direct.fn_pf_pos_to_cell))(pf, pos, res);
  sj_srv_map_tile_xy_pack(res[0], res[1], out);
  return 0;
}

static int32_t sj_srv_dir_map_get_size_w8(void *proxy, double *out)
{
  uint8_t *map = *(uint8_t **)((uint8_t *)proxy + 0x08);
  uint8_t *grid = map ? *(uint8_t **)(map + 0x1a0) : NULL;
  if (!grid) return -1; /* Fallback to C++ warning log */
  sj_srv_map_size_pack(*(const int32_t *)(grid + 0x10),
                       *(const int32_t *)(grid + 0x14), out);
  return 0;
}
#endif

static int32_t sj_srv_dir_nv_ent_set_nil_r28(void *nv_ptr, const char *opt_str)
{
  uint8_t *nv = (uint8_t *)nv_ptr;
  if (opt_str != NULL || *(const uintptr_t *)nv != (g_srv_base + g_srv_rvas->luna[SJ_WIN64_LUNA_NV_ENTITY].vtbl_rva))
    return -1;
  if (*(const uint64_t *)(nv + 0x40) != UINT64_MAX) {
    *(uint64_t *)(nv + 0x40) = UINT64_MAX;
    sj_srv_nv_mark_dirty(nv);
  } else if (nv[0x08] & 0x04u) {
    sj_srv_nv_mark_dirty(nv);
  }
  return 0;
}

static int32_t sj_srv_dir_nv_ent_set_local_nil_r28(void *nv_ptr, const char *opt_str)
{
  uint8_t *nv = (uint8_t *)nv_ptr;
  if (opt_str != NULL || *(const uintptr_t *)nv != (g_srv_base + g_srv_rvas->luna[SJ_WIN64_LUNA_NV_ENTITY].vtbl_rva))
    return -1;
  *(uint64_t *)(nv + 0x40) = UINT64_MAX;
  if (nv[0x08] != 0x0bu)
    nv[0x08] |= 0x0cu;
  return 0;
}

#ifdef STARVEJIT_HAS_R28_BRIDGE_HELPERS
static void *sj_srv_dir_sim_create_entity_r28(void *sim_proxy, lua_State *L)
{
  typedef void *(*klei_alloc_fn)(size_t sz);
  typedef void  (*klei_free_fn)(void *p);
  typedef void *(*em_create_fn)(void *em, uint8_t local_flag);
  typedef void *(*eproxy_ctor_fn)(void *proxy, void *ent);
  uint8_t *sim, *em, *ent, *proxy = NULL, *ud_pay = NULL;
  void *ud_gc = NULL, *ent_tab = NULL;
  uint32_t next_guid, guid, cnt;

  if (!sim_proxy || !L || G(L) != g_srv_lua_cache_g)
    return NULL;
  sim = *(uint8_t **)sim_proxy;
  em  = sim ? *(uint8_t **)(sim + 0x78) : NULL;
  if (!em)
    return NULL;

  next_guid = *(const uint32_t *)(em + 0x08);
  GCtab *ents = sj_current_plain_ents(L, g_srv_ents_key_ref);
  GCstr *key = sj_binding_key(L, g_srv_entity_hi_ref, "Entity");
  if (!sj_srv_createent_precheck(
          ents != NULL,
          ents != NULL && tabref(ents->metatable) != NULL,
          next_guid,
          (ents && next_guid <= (uint32_t)INT32_MAX)
              ? starvejit_tab_can_setint_norehash(ents, (int32_t)next_guid)
              : 0,
          sj_binding_matches_mt(L, g_srv_ent_mt_ref, key),
          key != NULL))
    return NULL;

  /* Pre-allocate EntityProxy (0x18B), GCudata*, and 1-KV { Entity = ud } BEFORE
     mutating C++ cEntityManager state (100% pre-mutation zero-throw safe!). */
  proxy = (uint8_t *)((klei_alloc_fn)(g_srv_base + g_srv_rvas->direct.fn_klei_alloc))(0x18u);
  if (!proxy)
    return NULL;

  ud_gc = starvejit_newuserdata_mt_nothrow(L, 0x18u, g_srv_ent_mt_ref, (void **)&ud_pay);
  if (!ud_gc || !ud_pay) {
    ((klei_free_fn)(g_srv_base + g_srv_rvas->spatial.klei_free))(proxy);
    return NULL;
  }
  *(void **)(ud_pay + 0x00) = NULL;
  *(void **)(ud_pay + 0x08) = NULL;
  ud_pay[0x10] = 0u;
  *(uint32_t *)(ud_pay + 0x14) = 0u;

  ent_tab = starvejit_tab_new_1kv_nothrow(L, key, ud_gc);
  if (!ent_tab) {
    ((klei_free_fn)(g_srv_base + g_srv_rvas->spatial.klei_free))(proxy);
    return NULL;
  }

  ent = (uint8_t *)((em_create_fn)(g_srv_base + g_srv_rvas->direct.fn_em_create_ent))(em, 0u);
  if (!ent) {
    ((klei_free_fn)(g_srv_base + g_srv_rvas->spatial.klei_free))(proxy);
    return NULL;
  }

  ((eproxy_ctor_fn)(g_srv_base + g_srv_rvas->direct.fn_ent_proxy_ctor))(proxy, ent);
  guid = *(const uint32_t *)(ent + 0x08);

  *(void **)(ud_pay + 0x00) = proxy;
  *(void **)(ud_pay + 0x08) = (void *)(g_srv_base + g_srv_rvas->luna[SJ_WIN64_LUNA_ENTITY].tag_rva);
  ud_pay[0x10] = 1u;
  cnt = *(uint32_t *)(g_srv_base + g_srv_rvas->direct.ent_proxy_ctr) + 1u;
  *(uint32_t *)(ud_pay + 0x14) = cnt;
  *(uint32_t *)(g_srv_base + g_srv_rvas->direct.ent_proxy_ctr) = cnt;

  (void)starvejit_tab_setint_tab_norehash(L, ents, (int32_t)guid, ent_tab);
  return ud_gc;
}
#endif

static int g_srv_direct_verified = 0;
static int g_srv_direct_logged = 0;

static int sj_srv_verify_direct_bridge(void)
{
  static const uint8_t sig_tr_upd[8]   = {0x4c, 0x8b, 0xdc, 0x49, 0x89, 0x5b, 0x08, 0x49};
  static const uint8_t sig_p_vel[8]    = {0x4c, 0x8b, 0x41, 0x78, 0x4d, 0x85, 0xc0, 0x75};
  static const uint8_t sig_p_mspd[8]   = {0xf3, 0x0f, 0x10, 0x49, 0x58, 0xf3, 0x0f, 0x10};
  static const uint8_t sig_a_done[8]   = {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b};
  static const uint8_t sig_a_len[8]    = {0x48, 0x8b, 0x81, 0xf0, 0x00, 0x00, 0x00, 0x48};
  static const uint8_t sig_a_time[8]   = {0x83, 0xb9, 0x90, 0x00, 0x00, 0x00, 0x01, 0x75};
  static const uint8_t sig_a_nfr[8]    = {0x48, 0x8b, 0x81, 0xf0, 0x00, 0x00, 0x00, 0x48};
  static const uint8_t sig_a_fr[8]     = {0x48, 0x8b, 0x81, 0xf0, 0x00, 0x00, 0x00, 0x4c};
  static const uint8_t sig_a_dt[8]     = {0xf3, 0x0f, 0x10, 0x41, 0x2c, 0x0f, 0x2e, 0xc1};
  static const uint8_t sig_a_rt[8]     = {0x38, 0x91, 0x98, 0x00, 0x00, 0x00, 0x74, 0x10};
  static const uint8_t sig_m_tile[8]   = {0x48, 0x8b, 0x81, 0xa0, 0x01, 0x00, 0x00, 0xf3};
  static const uint8_t sig_m_vg[8]     = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c};
  static const uint8_t sig_tr_sp[8]    = {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b};
  static const uint8_t sig_p_sp[8]     = {0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x48};
  static const uint8_t sig_p_mv[8]     = {0x48, 0x83, 0xec, 0x38, 0x48, 0x8b, 0x41, 0x28};
  static const uint8_t sig_a_pl[8]     = {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x4c, 0x8b};
  static const uint8_t sig_nv_md[7]    = {0xc6, 0x41, 0x08, 0x0b, 0x48, 0x8b, 0x15};
  static const uint8_t sig_m_txy[8]    = {0x85, 0xd2, 0x78, 0x2b, 0x4c, 0x8b, 0x89, 0xa0};
  static const uint8_t sig_tr_plat[8]  = {0x88, 0x91, 0x9c, 0x01, 0x00, 0x00, 0xc3, 0xcc};
  static const uint8_t sig_a_shd[16]   = {
    0xf3, 0x0f, 0x10, 0x05, 0x00, 0x00, 0x00, 0x00,
    0x0f, 0x57, 0xd2, 0x48, 0x8d, 0x44, 0x24, 0x10
  };
  static const uint8_t mask_a_shd[16]  = {
    0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff
  };
  static const uint8_t sig_a_ero[8]    = {0x4c, 0x8b, 0x81, 0xf0, 0x00, 0x00, 0x00, 0xf3};
  static const uint8_t sig_a_hat[8]    = {0x48, 0x8b, 0x89, 0xf0, 0x00, 0x00, 0x00, 0xe9};
  static const uint8_t sig_s_pl1[8]    = {0x4c, 0x8b, 0xdc, 0x55, 0x41, 0x54, 0x41, 0x56};
  static const uint8_t sig_s_pl2[8]    = {0x4c, 0x8b, 0xdc, 0x55, 0x41, 0x54, 0x41, 0x55};
  static const uint8_t sig_hs_ct[8]    = {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b};
  static const uint8_t sig_s_prm[8]    = {0x40, 0x55, 0x41, 0x54, 0x41, 0x55, 0x48, 0x83};
  static const uint8_t sig_a_csb[8]    = {0x48, 0x83, 0xec, 0x48, 0x48, 0x83, 0xb9, 0x50};
  static const uint8_t sig_e_ret[8]    = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83};
  static const uint8_t sig_nm_ge[8]    = {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b};
  static const uint8_t sig_em_ce[8]    = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74};
  static const uint8_t sig_k_alc[8]    = {0x48, 0x83, 0xec, 0x48, 0x33, 0xc0, 0x48, 0x8b};
  static const uint8_t sig_ep_ct[8]    = {0x48, 0x89, 0x11, 0x4c, 0x8b, 0x82, 0xf0, 0x00};
  static const uint8_t sig_m_tc3[8]    = {0x48, 0x83, 0xec, 0x18, 0x48, 0x8b, 0x81, 0xa0};
  static const uint8_t sig_m_tvis[8]   = {0x48, 0x83, 0xec, 0x48, 0x4c, 0x8b, 0x89, 0xa8};
  static const uint8_t sig_pf_p2c[8]   = {0x48, 0x8b, 0x41, 0x20, 0xf3, 0x0f, 0x10, 0x25};
  static const uint8_t sig_pf_hop[8]   = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x4c, 0x8b, 0x89};
  static const uint8_t sig_pf_addw_srv[8] = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x83};
  static const uint8_t sig_pf_addw_cli[8] = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c};
  const uint8_t *sig_pf_addw = g_srv_rvas->is_client ? sig_pf_addw_cli : sig_pf_addw_srv;
  static const uint8_t sig_pf_remw[8]  = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c};
  static const uint8_t sig_e_cpred[8]  = {0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8b};
  static const uint8_t sig_e_onsp[8]   = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x56, 0x48, 0x83};
  static const uint8_t sig_em_getg[8]  = {0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83};
  static const uint8_t sig_nm_ref[8]   = {0x48, 0x85, 0xd2, 0x74, 0x13, 0x48, 0x8b, 0x89};
  static const uint8_t sig_m_tco[8]    = {0x4c, 0x8b, 0x89, 0xa0, 0x01, 0x00, 0x00, 0xf3};
  static const uint8_t sig_m_txy7[8]   = {0x48, 0x8b, 0x81, 0xa0, 0x01, 0x00, 0x00, 0xf3};
  /* Exact 14B prologue of cFollowerComponent::SetOffset (srv 0x0aa180 / cli 0x0b57f0),
     including movss xmm1, [rdx] (f3 0f 10 0a) proving const float v[3] pointer ABI. */
  static const uint8_t sig_fol_off[14] = {
    0x83, 0x79, 0x4c, 0x00, 0x0f, 0x84, 0x88, 0x00,
    0x00, 0x00, 0xf3, 0x0f, 0x10, 0x0a
  };
  /* Exact 16B prologue of cFollowerComponent::FollowSymbol (srv 0x0aa4b0 / cli 0x0b5b20):
     mov [rsp+8],rbx; mov [rsp+0x10],rbp; mov [rsp+0x18],rsi; push rdi (7-arg ABI). */
  static const uint8_t sig_fol_stop[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
    0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57
  };

  if (!sj_srv_verify_bytes(g_srv_rvas->direct.fn_tr_update, sig_tr_upd, 8, "DB::cTransform::Update") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_phys_get_vel, sig_p_vel, 8, "DB::cPhys::GetVel") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_phys_get_mspeed, sig_p_mspd, 8, "DB::cPhys::GetMSpeed") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_done, sig_a_done, 8, "DB::cAnim::Done") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_get_len, sig_a_len, 8, "DB::cAnim::GetLen") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_get_time, sig_a_time, 8, "DB::cAnim::GetTime") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_get_nframes, sig_a_nfr, 8, "DB::cAnim::GetNFrames") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_get_frame, sig_a_fr, 8, "DB::cAnim::GetFrame") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_set_dtmult, sig_a_dt, 8, "DB::cAnim::SetDTMult") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_set_raytest, sig_a_rt, 8, "DB::cAnim::SetRayTest") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_get_tile, sig_m_tile, 8, "DB::cMap::GetTile") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_is_vground, sig_m_vg, 8, "DB::cMap::IsVGround") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_tr_set_pos, sig_tr_sp, 8, "DB::cTransform::SetPos") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_phys_set_pos, sig_p_sp, 8, "DB::cPhys::SetPos") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_phys_set_mvel, sig_p_mv, 8, "DB::cPhys::SetMVel") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_play, sig_a_pl, 8, "DB::cAnim::PlayAnim") ||
      !sj_srv_verify_bytes(g_srv_rvas->nv.mark_dirty, sig_nv_md, sizeof(sig_nv_md), "DB::cNetVar::MarkDirty") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_get_tile_xy, sig_m_txy, 8, "DB::cMap::GetTileXY") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_tr_set_on_plat, sig_tr_plat, 8, "DB::cTr::SetOnPlat") ||
      !sj_srv_verify_bytes_masked(g_srv_rvas->direct.fn_anim_ovr_shade, sig_a_shd, mask_a_shd, sizeof(sig_a_shd), "DB::cAnim::OvrShade") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_set_erosion, sig_a_ero, 8, "DB::cAnim::SetErosion") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_set_hat_off, sig_a_hat, 8, "DB::cAnim::SetHatOff") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_snd_play1, sig_s_pl1, 8, "DB::cSnd::Play1") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_snd_play2, sig_s_pl2, 8, "DB::cSnd::Play2") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_hs_ctor, sig_hs_ct, 8, "DB::HashedStr::ctor") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_snd_setparam, sig_s_prm, 8, "DB::cSnd::SetParam") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_anim_set_csbo, sig_a_csb, 8, "DB::cAnim::SetCSBO") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_ent_retire, sig_e_ret, 8, "DB::cEnt::Retire") ||
      !sj_srv_verify_bytes(g_srv_rvas->nv.nm_get_ent_by_netid, sig_nm_ge, 8, "DB::NM::GetEntByNID") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_em_create_ent, sig_em_ce, 8, "DB::cEM::CreateEnt") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_klei_alloc, sig_k_alc, 8, "DB::KleiAlloc") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_ent_proxy_ctor, sig_ep_ct, 8, "DB::EntProxy::ctor") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_get_tcenter3, sig_m_tc3, 8, "DB::cMap::GetTCenter3") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_tile_visited, sig_m_tvis, 8, "DB::cMap::TileVisited") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_pf_pos_to_cell, sig_pf_p2c, 8, "DB::cPF::PosToCell") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_pf_has_hoppable, sig_pf_hop, 8, "DB::cPF::HasHoppable") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_pf_add_wall, sig_pf_addw, 8, "DB::cPF::AddWall") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_pf_rem_wall, sig_pf_remw, 8, "DB::cPF::RemWall") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_ent_can_pred_mvmt, sig_e_cpred, 8, "DB::cEnt::CanPredMvmt") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_get_tcoords, sig_m_tco, 8, "DB::cMap::GetTCoords") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_get_txy, sig_m_txy7, 8, "DB::cMap::GetTXY") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_fol_set_offset, sig_fol_off, sizeof(sig_fol_off), "DB::cFollower::SetOffset") ||
      !sj_srv_verify_bytes(g_srv_rvas->direct.fn_fol_stop, sig_fol_stop, sizeof(sig_fol_stop), "DB::cFollower::FollowSymbol")) {
    return 0;
  }
  if (sj_srv_verify_bytes(g_srv_rvas->direct.fn_ent_on_spawned, sig_e_onsp, 8, "Spawn::cEnt::OnSpawned") &&
      (g_srv_opt6_getent_hooked ||
       sj_srv_verify_bytes(g_srv_rvas->core.entmgr_get_by_guid, sig_em_getg, 8, "Spawn::cEM::GetByGUID")) &&
      sj_srv_verify_bytes(g_srv_rvas->direct.fn_nm_reference, sig_nm_ref, 8, "Spawn::cNM::Reference")) {
    g_srv_spawn_prefab_ok = 1;
  }
#ifdef STARVEJIT_HAS_DIRECT_TAB_RET
  {
    static const uint8_t sig_emfer_db[8] = {
      0x40, 0x57, 0x48, 0x83, 0xec, 0x60, 0x0f, 0xb7
    };
    g_srv_direct_findent_ok = (g_srv_entmgr_find != NULL) ? 1 : 0;
    g_srv_direct_findent_reg_ok =
      (g_srv_vec_reserve != NULL &&
       sj_srv_verify_bytes(g_srv_rvas->proxies.em_find_ents_reg, sig_emfer_db, 8,
                           "DB::cEM::FindEntsReg")) ? 1 : 0;
  }
#endif
  g_srv_direct_verified = 1;
  return 1;
}

int sj_dst_opt_win64_server_register_direct(lua_State *L)
{
#ifdef STARVEJIT_HAS_DIRECT_CFUNC
  typedef struct SjSrvDbSpec {
    uint8_t     cls_idx;
    const char *method_name;
    void       *native_fn;
    uint8_t     nlua_args;
    uint8_t     nnative_args;
    uint8_t     a0, a1, a2, a3;
    uint8_t     ret_kind;
    uint32_t    flags;
    int         use_strhash;
  } SjSrvDbSpec;

  static const SjSrvDbSpec specs[] = {
    /* Entity (15) */
    { SJ_WIN64_LUNA_ENTITY, "GetGUID",
      (void *)sj_srv_dir_ent_get_guid, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ENTITY, "IsValid",
      (void *)sj_srv_dir_ent_is_valid, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ENTITY, "IsAwake",
      (void *)sj_srv_dir_ent_is_awake, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ENTITY, "IsVisible",
      (void *)sj_srv_dir_ent_is_visible, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ENTITY, "HasTag",
      (void *)sj_srv_dir_ent_has_tag, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 1 },
    { SJ_WIN64_LUNA_ENTITY, "SetInLimbo",
      (void *)sj_srv_dir_ent_set_in_limbo, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_ENTITY, "Show",
      (void *)sj_srv_dir_ent_show, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "Hide",
      (void *)sj_srv_dir_ent_hide, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "SetCanSleep",
      (void *)sj_srv_dir_ent_set_cansleep, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_ENTITY, "SetClickable",
      (void *)sj_srv_dir_ent_set_clickable, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_ENTITY, "SetAABB",
      (void *)sj_srv_dir_ent_set_aabb, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "SetPrefabName",
      (void *)sj_srv_dir_ent_set_prefab, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "SetPristine",
      (void *)sj_srv_dir_ent_set_pristine, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "AddTag",
      (void *)sj_srv_dir_ent_add_tag, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "RemoveTag",
      (void *)sj_srv_dir_ent_remove_tag, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0,
      SJ_DRET_VOID, 0, 1 },

    /* Transform (16) */
    { SJ_WIN64_LUNA_TRANSFORM, "SetPosition",
      (void *)sj_srv_dir_tr_set_pos, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "GetWorldPosition",
      (void *)sj_srv_dir_tr_get_wpos, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM3, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "GetLocalPosition",
      (void *)sj_srv_dir_tr_get_lpos, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM3, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "GetScale",
      (void *)sj_srv_dir_tr_get_scale, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM3, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "SetScale",
      (void *)sj_srv_dir_tr_set_scale, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "GetRotation",
      (void *)sj_srv_dir_tr_get_rot, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "SetRotation",
      (void *)sj_srv_dir_tr_set_rot, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "UpdateTransform",
      (void *)sj_srv_dir_tr_update, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "GetFacing",
      (void *)sj_srv_dir_tr_get_facing, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "GetFacingRotation",
      (void *)sj_srv_dir_tr_get_facing_rot, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "SetNoFaced",
      (void *)sj_srv_dir_tr_set_nofaced, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "SetTwoFaced",
      (void *)sj_srv_dir_tr_set_twofaced, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "SetFourFaced",
      (void *)sj_srv_dir_tr_set_fourfaced, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "SetSixFaced",
      (void *)sj_srv_dir_tr_set_sixfaced, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "SetEightFaced",
      (void *)sj_srv_dir_tr_set_eightfaced, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "ClearTransformationHistory",
      (void *)sj_srv_dir_tr_clr_hist, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },

    /* Physics (32) */
    { SJ_WIN64_LUNA_PHYSICS, "GetRadius",
      (void *)sj_srv_dir_phys_get_radius, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "GetHeight",
      (void *)sj_srv_dir_phys_get_height, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "GetMass",
      (void *)sj_srv_dir_phys_get_mass, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "IsActive",
      (void *)sj_srv_dir_phys_is_active, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "GetCollisionMask",
      (void *)sj_srv_dir_phys_get_cmask, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "GetCollisionGroup",
      (void *)sj_srv_dir_phys_get_cgroup, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "GetMotorVel",
      (void *)sj_srv_dir_phys_get_motor_vel, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM3, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "GetVelocity",
      (void *)sj_srv_dir_phys_get_vel, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM3, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "GetMotorSpeed",
      (void *)sj_srv_dir_phys_get_motor_speed, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetMotorVel",
      (void *)sj_srv_dir_phys_set_mvel, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetMotorVelOverride",
      (void *)sj_srv_dir_phys_set_mvelovr, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "ClearMotorVelOverride",
      (void *)sj_srv_dir_phys_clr_mvelovr, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetVel",
      (void *)sj_srv_dir_phys_set_vel, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "Stop",
      (void *)sj_srv_dir_phys_stop, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetDamping",
      (void *)sj_srv_dir_phys_set_damping, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "Teleport",
      (void *)sj_srv_dir_phys_teleport, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetCollisionMask",
      (void *)sj_srv_dir_phys_set_cmask1, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "CollidesWith",
      (void *)sj_srv_dir_phys_coll_with, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "ClearCollidesWith",
      (void *)sj_srv_dir_phys_clr_collwith, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "ClearCollisionMask",
      (void *)sj_srv_dir_phys_clr_cmask, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetCollisionGroup",
      (void *)sj_srv_dir_phys_set_cgroup, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetMass",
      (void *)sj_srv_dir_phys_set_mass, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetTempMass0",
      (void *)sj_srv_dir_phys_set_tmass0, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetCollides",
      (void *)sj_srv_dir_phys_set_collides, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetActive",
      (void *)sj_srv_dir_phys_set_active, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetDontRemoveOnSleep",
      (void *)sj_srv_dir_phys_set_dontrem, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetFriction",
      (void *)sj_srv_dir_phys_set_frict, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetRestitution",
      (void *)sj_srv_dir_phys_set_restit, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "ClearTransformationHistory",
      (void *)sj_srv_dir_phys_clr_hist, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetSphere",
      (void *)sj_srv_dir_phys_set_sphere, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetCapsule",
      (void *)sj_srv_dir_phys_set_capsule, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetCylinder",
      (void *)sj_srv_dir_phys_set_cylinder, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, 0, SJ_DRET_VOID, 0, 0 },

    /* AnimState (48) */
    { SJ_WIN64_LUNA_ANIMSTATE, "IsCurrentAnimation",
      (void *)sj_srv_dir_anim_is_cur, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetCurrentFacing",
      (void *)sj_srv_dir_anim_get_facing, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "AnimDone",
      (void *)sj_srv_dir_anim_done, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetCurrentAnimationLength",
      (void *)sj_srv_dir_anim_get_len, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetCurrentAnimationTime",
      (void *)sj_srv_dir_anim_get_time, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetCurrentAnimationNumFrames",
      (void *)sj_srv_dir_anim_get_nframes, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetCurrentAnimationFrame",
      (void *)sj_srv_dir_anim_get_frame, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetDeltaTimeMultiplier",
      (void *)sj_srv_dir_anim_set_dtmult, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetRayTestOnBB",
      (void *)sj_srv_dir_anim_set_raytest, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_BOOL, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "PlayAnimation",
      (void *)sj_srv_dir_anim_play_r26, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_BOOL, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "PushAnimation",
      (void *)sj_srv_dir_anim_push2, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH, SJ_DARG_STRICT_BOOL, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetBuild",
      (void *)sj_srv_dir_anim_set_build, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "BuildHasSymbol",
      (void *)sj_srv_dir_anim_build_has_sym, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetBank",
      (void *)sj_srv_dir_anim_set_bank, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetBankAndPlayAnimation",
      (void *)sj_srv_dir_anim_set_bank_play, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH, SJ_DARG_NUM_OR_STRHASH, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetLayer",
      (void *)sj_srv_dir_anim_set_layer, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetLayer",
      (void *)sj_srv_dir_anim_get_layer, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetScale",
      (void *)sj_srv_dir_anim_set_scale, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetDepthTestEnabled",
      (void *)sj_srv_dir_anim_set_dtest, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetDepthWriteEnabled",
      (void *)sj_srv_dir_anim_set_dwrite, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetDepthBias",
      (void *)sj_srv_dir_anim_set_dbias, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "Hide",
      (void *)sj_srv_dir_anim_hide, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "Show",
      (void *)sj_srv_dir_anim_show, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "HideSymbol",
      (void *)sj_srv_dir_anim_hide_sym, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "ShowSymbol",
      (void *)sj_srv_dir_anim_show_sym, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "Pause",
      (void *)sj_srv_dir_anim_pause, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "Resume",
      (void *)sj_srv_dir_anim_resume, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetPercent",
      (void *)sj_srv_dir_anim_set_pct, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, SJ_DARG_NUM, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetHue",
      (void *)sj_srv_dir_anim_set_hue, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetSaturation",
      (void *)sj_srv_dir_anim_set_sat, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetBrightness",
      (void *)sj_srv_dir_anim_set_bri, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetTime",
      (void *)sj_srv_dir_anim_set_time, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetFrame",
      (void *)sj_srv_dir_anim_set_frame, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "ClearAllOverrideSymbols",
      (void *)sj_srv_dir_anim_clr_allsym, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "ClearOverrideSymbol",
      (void *)sj_srv_dir_anim_clr_sym, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetFinalOffset",
      (void *)sj_srv_dir_anim_set_finoff, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetSortOrder",
      (void *)sj_srv_dir_anim_set_sortord, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetSortOrder",
      (void *)sj_srv_dir_anim_get_sortord, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetOrientation",
      (void *)sj_srv_dir_anim_set_orient1, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "ClearBloomEffectHandle",
      (void *)sj_srv_dir_anim_clr_bloom, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetBloomEffectHandle",
      (void *)sj_srv_dir_anim_set_bloom, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetHaunted",
      (void *)sj_srv_dir_anim_set_haunted, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetLightOverride",
      (void *)sj_srv_dir_anim_set_lightovr, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetFloatParams",
      (void *)sj_srv_dir_anim_set_floatp, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "UsePointFiltering",
      (void *)sj_srv_dir_anim_use_ptfilt, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetCurrentAnimationHash",
      (void *)sj_srv_dir_anim_get_curhash, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetBankHash",
      (void *)sj_srv_dir_anim_get_bankhash, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "MakeFacingDirty",
      (void *)sj_srv_dir_anim_make_fdirty, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },

    /* Network (2) */
    { SJ_WIN64_LUNA_NETWORK, "GetNetworkID",
      (void *)sj_srv_dir_net_get_netid, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETWORK, "GetPlayerAge",
      (void *)sj_srv_dir_net_get_age, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    /* Map (3) */
    { SJ_WIN64_LUNA_MAP, "GetTile",
      (void *)sj_srv_dir_map_get_tile_xy, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_INT32, SJ_DARG_INT32, 0,
      SJ_DRET_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_MAP, "GetTileAtPoint",
      (void *)sj_srv_dir_map_get_tile, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_MAP, "IsVisualGroundAtPoint",
      (void *)sj_srv_dir_map_is_vground, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },

    /* Sim (7) */
    { SJ_WIN64_LUNA_SIM, "GetTick",
      (void *)sj_srv_dir_sim_get_tick, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_SIM, "GetStaticTick",
      (void *)sj_srv_dir_sim_get_statick, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_SIM, "GetStep",
      (void *)sj_srv_dir_sim_get_step, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_SIM, "GetTickTime",
      (void *)sj_srv_dir_sim_get_ticktime, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_SIM, "GetNumberOfEntities",
      (void *)sj_srv_dir_sim_get_nents, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_SIM, "GetTimeScale",
      (void *)sj_srv_dir_sim_get_timescale, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_SIM, "GetAmbientColour",
      (void *)sj_srv_dir_sim_get_ambcol, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM3, SJ_DCALL_PURE_READ, 0 },

    /* NetworkProxy / TheNet (9) */
    { SJ_WIN64_LUNA_NETPROXY, "GetIsServer",
      (void *)sj_srv_dir_np_is_server, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETPROXY, "GetIsMasterSimulation",
      (void *)sj_srv_dir_np_is_server, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETPROXY, "GetIsClient",
      (void *)sj_srv_dir_np_is_client, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETPROXY, "IsDedicated",
      (void *)sj_srv_dir_np_const_true, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETPROXY, "GetIsHosting",
      (void *)sj_srv_dir_np_const_true, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETPROXY, "GetPVPEnabled",
      (void *)sj_srv_dir_np_get_pvp, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETPROXY, "GetServerIsDedicated",
      (void *)sj_srv_dir_np_get_srvded, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETPROXY, "GetServerIsClientHosted",
      (void *)sj_srv_dir_np_get_srvclihost, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETPROXY, "GetServerMaxPlayers",
      (void *)sj_srv_dir_np_get_maxplayers, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    /* Light (10) */
    { SJ_WIN64_LUNA_LIGHT, "Enable",
      (void *)sj_srv_dir_light_enable, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_LIGHT, "IsEnabled",
      (void *)sj_srv_dir_light_is_enabled, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHT, "SetRadius",
      (void *)sj_srv_dir_light_set_rad, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_LIGHT, "GetRadius",
      (void *)sj_srv_dir_light_get_rad, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHT, "SetFalloff",
      (void *)sj_srv_dir_light_set_falloff, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_LIGHT, "GetFalloff",
      (void *)sj_srv_dir_light_get_falloff, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHT, "SetIntensity",
      (void *)sj_srv_dir_light_set_intens, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_LIGHT, "GetIntensity",
      (void *)sj_srv_dir_light_get_intens, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHT, "SetColour",
      (void *)sj_srv_dir_light_set_colour, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_LIGHT, "EnableClientModulation",
      (void *)sj_srv_dir_light_en_climod, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },

    /* LightWatcher (4) */
    { SJ_WIN64_LUNA_LIGHTW, "IsInLight",
      (void *)sj_srv_dir_lw_is_in_light, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHTW, "GetTimeInLight",
      (void *)sj_srv_dir_lw_time_in_light, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHTW, "GetTimeInDark",
      (void *)sj_srv_dir_lw_time_in_dark, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHTW, "GetLightValue",
      (void *)sj_srv_dir_light_get_intens, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    /* DynamicShadow (2) */
    { SJ_WIN64_LUNA_DYNSHAD, "SetSize",
      (void *)sj_srv_dir_ds_set_size, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_DYNSHAD, "Enable",
      (void *)sj_srv_dir_ds_enable, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },

    /* MiniMapEntity (3) */
    { SJ_WIN64_LUNA_MINIMAP, "SetIcon",
      (void *)sj_srv_dir_mm_set_icon, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_MINIMAP, "SetPriority",
      (void *)sj_srv_dir_mm_set_prio, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_MINIMAP, "SetEnabled",
      (void *)sj_srv_dir_mm_set_enabled, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },

    /* SoundEmitter (6) */
    { SJ_WIN64_LUNA_SOUND, "KillSound",
      (void *)sj_srv_dir_snd_kill, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_SOUND, "KillAllSounds",
      (void *)sj_srv_dir_snd_killall, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_SOUND, "PlaySound",
      (void *)sj_srv_dir_snd_play_r27, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_OPT_STR_PTR, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_SOUND, "SetVolume",
      (void *)sj_srv_dir_snd_set_vol, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, SJ_DARG_NUM, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_SOUND, "PlayingSound",
      (void *)sj_srv_dir_snd_playing, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STR_HASH, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 1 },
    { SJ_WIN64_LUNA_SOUND, "SetMute",
      (void *)sj_srv_dir_snd_set_mute, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },

    /* Follower (3) */
    { SJ_WIN64_LUNA_FOLLOWER, "SetOffset",
      (void *)sj_srv_dir_fol_set_offset, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_FOLLOWER, "StopFollowing",
      (void *)sj_srv_dir_fol_stop, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_FOLLOWER, "IsFollowing",
      (void *)sj_srv_dir_fol_is_following, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },

    /* Scalar NetVars: 10 classes x 3 (set_local, set, value) = 30 */
    { SJ_WIN64_LUNA_NV_FLOAT, "set_local",
      (void *)sj_srv_dir_nv_float_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_FLOAT, "set",
      (void *)sj_srv_dir_nv_float_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_FLOAT, "value",
      (void *)sj_srv_dir_nv_float_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_BYTE, "set_local",
      (void *)sj_srv_dir_nv_u8_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_NV_BYTE, "set",
      (void *)sj_srv_dir_nv_u8_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_BYTE, "value",
      (void *)sj_srv_dir_nv_u8_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_SHORTINT, "set_local",
      (void *)sj_srv_dir_nv_u16_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_NV_SHORTINT, "set",
      (void *)sj_srv_dir_nv_u16_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_SHORTINT, "value",
      (void *)sj_srv_dir_nv_s16_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_USHORTINT, "set_local",
      (void *)sj_srv_dir_nv_u16_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_NV_USHORTINT, "set",
      (void *)sj_srv_dir_nv_u16_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_USHORTINT, "value",
      (void *)sj_srv_dir_nv_u16_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_INT, "set_local",
      (void *)sj_srv_dir_nv_u32_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_INT, "set",
      (void *)sj_srv_dir_nv_u32_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_INT, "value",
      (void *)sj_srv_dir_nv_s32_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_UINT, "set_local",
      (void *)sj_srv_dir_nv_u32_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_UINT, "set",
      (void *)sj_srv_dir_nv_u32_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_UINT, "value",
      (void *)sj_srv_dir_nv_u32_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_BOOL, "set_local",
      (void *)sj_srv_dir_nv_bool_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_NV_BOOL, "set",
      (void *)sj_srv_dir_nv_bool_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_BOOL, "value",
      (void *)sj_srv_dir_nv_bool_val, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_HASH, "set_local",
      (void *)sj_srv_dir_nv_hash_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 1 },
    { SJ_WIN64_LUNA_NV_HASH, "set",
      (void *)sj_srv_dir_nv_hash_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM_OR_STRHASH, 0, 0, SJ_DRET_VOID, 0, 1 },
    { SJ_WIN64_LUNA_NV_HASH, "value",
      (void *)sj_srv_dir_nv_u32_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_TINYBYTE, "set_local",
      (void *)sj_srv_dir_nv_u8_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_NV_TINYBYTE, "set",
      (void *)sj_srv_dir_nv_u8_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_TINYBYTE, "value",
      (void *)sj_srv_dir_nv_u8_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NV_SMALLBYTE, "set_local",
      (void *)sj_srv_dir_nv_u8_set_local, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_NV_SMALLBYTE, "set",
      (void *)sj_srv_dir_nv_u8_set, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_SMALLBYTE, "value",
      (void *)sj_srv_dir_nv_u8_val, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },

    /* Wave 3 (+26 verified lua=0 leaves -> 216 total: 100% direct-r24 + 17 hot server leaves) */
    { SJ_WIN64_LUNA_LIGHTW, "SetLightThresh",
      (void *)sj_srv_dir_lw_set_lthresh, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_LIGHTW, "SetDarkThresh",
      (void *)sj_srv_dir_lw_set_dthresh, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_LIGHTW, "SetMinLightThresh",
      (void *)sj_srv_dir_lw_set_mthresh, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },

    { SJ_WIN64_LUNA_LIGHT, "GetCalculatedRadius",
      (void *)sj_srv_dir_light_get_calcrad, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHT, "GetColour",
      (void *)sj_srv_dir_light_get_colour, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM3, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_LIGHT, "SetDisableOnSceneRemoval",
      (void *)sj_srv_dir_light_set_dissr, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_BOOL, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_LIGHT, "GetDisableOnSceneRemoval",
      (void *)sj_srv_dir_light_get_dissr, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_MINIMAP, "SetCanUseCache",
      (void *)sj_srv_dir_mm_set_canucache, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_BOOL, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_MINIMAP, "SetIsProxy",
      (void *)sj_srv_dir_mm_set_isproxy, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_BOOL, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_MINIMAP, "SetAlwaysOutsideVRS",
      (void *)sj_srv_dir_mm_set_alwoutvrs, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_BOOL, 0, 0, SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_MINIMAP, "GetAlwaysOutsideVRS",
      (void *)sj_srv_dir_mm_get_alwoutvrs, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_SOUND, "OverrideVolumeMultiplier",
      (void *)sj_srv_dir_snd_overvolmult, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0, SJ_DRET_VOID, 0, 0 },

    { SJ_WIN64_LUNA_GCREEP, "OnCreep",
      (void *)sj_srv_dir_gc_on_creep, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ROADMGR, "IsOnRoad",
      (void *)sj_srv_dir_rm_is_on_road, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_PATHFINDER, "HasWall",
      (void *)sj_srv_dir_pf_has_wall, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PATHFINDER, "GetSearchStatus",
      (void *)sj_srv_dir_pf_get_status, 2, 3, SJ_DARG_SELF_THIS, SJ_DARG_INT32, SJ_DARG_OUT3_PTR, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PATHFINDER, "KillSearch",
      (void *)sj_srv_dir_pf_kill_search, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0, SJ_DRET_VOID, 0, 0 },

    { SJ_WIN64_LUNA_MAP, "IsNotValidGroundAtPoint",
      (void *)sj_srv_dir_map_is_notvalid, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_OPT_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_MAP, "GetNodeIdAtPoint",
      (void *)sj_srv_dir_map_get_nodeid_pt, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_MAP, "GetTileNodeId",
      (void *)sj_srv_dir_map_get_tilenode, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_INT32, SJ_DARG_INT32, 0,
      SJ_DRET_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_MAP, "GetIslandAtPoint",
      (void *)sj_srv_dir_map_get_island, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_NUM, SJ_DCALL_PURE_READ, 0 },

    { SJ_WIN64_LUNA_NETWORK, "GetUserFlags",
      (void *)sj_srv_dir_net_get_uflags, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETWORK, "IsServerAdmin",
      (void *)sj_srv_dir_net_is_admin, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETWORK, "IsConsecutiveMatch",
      (void *)sj_srv_dir_net_is_consec, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETWORK, "IsPlayingWithFriends",
      (void *)sj_srv_dir_net_is_friends, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_NETWORK, "IsBorrowed",
      (void *)sj_srv_dir_net_is_borrowed, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },

    /* Wave 4 R25+R26 Leaves (+13 -> 229 total) */
    { SJ_WIN64_LUNA_ENTITY, "HasAnyTag",
      (void *)sj_srv_dir_ent_has_any_tag_r26, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_OPT_STR_PTR, SJ_DARG_OPT_STR_PTR,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ENTITY, "HasAllTags",
      (void *)sj_srv_dir_ent_has_all_tags_r26, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_OPT_STR_PTR, SJ_DARG_OPT_STR_PTR,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_TRANSFORM, "SetIsOnPlatform",
      (void *)sj_srv_dir_tr_set_on_platform, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_BOOL, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "IsPassable",
      (void *)sj_srv_dir_phys_is_passable, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "CheckGridOffset",
      (void *)sj_srv_dir_phys_check_grid, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetInheritsSortKey",
      (void *)sj_srv_dir_anim_get_inh_sort, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_OPT_BOOL, SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetInheritsSortKey",
      (void *)sj_srv_dir_anim_set_inh_sort, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_BOOL, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetHue",
      (void *)sj_srv_dir_anim_get_hue, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetSaturation",
      (void *)sj_srv_dir_anim_get_sat, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "GetBrightness",
      (void *)sj_srv_dir_anim_get_bri, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_OPT_NUM, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "OverrideShade",
      (void *)sj_srv_dir_anim_ovr_shade, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_NUM, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetErosionParams",
      (void *)sj_srv_dir_anim_set_erosion, 4, 4, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetHatOffset",
      (void *)sj_srv_dir_anim_set_hat_off, 3, 3, SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, 0,
      SJ_DRET_VOID, 0, 0 },

    /* Wave 5 R27+R28 Leaves (+7 -> 236 total) */
    { SJ_WIN64_LUNA_SOUND, "SetParameter",
      (void *)sj_srv_dir_snd_set_param_r27, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_STR_PTR, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ANIMSTATE, "SetClientsideBuildOverride",
      (void *)sj_srv_dir_anim_set_csbo_r27, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_STR_PTR, SJ_DARG_STR_PTR, SJ_DARG_STR_PTR,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "Retire",
      (void *)sj_srv_dir_ent_retire_r27, 1, 1, SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "SetParent",
      (void *)sj_srv_dir_ent_set_parent_r28, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_OPT_UDATA_THIS, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_ENTITY, "set",
      (void *)sj_srv_dir_nv_ent_set_nil_r28, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_OPT_STR_PTR, 0, 0,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_NV_ENTITY, "set_local",
      (void *)sj_srv_dir_nv_ent_set_local_nil_r28, 2, 2, SJ_DARG_SELF_THIS, SJ_DARG_OPT_STR_PTR, 0, 0,
      SJ_DRET_VOID, 0, 0 },
#ifdef STARVEJIT_HAS_R28_BRIDGE_HELPERS
    { SJ_WIN64_LUNA_SIM, "CreateEntity",
      (void *)sj_srv_dir_sim_create_entity_r28, 1, 2, SJ_DARG_SELF_THIS, SJ_DARG_LUA_STATE, 0, 0,
      SJ_DRET_UDATA, 0, 0 },
#endif

    /* Wave 6 R30 Leaves (+7 verified zero-Lua-reentry -> 243 total) */
    { SJ_WIN64_LUNA_MAP, "GetTileCenterPoint",
      (void *)sj_srv_dir_map_get_tile_center_w6, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_OUT3_PTR,
      SJ_DRET_NUM3, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_MAP, "TileVisited",
      (void *)sj_srv_dir_map_tile_visited_w6, 3, 3,
      SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, 0,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PATHFINDER, "HasStaticHoppablePlatform",
      (void *)sj_srv_dir_pf_has_hoppable_w6, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },
    { SJ_WIN64_LUNA_PATHFINDER, "AddWall",
      (void *)sj_srv_dir_pf_add_wall_w6, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_PATHFINDER, "RemoveWall",
      (void *)sj_srv_dir_pf_rem_wall_w6, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_NUM,
      SJ_DRET_VOID, 0, 0 },
    { SJ_WIN64_LUNA_ENTITY, "SetSelected",
      (void *)sj_srv_dir_ent_set_selected_w6, 2, 2,
      SJ_DARG_SELF_THIS, SJ_DARG_STRICT_BOOL, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NOFPRCLOBBER, 0 },
    { SJ_WIN64_LUNA_ENTITY, "CanPredictMovement",
      (void *)sj_srv_dir_ent_can_predict_w6, 1, 1,
      SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_BOOL, SJ_DCALL_PURE_READ, 0 },

    /* Wave 7 Opt 24 (Opt 74E-1): +2 SJ_DRET_NUM2 Map pure leaves (243 -> 245 total) */
#ifdef STARVEJIT_HAS_R32_BRIDGE_HELPERS
    { SJ_WIN64_LUNA_MAP, "GetTileCoordsAtPoint",
      (void *)sj_srv_dir_map_get_tile_coords_w7, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_OUT3_PTR,
      SJ_DRET_NUM2, SJ_DCALL_PURE_READ | SJ_DCALL_NO_TAB_MUT, 0 },
    { SJ_WIN64_LUNA_MAP, "GetTileXYAtPoint",
      (void *)sj_srv_dir_map_get_tile_xy_w7, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_OUT3_PTR,
      SJ_DRET_NUM2, SJ_DCALL_PURE_READ | SJ_DCALL_NO_TAB_MUT, 0 },
#endif

    /* Wave 8 Opt 32 (Wave 12): +6 Direct-Bridge leaves (245 -> 251 total) */
    { SJ_WIN64_LUNA_SIM, "GetRealTime",
      (void *)sj_srv_dir_sim_get_realtime_w8, 1, 1,
      SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_NUM, SJ_DCALL_PURE_READ | SJ_DCALL_NO_TAB_MUT, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "ClearLocalCollisionMask",
      (void *)sj_srv_dir_phys_clr_local_cmask_w8, 1, 1,
      SJ_DARG_SELF_THIS, 0, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NO_TAB_MUT, 0 },
    { SJ_WIN64_LUNA_PHYSICS, "SetLocalCollisionMask",
      (void *)sj_srv_dir_phys_set_local_cmask_w8, 2, 2,
      SJ_DARG_SELF_THIS, SJ_DARG_INT32, 0, 0,
      SJ_DRET_VOID, SJ_DCALL_NO_TAB_MUT, 0 },
#ifdef STARVEJIT_HAS_R32_BRIDGE_HELPERS
    { SJ_WIN64_LUNA_PATHFINDER, "GetPathTileIndexFromPoint",
      (void *)sj_srv_dir_pf_get_tile_idx_w8, 4, 4,
      SJ_DARG_SELF_THIS, SJ_DARG_NUM, SJ_DARG_NUM, SJ_DARG_OUT3_PTR,
      SJ_DRET_NUM2, SJ_DCALL_PURE_READ | SJ_DCALL_NO_TAB_MUT, 0 },
    { SJ_WIN64_LUNA_MAP, "GetSize",
      (void *)sj_srv_dir_map_get_size_w8, 1, 2,
      SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM2, SJ_DCALL_PURE_READ | SJ_DCALL_NO_TAB_MUT, 0 },
    { SJ_WIN64_LUNA_MAP, "GetWorldSize",
      (void *)sj_srv_dir_map_get_size_w8, 1, 2,
      SJ_DARG_SELF_THIS, SJ_DARG_OUT3_PTR, 0, 0,
      SJ_DRET_NUM2, SJ_DCALL_PURE_READ | SJ_DCALL_NO_TAB_MUT, 0 },
#endif
  };
  size_t i, n = sizeof(specs) / sizeof(specs[0]);
  size_t total = n;
  int count = 0;

  /* Purge stale Lua/GC caches on every newly created lua_State (ABA safety). */
  sj_srv_purge_lua_caches();

  if (!L || !g_srv_verified || !g_srv_direct_verified)
    return 0;
  if (sj_srv_env_is_disabled("STARVEJIT_DST_ENGINE_OPT") ||
      sj_srv_env_is_disabled("STARVEJIT_DST_DIRECT_BRIDGE"))
    return 0;

  for (i = 0; i < n; i++) {
    const SjSrvDbSpec *sp = &specs[i];
    const SjWin64LunaClassRva *lc = &g_srv_rvas->luna[sp->cls_idx];
    uintptr_t reg_rva;
    void *native_fn = sp->native_fn;
    /* SetParent can trigger sleep/wake callbacks. A trace returning from
       the native leaf was observed with a displaced Lua frame. Keep the
       normal C call boundary for these mutations. */
    if (sp->cls_idx == SJ_WIN64_LUNA_ENTITY && strcmp(sp->method_name, "SetParent") == 0)
      continue;
    reg_rva = sj_win64_find_luna_reg_rva(g_srv_base, lc->reg_table_rva, sp->method_name);
    if (!reg_rva)
      continue;
    /* Client-specific NetworkProxy semantics: NEVER bind const_true on client! */
    if (g_srv_rvas->is_client && sp->cls_idx == SJ_WIN64_LUNA_NETPROXY) {
      if (strcmp(sp->method_name, "IsDedicated") == 0)
        native_fn = (void *)sj_srv_dir_np_const_false;
      else if (strcmp(sp->method_name, "GetIsHosting") == 0)
        native_fn = (void *)sj_srv_dir_np_client_is_hosting;
    }
    SJDirectCFuncDesc d;
    memset(&d, 0, sizeof(d));
    d.lua_cfunc        = (lua_CFunction)(g_srv_base + lc->thunk_rva);
    d.match_uv0_lud    = 1;
    d.expected_uv0_lud = (void *)(g_srv_base + reg_rva);
    d.native_fn        = native_fn;
    d.nlua_args        = sp->nlua_args;
    d.nnative_args     = sp->nnative_args;
    if ((sp->cls_idx == SJ_WIN64_LUNA_ANIMSTATE && strcmp(sp->method_name, "PlayAnimation") == 0) ||
        (sp->cls_idx == SJ_WIN64_LUNA_SOUND && strcmp(sp->method_name, "PlaySound") == 0) ||
        (sp->cls_idx == SJ_WIN64_LUNA_ENTITY &&
         (strcmp(sp->method_name, "HasAnyTag") == 0 || strcmp(sp->method_name, "HasAllTags") == 0)))
      d.min_lua_args = 2;
    else if (sp->cls_idx == SJ_WIN64_LUNA_NV_ENTITY &&
             (strcmp(sp->method_name, "set") == 0 || strcmp(sp->method_name, "set_local") == 0))
      d.min_lua_args = 1;
    d.arg_kinds[0]     = sp->a0;
    d.arg_kinds[1]     = sp->a1;
    d.arg_kinds[2]     = sp->a2;
    d.arg_kinds[3]     = sp->a3;
    if ((sp->cls_idx == SJ_WIN64_LUNA_MAP &&
         (strcmp(sp->method_name, "GetTileCenterPoint") == 0 ||
          strcmp(sp->method_name, "GetTileCoordsAtPoint") == 0 ||
          strcmp(sp->method_name, "GetTileXYAtPoint") == 0)) ||
        (sp->cls_idx == SJ_WIN64_LUNA_PATHFINDER &&
         strcmp(sp->method_name, "GetPathTileIndexFromPoint") == 0)) {
      /* All four ignore pos[1] (y): pass (self=1, x=2, z=4, out3). */
      d.arg_lua_pos[0] = 1;
      d.arg_lua_pos[1] = 2;
      d.arg_lua_pos[2] = 4;
      d.arg_lua_pos[3] = 0;
    }
    d.ret_kind         = sp->ret_kind;
    d.flags            = sp->flags;
    d.ud_mt_name       = lc->class_name;
    d.min_ud_len       = 0x18;
    d.tag_ofs          = 0x08;
    d.this_ofs         = 0x00;
    d.expected_tag     = (void *)(g_srv_base + lc->tag_rva);
    d.str_hash_fn      = sp->use_strhash ? sj_srv_string_hash_len : NULL;
    if (starvejit_register_direct_cfunc(L, &d) == 0)
      count++;
  }
#ifdef STARVEJIT_HAS_DIRECT_TAB_RET
  if (g_srv_direct_findent_ok || g_srv_direct_findent_reg_ok) {
    const SjWin64LunaClassRva *sim_lc = &g_srv_rvas->luna[SJ_WIN64_LUNA_SIM];
    sj_srv_warm_lua_caches(L);
    if (g_srv_direct_findent_ok && sim_lc->thunk_rva && sim_lc->reg_table_rva) {
      total++;
      uintptr_t reg_rva = sj_win64_find_luna_reg_rva(g_srv_base, sim_lc->reg_table_rva, "FindEntities");
      if (reg_rva) {
        SJDirectCFuncDesc d;
        memset(&d, 0, sizeof(d));
        d.lua_cfunc        = (lua_CFunction)(g_srv_base + sim_lc->thunk_rva);
        d.match_uv0_lud    = 1;
        d.expected_uv0_lud = (void *)(g_srv_base + reg_rva);
        d.native_fn        = (void *)sj_srv_dir_sim_find_entities;
        d.nlua_args        = 8;
        d.min_lua_args     = 5;
        d.nnative_args     = 9;
        d.arg_kinds[0] = SJ_DARG_SELF_THIS;   d.arg_lua_pos[0] = 1;
        d.arg_kinds[1] = SJ_DARG_LUA_STATE;   d.arg_lua_pos[1] = 0;
        d.arg_kinds[2] = SJ_DARG_NUM;         d.arg_lua_pos[2] = 2;
        d.arg_kinds[3] = SJ_DARG_NUM;         d.arg_lua_pos[3] = 3;
        d.arg_kinds[4] = SJ_DARG_NUM;         d.arg_lua_pos[4] = 4;
        d.arg_kinds[5] = SJ_DARG_NUM;         d.arg_lua_pos[5] = 5;
        d.arg_kinds[6] = SJ_DARG_OPT_TAB_PTR; d.arg_lua_pos[6] = 6;
        d.arg_kinds[7] = SJ_DARG_OPT_TAB_PTR; d.arg_lua_pos[7] = 7;
        d.arg_kinds[8] = SJ_DARG_OPT_TAB_PTR; d.arg_lua_pos[8] = 8;
        d.ret_kind         = SJ_DRET_TAB;
        d.flags            = SJ_DCALL_NO_TAB_MUT;
        d.ud_mt_name       = sim_lc->class_name;
        d.min_ud_len       = 0x18;
        d.tag_ofs          = 0x08;
        d.this_ofs         = 0x00;
        d.expected_tag     = (void *)(g_srv_base + sim_lc->tag_rva);
        if (starvejit_register_direct_cfunc(L, &d) == 0)
          count++;
      }
    }
    if (g_srv_direct_findent_reg_ok && sim_lc->thunk_rva && sim_lc->reg_table_rva) {
      total++;
      uintptr_t reg_rva = sj_win64_find_luna_reg_rva(g_srv_base, sim_lc->reg_table_rva, "FindEntities_Registered");
      if (reg_rva) {
        SJDirectCFuncDesc d;
        memset(&d, 0, sizeof(d));
        d.lua_cfunc        = (lua_CFunction)(g_srv_base + sim_lc->thunk_rva);
        d.match_uv0_lud    = 1;
        d.expected_uv0_lud = (void *)(g_srv_base + reg_rva);
        d.native_fn        = (void *)sj_srv_dir_sim_find_entities_reg;
        d.nlua_args        = 6;
        d.min_lua_args     = 6;
        d.nnative_args     = 7;
        d.arg_kinds[0] = SJ_DARG_SELF_THIS; d.arg_lua_pos[0] = 1;
        d.arg_kinds[1] = SJ_DARG_LUA_STATE; d.arg_lua_pos[1] = 0;
        d.arg_kinds[2] = SJ_DARG_NUM;       d.arg_lua_pos[2] = 2;
        d.arg_kinds[3] = SJ_DARG_NUM;       d.arg_lua_pos[3] = 3;
        d.arg_kinds[4] = SJ_DARG_NUM;       d.arg_lua_pos[4] = 4;
        d.arg_kinds[5] = SJ_DARG_NUM;       d.arg_lua_pos[5] = 5;
        d.arg_kinds[6] = SJ_DARG_NUM;       d.arg_lua_pos[6] = 6;
        d.ret_kind         = SJ_DRET_TAB;
        d.flags            = SJ_DCALL_NO_TAB_MUT;
        d.ud_mt_name       = sim_lc->class_name;
        d.min_ud_len       = 0x18;
        d.tag_ofs          = 0x08;
        d.this_ofs         = 0x00;
        d.expected_tag     = (void *)(g_srv_base + sim_lc->tag_rva);
        if (starvejit_register_direct_cfunc(L, &d) == 0)
          count++;
      }
    }
  }
#endif
  if (count > 0 && !g_srv_direct_logged && g_srv_log) {
    g_srv_direct_logged = 1;
    g_srv_log("%s Direct-Bridge (Win64): registered %d/%zu verified C++ leaf intrinsics (Opt 64A guarded)",
              g_srv_rvas->is_client ? "Client" : "Server", count, total);
  }
  return count;
#else
  (void)L;
  return 0;
#endif
}

/* =========================================================================
** Opt 11: Win32 Mmap ZIP O(1) EOCD/CD Reader + Reusable LLP64 Zlib Engine
** ========================================================================= */

static inline uint16_t sj_rd16le(const uint8_t *p)
{
  return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t sj_rd32le(const uint8_t *p)
{
  return (uint32_t)p[0] |
         ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

static uint32_t sj_zip_path_hash(const char *s, size_t len)
{
  uint32_t h = 2166136261U;
  size_t i;
  for (i = 0; i < len; i++) {
    uint8_t c = (uint8_t)s[i];
    if (c == '\\') c = '/';
    if (c >= 'A' && c <= 'Z') c = (uint8_t)(c + 32);
    h ^= c;
    h *= 16777619U;
  }
  return h ? h : 1U;
}

static int sj_zip_path_eq(const char *a, size_t alen, const char *b, size_t blen)
{
  size_t i;
  if (alen != blen)
    return 0;
  for (i = 0; i < alen; i++) {
    uint8_t ca = (uint8_t)a[i];
    uint8_t cb = (uint8_t)b[i];
    if (ca == '\\') ca = '/';
    if (cb == '\\') cb = '/';
    if (ca >= 'A' && ca <= 'Z') ca = (uint8_t)(ca + 32);
    if (cb >= 'A' && cb <= 'Z') cb = (uint8_t)(cb + 32);
    if (ca != cb)
      return 0;
  }
  return 1;
}

SJ_SRV_API void sj_srv_zip_free(SjWinZipIndex *idx)
{
  if (!idx) return;
  free(idx->slots);
  memset(idx, 0, sizeof(*idx));
}

SJ_SRV_API int sj_srv_zip_parse(SjWinZipIndex *idx, const uint8_t *buf, size_t sz)
{
  size_t min_pos, pos;
  int found = 0;
  uint16_t nentries;
  uint32_t cd_size, cd_off;
  uint32_t cap, mask, i;
  size_t cur;

  memset(idx, 0, sizeof(*idx));
  if (!buf || sz < 22)
    return 0;

  min_pos = (sz > 65557) ? (sz - 65557) : 0;
  pos = sz - 22;
  for (;;) {
    if (sj_rd32le(buf + pos) == 0x06054b50U) {
      uint16_t comment_len = sj_rd16le(buf + pos + 20);
      if (pos + 22 + comment_len == sz) {
        found = 1;
        break;
      }
    }
    if (pos == min_pos)
      break;
    pos--;
  }
  if (!found)
    return 0;

  /* Reject multi-disk / ZIP64 sentinels cleanly. */
  if (sj_rd16le(buf + pos + 4) != 0 || sj_rd16le(buf + pos + 6) != 0)
    return 0;
  nentries = sj_rd16le(buf + pos + 10);
  cd_size  = sj_rd32le(buf + pos + 12);
  cd_off   = sj_rd32le(buf + pos + 16);
  if (nentries == 0xffffU || cd_size == 0xffffffffU || cd_off == 0xffffffffU)
    return 0;
  if ((uint64_t)cd_off + (uint64_t)cd_size > sz)
    return 0;

  cap = 64U;
  while (cap < (uint32_t)nentries * 2U) {
    if (cap > 0x1000000U)
      return 0;
    cap <<= 1;
  }
  idx->slots = (SjWinZipEntry *)calloc(cap, sizeof(SjWinZipEntry));
  if (!idx->slots)
    return 0;
  idx->base = buf;
  idx->size = sz;
  idx->cap  = cap;
  idx->mask = mask = cap - 1;

  cur = cd_off;
  for (i = 0; i < nentries; i++) {
    uint16_t method, nlen, elen, clen;
    uint32_t csz, usz, lhoff, h, slot;
    if (cur + 46 > (size_t)cd_off + cd_size) {
      sj_srv_zip_free(idx);
      return 0;
    }
    if (sj_rd32le(buf + cur) != 0x02014b50U) {
      sj_srv_zip_free(idx);
      return 0;
    }
    method = sj_rd16le(buf + cur + 10);
    csz    = sj_rd32le(buf + cur + 20);
    usz    = sj_rd32le(buf + cur + 24);
    nlen   = sj_rd16le(buf + cur + 28);
    elen   = sj_rd16le(buf + cur + 30);
    clen   = sj_rd16le(buf + cur + 32);
    lhoff  = sj_rd32le(buf + cur + 42);
    if (cur + 46 + nlen + elen + clen > (size_t)cd_off + cd_size) {
      sj_srv_zip_free(idx);
      return 0;
    }
    if (nlen > 0 && csz != 0xffffffffU && usz != 0xffffffffU && lhoff != 0xffffffffU) {
      h = sj_zip_path_hash((const char *)(buf + cur + 46), nlen);
      slot = h & mask;
      while (idx->slots[slot].hash != 0)
        slot = (slot + 1) & mask;
      idx->slots[slot].hash          = h;
      idx->slots[slot].local_hdr_off = lhoff;
      idx->slots[slot].comp_size     = csz;
      idx->slots[slot].uncomp_size   = usz;
      idx->slots[slot].method        = method;
      idx->slots[slot].name_len      = nlen;
      idx->slots[slot].name_off      = (uint32_t)(cur + 46);
      idx->count++;
    }
    cur += 46U + nlen + elen + clen;
  }
  return 1;
}

SJ_SRV_API const SjWinZipEntry *sj_srv_zip_find(const SjWinZipIndex *idx,
                                                const char *path)
{
  size_t len;
  uint32_t h, slot;

  if (!idx || !idx->slots || !path)
    return NULL;
  len = strlen(path);
  h = sj_zip_path_hash(path, len);
  slot = h & idx->mask;
  while (idx->slots[slot].hash != 0) {
    const SjWinZipEntry *e = &idx->slots[slot];
    if (e->hash == h &&
        sj_zip_path_eq((const char *)(idx->base + e->name_off), e->name_len, path, len)) {
      return e;
    }
    slot = (slot + 1) & idx->mask;
  }
  return NULL;
}

SJ_SRV_API int sj_srv_zip_get_data_slice(const SjWinZipIndex *idx,
                                         const SjWinZipEntry *ent,
                                         const uint8_t **out_ptr,
                                         uint32_t *out_comp_size)
{
  size_t lh, data_off;
  uint16_t nlen, elen;

  if (!idx || !idx->base || !ent || !out_ptr || !out_comp_size)
    return 0;
  lh = ent->local_hdr_off;
  if (lh + 30 > idx->size || sj_rd32le(idx->base + lh) != 0x04034b50U)
    return 0;
  nlen = sj_rd16le(idx->base + lh + 26);
  elen = sj_rd16le(idx->base + lh + 28);
  data_off = lh + 30 + nlen + elen;
  if (data_off + ent->comp_size > idx->size)
    return 0;
  *out_ptr = idx->base + data_off;
  *out_comp_size = ent->comp_size;
  return 1;
}

/* Built-in DST zlib 1.2.3 function pointers (verified in Opt 11 init). */
typedef int (*srv_z_inflate_init2_fn)(SjZStreamWin64 *strm, int wbits,
                                      const char *version, int stream_size);
typedef int (*srv_z_inflate_reset_fn)(SjZStreamWin64 *strm);
typedef int (*srv_z_inflate_fn)(SjZStreamWin64 *strm, int flush);
typedef int (*srv_z_inflate_end_fn)(SjZStreamWin64 *strm);

static srv_z_inflate_init2_fn g_srv_z_init2 = NULL;
static srv_z_inflate_reset_fn g_srv_z_reset = NULL;
static srv_z_inflate_fn       g_srv_z_inflate = NULL;
static srv_z_inflate_end_fn   g_srv_z_end = NULL;
static int                    g_srv_zlib_verified = 0;

static lua_CFunction          g_srv_orig_kleiloadlua = NULL;
static sj_dst_opt_chunk_load_cb_fn g_srv_chunk_load_cb = NULL;

void sj_dst_opt_win64_server_set_chunk_load_cb(sj_dst_opt_chunk_load_cb_fn cb)
{
  g_srv_chunk_load_cb = cb;
}
static SRWLOCK                g_srv_zip_lock = SRWLOCK_INIT;
static int                    g_srv_zip_init_done = 0;
static HANDLE                 g_srv_zip_hfile = INVALID_HANDLE_VALUE;
static HANDLE                 g_srv_zip_hmap = NULL;
static const uint8_t         *g_srv_zip_view = NULL;
static SjWinZipIndex          g_srv_scripts_zip;
static SjZStreamWin64         g_srv_zstrm;
static int                    g_srv_zstrm_ready = 0;
static uint8_t               *g_srv_inflate_buf = NULL;
static size_t                 g_srv_inflate_cap = 0;

static int sj_srv_zip_try_open_scripts(void)
{
  static const char *const candidates[] = {
    "../data/databundles/scripts.zip",
    "data/databundles/scripts.zip"
  };
  size_t i;

  if (g_srv_zip_init_done)
    return (g_srv_scripts_zip.slots != NULL);
  g_srv_zip_init_done = 1;

  for (i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
    LARGE_INTEGER fsz;
    HANDLE hf = CreateFileA(candidates[i], GENERIC_READ, FILE_SHARE_READ,
                            NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE)
      continue;
    if (!GetFileSizeEx(hf, &fsz) || fsz.QuadPart < 22 || fsz.QuadPart > (256LL << 20)) {
      CloseHandle(hf);
      continue;
    }
    HANDLE hm = CreateFileMappingA(hf, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!hm) {
      CloseHandle(hf);
      continue;
    }
    const uint8_t *view = (const uint8_t *)MapViewOfFile(hm, FILE_MAP_READ, 0, 0, 0);
    if (!view) {
      CloseHandle(hm);
      CloseHandle(hf);
      continue;
    }
    if (!sj_srv_zip_parse(&g_srv_scripts_zip, view, (size_t)fsz.QuadPart)) {
      UnmapViewOfFile(view);
      CloseHandle(hm);
      CloseHandle(hf);
      continue;
    }
    g_srv_zip_hfile = hf;
    g_srv_zip_hmap  = hm;
    g_srv_zip_view  = view;
    return 1;
  }
  return 0;
}

static int sj_srv_loose_file_exists(const char *rel_path)
{
  char buf[512];
  if (GetFileAttributesA(rel_path) != INVALID_FILE_ATTRIBUTES)
    return 1;
  if (snprintf(buf, sizeof(buf), "../data/%s", rel_path) < (int)sizeof(buf) &&
      GetFileAttributesA(buf) != INVALID_FILE_ATTRIBUTES)
    return 1;
  if (snprintf(buf, sizeof(buf), "data/%s", rel_path) < (int)sizeof(buf) &&
      GetFileAttributesA(buf) != INVALID_FILE_ATTRIBUTES)
    return 1;
  return 0;
}

static int sj_srv_kleiloadlua_hook(lua_State *L)
{
  const char *fname = luaL_checklstring(L, 1, NULL);
  const char *modname = luaL_optlstring(L, 2, NULL, NULL);
  const char *assetname = luaL_optlstring(L, 3, NULL, NULL);

  /* Fall back to stock for mod-manifest loads or non-scripts/ paths. */
  if (!fname || (modname && assetname) || strncmp(fname, "scripts/", 8) != 0)
    return g_srv_orig_kleiloadlua(L);

  if (sj_srv_loose_file_exists(fname))
    return g_srv_orig_kleiloadlua(L);

  AcquireSRWLockExclusive(&g_srv_zip_lock);
  if (!sj_srv_zip_try_open_scripts()) {
    ReleaseSRWLockExclusive(&g_srv_zip_lock);
    return g_srv_orig_kleiloadlua(L);
  }

  {
    const SjWinZipEntry *ent = sj_srv_zip_find(&g_srv_scripts_zip, fname);
    const uint8_t *comp_ptr = NULL;
    uint32_t comp_sz = 0;
    const char *lua_buf = NULL;
    size_t lua_len = 0;
    int ok = 0;

    if (ent && sj_srv_zip_get_data_slice(&g_srv_scripts_zip, ent, &comp_ptr, &comp_sz)) {
      if (ent->method == 0 && comp_sz == ent->uncomp_size) {
        lua_buf = (const char *)comp_ptr;
        lua_len = ent->uncomp_size;
        ok = 1;
      } else if (ent->method == 8 && g_srv_zlib_verified && ent->uncomp_size <= (32U << 20)) {
        size_t need = (size_t)ent->uncomp_size + 1U;
        if (need > g_srv_inflate_cap) {
          size_t new_cap = g_srv_inflate_cap ? g_srv_inflate_cap : 65536U;
          while (new_cap < need)
            new_cap *= 2U;
          uint8_t *nb = (uint8_t *)realloc(g_srv_inflate_buf, new_cap);
          if (nb) {
            g_srv_inflate_buf = nb;
            g_srv_inflate_cap = new_cap;
          }
        }
        if (g_srv_inflate_buf && g_srv_inflate_cap >= need) {
          int zrc;
          if (!g_srv_zstrm_ready) {
            memset(&g_srv_zstrm, 0, sizeof(g_srv_zstrm));
            zrc = g_srv_z_init2(&g_srv_zstrm, -15, "1.2.3", (int)sizeof(SjZStreamWin64));
            if (zrc == 0)
              g_srv_zstrm_ready = 1;
          } else {
            zrc = g_srv_z_reset(&g_srv_zstrm);
          }
          if (g_srv_zstrm_ready && zrc == 0) {
            g_srv_zstrm.next_in   = comp_ptr;
            g_srv_zstrm.avail_in  = comp_sz;
            g_srv_zstrm.next_out  = g_srv_inflate_buf;
            g_srv_zstrm.avail_out = ent->uncomp_size;
            zrc = g_srv_z_inflate(&g_srv_zstrm, 4 /* Z_FINISH */);
            if (zrc == 1 /* Z_STREAM_END */ && g_srv_zstrm.total_out == ent->uncomp_size) {
              g_srv_inflate_buf[ent->uncomp_size] = 0;
              lua_buf = (const char *)g_srv_inflate_buf;
              lua_len = ent->uncomp_size;
              ok = 1;
            } else {
              g_srv_z_end(&g_srv_zstrm);
              g_srv_zstrm_ready = 0;
            }
          }
        }
      }
    }

    if (ok) {
      char stack_copy[16384];
      char *heap_copy = NULL;
      const char *load_src = lua_buf;
      int lrc;

      /* Release SRWLOCK BEFORE calling any Lua API (luaL_loadbuffer can
         longjmp on OOM; STORED view is immutable, DEFLATE buffer is shared). */
      if (ent->method == 8) {
        if (lua_len <= sizeof(stack_copy)) {
          memcpy(stack_copy, lua_buf, lua_len);
          load_src = stack_copy;
        } else {
          heap_copy = (char *)malloc(lua_len);
          if (heap_copy) {
            memcpy(heap_copy, lua_buf, lua_len);
            load_src = heap_copy;
          } else {
            ReleaseSRWLockExclusive(&g_srv_zip_lock);
            return g_srv_orig_kleiloadlua(L);
          }
        }
      }
      ReleaseSRWLockExclusive(&g_srv_zip_lock);

      lrc = luaL_loadbuffer(L, load_src, lua_len, fname);
      free(heap_copy);
      if (g_srv_chunk_load_cb)
        g_srv_chunk_load_cb(L);
      if (lrc == 0)
        starvejit_setfuncsource(L, -1, fname);
      return 1;
    }
  }

  ReleaseSRWLockExclusive(&g_srv_zip_lock);
  return g_srv_orig_kleiloadlua(L);
}

static int sj_srv_install_opt11_loadlua(void)
{
  static const uint8_t sig_reset[8]   = {0x48, 0x85, 0xc9, 0x74, 0x5a, 0x48, 0x8b, 0x51};
  static const uint8_t sig_init2[8]   = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x83};
  static const uint8_t sig_inflate[8] = {0x89, 0x54, 0x24, 0x10, 0x53, 0x41, 0x55, 0x41};
  static const uint8_t sig_end[8]     = {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b};
  static const uint8_t sig_kll[16]    = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c,
    0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57
  };
  uintptr_t orig = 0;

  if (!sj_srv_verify_bytes(g_srv_rvas->zip.zlib_inflate_reset, sig_reset, 8, "zlib::inflateReset") ||
      !sj_srv_verify_bytes(g_srv_rvas->zip.zlib_inflate_init2, sig_init2, 8, "zlib::inflateInit2_") ||
      !sj_srv_verify_bytes(g_srv_rvas->zip.zlib_inflate, sig_inflate, 8, "zlib::inflate") ||
      !sj_srv_verify_bytes(g_srv_rvas->zip.zlib_inflate_end, sig_end, 8, "zlib::inflateEnd")) {
    return 0;
  }
  g_srv_z_reset   = (srv_z_inflate_reset_fn)(g_srv_base + g_srv_rvas->zip.zlib_inflate_reset);
  g_srv_z_init2   = (srv_z_inflate_init2_fn)(g_srv_base + g_srv_rvas->zip.zlib_inflate_init2);
  g_srv_z_inflate = (srv_z_inflate_fn)(g_srv_base + g_srv_rvas->zip.zlib_inflate);
  g_srv_z_end     = (srv_z_inflate_end_fn)(g_srv_base + g_srv_rvas->zip.zlib_inflate_end);
  g_srv_zlib_verified = 1;

  if (!sj_srv_install_detour(g_srv_rvas->zip.kleiloadlua, sig_kll, sizeof(sig_kll), 10,
                             (uintptr_t)sj_srv_kleiloadlua_hook, &orig,
                             "kleiloadlua")) {
    return 0;
  }
  g_srv_orig_kleiloadlua = (lua_CFunction)orig;
  return 1;
}

/* =========================================================================
** Opt 12: cAnimManager::FindBuild & FindAnim Self-Verifying O(1) Caches
** ========================================================================= */

#define SJ_SRV_ANIM_BUILD_CACHE_SZ 64U
#define SJ_SRV_ANIM_ANIM_CACHE_SZ  128U

typedef struct SjSrvBuildCacheSlot {
  const void             *mgr;
  const SjMsvcBuildEntry *beg;
  const SjMsvcBuildEntry *end;
  uint32_t                hash;
  uint32_t                idx;
} SjSrvBuildCacheSlot;

typedef struct SjSrvAnimCacheSlot {
  const void            *mgr;
  const SjMsvcBankEntry *beg;
  const SjMsvcBankEntry *end;
  uint32_t               bank_hash;
  uint32_t               anim_hash;
  uint32_t               bank_idx;
  uint32_t               anim_idx;
} SjSrvAnimCacheSlot;

static SjSrvBuildCacheSlot g_srv_build_cache[SJ_SRV_ANIM_BUILD_CACHE_SZ];
static SjSrvAnimCacheSlot  g_srv_anim_cache[SJ_SRV_ANIM_ANIM_CACHE_SZ];

SJ_SRV_API void sj_srv_anim_cache_reset(void)
{
  memset(g_srv_build_cache, 0, sizeof(g_srv_build_cache));
  memset(g_srv_anim_cache, 0, sizeof(g_srv_anim_cache));
}

SJ_SRV_API void *sj_srv_anim_cache_lookup_build(const void *mgr,
                                                const SjMsvcBuildEntry *beg,
                                                const SjMsvcBuildEntry *end,
                                                uint32_t hash, int *out_hit)
{
  uint32_t slot = (hash * 2654435761u) & (SJ_SRV_ANIM_BUILD_CACHE_SZ - 1u);
  const SjSrvBuildCacheSlot *s = &g_srv_build_cache[slot];
  if (s->mgr == mgr && s->beg == beg && s->end == end && s->hash == hash) {
    size_t n = (end > beg) ? (size_t)(end - beg) : 0;
    if (s->idx < n && beg[s->idx].hash == hash) {
      if (out_hit) *out_hit = 1;
      return beg[s->idx].build_ptr;
    }
  }
  if (out_hit) *out_hit = 0;
  return NULL;
}

SJ_SRV_API void sj_srv_anim_cache_store_build(const void *mgr,
                                              const SjMsvcBuildEntry *beg,
                                              const SjMsvcBuildEntry *end,
                                              uint32_t hash, uint32_t idx)
{
  uint32_t slot = (hash * 2654435761u) & (SJ_SRV_ANIM_BUILD_CACHE_SZ - 1u);
  SjSrvBuildCacheSlot *s = &g_srv_build_cache[slot];
  s->mgr = mgr; s->beg = beg; s->end = end; s->hash = hash; s->idx = idx;
}

SJ_SRV_API const SjMsvcAnimEntry *sj_srv_anim_cache_lookup_anim(
    const void *mgr, const SjMsvcBankEntry *beg, const SjMsvcBankEntry *end,
    uint32_t bank_hash, uint32_t anim_hash, int *out_hit)
{
  uint32_t key = bank_hash ^ (anim_hash * 2654435761u);
  uint32_t slot = (key ^ (key >> 16)) & (SJ_SRV_ANIM_ANIM_CACHE_SZ - 1u);
  const SjSrvAnimCacheSlot *s = &g_srv_anim_cache[slot];
  if (s->mgr == mgr && s->beg == beg && s->end == end &&
      s->bank_hash == bank_hash && s->anim_hash == anim_hash) {
    size_t nb = (end > beg) ? (size_t)(end - beg) : 0;
    if (s->bank_idx < nb && beg[s->bank_idx].hash == bank_hash) {
      const SjMsvcBankEntry *b = &beg[s->bank_idx];
      size_t na = (b->anim_end > b->anim_beg) ? (size_t)(b->anim_end - b->anim_beg) : 0;
      if (s->anim_idx < na && b->anim_beg[s->anim_idx].hash == anim_hash) {
        if (out_hit) *out_hit = 1;
        return &b->anim_beg[s->anim_idx];
      }
    }
  }
  if (out_hit) *out_hit = 0;
  return NULL;
}

SJ_SRV_API void sj_srv_anim_cache_store_anim(
    const void *mgr, const SjMsvcBankEntry *beg, const SjMsvcBankEntry *end,
    uint32_t bank_hash, uint32_t anim_hash, uint32_t bank_idx, uint32_t anim_idx)
{
  uint32_t key = bank_hash ^ (anim_hash * 2654435761u);
  uint32_t slot = (key ^ (key >> 16)) & (SJ_SRV_ANIM_ANIM_CACHE_SZ - 1u);
  SjSrvAnimCacheSlot *s = &g_srv_anim_cache[slot];
  s->mgr = mgr; s->beg = beg; s->end = end;
  s->bank_hash = bank_hash; s->anim_hash = anim_hash;
  s->bank_idx = bank_idx; s->anim_idx = anim_idx;
}

typedef void *(*srv_find_build_fn)(void *mgr, const SjMsvcHashedString *hs);
typedef void *(*srv_find_anim_fn)(void *mgr, const SjMsvcHashedString *bank,
                                  const SjMsvcHashedString *anim, int32_t facing);
typedef void *(*srv_get_facing_fn)(const void *bank_anim, int32_t facing);

static srv_find_build_fn g_srv_orig_find_build = NULL;
static srv_find_anim_fn  g_srv_orig_find_anim  = NULL;

static void *sj_srv_find_build_fast(void *mgr, const SjMsvcHashedString *hs)
{
  const uint8_t *m = (const uint8_t *)mgr;
  const SjMsvcBuildEntry *beg = *(const SjMsvcBuildEntry *const *)(m + 0xe0);
  const SjMsvcBuildEntry *end = *(const SjMsvcBuildEntry *const *)(m + 0xe8);
  uint32_t hash = hs->hash;
  int hit = 0;
  void *res = sj_srv_anim_cache_lookup_build(mgr, beg, end, hash, &hit);
  if (hit)
    return res;

  if (beg && end > beg) {
    size_t lo = 0, hi = (size_t)(end - beg);
    while (lo < hi) {
      size_t mid = lo + ((hi - lo) >> 1);
      if (beg[mid].hash < hash) lo = mid + 1;
      else hi = mid;
    }
    if (lo < (size_t)(end - beg) && beg[lo].hash == hash) {
      sj_srv_anim_cache_store_build(mgr, beg, end, hash, (uint32_t)lo);
      return beg[lo].build_ptr;
    }
  }
  return g_srv_orig_find_build(mgr, hs);
}

static void *sj_srv_find_anim_fast(void *mgr, const SjMsvcHashedString *bank,
                                   const SjMsvcHashedString *anim, int32_t facing)
{
  const uint8_t *m = (const uint8_t *)mgr;
  const SjMsvcBankEntry *beg = *(const SjMsvcBankEntry *const *)(m + 0xc0);
  const SjMsvcBankEntry *end = *(const SjMsvcBankEntry *const *)(m + 0xc8);
  uint32_t bh = bank->hash, ah = anim->hash;
  int hit = 0;
  const SjMsvcAnimEntry *ae = sj_srv_anim_cache_lookup_anim(mgr, beg, end, bh, ah, &hit);
  if (hit) {
    return ((srv_get_facing_fn)(g_srv_base + g_srv_rvas->anim.get_facing))(
        &ae->bank_anim_data[0], facing);
  }

  if (beg && end > beg) {
    size_t blo = 0, bhi = (size_t)(end - beg);
    while (blo < bhi) {
      size_t mid = blo + ((bhi - blo) >> 1);
      if (beg[mid].hash < bh) blo = mid + 1;
      else bhi = mid;
    }
    if (blo < (size_t)(end - beg) && beg[blo].hash == bh) {
      const SjMsvcAnimEntry *ab = beg[blo].anim_beg;
      const SjMsvcAnimEntry *ae_end = beg[blo].anim_end;
      if (ab && ae_end > ab) {
        size_t alo = 0, ahi = (size_t)(ae_end - ab);
        while (alo < ahi) {
          size_t mid = alo + ((ahi - alo) >> 1);
          if (ab[mid].hash < ah) alo = mid + 1;
          else ahi = mid;
        }
        if (alo < (size_t)(ae_end - ab) && ab[alo].hash == ah) {
          sj_srv_anim_cache_store_anim(mgr, beg, end, bh, ah,
                                       (uint32_t)blo, (uint32_t)alo);
          return ((srv_get_facing_fn)(g_srv_base + g_srv_rvas->anim.get_facing))(
              &ab[alo].bank_anim_data[0], facing);
        }
      }
    }
  }
  return g_srv_orig_find_anim(mgr, bank, anim, facing);
}

static int sj_srv_install_opt12_anim_cache(int *out_build, int *out_anim)
{
  static const uint8_t sig_fb[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83,
    0xec, 0x30, 0x4c, 0x8b, 0x89, 0xe8, 0x00, 0x00
  };
  static const uint8_t sig_fa[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
    0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57
  };
  static const uint8_t sig_gf[8] = {
    0x83, 0xfa, 0x08, 0x77, 0x3e, 0x4c, 0x8d, 0x05
  };
  uintptr_t o_fb = 0, o_fa = 0;
  int ok_b = 0, ok_a = 0;

  sj_srv_anim_cache_reset();
  if (sj_srv_install_detour(g_srv_rvas->anim.find_build, sig_fb, sizeof(sig_fb), 10,
                            (uintptr_t)sj_srv_find_build_fast, &o_fb,
                            "cAnimManager::FindBuild")) {
    g_srv_orig_find_build = (srv_find_build_fn)o_fb;
    ok_b = 1;
  }
  if (sj_srv_verify_bytes(g_srv_rvas->anim.get_facing, sig_gf, 8, "cAnimBank::GetFacing") &&
      sj_srv_install_detour(g_srv_rvas->anim.find_anim, sig_fa, sizeof(sig_fa), 10,
                            (uintptr_t)sj_srv_find_anim_fast, &o_fa,
                            "cAnimManager::FindAnim")) {
    g_srv_orig_find_anim = (srv_find_anim_fn)o_fa;
    ok_a = 1;
  }
  *out_build = ok_b;
  *out_anim = ok_a;
  return (ok_b || ok_a);
}

/* =========================================================================
** Opt 13: Fast C++ Proxy Hot Paths
**   - EntityProxy::HasAnyTag & HasAllTags (zero-Lua-API TValue loop)
**   - PhysicsProxy::SetCollisionMask (zero-Lua-API TValue OR loop)
**   - EntityProxy::SetParent (zero-Lua-API TValue fast path)
**   - PathfinderProxy::IsClear (zero-Lua-API TValue + direct GCtab scan)
**   - SimProxy::FindEntities_Registered (reusable vector + gather_ints)
** ========================================================================= */

SJ_SRV_API int sj_srv_tagset_match_multi(const uint32_t *tags, uint32_t count,
                                         const uint32_t *query, size_t nq,
                                         int require_all)
{
  size_t i;
  if (!query || nq == 0 || !tags || count == 0)
    return 0;
  if (require_all) {
    for (i = 0; i < nq; i++) {
      if (!sj_srv_tagset_has_tag(tags, count, query[i]))
        return 0;
    }
    return 1;
  }
  for (i = 0; i < nq; i++) {
    if (sj_srv_tagset_has_tag(tags, count, query[i]))
      return 1;
  }
  return 0;
}

/* Pathfinder::IsClear flag hash table (verified @ 0x06c271..0x06c325) */
SJ_SRV_API int sj_srv_pf_apply_flag_hash(uint8_t flags[6], uint32_t hash, uint8_t val)
{
  switch (hash) {
    case 0x2583a46fu: flags[0] = val; return 1; /* ignorecreep  -> [rdi+0] */
    case 0x6080a217u: flags[1] = val; return 1; /* ignorewalls  -> [rdi+1] */
    case 0xdb2e7e95u: flags[2] = val; return 1; /* allowocean   -> [rdi+2] */
    case 0x9390a778u: flags[3] = val; return 1; /* flags[3]     -> [rdi+3] */
    case 0x173fbd9du: flags[4] = val; return 1; /* ignoreland   -> [rdi+4] */
    case 0x5784f61fu: flags[5] = val; return 1; /* flags[5]     -> [rdi+5] */
    default: return 0;
  }
}

typedef int (*srv_proxy_mfn_t)(void *proxy, lua_State *L);
static srv_proxy_mfn_t g_srv_orig_has_any_tag    = NULL;
static srv_proxy_mfn_t g_srv_orig_has_all_tags   = NULL;
static srv_proxy_mfn_t g_srv_orig_set_cmask      = NULL;
static srv_proxy_mfn_t g_srv_orig_set_parent     = NULL;
static srv_proxy_mfn_t g_srv_orig_pf_isclear     = NULL;
static srv_proxy_mfn_t g_srv_orig_find_ents_reg  = NULL;
static srv_proxy_mfn_t g_srv_orig_map_tcoords    = NULL;
static srv_proxy_mfn_t g_srv_orig_map_txy        = NULL;

/* Opt 13 v2 (R30B Opt 73E): Trailing-nil trim length kernel for toarrayornil (0x11cda0). */
SJ_SRV_API int sj_srv_toarrayornil_trim_len(const uint8_t *is_nil_flags, int top)
{
  int n = top;
  if (!is_nil_flags || n <= 0)
    return 0;
  while (n > 0 && is_nil_flags[n - 1] != 0u)
    n--;
  return n;
}

static int sj_srv_map_get_tcoords_hook(void *proxy, lua_State *L)
{
  /* Win64 MSVC sret ABI: (rcx=map, rdx=out_f2, r8=in_pos3) verified @ 0x06deb8! */
  typedef float *(*map_tcoords_fn)(void *map, float out2[2], const float pos[3]);
  TValue *base = L->base;
  TValue *top  = L->top;
  if ((top - base) >= 3 &&
      tvisnumber(&base[0]) && tvisnumber(&base[1]) && tvisnumber(&base[2])) {
    void *map = *(void **)((uint8_t *)proxy + 0x08);
    if (map) {
      float pos[3], out[2];
      pos[0] = (float)numberVnum(&base[0]);
      pos[1] = (float)numberVnum(&base[1]);
      pos[2] = (float)numberVnum(&base[2]);
      out[0] = 0.0f; out[1] = 0.0f;
      ((map_tcoords_fn)(g_srv_base + g_srv_rvas->direct.fn_map_get_tcoords))(map, out, pos);
      setnumV(&base[0], (double)out[0]);
      setnumV(&base[1], (double)out[1]);
      L->top = base + 2;
      return 2;
    }
  }
  return g_srv_orig_map_tcoords(proxy, L);
}

static int sj_srv_map_get_txy_hook(void *proxy, lua_State *L)
{
  typedef void (*map_txy_fn)(void *map, const float pos[3], int32_t *out_x, int32_t *out_y);
  TValue *base = L->base;
  TValue *top  = L->top;
  if ((top - base) >= 3 &&
      tvisnumber(&base[0]) && tvisnumber(&base[1]) && tvisnumber(&base[2])) {
    void *map = *(void **)((uint8_t *)proxy + 0x08);
    if (map) {
      float pos[3];
      int32_t tx = 0, ty = 0;
      pos[0] = (float)numberVnum(&base[0]);
      pos[1] = (float)numberVnum(&base[1]);
      pos[2] = (float)numberVnum(&base[2]);
      ((map_txy_fn)(g_srv_base + g_srv_rvas->direct.fn_map_get_txy))(map, pos, &tx, &ty);
      setnumV(&base[0], (double)tx);
      setnumV(&base[1], (double)ty);
      L->top = base + 2;
      return 2;
    }
  }
  return g_srv_orig_map_txy(proxy, L);
}

static int sj_srv_toarrayornil_hook(lua_State *L)
{
  TValue *base = L->base;
  int n = (int)(L->top - base);
  while (n > 0 && tvisnil(&base[n - 1]))
    n--;
  if (n <= 0)
    return 0;
  lua_createtable(L, n, 0);
  {
    GCtab *res = tabV(L->top - 1);
    base = L->base; /* reload after potential stack grow / GC */
    if (res && res->asize > (uint32_t)n && !isblack(obj2gco(res))) {
      TValue *arr = tvref(res->array);
      int i;
      for (i = 0; i < n; i++)
        arr[i + 1].u64 = base[i].u64;
      return 1;
    }
  }
  {
    int i;
    for (i = 1; i <= n; i++) {
      lua_pushvalue(L, i);
      lua_rawseti(L, -2, i);
    }
    return 1;
  }
}

static int sj_srv_ent_has_multitag_fast(void *proxy, lua_State *L,
                                        int require_all, srv_proxy_mfn_t orig)
{
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  ptrdiff_t nargs;
  uint32_t q[16];
  ptrdiff_t i;
  const SjMsvcTagSet *ts;

  if (!ent) {
    lua_pushboolean(L, 0);
    return 1;
  }
  nargs = L->top - L->base;
  if (nargs <= 0) {
    lua_pushboolean(L, 0);
    return 1;
  }
  if (nargs > 16)
    return orig(proxy, L);

  for (i = 0; i < nargs; i++) {
    const TValue *tv = L->base + i;
    if (tvisstr(tv)) {
      const GCstr *s = strV(tv);
      q[i] = sj_srv_string_hash_len(strdata(s), s->len);
    } else if (tvisnum(tv)) {
      q[i] = (uint32_t)(int64_t)numV(tv);
    } else {
      return orig(proxy, L);
    }
  }
  ts = (const SjMsvcTagSet *)(ent + 0x150);
  lua_pushboolean(L, sj_srv_tagset_match_multi(ts->data, ts->count, q,
                                               (size_t)nargs, require_all));
  return 1;
}

static int sj_srv_ent_has_any_tag_hook(void *proxy, lua_State *L)
{
  return sj_srv_ent_has_multitag_fast(proxy, L, 0, g_srv_orig_has_any_tag);
}

static int sj_srv_ent_has_all_tags_hook(void *proxy, lua_State *L)
{
  return sj_srv_ent_has_multitag_fast(proxy, L, 1, g_srv_orig_has_all_tags);
}

static int sj_srv_phys_set_cmask_hook(void *proxy, lua_State *L)
{
  typedef void (*set_cmask_fn)(void *, uint16_t);
  uint8_t *comp = sj_srv_comp_resolve(proxy);
  const TValue *tv;
  uint16_t mask = 0;

  if (!comp)
    return g_srv_orig_set_cmask(proxy, L);
  for (tv = L->base; tv < L->top; tv++) {
    if (!tvisnum(tv))
      return g_srv_orig_set_cmask(proxy, L);
    mask |= (uint16_t)(int64_t)numV(tv);
  }
  ((set_cmask_fn)(g_srv_base + g_srv_rvas->direct.fn_phys_set_cmask))(comp, mask);
  return 0;
}

static int sj_srv_ent_set_parent_hook(void *proxy, lua_State *L)
{
  typedef void (*set_parent_fn)(void *, void *, uint8_t);
  uint8_t *ent = sj_srv_ent_resolve(proxy);
  ptrdiff_t nargs;

  if (!ent)
    return 0;
  nargs = L->top - L->base;
  if (nargs <= 0 || tvisnil(L->base)) {
    ((set_parent_fn)(g_srv_base + g_srv_rvas->proxies.ent_set_parent_cpp))(ent, NULL, 0);
    return 0;
  }
  if (tvisudata(L->base)) {
    GCudata *ud = udataV(L->base);
    if (ud->len >= 0x18u) {
      const uint8_t *payload = (const uint8_t *)uddata(ud);
      if (*(void *const *)(payload + 0x08) ==
          (const void *)(g_srv_base + g_srv_rvas->luna[SJ_WIN64_LUNA_ENTITY].tag_rva)) {
        void *parent_proxy = *(void *const *)(payload + 0x00);
        if (parent_proxy) {
          uint8_t *parent_ent = sj_srv_ent_resolve(parent_proxy);
          if (parent_ent) {
            uint8_t flag = 0;
            if (nargs >= 2 && !tvisnil(L->base + 1) && !tvisfalse(L->base + 1))
              flag = 1;
            ((set_parent_fn)(g_srv_base + g_srv_rvas->proxies.ent_set_parent_cpp))(
                ent, parent_ent, flag);
            return 0;
          }
          return 0;
        }
      }
    }
  }
  return g_srv_orig_set_parent(proxy, L);
}

static int sj_srv_pf_parse_flags_tab(const GCtab *t, uint8_t flags[6])
{
  uint32_t hi;
  if (!t)
    return 0;
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(t)) {
    const SJShape *sh = sj_tab_shape(t);
    const TValue *slots = tvref(t->array);
    uint32_t nk = (uint32_t)sh->nkeys;
    for (hi = 0; hi < nk; hi++) {
      if (tvisnil(&slots[hi]))
        continue;
      if (!tvisbool(&slots[hi]))
        return 0;
      {
        const GCstr *ks = sh->keys[hi];
        uint32_t h = sj_srv_string_hash_len(strdata(ks), ks->len);
        sj_srv_pf_apply_flag_hash(flags, h, tvistrue(&slots[hi]) ? 1 : 0);
      }
    }
    return 1;
  }
#endif
  if (t->asize > 0) {
    /* If array part has non-nil entries, fall back to stock lua_next */
    uint32_t ai;
    const TValue *arr = tvref(t->array);
    for (ai = 0; ai < t->asize; ai++) {
      if (!tvisnil(&arr[ai]))
        return 0;
    }
  }
  {
    uint32_t hmask = t->hmask;
    const Node *nodes = noderef(t->node);
    if (hmask > 0) {
      for (hi = 0; hi <= hmask; hi++) {
        const Node *nd = &nodes[hi];
        if (tvisnil(&nd->val))
          continue;
        if (!tvisstr(&nd->key))
          return 0;
        if (!tvisbool(&nd->val))
          return 0;
        {
          const GCstr *ks = strV(&nd->key);
          uint32_t h = sj_srv_string_hash_len(strdata(ks), ks->len);
          sj_srv_pf_apply_flag_hash(flags, h, tvistrue(&nd->val) ? 1 : 0);
        }
      }
    }
  }
  return 1;
}

static int sj_srv_pf_isclear_hook(void *proxy, lua_State *L)
{
  typedef void (*w2t_fn)(void *pf, const float pos[3], int32_t out_xy[2]);
  typedef uint8_t (*isclear_fn)(void *pf, const int32_t p1[3],
                                const int32_t p2[3], const uint8_t flags[6]);
  ptrdiff_t nargs = L->top - L->base;
  uint8_t flags[6] = {0, 0, 0, 0, 0, 0};
  float p1[3], p2[3];
  int32_t t1[3] = {2, 0, 0}, t2[3] = {2, 0, 0};
  void *pf;
  int i;

  if (nargs < 6)
    return g_srv_orig_pf_isclear(proxy, L);
  for (i = 0; i < 6; i++) {
    if (!tvisnum(L->base + i))
      return g_srv_orig_pf_isclear(proxy, L);
  }
  if (nargs >= 7 && !tvisnil(L->base + 6)) {
    const TValue *ftv = L->base + 6;
    if (!tvistab(ftv) || !sj_srv_pf_parse_flags_tab(tabV(ftv), flags))
      return g_srv_orig_pf_isclear(proxy, L);
  }

  p1[0] = (float)numV(L->base + 0);
  p1[1] = (float)numV(L->base + 1);
  p1[2] = (float)numV(L->base + 2);
  p2[0] = (float)numV(L->base + 3);
  p2[1] = (float)numV(L->base + 4);
  p2[2] = (float)numV(L->base + 5);

  pf = *(void **)((uint8_t *)proxy + 0x08);
  if (!pf)
    return g_srv_orig_pf_isclear(proxy, L);
  ((w2t_fn)(g_srv_base + g_srv_rvas->proxies.pf_world_to_tile))(pf, p1, &t1[1]);
  ((w2t_fn)(g_srv_base + g_srv_rvas->proxies.pf_world_to_tile))(pf, p2, &t2[1]);
  lua_pushboolean(L, ((isclear_fn)(g_srv_base + g_srv_rvas->proxies.pf_is_clear_cpp))(
                         pf, t1, t2, flags) ? 1 : 0);
  return 1;
}

static SjMsvcPtrVec g_srv_fereg_vec = { NULL, NULL, NULL, NULL };
static int g_srv_fereg_in_use = 0;

#ifdef STARVEJIT_HAS_DIRECT_TAB_RET
/* Item #9b: Direct-Bridge SJ_DRET_TAB leaf for Win64 Sim:FindEntities_Registered. */
static void *sj_srv_dir_sim_find_entities_reg(void *sim_proxy, lua_State *L,
                                              double x, double y, double z,
                                              double rad_d, double reg_d)
{
  typedef void (*em_fereg_fn)(void *em, const float pos[3], float radius,
                              uint16_t reg_id, SjMsvcPtrVec *out_vec);
  uint8_t *sim, *em;
  const GCtab *et;
  float pos[3], radius;
  uint16_t reg_id;
  size_t count, i;
  GCtab *out_t;

  if (!g_srv_direct_findent_reg_ok || !sim_proxy || !L || g_srv_fereg_in_use)
    return NULL;
  sim = *(uint8_t **)sim_proxy;
  em  = sim ? *(uint8_t **)(sim + 0x78) : NULL;
  if (!em)
    return NULL;
  if (g_srv_lua_cache_g != G(L))
    return NULL;
  et = sj_current_plain_ents(L, g_srv_ents_key_ref);
  if (!et)
    return NULL;

  pos[0] = (float)x;
  pos[1] = (float)y;
  pos[2] = (float)z;
  radius = (float)rad_d;
  reg_id = (reg_d >= 0.0 && reg_d < 65536.0) ? (uint16_t)(int64_t)reg_d : 0xffffu;

  g_srv_fereg_in_use = 1;
  if (!g_srv_fereg_vec.begin && g_srv_vec_reserve)
    g_srv_vec_reserve(&g_srv_fereg_vec, 64);
  g_srv_fereg_vec.end = g_srv_fereg_vec.begin;

  ((em_fereg_fn)(g_srv_base + g_srv_rvas->proxies.em_find_ents_reg))(
      em, pos, radius, reg_id, &g_srv_fereg_vec);

  count = (g_srv_fereg_vec.begin && g_srv_fereg_vec.end > g_srv_fereg_vec.begin)
              ? (size_t)(g_srv_fereg_vec.end - g_srv_fereg_vec.begin)
              : 0u;
  if (count == 0u) {
    g_srv_fereg_vec.end = g_srv_fereg_vec.begin;
    g_srv_fereg_in_use = 0;
    return starvejit_tab_new_array_nothrow(L, 0u);
  }
  if (count > 65536u) {
    g_srv_fereg_vec.end = g_srv_fereg_vec.begin;
    g_srv_fereg_in_use = 0;
    return NULL;
  }

  out_t = (GCtab *)starvejit_tab_new_array_nothrow(L, (uint32_t)count);
  if (!out_t || out_t->asize <= (uint32_t)count) {
    g_srv_fereg_vec.end = g_srv_fereg_vec.begin;
    g_srv_fereg_in_use = 0;
    return NULL;
  }

  {
    void **ents = g_srv_fereg_vec.begin;
    TValue *arr = tvref(out_t->array);
    uint32_t out_i = 1u;
    for (i = 0u; i < count; i++) {
      uint32_t guid = *(const uint32_t *)((const uint8_t *)ents[i] + 0x08);
      cTValue *value = sj_lj_tab_getu32_fast(et, guid);
      if (value && !tvisnil(value))
        arr[out_i++].u64 = value->u64;
    }
  }

  g_srv_fereg_vec.end = g_srv_fereg_vec.begin;
  g_srv_fereg_in_use = 0;
  return (void *)out_t;
}
#endif

/* 2A-08: Cold (>256) protected result table builder so heap-allocated `guids`
   is ALWAYS freed even if lua_getfield("Ents") or lua_createtable raises. */
typedef struct SjSrvFeregBuildCtx {
  const uint32_t *guids;
  size_t          count;
} SjSrvFeregBuildCtx;

static int sj_srv_fereg_build_table_c(lua_State *L)
{
  const SjSrvFeregBuildCtx *ctx = (const SjSrvFeregBuildCtx *)lua_touserdata(L, 1);
  const uint32_t *guids = ctx->guids;
  size_t count = ctx->count;
  size_t i;
  int ents_idx, res_idx, out_i = 1;

  lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
  ents_idx = lua_gettop(L);
  lua_createtable(L, (count > (size_t)INT32_MAX) ? INT32_MAX : (int)count, 0);
  res_idx = lua_gettop(L);

  for (i = 0u; i < count; i++) {
    uint32_t guid = guids[i];
    if (guid <= (uint32_t)INT32_MAX) {
      lua_rawgeti(L, ents_idx, (int)guid);
    } else {
      lua_pushnumber(L, (lua_Number)guid);
      lua_rawget(L, ents_idx);
    }
    if (!lua_isnil(L, -1))
      lua_rawseti(L, res_idx, out_i++);
    else
      lua_pop(L, 1);
  }
  lua_remove(L, ents_idx);
  return 1;
}

#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
static uint64_t g_srv_ut_fereg_allocs = 0u;
static uint64_t g_srv_ut_fereg_frees = 0u;
#endif

static int sj_srv_sim_find_ents_reg_hook(void *proxy, lua_State *L)
{
  typedef void (*em_fereg_fn)(void *em, const float pos[3], float radius,
                              uint16_t reg_id, SjMsvcPtrVec *out_vec);
  ptrdiff_t nargs = L->top - L->base;
  uint8_t *sim, *em;
  float pos[3], radius;
  double reg_d;
  uint16_t reg_id;
  size_t count, i;
  uint32_t guid_stack[256];
  uint32_t *guids = guid_stack;
  int ents_idx, res_idx;

  if (nargs < 5 || !tvisnum(L->base + 0) || !tvisnum(L->base + 1) ||
      !tvisnum(L->base + 2) || !tvisnum(L->base + 3) || !tvisnum(L->base + 4)) {
    return g_srv_orig_find_ents_reg(proxy, L);
  }
  sim = *(uint8_t **)proxy;
  em  = sim ? *(uint8_t **)(sim + 0x78) : NULL;
  if (!em || g_srv_fereg_in_use)
    return g_srv_orig_find_ents_reg(proxy, L);

  pos[0] = (float)numV(L->base + 0);
  pos[1] = (float)numV(L->base + 1);
  pos[2] = (float)numV(L->base + 2);
  radius = (float)numV(L->base + 3);
  reg_d  = numV(L->base + 4);
  reg_id = (reg_d >= 0.0 && reg_d < 65536.0) ? (uint16_t)(int64_t)reg_d : 0xffffu;

  /* Reuse persistent vector buffer across calls (zero malloc/free per call!),
     guarded by g_srv_fereg_in_use and released BEFORE calling Lua C-API (A-07). */
  g_srv_fereg_in_use = 1;
  if (!g_srv_fereg_vec.begin && g_srv_vec_reserve)
    g_srv_vec_reserve(&g_srv_fereg_vec, 64);
  g_srv_fereg_vec.end = g_srv_fereg_vec.begin;

  ((em_fereg_fn)(g_srv_base + g_srv_rvas->proxies.em_find_ents_reg))(
      em, pos, radius, reg_id, &g_srv_fereg_vec);

  count = (g_srv_fereg_vec.begin && g_srv_fereg_vec.end > g_srv_fereg_vec.begin)
              ? (size_t)(g_srv_fereg_vec.end - g_srv_fereg_vec.begin)
              : 0u;

  if (count > 0u) {
    if (count > 256u) {
      guids = (uint32_t *)malloc(count * sizeof(uint32_t));
#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
      if (guids) g_srv_ut_fereg_allocs++;
#endif
    }
    if (guids) {
      void **ents = g_srv_fereg_vec.begin;
      for (i = 0u; i < count; i++)
        guids[i] = *(const uint32_t *)((const uint8_t *)ents[i] + 0x08);
    }
  }
  g_srv_fereg_vec.end = g_srv_fereg_vec.begin;
  g_srv_fereg_in_use = 0;

  if (count > 0u && !guids)
    return g_srv_orig_find_ents_reg(proxy, L);

  if (guids != guid_stack) {
    /* 2A-08: Cold heap-backed path (>256 results) runs inside lua_pcall so
       `guids` is guaranteed freed on Lua error/OOM (lua_cpcall cannot be used
       because Lua 5.1 lua_cpcall discards return values). */
    SjSrvFeregBuildCtx ctx;
    int rc;
    ctx.guids = guids;
    ctx.count = count;
    lua_pushcfunction(L, sj_srv_fereg_build_table_c);
    lua_pushlightuserdata(L, &ctx);
    rc = lua_pcall(L, 1, 1, 0);
    free(guids);
#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
    g_srv_ut_fereg_frees++;
#endif
    if (rc != 0)
      return lua_error(L);
    return 1;
  }

  lua_getfield(L, LUA_GLOBALSINDEX, "Ents");
  ents_idx = lua_gettop(L);
  lua_createtable(L, (count > (size_t)INT32_MAX) ? INT32_MAX : (int)count, 0);
  res_idx = lua_gettop(L);

  if (count > 0u) {
    int out_i = 1;
    for (i = 0u; i < count; i++) {
      uint32_t guid = guids[i];
      if (guid <= (uint32_t)INT32_MAX) {
        lua_rawgeti(L, ents_idx, (int)guid);
      } else {
        lua_pushnumber(L, (lua_Number)guid);
        lua_rawget(L, ents_idx);
      }
      if (!lua_isnil(L, -1))
        lua_rawseti(L, res_idx, out_i++);
      else
        lua_pop(L, 1);
    }
  }
  lua_remove(L, ents_idx);
  return 1;
}

static int sj_srv_install_opt13_proxies(void)
{
  static const uint8_t sig_any[16] = {
    0x40, 0x56, 0x57, 0x41, 0x55, 0x48, 0x83, 0xec,
    0x40, 0x48, 0x8b, 0xf9, 0x48, 0x8b, 0x49, 0x08
  };
  static const uint8_t sig_all[16] = {
    0x40, 0x56, 0x57, 0x41, 0x54, 0x48, 0x83, 0xec,
    0x40, 0x48, 0x8b, 0xf9, 0x48, 0x8b, 0x49, 0x08
  };
  static const uint8_t sig_cm[16] = {
    0x48, 0x89, 0x6c, 0x24, 0x20, 0x56, 0x48, 0x83,
    0xec, 0x20, 0x48, 0x8b, 0xf2, 0x48, 0x8b, 0xe9
  };
  static const uint8_t sig_sp[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x56, 0x48, 0x83,
    0xec, 0x20, 0x48, 0x8b, 0xd9, 0x48, 0x8b, 0x49
  };
  static const uint8_t sig_sp_cpp[8] = {
    0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74
  };
  static const uint8_t sig_pf[16] = {
    0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x10, 0x48,
    0x89, 0x70, 0x18, 0x57, 0x48, 0x81, 0xec, 0xb0
  };
  static const uint8_t sig_w2t[8] = {
    0x48, 0x8b, 0x41, 0x20, 0xf3, 0x0f, 0x10, 0x25
  };
  static const uint8_t sig_pfc[8] = {
    0x4c, 0x89, 0x4c, 0x24, 0x20, 0x48, 0x89, 0x4c
  };
  static const uint8_t sig_fer[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74,
    0x24, 0x10, 0x57, 0x48, 0x81, 0xec, 0x80, 0x00
  };
  static const uint8_t sig_emfer[8] = {
    0x40, 0x57, 0x48, 0x83, 0xec, 0x60, 0x0f, 0xb7
  };
  uintptr_t orig = 0;
  int n = 0;

  if (sj_srv_install_detour(g_srv_rvas->proxies.ent_has_any_tag, sig_any, sizeof(sig_any), 9,
                            (uintptr_t)sj_srv_ent_has_any_tag_hook, &orig,
                            "EntityProxy::HasAnyTag")) {
    g_srv_orig_has_any_tag = (srv_proxy_mfn_t)orig;
    n++;
  }
  if (sj_srv_install_detour(g_srv_rvas->proxies.ent_has_all_tags, sig_all, sizeof(sig_all), 9,
                            (uintptr_t)sj_srv_ent_has_all_tags_hook, &orig,
                            "EntityProxy::HasAllTags")) {
    g_srv_orig_has_all_tags = (srv_proxy_mfn_t)orig;
    n++;
  }
  if (sj_srv_install_detour(g_srv_rvas->proxies.phys_set_cmask_proxy, sig_cm, sizeof(sig_cm), 10,
                            (uintptr_t)sj_srv_phys_set_cmask_hook, &orig,
                            "PhysicsProxy::SetCollisionMask")) {
    g_srv_orig_set_cmask = (srv_proxy_mfn_t)orig;
    n++;
  }
  if (sj_srv_verify_bytes(g_srv_rvas->proxies.ent_set_parent_cpp, sig_sp_cpp, 8, "cEntity::SetParent") &&
      sj_srv_install_detour(g_srv_rvas->proxies.ent_set_parent_proxy, sig_sp, sizeof(sig_sp), 10,
                            (uintptr_t)sj_srv_ent_set_parent_hook, &orig,
                            "EntityProxy::SetParent")) {
    g_srv_orig_set_parent = (srv_proxy_mfn_t)orig;
    n++;
  }
  if (sj_srv_verify_bytes(g_srv_rvas->proxies.pf_world_to_tile, sig_w2t, 8, "cPF::WorldToTile") &&
      sj_srv_verify_bytes(g_srv_rvas->proxies.pf_is_clear_cpp, sig_pfc, 8, "cPF::IsClear") &&
      sj_srv_install_detour(g_srv_rvas->proxies.pf_is_clear_proxy, sig_pf, sizeof(sig_pf), 7,
                            (uintptr_t)sj_srv_pf_isclear_hook, &orig,
                            "PathfinderProxy::IsClear")) {
    g_srv_orig_pf_isclear = (srv_proxy_mfn_t)orig;
    n++;
  }
  if (sj_srv_verify_bytes(g_srv_rvas->proxies.em_find_ents_reg, sig_emfer, 8, "cEM::FindEntsReg") &&
      sj_srv_install_detour(g_srv_rvas->proxies.sim_find_ents_reg, sig_fer, sizeof(sig_fer), 10,
                            (uintptr_t)sj_srv_sim_find_ents_reg_hook, &orig,
                            "SimProxy::FindEntities_Registered")) {
    g_srv_orig_find_ents_reg = (srv_proxy_mfn_t)orig;
    n++;
  }
  /* Opt 13 v2 (R30B Opt 73E): Fast zero-Lua-API TValue hooks (+3 -> 9 total) */
  {
    static const uint8_t sig_mtc[16] = {
      0x48,0x89,0x5c,0x24,0x10, 0x57, 0x48,0x83,0xec,0x40,
      0x48,0x8b,0xfa, 0x48,0x8b,0xd9
    };
    static const uint8_t sig_mtc_cpp[8] = {
      0x4c,0x8b,0x89,0xa0,0x01,0x00,0x00, 0xf3
    };
    static const uint8_t sig_mtxy[16] = {
      0x48,0x89,0x5c,0x24,0x10, 0x57, 0x48,0x83,0xec,0x30,
      0x48,0x8b,0xfa, 0x48,0x8b,0xd9
    };
    static const uint8_t sig_mtxy_cpp[8] = {
      0x48,0x8b,0x81,0xa0,0x01,0x00,0x00, 0xf3
    };
    static const uint8_t sig_taon[16] = {
      0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x20,
      0x48,0x8b,0xf9, 0xe8,0x00,0x00
    };
    static const uint8_t mask_taon[16] = {
      0xff,0xff,0xff,0xff,0xff, 0xff, 0xff,0xff,0xff,0xff,
      0xff,0xff,0xff, 0xff,0x00,0x00
    };
    if (sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_get_tcoords, sig_mtc_cpp, 8, "Map::GetTileCoords_cpp") &&
        sj_srv_install_detour(g_srv_rvas->proxies.map_get_tcoords_proxy, sig_mtc, sizeof(sig_mtc), 10,
                              (uintptr_t)sj_srv_map_get_tcoords_hook, &orig,
                              "MapProxy::GetTileCoordsAtPoint")) {
      g_srv_orig_map_tcoords = (srv_proxy_mfn_t)orig;
      n++;
    }
    if (sj_srv_verify_bytes(g_srv_rvas->direct.fn_map_get_txy, sig_mtxy_cpp, 8, "Map::GetTileXY_cpp") &&
        sj_srv_install_detour(g_srv_rvas->proxies.map_get_txy_proxy, sig_mtxy, sizeof(sig_mtxy), 10,
                              (uintptr_t)sj_srv_map_get_txy_hook, &orig,
                              "MapProxy::GetTileXYAtPoint")) {
      g_srv_orig_map_txy = (srv_proxy_mfn_t)orig;
      n++;
    }
    if (sj_srv_install_detour_masked(g_srv_rvas->proxies.lua_toarrayornil, sig_taon, mask_taon,
                                     sizeof(sig_taon), 10,
                                     (uintptr_t)sj_srv_toarrayornil_hook, &orig,
                                     "toarrayornil")) {
      n++;
    }
  }
  return n;
}

/* =========================================================================
** Opt 14: Connection_RM3::SendSerializeIfChanged 11-Class Clean-Entity Skip
** ========================================================================= */

SJ_SRV_API int sj_srv_rm3_comp_is_clean(const uint8_t *comp, uintptr_t exe_base)
{
  void *const *vtbl;
  uintptr_t v_rva;
  if (!comp)
    return 1;
  vtbl = *(void *const *const *)comp;
  if (!vtbl)
    return 0;
  /* Non-networked component: vtbl[+0x80] != GetNetworkInterface_This (0x22b070) */
  if (vtbl[0x80 / sizeof(void *)] != (void *)(exe_base + g_srv_rvas->rm3.comp_getnet_this))
    return 1;
  if ((uintptr_t)vtbl < exe_base)
    return 0;
  v_rva = (uintptr_t)vtbl - exe_base;

  {
    const SjWin64Rvas_Rm3 *rm3 = &g_srv_rvas->rm3;
    if (v_rva == rm3->vtbl_comp_transform)
      return (*(const uint16_t *)(comp + 0x1ba) == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_animstate)
      return (*(const uint32_t *)(comp + 0xa0) == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_physics)
      return (*(const uint16_t *)(comp + 0xb4) == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_light)
      return (comp[0x38] == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_minimap)
      return (comp[0x3a] == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_dynshadow || v_rva == rm3->vtbl_comp_dynshadow2)
      return (comp[0x2a] == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_follower)
      return ((comp[0x20] & 0x02u) == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_soundemit) {
      const uint8_t *p80 = *(const uint8_t *const *)(comp + 0x80);
      if (p80 && *(void *const *)(p80 + 0x08) == *(void *const *)(p80 + 0x10) &&
          comp[0x7b] == 0u)
        return 1;
      return 0;
    }
    if (v_rva == rm3->vtbl_comp_lightwatch)
      return (comp[0x4d] == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_mapexpl)
      return (comp[0x110] == 0u) ? 1 : 0;
    if (v_rva == rm3->vtbl_comp_shardcli)
      return 0;
    return 0;
  }
}

SJ_SRV_API int sj_srv_rm3_send_serialize_decide(int is_netcomp_vtbl, int has_net_id,
                                                int force_send, int is_initial,
                                                int nm_is_client, int ent_invalid,
                                                uint32_t last_mode, uint32_t bs_bits,
                                                int all_clean)
{
  if (!is_netcomp_vtbl || !has_net_id || force_send || is_initial ||
      nm_is_client || ent_invalid)
    return 0;
  if (last_mode == 2u && bs_bits == 0u)
    return 1;
  if (last_mode == 0u && bs_bits == 0u && all_clean)
    return 2;
  return 0;
}

/* Opt 14 v3: Zero-virtual-call inlined PostSerialize for 10/11 networked
   component classes (exact Build 765779 Win64 MSVC disassembly match).
   Returns 1 if handled inline, 0 to call stock vtbl[0x80]/vtbl[0xa8]. */
SJ_SRV_API int sj_srv_rm3_comp_postser_inline(uint8_t *comp, uintptr_t exe_base)
{
  void *const *vtbl;
  uintptr_t v_rva;
  if (!comp)
    return 0;
  vtbl = *(void *const *const *)comp;
  if (!vtbl)
    return 0;
  if (vtbl[0x80 / sizeof(void *)] == (void *)(exe_base + g_srv_rvas->rm3.comp_getnet_null))
    return 1;
  if ((uintptr_t)vtbl < exe_base)
    return 0;
  v_rva = (uintptr_t)vtbl - exe_base;

  {
    const SjWin64Rvas_Rm3 *rm3 = &g_srv_rvas->rm3;
    if (v_rva == rm3->vtbl_comp_transform) {
      uint16_t d;
      if (*(void *const *)(comp + 0x30) != NULL)
        return 0;
      d = *(const uint16_t *)(comp + 0x1ba);
      if (d != 0u) {
        *(uint16_t *)(comp + 0x1b8) |= (uint16_t)(d & 0xef9fu);
        *(uint16_t *)(comp + 0x1ba) = 0u;
      }
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_animstate) {
      uint32_t d = *(const uint32_t *)(comp + 0xa0);
      uint32_t s = *(const uint32_t *)(comp + 0x9c);
      uint32_t r = ((d & 0x9efeffdfu) | s) ^ (d & 0x61010020u);
      if ((r & 4u) == 0u && comp[0x99] == 0u && *(const uint32_t *)(comp + 0x90) != 2u)
        r |= 4u;
      *(uint32_t *)(comp + 0x9c) = r;
      *(uint32_t *)(comp + 0xa0) = 0u;
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_physics) {
      uint16_t d = *(const uint16_t *)(comp + 0xb4);
      if (d != 0u) {
        uint16_t s = *(const uint16_t *)(comp + 0xb2);
        *(uint16_t *)(comp + 0xb2) = (uint16_t)(((d & 0xfbfcu) | s) ^ (d & 0x0403u));
        *(uint16_t *)(comp + 0xb4) = 0u;
      }
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_soundemit) {
      uint8_t d = comp[0x7b];
      if (d != 0u) {
        comp[0x7b] = 0u;
        comp[0x7a] ^= (uint8_t)(d & 0x02u);
      }
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_dynshadow || v_rva == rm3->vtbl_comp_dynshadow2) {
      uint8_t d = comp[0x2a];
      if (d != 0u) {
        comp[0x2a] = 0u;
        comp[0x29] = (uint8_t)(((d & 0xfeu) | comp[0x29]) ^ (d & 0x01u));
      }
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_minimap) {
      uint8_t d = comp[0x3a];
      if (d != 0u) {
        comp[0x3a] = 0u;
        comp[0x39] = (uint8_t)(((d & 0xfcu) | comp[0x39]) ^ (d & 0x03u));
      }
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_light) {
      uint8_t d = comp[0x38];
      if (d != 0u) {
        comp[0x38] = 0u;
        comp[0x37] = (uint8_t)(((d & 0xbcu) | comp[0x37]) ^ (d & 0x43u));
      }
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_lightwatch) {
      uint8_t d = comp[0x4d];
      if (d != 0u) {
        comp[0x4d] = 0u;
        comp[0x4c] |= d;
      }
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_follower) {
      comp[0x20] &= 0xfdu;
      return 1;
    }
    if (v_rva == rm3->vtbl_comp_mapexpl)
      return 1;
    return 0;
  }
}

/* Opt 14 v3: Exact Uses32BitSize check (vtbl[+0x90] on MSVC).
   Returns 1 for MapExplorer (0x37b600), 0 for the other 10 classes (0x033b90),
   or -1 if unknown. */
SJ_SRV_API int sj_srv_rm3_comp_uses_u32_size(const uint8_t *comp, uintptr_t exe_base)
{
  void *const *vtbl;
  void *fn;
  if (!comp)
    return -1;
  vtbl = *(void *const *const *)comp;
  if (!vtbl)
    return -1;
  fn = vtbl[0x90 / sizeof(void *)];
  if (fn == (void *)(exe_base + g_srv_rvas->rm3.comp_uses32_false))
    return 0;
  if (fn == (void *)(exe_base + g_srv_rvas->rm3.comp_uses32_true))
    return 1;
  return -1;
}

/* Opt 14 v3: Write 16-bit or 32-bit length header at byte-aligned bit_ofs
   matching RakNet BitStream endianness (is_net_order==0 => big-endian). */
SJ_SRV_API void sj_srv_rm3_bs_write_len_hdr(uint8_t *buf, uint32_t bit_ofs,
                                            uint32_t len_bits, int is32,
                                            int is_net_order)
{
  uint8_t *p = buf + (bit_ofs >> 3);
  if (is32) {
    if (is_net_order) {
      p[0] = (uint8_t)(len_bits & 0xffu);
      p[1] = (uint8_t)((len_bits >> 8) & 0xffu);
      p[2] = (uint8_t)((len_bits >> 16) & 0xffu);
      p[3] = (uint8_t)((len_bits >> 24) & 0xffu);
    } else {
      p[0] = (uint8_t)((len_bits >> 24) & 0xffu);
      p[1] = (uint8_t)((len_bits >> 16) & 0xffu);
      p[2] = (uint8_t)((len_bits >> 8) & 0xffu);
      p[3] = (uint8_t)(len_bits & 0xffu);
    }
  } else {
    if (is_net_order) {
      p[0] = (uint8_t)(len_bits & 0xffu);
      p[1] = (uint8_t)((len_bits >> 8) & 0xffu);
    } else {
      p[0] = (uint8_t)((len_bits >> 8) & 0xffu);
      p[1] = (uint8_t)(len_bits & 0xffu);
    }
  }
}

typedef int (*srv_rm3_sendser_fn)(void *conn, void *lsr, void *sp, uint64_t cur_time,
                                  uint8_t force_send, void *world, uint64_t cur_tick);
typedef int (*srv_netcomp_ser_fn)(void *rep, void *sp);
typedef void (*srv_netcomp_postser_fn)(void *rep);
static srv_rm3_sendser_fn     g_srv_orig_rm3_sendser  = NULL;
static srv_netcomp_ser_fn     g_srv_orig_nc_serialize = NULL;
static srv_netcomp_postser_fn g_srv_orig_nc_postser   = NULL;

static inline void sj_srv_bs_write_aligned_zeros(uint8_t *bs, uint32_t nbytes)
{
  typedef void (*bs_write_bits_fn)(void *bs, const uint8_t *in, uint32_t bits, uint8_t right_align);
  static const uint8_t k_zeros[4] = { 0u, 0u, 0u, 0u };
  uint32_t bits = (*(uint32_t *)(bs + 0x00) + 7u) & ~7u;
  uint32_t alloc = *(const uint32_t *)(bs + 0x04);
  uint8_t *data = *(uint8_t **)(bs + 0x10);
  uint32_t nbits = nbytes << 3;
  *(uint32_t *)(bs + 0x00) = bits;
  if (data && bits + nbits <= alloc) {
    uint8_t *dst = data + (bits >> 3);
    dst[0] = 0u;
    dst[1] = 0u;
    if (nbytes == 4u) {
      dst[2] = 0u;
      dst[3] = 0u;
    }
    *(uint32_t *)(bs + 0x00) = bits + nbits;
  } else {
    ((bs_write_bits_fn)(g_srv_base + g_srv_rvas->rm3.bs_write_bits))(bs, k_zeros, nbits, 1u);
  }
}

/* Opt 14 v4: RM3 Full Pipeline pure kernels */
static int g_srv_rm3_full_enabled = 0;

/* Stock Win64 cEntity (without Linux Opt 10 MarkDirty hook) relies on
   ent[0x1c1] bit 1 (0x02) staying armed across ticks so cEntity::SerializeNetVars
   scans mNetVars (size at ent+0x1b8). An entity's header/NetVars section is
   guaranteed to emit 0 bits on incremental sync iff tags are clean, non-NetVar
   dirty bits (0xfc) are 0, and either bit 1 (0x02) is 0 or nv_count == 0. */
SJ_SRV_API int sj_srv_rm3_ent_header_is_clean(uint8_t tag_dirty,
                                              uint8_t ent_flags,
                                              uint64_t nv_count)
{
  if (tag_dirty != 0u) return 0;
  if ((ent_flags & 0xfcu) != 0u) return 0;
  if ((ent_flags & 0x02u) != 0u && nv_count != 0ULL) return 0;
  return 1;
}

/* Stock Win64 cEntity::PostSerialize (0x1025f0) reduces strictly to
   `ent[0x1c1] = 0x02u` (leaving ent[0x1c0] unchanged and skipping the mNetVars
   RB-tree walk) iff tags are clean, all non-bit-1 flags (0xfd, including bit 0)
   are 0, and either bit 1 (0x02) is 0 or nv_count == 0.
   CRITICAL: Any caller skipping stock cEntity::PostSerialize MUST still write
   `ent[0x1c1] = 0x02u` (matching 0x1027d6) so future NetVar updates replicate! */
SJ_SRV_API int sj_srv_rm3_ent_postser_rearm_only(uint8_t tag_dirty,
                                                 uint8_t ent_flags,
                                                 uint64_t nv_count)
{
  if (tag_dirty != 0u) return 0;
  if ((ent_flags & 0xfdu) != 0u) return 0;
  if ((ent_flags & 0x02u) != 0u && nv_count != 0ULL) return 0;
  return 1;
}

SJ_SRV_API int sj_srv_rm3_postser_can_skip_clean(uint32_t last_mode,
                                                 uint32_t bs_bits,
                                                 uint8_t tag_dirty,
                                                 uint8_t nv_ever_dirty)
{
  return (last_mode == 2u && bs_bits == 0u &&
          tag_dirty == 0u && nv_ever_dirty == 0u) ? 1 : 0;
}

static inline void sj_srv_bs_buf_write_bit(uint8_t *buf, uint32_t *bit_pos, int bit)
{
  uint32_t bp = *bit_pos;
  uint32_t byte_i = bp >> 3;
  uint32_t bit_mod = bp & 7u;
  if (bit_mod == 0u)
    buf[byte_i] = 0u;
  if (bit)
    buf[byte_i] |= (uint8_t)(0x80u >> bit_mod);
  *bit_pos = bp + 1u;
}

static inline void sj_srv_bs_buf_write_bits_u8_ra(uint8_t *buf, uint32_t *bit_pos,
                                                  uint8_t val, uint32_t nbits)
{
  uint32_t k;
  for (k = 0u; k < nbits; k++) {
    uint32_t shift = (nbits - 1u) - k;
    sj_srv_bs_buf_write_bit(buf, bit_pos, (int)((val >> shift) & 1u));
  }
}

static inline void sj_srv_bs_buf_write_u32_wire(uint8_t *buf, uint32_t *bit_pos,
                                                uint32_t val, int is_net_order)
{
  uint32_t w = is_net_order ? val : __builtin_bswap32(val);
  uint32_t bp = *bit_pos;
  uint32_t byte_i = bp >> 3;
  uint32_t bit_mod = bp & 7u;
  if (bit_mod == 0u) {
    memcpy(buf + byte_i, &w, 4u);
    *bit_pos = bp + 32u;
  } else {
    const uint8_t *sb = (const uint8_t *)&w;
    uint32_t rshift = bit_mod;
    uint32_t lshift = 8u - bit_mod;
    buf[byte_i + 0u] |= (uint8_t)(sb[0] >> rshift);
    buf[byte_i + 1u]  = (uint8_t)((sb[0] << lshift) | (sb[1] >> rshift));
    buf[byte_i + 2u]  = (uint8_t)((sb[1] << lshift) | (sb[2] >> rshift));
    buf[byte_i + 3u]  = (uint8_t)((sb[2] << lshift) | (sb[3] >> rshift));
    buf[byte_i + 4u]  = (uint8_t)(sb[3] << lshift);
    *bit_pos = bp + 32u;
  }
}

SJ_SRV_API int sj_srv_ent_serialize_tags_encode(const uint32_t *cur, uint32_t n_cur,
                                                const uint32_t *prev, uint32_t n_prev,
                                                int has_prev_vec, uint8_t dirty_flag,
                                                uint8_t ever_tags_bit, uint8_t full_sync,
                                                int is_net_order, uint8_t *out_buf,
                                                uint32_t out_cap_bits, uint32_t *io_bit_pos)
{
  uint32_t bp;
  if (!out_buf || !io_bit_pos)
    return -1;
  bp = *io_bit_pos;

  if ((ever_tags_bit == 0u || full_sync == 0u) && dirty_flag == 0u) {
    if (bp + 3u > out_cap_bits) return -1;
    sj_srv_bs_buf_write_bit(out_buf, &bp, 0);
    sj_srv_bs_buf_write_bit(out_buf, &bp, 0);
    sj_srv_bs_buf_write_bit(out_buf, &bp, 0);
    *io_bit_pos = bp;
    return 0;
  }
  if (n_cur > 63u || n_prev > 63u)
    return -1;

  if (!has_prev_vec || n_prev == 0u) {
    if (n_cur == 0u) {
      if (full_sync) {
        if (bp + 2u > out_cap_bits) return -1;
        sj_srv_bs_buf_write_bit(out_buf, &bp, 0);
        sj_srv_bs_buf_write_bit(out_buf, &bp, 1);
        *io_bit_pos = bp;
        return 1;
      } else {
        if (bp + 3u > out_cap_bits) return -1;
        sj_srv_bs_buf_write_bit(out_buf, &bp, 0);
        sj_srv_bs_buf_write_bit(out_buf, &bp, 0);
        sj_srv_bs_buf_write_bit(out_buf, &bp, 0);
        *io_bit_pos = bp;
        return 0;
      }
    }
    {
      uint32_t i;
      if (bp + 8u + n_cur * 32u > out_cap_bits) return -1;
      sj_srv_bs_buf_write_bit(out_buf, &bp, 1);
      sj_srv_bs_buf_write_bit(out_buf, &bp, 1);
      sj_srv_bs_buf_write_bits_u8_ra(out_buf, &bp, (uint8_t)n_cur, 6u);
      for (i = 0u; i < n_cur; i++)
        sj_srv_bs_buf_write_u32_wire(out_buf, &bp, cur[i], is_net_order);
      *io_bit_pos = bp;
      return 1;
    }
  }

  if (n_cur == 0u) {
    if (bp + 2u > out_cap_bits) return -1;
    sj_srv_bs_buf_write_bit(out_buf, &bp, 0);
    sj_srv_bs_buf_write_bit(out_buf, &bp, 1);
    *io_bit_pos = bp;
    return 1;
  }

  if (full_sync) {
    uint32_t i;
    if (bp + 8u + n_cur * 32u > out_cap_bits) return -1;
    sj_srv_bs_buf_write_bit(out_buf, &bp, 1);
    sj_srv_bs_buf_write_bit(out_buf, &bp, 1);
    sj_srv_bs_buf_write_bits_u8_ra(out_buf, &bp, (uint8_t)n_cur, 6u);
    for (i = 0u; i < n_cur; i++)
      sj_srv_bs_buf_write_u32_wire(out_buf, &bp, cur[i], is_net_order);
    *io_bit_pos = bp;
    return 1;
  }

  {
    uint32_t out_tags[64];
    uint32_t n_out = 0u, ic = 0u, ip = 0u, k;
    while (ic < n_cur) {
      if (ip < n_prev && cur[ic] >= prev[ip]) {
        if (cur[ic] == prev[ip]) ic++;
        ip++;
      } else {
        out_tags[n_out++] = cur[ic++];
      }
    }
    if (n_out < n_cur) {
      ic = 0u; ip = 0u;
      while (ic < n_cur && ip < n_prev) {
        if (cur[ic] < prev[ip]) ic++;
        else if (cur[ic] > prev[ip]) ip++;
        else { out_tags[n_out++] = cur[ic++]; ip++; }
      }
    }
    if (bp + 8u + n_out * 32u > out_cap_bits) return -1;
    sj_srv_bs_buf_write_bit(out_buf, &bp, 1);
    sj_srv_bs_buf_write_bit(out_buf, &bp, 1);
    sj_srv_bs_buf_write_bits_u8_ra(out_buf, &bp, (uint8_t)n_out, 6u);
    for (k = 0u; k < n_out; k++)
      sj_srv_bs_buf_write_u32_wire(out_buf, &bp, out_tags[k], is_net_order);
    *io_bit_pos = bp;
    return 1;
  }
}

SJ_SRV_API int sj_srv_bs_fast_copy_reset(uint8_t *dst_data, uint32_t dst_alloc_bits,
                                         uint32_t *dst_bits_used, uint32_t *dst_read_off,
                                         const uint8_t *src_data, uint32_t src_bits_used,
                                         uint32_t *src_read_off)
{
  uint32_t nbytes;
  if (!dst_data || !dst_bits_used || !dst_read_off || !src_read_off)
    return 0;
  if (*dst_bits_used != 0u || *src_read_off != 0u)
    return 0;
  if (src_bits_used == 0u)
    return 1;
  if (!src_data || src_bits_used > dst_alloc_bits)
    return 0;
  nbytes = (src_bits_used + 7u) >> 3;
  memcpy(dst_data, src_data, nbytes);
  if ((src_bits_used & 7u) != 0u) {
    uint8_t mask = (uint8_t)(0xffu << (8u - (src_bits_used & 7u)));
    dst_data[nbytes - 1u] &= mask;
  }
  *dst_bits_used = src_bits_used;
  *src_read_off = src_bits_used;
  return 1;
}

typedef uint8_t (*srv_ent_ser_tags_fn)(void *ent, void *bs, uint8_t full_sync);
static srv_ent_ser_tags_fn g_srv_orig_ent_ser_tags = NULL;

static uint8_t sj_srv_ent_serialize_tags_hook(void *ent_ptr, void *bs_ptr, uint8_t full_sync)
{
  typedef void (*bs_realloc_fn)(void *bs, uint32_t bits_to_write);
  uint8_t *ent = (uint8_t *)ent_ptr;
  uint8_t *bs = (uint8_t *)bs_ptr;
  const SjMsvcTagSet *ts;
  const uint8_t *prev_vec;
  const uint32_t *prev_beg = NULL;
  uint32_t n_cur, n_prev = 0u, bits_used, alloc_bits, need_bits;
  int has_prev_vec = 0, is_net_order, res;

  if (sj_srv_is_pure_client() || !ent || !bs ||
      (*(const uint32_t *)(g_srv_base + g_srv_rvas->rm3.bs_netorder_guard) & 1u) == 0u)
    return g_srv_orig_ent_ser_tags(ent_ptr, bs_ptr, full_sync);

  ts = (const SjMsvcTagSet *)(ent + 0x150);
  n_cur = ts->count;
  if (n_cur > 63u)
    return g_srv_orig_ent_ser_tags(ent_ptr, bs_ptr, full_sync);

  prev_vec = *(const uint8_t *const *)(ent + 0x1a0);
  if (prev_vec != NULL) {
    /* MSVC SjMsvcPtrVec layout: begin @ +0x08, end @ +0x10 */
    const uint32_t *pb = *(const uint32_t *const *)(prev_vec + 0x08);
    const uint32_t *pe = *(const uint32_t *const *)(prev_vec + 0x10);
    has_prev_vec = 1;
    if (pb && pe >= pb) {
      size_t diff = (size_t)(pe - pb);
      if (diff > 63u)
        return g_srv_orig_ent_ser_tags(ent_ptr, bs_ptr, full_sync);
      prev_beg = pb;
      n_prev = (uint32_t)diff;
    }
  }

  bits_used = *(const uint32_t *)(bs + 0x00);
  alloc_bits = *(const uint32_t *)(bs + 0x04);
  need_bits = 8u + n_cur * 32u;
  if (bits_used + need_bits > alloc_bits) {
    ((bs_realloc_fn)(g_srv_base + g_srv_rvas->rm3.bs_add_bits_realloc))(bs, need_bits);
    alloc_bits = *(const uint32_t *)(bs + 0x04);
  }
  is_net_order = (*(const uint8_t *)(g_srv_base + g_srv_rvas->rm3.bs_netorder_flag) != 0u) ? 1 : 0;
  res = sj_srv_ent_serialize_tags_encode(
      ts->data, n_cur, prev_beg, n_prev, has_prev_vec,
      ent[0x198], (uint8_t)(ent[0x1c0] & 1u), full_sync, is_net_order,
      *(uint8_t **)(bs + 0x10), alloc_bits, &bits_used);
  if (res < 0)
    return g_srv_orig_ent_ser_tags(ent_ptr, bs_ptr, full_sync);
  /* Match stock 0x101374: clear dirty flag when both cur and prev are empty. */
  if (n_cur == 0u && (!has_prev_vec || n_prev == 0u) &&
      !(((ent[0x1c0] & 1u) == 0u || full_sync == 0u) && ent[0x198] == 0u)) {
    ent[0x198] = 0u;
  }
  *(uint32_t *)(bs + 0x00) = bits_used;
  return (uint8_t)res;
}

static void sj_srv_bs_write_bs_fast(void *dst_ptr, void *src_ptr)
{
  typedef void (*bs_write_bs_fn)(void *dst, void *src);
  if (dst_ptr && src_ptr) {
    uint8_t *dst = (uint8_t *)dst_ptr;
    uint8_t *src = (uint8_t *)src_ptr;
    if (sj_srv_bs_fast_copy_reset(*(uint8_t **)(dst + 0x10),
                                  *(const uint32_t *)(dst + 0x04),
                                  (uint32_t *)(dst + 0x00),
                                  (uint32_t *)(dst + 0x08),
                                  *(const uint8_t *const *)(src + 0x10),
                                  *(const uint32_t *)(src + 0x00),
                                  (uint32_t *)(src + 0x08))) {
      return;
    }
  }
  ((bs_write_bs_fn)(g_srv_base + g_srv_rvas->rm3.bs_write_bs))(dst_ptr, src_ptr);
}

static int sj_srv_netcomp_serialize_hook(void *rep_ptr, void *sp_ptr)
{
  typedef void (*ent_ser_fn)(void *ent, void *bs, uint8_t full_sync);
  typedef void *(*comp_getnet_fn)(void *comp);
  typedef uint8_t (*comp_uses32_fn)(void *net_if);
  typedef void (*comp_ser_fn)(void *net_if, void *bs, uint8_t full_sync);
  typedef void (*bs_write_bits_fn)(void *bs, const uint8_t *in, uint32_t bits, uint8_t right_align);
  uint8_t *rep = (uint8_t *)rep_ptr;
  uint8_t *sp = (uint8_t *)sp_ptr;
  const uint8_t *nm;
  uint8_t *ent, *bs;
  int is_net_order, is_initial;
  uint32_t last_nonzero_bits = 0u;
  uint8_t pending_hdrs[32];
  uint32_t n_pending = 0u;
  void **cbeg, **cend;

  if (sj_srv_is_pure_client() || !rep || !sp)
    return g_srv_orig_nc_serialize(rep_ptr, sp_ptr);

  /* Opt 14 v4: Accelerate BOTH incremental sync AND initial full-sync (whenLastSerialized == 0). */
  is_initial = (*(const uint64_t *)(sp + 0x150) == 0ULL) ? 1 : 0;
  if ((is_initial && !g_srv_rm3_full_enabled) ||
      *(const uint32_t *)(rep + 0x2e8) != 0u ||
      *(const uint32_t *)(rep + 0x1c8) != 0u ||
      (*(const uint32_t *)(g_srv_base + g_srv_rvas->rm3.bs_netorder_guard) & 1u) == 0u) {
    return g_srv_orig_nc_serialize(rep_ptr, sp_ptr);
  }

  nm = *(const uint8_t *const *)(g_srv_base + g_srv_rvas->g_netmgr);
  if (!nm || nm[0x308] != 0u)
    return 5; /* RM3SR_DO_NOT_SERIALIZE */

  ent = *(uint8_t **)(rep - 0x08);
  if (!ent)
    return g_srv_orig_nc_serialize(rep_ptr, sp_ptr);

  is_net_order = (*(const uint8_t *)(g_srv_base + g_srv_rvas->rm3.bs_netorder_flag) != 0u) ? 1 : 0;
  bs = rep + 0x1c8;
  *(uint32_t *)(rep + 0x2e8) = is_initial ? 1u : 2u; /* 1=initial, 2=incremental */

  /* 1. Entity tags & NetVars section (16-bit header). */
  if (!is_initial &&
      sj_srv_rm3_ent_header_is_clean(ent[0x198], ent[0x1c1],
                                     *(const uint64_t *)(ent + 0x1b8))) {
    pending_hdrs[n_pending++] = 0u;
  } else {
    uint32_t hdr_pos = 0u, bits_before, bits_after;
    sj_srv_bs_write_aligned_zeros(bs, 2u);
    bits_before = *(const uint32_t *)(bs + 0x00);
    ((ent_ser_fn)(g_srv_base + g_srv_rvas->rm3.ent_serialize_fn))(ent, bs, (uint8_t)is_initial);
    bits_after = *(const uint32_t *)(bs + 0x00);
    if (bits_after != bits_before) {
      uint32_t delta = bits_after - bits_before;
      if (delta <= 0xffffu) {
        sj_srv_rm3_bs_write_len_hdr(*(uint8_t **)(bs + 0x10), hdr_pos, delta, 0, is_net_order);
        last_nonzero_bits = bits_after;
      } else {
        *(uint32_t *)(bs + 0x00) = bits_before;
      }
    }
  }

  /* 2. Component loop: skip non-networked, defer clean networked headers (incremental only),
        serialize dirty/initial networked components with inline length backpatch. */
  cbeg = *(void ***)(ent + 0x100);
  cend = *(void ***)(ent + 0x108);
  for (; cbeg < cend; cbeg++) {
    uint8_t *comp = (uint8_t *)(*cbeg);
    void *const *vtbl = *(void *const *const *)comp;
    void *getnet = vtbl[0x80 / sizeof(void *)];
    if (getnet == (void *)(g_srv_base + g_srv_rvas->rm3.comp_getnet_null))
      continue;
    if (!is_initial && sj_srv_rm3_comp_is_clean(comp, g_srv_base)) {
      int u32 = sj_srv_rm3_comp_uses_u32_size(comp, g_srv_base);
      if (u32 >= 0) {
        if (n_pending == sizeof(pending_hdrs)) {
          uint32_t k;
          for (k = 0u; k < n_pending; k++)
            sj_srv_bs_write_aligned_zeros(bs, pending_hdrs[k] ? 4u : 2u);
          n_pending = 0u;
        }
        pending_hdrs[n_pending++] = (uint8_t)u32;
        continue;
      }
    }
    {
      uint8_t *net_if = (getnet == (void *)(g_srv_base + g_srv_rvas->rm3.comp_getnet_this))
          ? comp
          : (uint8_t *)((comp_getnet_fn)getnet)(comp);
      if (!net_if)
        continue;
      {
        uint32_t k;
        for (k = 0u; k < n_pending; k++)
          sj_srv_bs_write_aligned_zeros(bs, pending_hdrs[k] ? 4u : 2u);
        n_pending = 0u;
      }
      {
        void *const *nvtbl = *(void *const *const *)net_if;
        void *u32_fn = nvtbl[0x90 / sizeof(void *)];
        int is32;
        uint32_t hdr_pos, bits_before, bits_after;
        if (u32_fn == (void *)(g_srv_base + g_srv_rvas->rm3.comp_uses32_false))
          is32 = 0;
        else if (u32_fn == (void *)(g_srv_base + g_srv_rvas->rm3.comp_uses32_true))
          is32 = 1;
        else
          is32 = (((comp_uses32_fn)u32_fn)(net_if) != 0u) ? 1 : 0;
        hdr_pos = (*(const uint32_t *)(bs + 0x00) + 7u) & ~7u;
        sj_srv_bs_write_aligned_zeros(bs, is32 ? 4u : 2u);
        bits_before = *(const uint32_t *)(bs + 0x00);
        ((comp_ser_fn)nvtbl[0x98 / sizeof(void *)])(net_if, bs, (uint8_t)is_initial);
        bits_after = *(const uint32_t *)(bs + 0x00);
        if (bits_after != bits_before) {
          uint32_t delta = bits_after - bits_before;
          if (!is32 && delta > 0xffffu) {
            *(uint32_t *)(bs + 0x00) = bits_before;
          } else {
            sj_srv_rm3_bs_write_len_hdr(*(uint8_t **)(bs + 0x10), hdr_pos,
                                        delta, is32, is_net_order);
            last_nonzero_bits = bits_after;
          }
        }
      }
    }
  }

  /* 3. Trim all trailing zero-length headers (pending_hdrs never written!). */
  *(uint32_t *)(bs + 0x00) = last_nonzero_bits;
  if (last_nonzero_bits == 0u)
    return 5; /* RM3SR_DO_NOT_SERIALIZE */

  /* Copy cached BitStream into sp->outputBitstream[0] (exact match 0x09dbca). */
  ((bs_write_bits_fn)(g_srv_base + g_srv_rvas->rm3.bs_write_bits))(
      sp, *(const uint8_t *const *)(bs + 0x10), last_nonzero_bits, 0u);
  *(uint32_t *)(sp + 0x134) = 3u;
  *(uint32_t *)(sp + 0x13c) = 0u;
  return 1;
}

static void sj_srv_netcomp_postser_hook(void *rep_ptr)
{
  typedef void *(*comp_getnet_fn)(void *comp);
  typedef void (*comp_postser_fn)(void *net_if);
  typedef void (*ent_postser_fn)(void *ent);
  uint8_t *rep = (uint8_t *)rep_ptr;
  const uint8_t *nm;
  uint8_t *ent;

  if (sj_srv_is_pure_client() || !rep) {
    g_srv_orig_nc_postser(rep_ptr);
    return;
  }
  nm = *(const uint8_t *const *)(g_srv_base + g_srv_rvas->g_netmgr);
  if (!nm || nm[0x308] != 0u)
    return;
  ent = *(uint8_t **)(rep - 0x08);
  if (!ent || ent[0x20c] != 0u)
    return;
  /* Opt 14 v4: O(1) clean PostSerialize skip when incremental sync wrote 0 bits
     and entity tags/NetVars only need the stock 0x1c1=0x02 re-arm. */
  {
    int ent_rearm_only = sj_srv_rm3_ent_postser_rearm_only(
        ent[0x198], ent[0x1c1], *(const uint64_t *)(ent + 0x1b8));
    if (g_srv_rm3_full_enabled &&
        sj_srv_rm3_postser_can_skip_clean(*(const uint32_t *)(rep + 0x2e8),
                                          *(const uint32_t *)(rep + 0x1c8),
                                          ent[0x198], ent_rearm_only ? 0u : 1u)) {
      ent[0x1c1] = 0x02u; /* Match stock cEntity::PostSerialize (0x1027d6) re-arm! */
      *(uint32_t *)(rep + 0x2e8) = 0u;
      *(uint32_t *)(rep + 0x1c8) = 0u;
      *(uint32_t *)(rep + 0x1d0) = 0u;
      return;
    }
    {
      void **cbeg = *(void ***)(ent + 0x100);
      void **cend = *(void ***)(ent + 0x108);
      for (; cbeg < cend; cbeg++) {
        uint8_t *comp = (uint8_t *)(*cbeg);
        if (sj_srv_rm3_comp_postser_inline(comp, g_srv_base))
          continue;
        {
          void *const *vtbl = *(void *const *const *)comp;
          void *net_if = ((comp_getnet_fn)vtbl[0x80 / sizeof(void *)])(comp);
          if (net_if) {
            void *const *nvtbl = *(void *const *const *)net_if;
            ((comp_postser_fn)nvtbl[0xa8 / sizeof(void *)])(net_if);
          }
        }
      }
    }
    if (!g_srv_rm3_full_enabled || !ent_rearm_only) {
      ((ent_postser_fn)(g_srv_base + g_srv_rvas->rm3.ent_postser_fn))(ent);
    } else {
      ent[0x1c1] = 0x02u; /* Match stock cEntity::PostSerialize (0x1027d6) re-arm! */
    }
  }
  if (*(const uint32_t *)(rep + 0x2e8) != 0u) {
    *(uint32_t *)(rep + 0x2e8) = 0u;
    /* Inline BitStream::Reset (0x325bc0): numberOfBitsUsed=0, readOffset=0 */
    *(uint32_t *)(rep + 0x1c8) = 0u;
    *(uint32_t *)(rep + 0x1d0) = 0u;
  }
}

/* Opt 31 (Opt 75C): RM3::Update dirty-only alreadyPreSerialized reset state */
#ifndef STARVEJIT_WIN64_SRV_UNIT_TEST
#define SJ_SRV_RM3_PRESER_MAX 4096u
typedef struct SjSrvRm3PreSerState {
  uint8_t *dirty[SJ_SRV_RM3_PRESER_MAX];
  uint32_t count;
  uint8_t  any_serialized;
  uint8_t  overflow;
} SjSrvRm3PreSerState;
#endif

static SjSrvRm3PreSerState g_srv_rm3_preser;
static void *g_srv_rm3_preser_last_world = NULL;

static void sj_srv_rm3_preser_on_reset(void)
{
  g_srv_rm3_preser.count = 0u;
  g_srv_rm3_preser.any_serialized = 1u;
  g_srv_rm3_preser.overflow = 1u;
  g_srv_rm3_preser_last_world = NULL;
}

SJ_SRV_API void sj_srv_rm3_preser_mark_dirty(SjSrvRm3PreSerState *st, uint8_t *replica)
{
  if (!st || !replica) return;
  st->any_serialized = 1u;
  if (st->overflow) return;
  if (st->count < SJ_SRV_RM3_PRESER_MAX)
    st->dirty[st->count++] = replica;
  else
    st->overflow = 1u;
}

SJ_SRV_API void sj_srv_rm3_preser_on_deref(SjSrvRm3PreSerState *st, const void *replica)
{
  uint32_t i;
  if (!st || !replica || !st->any_serialized || st->count == 0u)
    return;
  for (i = 0u; i < st->count; i++) {
    if ((const void *)st->dirty[i] == replica)
      st->dirty[i] = NULL;
  }
}

SJ_SRV_API int sj_srv_rm3_preser_reset_tick(SjSrvRm3PreSerState *st,
                                            void *const *all_replicas,
                                            uint32_t all_count)
{
  uint32_t i;
  if (!st || !st->any_serialized)
    return 0; /* O(1) instant skip: nothing serialized last tick! */
  if (!st->overflow) {
    for (i = 0u; i < st->count; i++) {
      uint8_t *r = st->dirty[i];
      if (r) r[0x178] = 0u;
    }
    st->count = 0u;
    st->any_serialized = 0u;
    return 1; /* Dirty-only O(D) clear! */
  }
  if (all_replicas) {
    for (i = 0u; i < all_count; i++) {
      uint8_t *r = (uint8_t *)all_replicas[i];
      if (r) r[0x178] = 0u;
    }
  }
  st->count = 0u;
  st->any_serialized = 0u;
  st->overflow = 0u;
  return 2; /* Stock fallback clear on >4096 overflow */
}

static void sj_srv_rm3_preser_entry(void *world)
{
  if (sj_srv_is_pure_client()) {
    /* On pure client, perform the stock clear loop and reset host tracking. */
    if (world) {
      void *const *arr = *(void *const *const *)((const uint8_t *)world + 0x10);
      uint32_t cnt     = *(const uint32_t *)((const uint8_t *)world + 0x18);
      if (arr) {
        uint32_t i;
        for (i = 0u; i < cnt; i++) {
          uint8_t *r = (uint8_t *)arr[i];
          if (r) r[0x178] = 0u;
        }
      }
    }
    g_srv_rm3_preser.count = 0u;
    g_srv_rm3_preser.any_serialized = 0u;
    g_srv_rm3_preser.overflow = 0u;
    g_srv_rm3_preser_last_world = NULL;
    return;
  }
  if (__builtin_expect(g_srv_rm3_preser_last_world != NULL &&
                       g_srv_rm3_preser_last_world != world, 0)) {
    g_srv_rm3_preser.count = 0u;
    g_srv_rm3_preser.any_serialized = 1u;
    g_srv_rm3_preser.overflow = 1u;
  }
  g_srv_rm3_preser_last_world = world;
  if (!g_srv_rm3_preser.any_serialized)
    return;
  if (world) {
    void *const *arr = *(void *const *const *)((const uint8_t *)world + 0x10);
    uint32_t cnt     = *(const uint32_t *)((const uint8_t *)world + 0x18);
    (void)sj_srv_rm3_preser_reset_tick(&g_srv_rm3_preser, arr, cnt);
  } else {
    (void)sj_srv_rm3_preser_reset_tick(&g_srv_rm3_preser, NULL, 0u);
  }
}

typedef void (*srv_rm3_deref_fn)(void *rm3, void *replica, uint8_t world_id);
typedef void (*srv_rm3_dereflist_fn)(void *rm3, void *list_ptr, void *out_list, uint8_t world_id);
static srv_rm3_deref_fn     g_srv_orig_rm3_deref = NULL;
static srv_rm3_dereflist_fn g_srv_orig_rm3_dereflist = NULL;

static void sj_srv_rm3_deref_hook(void *rm3, void *replica, uint8_t world_id)
{
  if (!sj_srv_is_pure_client() && g_srv_rm3_preser.any_serialized && replica)
    sj_srv_rm3_preser_on_deref(&g_srv_rm3_preser, replica);
  g_srv_orig_rm3_deref(rm3, replica, world_id);
}

static void sj_srv_rm3_dereflist_hook(void *rm3, void *list_ptr, void *out_list, uint8_t world_id)
{
  if (!sj_srv_is_pure_client() && g_srv_rm3_preser.any_serialized && list_ptr) {
    void *const *arr = *(void *const *const *)list_ptr;
    uint32_t cnt     = *(const uint32_t *)((const uint8_t *)list_ptr + 0x08);
    if (arr && cnt > 0u) {
      if (cnt > 64u) {
        /* Large batch deref: trigger safe stock fallback on next Update tick! */
        g_srv_rm3_preser.overflow = 1u;
      } else {
        uint32_t i;
        for (i = 0u; i < cnt; i++)
          sj_srv_rm3_preser_on_deref(&g_srv_rm3_preser, arr[i]);
      }
    }
  }
  g_srv_orig_rm3_dereflist(rm3, list_ptr, out_list, world_id);
}

static int sj_srv_install_opt31_rm3_preser(int opt14_clean_ok)
{
  static const uint8_t sig_deref[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c,
    0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x41
  };
  static const uint8_t sig_dereflist[16] = {
    0x4c, 0x8b, 0xdc, 0x56, 0x41, 0x54, 0x41, 0x55,
    0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xec, 0xa0
  };
  static const uint8_t sig_preser_loop[45] = {
    0x45, 0x8b, 0xdd, 0x45, 0x39, 0x6e, 0x18, 0x76, 0x24,
    0x49, 0x8b, 0xd5, 0x0f, 0x1f, 0x40, 0x00, 0x49, 0x8b,
    0x46, 0x10, 0x41, 0xff, 0xc3, 0x48, 0x83, 0xc2, 0x08,
    0x48, 0x8b, 0x4c, 0x02, 0xf8, 0x44, 0x88, 0xa9, 0x78,
    0x01, 0x00, 0x00, 0x45, 0x3b, 0x5e, 0x18, 0x72, 0xe3
  };
  uintptr_t o_d = 0, o_dl = 0;
  uint8_t *stub;
  uint8_t *target;
  intptr_t rel;
  DWORD old_prot = 0;

  if (!opt14_clean_ok)
    return 0;
  if (!sj_srv_verify_bytes(g_srv_rvas->rm3.update_preser, sig_preser_loop,
                           sizeof(sig_preser_loop), "RM3::Update_PreSerLoop"))
    return 0;
  if (!sj_srv_install_detour(g_srv_rvas->rm3.dereference, sig_deref, sizeof(sig_deref), 10,
                             (uintptr_t)sj_srv_rm3_deref_hook, &o_d,
                             "RM3::Dereference"))
    return 0;
  g_srv_orig_rm3_deref = (srv_rm3_deref_fn)o_d;
  if (!sj_srv_install_detour(g_srv_rvas->rm3.dereference_list, sig_dereflist, sizeof(sig_dereflist), 12,
                             (uintptr_t)sj_srv_rm3_dereflist_hook, &o_dl,
                             "RM3::DereferenceList"))
    return 0;
  g_srv_orig_rm3_dereflist = (srv_rm3_dereflist_fn)o_dl;
  g_srv_opt31_deref_hooked = 1;

  stub = sj_srv_alloc_island_bytes(32);
  if (!stub)
    return 0;
  {
    uintptr_t fn_addr = (uintptr_t)sj_srv_rm3_preser_entry;
    /* mov rcx, r14; sub rsp, 0x28; mov rax, fn; call rax; add rsp, 0x28; ret */
    stub[0]  = 0x4c; stub[1]  = 0x89; stub[2]  = 0xf1;
    stub[3]  = 0x48; stub[4]  = 0x83; stub[5]  = 0xec; stub[6]  = 0x28;
    stub[7]  = 0x48; stub[8]  = 0xb8;
    memcpy(stub + 9, &fn_addr, sizeof(fn_addr));
    stub[17] = 0xff; stub[18] = 0xd0;
    stub[19] = 0x48; stub[20] = 0x83; stub[21] = 0xc4; stub[22] = 0x28;
    stub[23] = 0xc3;
    memset(stub + 24, 0x90, 8);
    FlushInstructionCache(GetCurrentProcess(), stub, 32);
  }
  target = (uint8_t *)(g_srv_base + g_srv_rvas->rm3.update_preser);
  rel = (intptr_t)stub - (intptr_t)(target + 5);
  if (rel < INT32_MIN || rel > INT32_MAX)
    return 0;
  if (!VirtualProtect(target, sizeof(sig_preser_loop), PAGE_EXECUTE_READWRITE, &old_prot))
    return 0;
  {
    int32_t rel32 = (int32_t)rel;
    target[0] = 0xe8;
    memcpy(target + 1, &rel32, 4);
    target[5] = 0xeb;
    target[6] = 0x26; /* jmp +0x26: 0x1f0e17 + 0x26 == 0x1f0e3d */
    memset(target + 7, 0x90, sizeof(sig_preser_loop) - 7);
  }
  VirtualProtect(target, sizeof(sig_preser_loop), old_prot, &old_prot);
  FlushInstructionCache(GetCurrentProcess(), target, sizeof(sig_preser_loop));
  return 1;
}

static int sj_srv_rm3_sendser_hook(void *conn, void *lsr, void *sp, uint64_t cur_time,
                                   uint8_t force_send, void *world, uint64_t cur_tick)
{
  uint8_t *replica;
  if (sj_srv_is_pure_client())
    return g_srv_orig_rm3_sendser(conn, lsr, sp, cur_time, force_send, world, cur_tick);
  replica = lsr ? *(uint8_t **)lsr : NULL;
  if (replica && replica[0x178] == 0u) {
    int is_nc = (*(void *const *)replica == (const void *)(g_srv_base + g_srv_rvas->rm3.vtbl_netcomp_rm3));
    if (is_nc) {
      uint64_t net_id = *(const uint64_t *)(replica + 0x08);
      int has_nid = (net_id != UINT64_MAX);
      int is_init = (*(void *const *)((const uint8_t *)lsr + 0x10) == NULL);
      const uint8_t *nm = *(const uint8_t *const *)(g_srv_base + g_srv_rvas->g_netmgr);
      int nm_cli = (!nm || nm[0x308] != 0u);
      const uint8_t *ent = *(const uint8_t *const *)(replica - 0x08);
      int ent_inv = (!ent || ent[0x20c] != 0u);
      uint32_t last_mode = *(const uint32_t *)(replica + 0x2e8);
      uint32_t bs_bits   = *(const uint32_t *)(replica + 0x1c8);
      int all_clean = 0;
      int dec;

      if (has_nid && !force_send && !is_init && !nm_cli && !ent_inv &&
          last_mode == 0u && bs_bits == 0u) {
        if (sj_srv_rm3_ent_header_is_clean(ent[0x198], ent[0x1c1],
                                           *(const uint64_t *)(ent + 0x1b8))) {
          uint8_t *const *cb = *(uint8_t *const *const *)(ent + 0x100);
          uint8_t *const *ce = *(uint8_t *const *const *)(ent + 0x108);
          all_clean = 1;
          for (; cb < ce; cb++) {
            if (!sj_srv_rm3_comp_is_clean(*cb, g_srv_base)) {
              all_clean = 0;
              break;
            }
          }
        }
      }

      dec = sj_srv_rm3_send_serialize_decide(is_nc, has_nid, force_send != 0,
                                             is_init, nm_cli, ent_inv,
                                             last_mode, bs_bits, all_clean);
      if (dec == 1)
        return 1;
      if (dec == 2) {
        *(uint32_t *)(replica + 0x2e8) = 2u;
        return 1;
      }
    }
  }
  {
    uint8_t was_set = replica ? replica[0x178] : 1u;
    int rc = g_srv_orig_rm3_sendser(conn, lsr, sp, cur_time, force_send, world, cur_tick);
    if (replica && !was_set && replica[0x178] != 0u)
      sj_srv_rm3_preser_mark_dirty(&g_srv_rm3_preser, replica);
    return rc;
  }
}

static int sj_srv_install_opt14_rm3(int want_v3, int want_full,
                                    int *out_clean, int *out_ser, int *out_post,
                                    int *out_tags, int *out_bsw)
{
  static const uint8_t sig_ss[16] = {
    0x40, 0x53, 0x56, 0x57, 0x41, 0x55, 0x41, 0x56,
    0x48, 0x83, 0xec, 0x60, 0x48, 0x8b, 0x32, 0x4c
  };
  static const uint8_t sig_ser[16] = {
    0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4c,
    0x24, 0x08, 0x56, 0x57, 0x48, 0x81, 0xec, 0xa8
  };
  static const uint8_t sig_post[16] = {
    0x40, 0x55, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b,
    0x05, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8b, 0xe9
  };
  static const uint8_t mask_post[16] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff
  };
  static const uint8_t sig_ent_ser[8]  = {0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x6c};
  static const uint8_t sig_ent_post[8] = {0x40, 0x53, 0x48, 0x83, 0xec, 0x40, 0x80, 0xb9};
  static const uint8_t sig_bs_wb[8]    = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c};
  static const uint8_t sig_bs_rst[8]   = {0x33, 0xc0, 0x89, 0x01, 0x89, 0x41, 0x08, 0xc3};
  static const uint8_t sig_gn_null[3]  = {0x33, 0xc0, 0xc3};
  static const uint8_t sig_u32_f[3]    = {0x32, 0xc0, 0xc3};
  static const uint8_t sig_u32_t[3]    = {0xb0, 0x01, 0xc3};
  static const uint8_t sig_ser_tags[16] = {
    0x40, 0x57, 0x41, 0x54, 0x41, 0x55, 0x48, 0x81,
    0xec, 0xb0, 0x01, 0x00, 0x00, 0x48, 0x8b, 0x05
  };
  static const uint8_t sig_bs_reall[8] = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x57, 0x48, 0x83};
  static const uint8_t sig_bs_wbs[8]   = {0x48, 0x83, 0xec, 0x28, 0x44, 0x8b, 0x02, 0x8b};
  uintptr_t bsw_rvas[4] = {
    g_srv_rvas->rm3.ssic_bsw_1, g_srv_rvas->rm3.ssic_bsw_2,
    g_srv_rvas->rm3.ssic_bsw_3, g_srv_rvas->rm3.ssic_bsw_4
  };
  uint8_t sig_bsw[4][5];
  uintptr_t nc_getnetid_rva = g_srv_rvas->is_client ? 0x2d1c80UL : 0x27c5e0UL;
  uintptr_t nc_queryser_rva = g_srv_rvas->is_client ? 0x0a85f0UL : 0x09d040UL;
  uintptr_t orig = 0;
  int ok_c = 0, ok_s = 0, ok_p = 0, ok_t = 0, ok_b = 0;
  int bi;

  for (bi = 0; bi < 4; bi++) {
    int32_t rel = (int32_t)((intptr_t)g_srv_rvas->rm3.bs_write_bs -
                            (intptr_t)(bsw_rvas[bi] + 5));
    sig_bsw[bi][0] = 0xe8;
    memcpy(&sig_bsw[bi][1], &rel, 4);
  }

  g_srv_rm3_full_enabled = (want_v3 && want_full) ? 1 : 0;

  if (!sj_srv_verify_vtable_slot(g_srv_rvas->rm3.vtbl_netcomp_rm3, 3, nc_getnetid_rva, "NetComp::GetNetID") ||
      !sj_srv_verify_vtable_slot(g_srv_rvas->rm3.vtbl_netcomp_rm3, 0x98 / 8, nc_queryser_rva, "NetComp::QuerySer") ||
      !sj_srv_verify_vtable_slot(g_srv_rvas->rm3.vtbl_netcomp_rm3, 0xa0 / 8, g_srv_rvas->rm3.netcomp_postser, "NetComp::PostSer") ||
      !sj_srv_verify_vtable_slot(g_srv_rvas->rm3.vtbl_netcomp_rm3, 0xa8 / 8, g_srv_rvas->rm3.netcomp_serialize, "NetComp::Serialize")) {
    *out_clean = 0; *out_ser = 0; *out_post = 0; *out_tags = 0; *out_bsw = 0;
    return 0;
  }
  if (sj_srv_install_detour(g_srv_rvas->rm3.send_ser_if_chg, sig_ss, sizeof(sig_ss), 12,
                            (uintptr_t)sj_srv_rm3_sendser_hook, &orig,
                            "Connection_RM3::SendSerializeIfChanged")) {
    g_srv_orig_rm3_sendser = (srv_rm3_sendser_fn)orig;
    ok_c = 1;
  }
  if (want_v3 &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.comp_getnet_null, sig_gn_null, 3, "cComp::GetNet_Null") &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.comp_uses32_false, sig_u32_f, 3, "cComp::Uses32_False") &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.comp_uses32_true, sig_u32_t, 3, "cComp::Uses32_True") &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.ent_serialize_fn, sig_ent_ser, 8, "cEntity::Serialize") &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.ent_postser_fn, sig_ent_post, 8, "cEntity::PostSerialize") &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.bs_write_bits, sig_bs_wb, 8, "BitStream::WriteBits") &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.bs_reset, sig_bs_rst, 8, "BitStream::Reset")) {
    orig = 0;
    if (sj_srv_install_detour(g_srv_rvas->rm3.netcomp_serialize, sig_ser, sizeof(sig_ser), 10,
                              (uintptr_t)sj_srv_netcomp_serialize_hook, &orig,
                              "cNetworkComponent::Serialize")) {
      g_srv_orig_nc_serialize = (srv_netcomp_ser_fn)orig;
      ok_s = 1;
    }
    orig = 0;
    {
      int32_t nm_disp = 0;
      uintptr_t nm_tgt;
      memcpy(&nm_disp, (const uint8_t *)(g_srv_base + g_srv_rvas->rm3.netcomp_postser) + 9, 4);
      nm_tgt = (uintptr_t)((intptr_t)(g_srv_rvas->rm3.netcomp_postser + 13) + (intptr_t)nm_disp);
      if (nm_tgt == g_srv_rvas->g_netmgr &&
          sj_srv_install_detour_masked(g_srv_rvas->rm3.netcomp_postser, sig_post, mask_post,
                                       sizeof(sig_post), 6,
                                       (uintptr_t)sj_srv_netcomp_postser_hook, &orig,
                                       "cNetworkComponent::PostSerialize")) {
        g_srv_orig_nc_postser = (srv_netcomp_postser_fn)orig;
        ok_p = 1;
      } else if (nm_tgt != g_srv_rvas->g_netmgr && g_srv_log) {
        g_srv_log("SrvOpt skip cNetworkComponent::PostSerialize: g_netmgr disp mismatch (got 0x%llx exp 0x%llx)",
                  (unsigned long long)nm_tgt, (unsigned long long)g_srv_rvas->g_netmgr);
      }
    }
  }
  /* Opt 14 v4: Zero-alloc cEntity::SerializeTags + 4x fast BitStream::Write(BitStream*). */
  if (want_full) {
    orig = 0;
    if (sj_srv_verify_bytes(g_srv_rvas->rm3.bs_add_bits_realloc, sig_bs_reall, 8, "BitStream::AddBitsRealloc") &&
        sj_srv_install_detour(g_srv_rvas->rm3.ent_serialize_tags, sig_ser_tags, sizeof(sig_ser_tags), 13,
                              (uintptr_t)sj_srv_ent_serialize_tags_hook, &orig,
                              "cEntity::SerializeTags")) {
      g_srv_orig_ent_ser_tags = (srv_ent_ser_tags_fn)orig;
      ok_t = 1;
    }
    if (sj_srv_verify_bytes(g_srv_rvas->rm3.bs_write_bs, sig_bs_wbs, 8, "BitStream::WriteBS") &&
        sj_srv_verify_bytes(bsw_rvas[0], sig_bsw[0], 5, "SSIC::BSWrite1") &&
        sj_srv_verify_bytes(bsw_rvas[1], sig_bsw[1], 5, "SSIC::BSWrite2") &&
        sj_srv_verify_bytes(bsw_rvas[2], sig_bsw[2], 5, "SSIC::BSWrite3") &&
        sj_srv_verify_bytes(bsw_rvas[3], sig_bsw[3], 5, "SSIC::BSWrite4")) {
      uint8_t *stub = sj_srv_alloc_island_bytes(16);
      if (stub) {
        uintptr_t target = (uintptr_t)sj_srv_bs_write_bs_fast;
        stub[0] = 0xff; stub[1] = 0x25;
        stub[2] = 0x00; stub[3] = 0x00; stub[4] = 0x00; stub[5] = 0x00;
        memcpy(stub + 6, &target, sizeof(target));
        stub[14] = 0x90; stub[15] = 0x90;
        FlushInstructionCache(GetCurrentProcess(), stub, 16);
        if (sj_srv_patch_call_rel32_to_stub(bsw_rvas[0], sig_bsw[0], stub, "SSIC::BSWrite1")) ok_b++;
        if (sj_srv_patch_call_rel32_to_stub(bsw_rvas[1], sig_bsw[1], stub, "SSIC::BSWrite2")) ok_b++;
        if (sj_srv_patch_call_rel32_to_stub(bsw_rvas[2], sig_bsw[2], stub, "SSIC::BSWrite3")) ok_b++;
        if (sj_srv_patch_call_rel32_to_stub(bsw_rvas[3], sig_bsw[3], stub, "SSIC::BSWrite4")) ok_b++;
      }
    }
  }
  *out_clean = ok_c;
  *out_ser   = ok_s;
  *out_post  = ok_p;
  *out_tags  = ok_t;
  *out_bsw   = ok_b;
  return (ok_c || ok_s || ok_p || ok_t || ok_b);
}

/* =========================================================================
** Opt 15: cEntityManager::Update & WallUpdate O(1) Noop Pool Skip
** ========================================================================= */

static void sj_srv_em_update_fast(void *em_ptr, float dt)
{
  typedef void (*batch_fn_t)(float);
  typedef void (*comp_upd_fn_t)(void *, float);
  typedef void (*flush_fn_t)(void *);
  uint8_t *em = (uint8_t *)em_ptr;
  const uint8_t *sim = *(const uint8_t *const *)(em + 0x10);
  const uint8_t *st = sim ? *(const uint8_t *const *)(sim + 0xb8) : NULL;
  uint32_t mode = st ? *(const uint32_t *)(st + 0x20) : 0u;
  void *noop_fn = (void *)(g_srv_base + g_srv_rvas->core.comp_postupdate_noop);

  if (mode != 1u && mode != 2u) {
    uint8_t **lb = *(uint8_t ***)(em + 0x40);
    uint8_t **le = *(uint8_t ***)(em + 0x48);
    em[0x268] = 0;
    for (; lb < le; lb++) {
      uint8_t *list = *lb;
      if (list[0x50] != 0u) {
        batch_fn_t bfn = *(batch_fn_t *)(list + 0x48);
        if (bfn) {
          bfn(dt);
        } else {
          void **cb = *(void ***)(list + 0x30);
          void **ce = *(void ***)(list + 0x38);
          if (cb < ce) {
            void *fn = (*(void *const *const *)(*cb))[1]; /* +0x08 */
            if (fn != noop_fn) {
              for (; cb < ce; cb++) {
                void *c = *cb;
                ((comp_upd_fn_t)((*(void *const *const *)c)[1]))(c, dt);
              }
            }
          }
        }
      } else {
        void **cb = *(void ***)(list + 0x10);
        void **ce = *(void ***)(list + 0x18);
        if (cb < ce) {
          void *fn = (*(void *const *const *)(*cb))[1];
          if (fn != noop_fn) {
            for (; cb < ce; cb++) {
              void *c = *cb;
              ((comp_upd_fn_t)((*(void *const *const *)c)[1]))(c, dt);
            }
          }
        }
      }
    }
    em[0x268] = 1;
  }
  ((flush_fn_t)(g_srv_base + g_srv_rvas->core.em_flush_pending))(em);
}

static void sj_srv_em_wallupdate_fast(void *em_ptr, float dt)
{
  typedef void (*comp_wupd_fn_t)(void *, float);
  uint8_t *em = (uint8_t *)em_ptr;
  const uint8_t *sim = *(const uint8_t *const *)(em + 0x10);
  const uint8_t *st = sim ? *(const uint8_t *const *)(sim + 0xb8) : NULL;
  uint32_t mode = st ? *(const uint32_t *)(st + 0x20) : 0u;
  void *noop_fn = (void *)(g_srv_base + g_srv_rvas->core.comp_postupdate_noop);

  if (mode != 1u && mode != 2u) {
    uint8_t **lb = *(uint8_t ***)(em + 0x60);
    uint8_t **le = *(uint8_t ***)(em + 0x68);
    for (; lb < le; lb++) {
      uint8_t *list = *lb;
      void **cb = list[0x50] ? *(void ***)(list + 0x30) : *(void ***)(list + 0x10);
      void **ce = list[0x50] ? *(void ***)(list + 0x38) : *(void ***)(list + 0x18);
      if (cb < ce) {
        void *fn = (*(void *const *const *)(*cb))[2]; /* +0x10 */
        if (fn != noop_fn) {
          for (; cb < ce; cb++) {
            void *c = *cb;
            ((comp_wupd_fn_t)((*(void *const *const *)c)[2]))(c, dt);
          }
        }
      }
    }
  } else {
    uint8_t **lb = *(uint8_t ***)(em + 0xc0);
    uint8_t **le = *(uint8_t ***)(em + 0xc8);
    em[0x268] = 0;
    for (; lb < le; lb++) {
      uint8_t *list = *lb;
      void **cb = list[0x50] ? *(void ***)(list + 0x30) : *(void ***)(list + 0x10);
      void **ce = list[0x50] ? *(void ***)(list + 0x38) : *(void ***)(list + 0x18);
      if (cb < ce) {
        void *fn = (*(void *const *const *)(*cb))[5]; /* +0x28 */
        if (fn != noop_fn) {
          for (; cb < ce; cb++) {
            void *c = *cb;
            ((comp_wupd_fn_t)((*(void *const *const *)c)[5]))(c, dt);
          }
        }
      }
    }
    em[0x268] = 1;
  }
}

static int sj_srv_install_opt15_em_updates(int *out_upd, int *out_wupd)
{
  static const uint8_t sig_upd[16] = {
    0x40, 0x55, 0x48, 0x83, 0xec, 0x50, 0x48, 0x8b,
    0xe9, 0x4c, 0x8d, 0x05, 0x00, 0x00, 0x00, 0x00
  };
  static const uint8_t mask_upd[16] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00
  };
  static const uint8_t sig_wupd[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c,
    0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57
  };
  static const uint8_t sig_flush[8] = {
    0x40, 0x56, 0x48, 0x83, 0xec, 0x50, 0x48, 0x8b
  };
  int ok_u = 0, ok_w = 0;

  if (sj_srv_verify_bytes(g_srv_rvas->core.em_flush_pending, sig_flush, 8, "cEM::FlushPending") &&
      sj_srv_install_detour_masked(g_srv_rvas->core.em_update, sig_upd, mask_upd,
                                   sizeof(sig_upd), 9,
                                   (uintptr_t)sj_srv_em_update_fast, NULL,
                                   "cEntityManager::Update")) {
    ok_u = 1;
  }
  if (sj_srv_install_detour(g_srv_rvas->core.em_wallupdate, sig_wupd, sizeof(sig_wupd), 10,
                            (uintptr_t)sj_srv_em_wallupdate_fast, NULL,
                            "cEntityManager::WallUpdate")) {
    ok_w = 1;
  }
  *out_upd = ok_u;
  *out_wupd = ok_w;
  return (ok_u || ok_w);
}

/* =========================================================================
** Opt 16: Fast Scalar & net_string Lua set/set_local (nv-lua-set-fast)
** ========================================================================= */

static int sj_srv_nv_set_dispatch(void *nv_ptr, lua_State *L, int is_local)
{
  typedef int (*nv_vfn_t)(void *, lua_State *);
  uint8_t *nv = (uint8_t *)nv_ptr;
  uintptr_t vtbl_addr = *(const uintptr_t *)nv;
  uintptr_t v_rva = (vtbl_addr >= g_srv_base) ? (vtbl_addr - g_srv_base) : 0;

  if (L->top > L->base) {
    const TValue *tv = L->base;
    if (v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_FLOAT].vtbl_rva && tvisnum(tv)) {
      if (sj_srv_nv_apply_f32(nv, (float)numV(tv), is_local))
        sj_srv_nv_mark_dirty(nv);
      return 0;
    }
    if ((v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_BYTE].vtbl_rva || v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_TINYBYTE].vtbl_rva ||
         v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_SMALLBYTE].vtbl_rva) && tvisnum(tv)) {
      if (sj_srv_nv_apply_u8(nv, (uint8_t)(int64_t)numV(tv), is_local))
        sj_srv_nv_mark_dirty(nv);
      return 0;
    }
    if ((v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_SHORTINT].vtbl_rva || v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_USHORTINT].vtbl_rva) &&
        tvisnum(tv)) {
      if (sj_srv_nv_apply_u16(nv, (uint16_t)(int64_t)numV(tv), is_local))
        sj_srv_nv_mark_dirty(nv);
      return 0;
    }
    if ((v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_INT].vtbl_rva || v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_UINT].vtbl_rva) &&
        tvisnum(tv)) {
      if (sj_srv_nv_apply_u32(nv, (uint32_t)(int64_t)numV(tv), is_local))
        sj_srv_nv_mark_dirty(nv);
      return 0;
    }
    if (v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_BOOL].vtbl_rva && tvisbool(tv)) {
      if (sj_srv_nv_apply_u8(nv, tvistrue(tv) ? 1 : 0, is_local))
        sj_srv_nv_mark_dirty(nv);
      return 0;
    }
    if (v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_HASH].vtbl_rva && (tvisstr(tv) || tvisnum(tv))) {
      uint32_t h;
      if (tvisstr(tv)) {
        const GCstr *s = strV(tv);
        h = sj_srv_string_hash_len(strdata(s), s->len);
      } else {
        h = (uint32_t)(int64_t)numV(tv);
      }
      if (is_local) {
        uint8_t fl = nv[0x08];
        *(uint32_t *)(nv + 0x40) = h;
        *(void **)(nv + 0x48) = NULL;
        if (fl != 0x0bu)
          nv[0x08] = (uint8_t)(fl | 0x0cu);
      } else if (*(uint32_t *)(nv + 0x40) != h) {
        *(uint32_t *)(nv + 0x40) = h;
        *(void **)(nv + 0x48) = NULL;
        sj_srv_nv_mark_dirty(nv);
      } else if (nv[0x08] & 0x04u) {
        sj_srv_nv_mark_dirty(nv);
      }
      return 0;
    }
    if (v_rva == g_srv_rvas->luna[SJ_WIN64_LUNA_NV_STRING].vtbl_rva && !is_local && tvisstr(tv)) {
      /* Unchanged net_string fast-skip (zero temporary RakString alloc!) */
      const uint8_t *ss = *(const uint8_t *const *)(nv + 0x40);
      if (ss && (nv[0x08] & 0x04u) == 0u) {
        const char *cur = *(const char *const *)(ss + 0x20);
        const GCstr *s = strV(tv);
        if (cur && strcmp(cur, strdata(s)) == 0)
          return 0;
      }
    }
  }
  /* Fallback to concrete vtable slot (+0x30 set_local, +0x38 set) */
  return ((nv_vfn_t)((*(void *const *const *)nv)[is_local ? 6 : 7]))(nv, L);
}

static int sj_srv_nv_set_local_hook(void *nv, lua_State *L)
{
  return sj_srv_nv_set_dispatch(nv, L, 1);
}

static int sj_srv_nv_set_hook(void *nv, lua_State *L)
{
  return sj_srv_nv_set_dispatch(nv, L, 0);
}

static int sj_srv_install_opt16_nv_fast(void)
{
  static const uint8_t sig_sl[8] = {0x48, 0x8b, 0x01, 0xff, 0x60, 0x30, 0xcc, 0xcc};
  static const uint8_t sig_st[8] = {0x48, 0x8b, 0x01, 0xff, 0x60, 0x38, 0xcc, 0xcc};
  static const uint8_t sig_md[7] = {0xc6, 0x41, 0x08, 0x0b, 0x48, 0x8b, 0x15};
  int ok = 0;

  if (!sj_srv_verify_bytes(g_srv_rvas->nv.mark_dirty, sig_md, sizeof(sig_md), "cNetVar::MarkDirty"))
    return 0;
  if (sj_srv_install_detour(g_srv_rvas->nv.set_local_thunk, sig_sl, sizeof(sig_sl), 6,
                            (uintptr_t)sj_srv_nv_set_local_hook, NULL,
                            "cNetVar::set_local"))
    ok++;
  if (sj_srv_install_detour(g_srv_rvas->nv.set_thunk, sig_st, sizeof(sig_st), 6,
                            (uintptr_t)sj_srv_nv_set_hook, NULL,
                            "cNetVar::set"))
    ok++;
  return (ok == 2);
}

/* =========================================================================
** Opt 17: Bullet Step Pipeline Fast (bullet-step-fast: applyDamping,
**         predictIntegratedTransform, createPredictiveContacts, sortIslands)
** ========================================================================= */

/* Opt 17-1: Bit-exact 8-slot direct-mapped cache for powf(1.0f - damp, dt) */
SJ_SRV_API float sj_srv_bt_damping_factor_cached(SjSrvBtDampCache *c,
                                                 float damp, float dt)
{
  uint32_t db = 0u, tb = 0u, idx;
  float factor;
  if (damp == 0.0f && isfinite(dt))
    return 1.0f;
  memcpy(&db, &damp, sizeof(db));
  memcpy(&tb, &dt, sizeof(tb));
  if (c) {
    idx = (db ^ (tb * 2654435761u)) & (SJ_SRV_BT_DAMP_CACHE_SIZE - 1u);
    if (c->slots[idx].valid &&
        c->slots[idx].damp_bits == db &&
        c->slots[idx].dt_bits == tb) {
      return c->slots[idx].factor;
    }
    factor = powf(1.0f - damp, dt);
    c->slots[idx].damp_bits = db;
    c->slots[idx].dt_bits = tb;
    c->slots[idx].factor = factor;
    c->slots[idx].valid = 1u;
    return factor;
  }
  return powf(1.0f - damp, dt);
}

/* Opt 17-2: Zero-angular-velocity fast path for btRigidBody::predictIntegratedTransform
   (MSVC x64 layout verified @ 0x374670: worldTransform @ +0x10..+0x48,
    linearVelocity @ +0x160..+0x168, angularVelocity @ +0x170..+0x178). */
SJ_SRV_API int sj_srv_bt_predict_integrated_zero_angvel(const uint8_t *body,
                                                        float dt, uint8_t *out_tr)
{
  uint32_t ax, ay, az;
  float b00, b01, b02, b10, b11, b12, b20, b21, b22;
  float ox, oy, oz, vx, vy, vz;
  if (!body || !out_tr)
    return 0;
  memcpy(&ax, body + 0x170, 4u);
  memcpy(&ay, body + 0x174, 4u);
  memcpy(&az, body + 0x178, 4u);
  if (((ax | ay | az) & 0x7fffffffu) != 0u)
    return 0;
  /* Copy 3x3 basis rows first (safe even if out_tr aliases body+0x10). */
  memcpy(&b00, body + 0x10, 4u); memcpy(&b01, body + 0x14, 4u); memcpy(&b02, body + 0x18, 4u);
  memcpy(&b10, body + 0x20, 4u); memcpy(&b11, body + 0x24, 4u); memcpy(&b12, body + 0x28, 4u);
  memcpy(&b20, body + 0x30, 4u); memcpy(&b21, body + 0x34, 4u); memcpy(&b22, body + 0x38, 4u);
  memcpy(&ox,  body + 0x40, 4u); memcpy(&oy,  body + 0x44, 4u); memcpy(&oz,  body + 0x48, 4u);
  memcpy(&vx,  body + 0x160, 4u); memcpy(&vy, body + 0x164, 4u); memcpy(&vz, body + 0x168, 4u);
  *(float *)(out_tr + 0x00) = b00; *(float *)(out_tr + 0x04) = b01;
  *(float *)(out_tr + 0x08) = b02; *(uint32_t *)(out_tr + 0x0c) = 0u;
  *(float *)(out_tr + 0x10) = b10; *(float *)(out_tr + 0x14) = b11;
  *(float *)(out_tr + 0x18) = b12; *(uint32_t *)(out_tr + 0x1c) = 0u;
  *(float *)(out_tr + 0x20) = b20; *(float *)(out_tr + 0x24) = b21;
  *(float *)(out_tr + 0x28) = b22; *(uint32_t *)(out_tr + 0x2c) = 0u;
  *(float *)(out_tr + 0x30) = ox + vx * dt;
  *(float *)(out_tr + 0x34) = oy + vy * dt;
  *(float *)(out_tr + 0x38) = oz + vz * dt;
  *(uint32_t *)(out_tr + 0x3c) = 0u;
  return 1;
}

/* Opt 17-4: O(N) path-compression + already-sorted check + counting sort
   replacing O(N log N) quicksort in btUnionFind::sortIslands (0x3c1b00). */
SJ_SRV_API int sj_srv_bt_uf_sort_islands_kernel(SjSrvBtUfElem *elems, int n,
                                                int32_t *counts,
                                                SjSrvBtUfElem *tmp)
{
  int i, sorted = 1, prev = 0;
  int32_t acc;
  if (!elems || n <= 0)
    return 1;
  for (i = 0; i < n; i++) {
    int32_t x = i;
    int32_t p = elems[x].m_id;
    if (p < 0 || p >= n)
      return 0;
    while (p != x) {
      int32_t gp = elems[p].m_id;
      if (gp < 0 || gp >= n)
        return 0;
      elems[x].m_id = gp;
      x = gp;
      p = elems[x].m_id;
      if (p < 0 || p >= n)
        return 0;
    }
    elems[i].m_id = x;
    if (i > 0 && x < prev)
      sorted = 0;
    prev = x;
  }
  if (sorted || n <= 1)
    return 1;
  if (!counts || !tmp)
    return 0;
  memset(counts, 0, (size_t)n * sizeof(int32_t));
  for (i = 0; i < n; i++)
    counts[elems[i].m_id]++;
  acc = 0;
  for (i = 0; i < n; i++) {
    int32_t c = counts[i];
    counts[i] = acc;
    acc += c;
  }
  for (i = 0; i < n; i++) {
    int32_t dst = counts[elems[i].m_id]++;
    tmp[dst] = elems[i];
  }
  memcpy(elems, tmp, (size_t)n * sizeof(SjSrvBtUfElem));
  return 1;
}

typedef void (*srv_bt_apply_damp_fn)(void *body, float dt);
typedef void (*srv_bt_pred_integ_fn)(const void *body, float dt, void *out_tr);
typedef void (*srv_bt_create_pred_fn)(void *world, float dt);
typedef void (*srv_bt_uf_sort_fn)(void *uf);

static srv_bt_apply_damp_fn  g_srv_orig_bt_apply_damp  = NULL;
static srv_bt_pred_integ_fn  g_srv_orig_bt_pred_integ  = NULL;
static srv_bt_create_pred_fn g_srv_orig_bt_create_pred = NULL;
static srv_bt_uf_sort_fn     g_srv_orig_bt_uf_sort     = NULL;
static SjSrvBtDampCache      g_srv_bt_damp_cache;
static int32_t              *g_srv_bt_uf_counts        = NULL;
static SjSrvBtUfElem        *g_srv_bt_uf_tmp           = NULL;
static int                   g_srv_bt_uf_cap           = 0;

static void sj_srv_bt_apply_damping_hook(void *body_ptr, float dt)
{
  uint8_t *body = (uint8_t *)body_ptr;
  float lin_d, ang_d;
  /* Exact MSVC btRigidBody offsets verified @ 0x373500 */
  if (!body || body[0x1f8] != 0u) {
    g_srv_orig_bt_apply_damp(body_ptr, dt);
    return;
  }
  lin_d = *(const float *)(body + 0x1f0);
  ang_d = *(const float *)(body + 0x1f4);
  if (lin_d != 0.0f) {
    float f = sj_srv_bt_damping_factor_cached(&g_srv_bt_damp_cache, lin_d, dt);
    *(float *)(body + 0x160) *= f;
    *(float *)(body + 0x164) *= f;
    *(float *)(body + 0x168) *= f;
  }
  if (ang_d != 0.0f) {
    float f = sj_srv_bt_damping_factor_cached(&g_srv_bt_damp_cache, ang_d, dt);
    *(float *)(body + 0x170) *= f;
    *(float *)(body + 0x174) *= f;
    *(float *)(body + 0x178) *= f;
  }
}

static void sj_srv_bt_pred_integ_hook(const void *body_ptr, float dt, void *out_tr)
{
  if (sj_srv_bt_predict_integrated_zero_angvel((const uint8_t *)body_ptr, dt, (uint8_t *)out_tr))
    return;
  g_srv_orig_bt_pred_integ(body_ptr, dt, out_tr);
}

static void sj_srv_bt_create_pred_contacts_hook(void *world_ptr, float dt)
{
  uint8_t *world = (uint8_t *)world_ptr;
  int32_t n, i;
  uint8_t **bodies;
  uint8_t use_ccd;

  /* Exact MSVC offsets verified @ 0x37a930..0x37aae5 */
  if (!world ||
      *(const int32_t *)(world + 0x1ac) > 0 ||
      *(void *const *)(world + 0x1b8) != NULL) {
    g_srv_orig_bt_create_pred(world_ptr, dt);
    return;
  }

  world[0x1c0] = 1u;
  *(void **)(world + 0x1b8) = NULL;
  *(uint32_t *)(world + 0x1ac) = 0u;
  *(uint32_t *)(world + 0x1b0) = 0u;

  n = *(const int32_t *)(world + 0x144);
  if (n <= 0)
    return;
  bodies = *(uint8_t ***)(world + 0x150);
  use_ccd = world[0x40];
  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    *(float *)(body + 0x118) = 1.0f;
    if (use_ccd) {
      int32_t act = *(const int32_t *)(body + 0xf4);
      if (act != 5 && act != 2 && (body[0xe8] & 3u) == 0u) {
        float ccd = *(const float *)(body + 0x120);
        if (!(ccd * ccd == 0.0f)) {
          g_srv_orig_bt_create_pred(world_ptr, dt);
          return;
        }
      }
    }
  }
}

static void sj_srv_bt_uf_sort_islands_hook(void *uf_ptr)
{
  uint8_t *uf = (uint8_t *)uf_ptr;
  int n;
  SjSrvBtUfElem *elems;

  if (!uf) {
    g_srv_orig_bt_uf_sort(uf_ptr);
    return;
  }
  n = *(const int32_t *)(uf + 0x04);
  if (n <= 0)
    return;
  elems = *(SjSrvBtUfElem **)(uf + 0x10);
  if (!elems)
    return;
  if (n > g_srv_bt_uf_cap) {
    int new_cap = (n < 2048) ? 2048 : (n + (n >> 1));
    int32_t *nc = (int32_t *)realloc(g_srv_bt_uf_counts, (size_t)new_cap * sizeof(int32_t));
    SjSrvBtUfElem *nt = (SjSrvBtUfElem *)realloc(g_srv_bt_uf_tmp, (size_t)new_cap * sizeof(SjSrvBtUfElem));
    if (nc) g_srv_bt_uf_counts = nc;
    if (nt) g_srv_bt_uf_tmp = nt;
    if (nc && nt) {
      g_srv_bt_uf_cap = new_cap;
    } else {
      g_srv_orig_bt_uf_sort(uf_ptr);
      return;
    }
  }
  if (!sj_srv_bt_uf_sort_islands_kernel(elems, n, g_srv_bt_uf_counts, g_srv_bt_uf_tmp))
    g_srv_orig_bt_uf_sort(uf_ptr);
}

static int sj_srv_install_opt17_bt_step_fast(void)
{
  static const uint8_t sig_damp[16] = {
    0x40, 0x53, 0x48, 0x81, 0xec, 0x80, 0x00, 0x00,
    0x00, 0x0f, 0x29, 0x74, 0x24, 0x70, 0x44, 0x0f
  };
  static const uint8_t sig_pred_i[16] = {
    0x48, 0x83, 0xec, 0x38, 0x49, 0x8b, 0xc0, 0x48,
    0x8d, 0x91, 0x60, 0x01, 0x00, 0x00, 0x4c, 0x8d
  };
  static const uint8_t sig_pred_c[16] = {
    0x40, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x57,
    0x48, 0x81, 0xec, 0x30, 0x03, 0x00, 0x00, 0x45
  };
  static const uint8_t sig_uf[16] = {
    0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x63,
    0x59, 0x04, 0x45, 0x33, 0xc0, 0x4c, 0x8b, 0xd1
  };
  uintptr_t orig = 0;
  int n = 0;

  memset(&g_srv_bt_damp_cache, 0, sizeof(g_srv_bt_damp_cache));
  if (sj_srv_install_detour(g_srv_rvas->bullet.apply_damping, sig_damp, sizeof(sig_damp), 9,
                            (uintptr_t)sj_srv_bt_apply_damping_hook, &orig,
                            "btRigidBody::applyDamping")) {
    g_srv_orig_bt_apply_damp = (srv_bt_apply_damp_fn)orig;
    n++;
  }
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->bullet.predict_integrated, sig_pred_i, sizeof(sig_pred_i), 7,
                            (uintptr_t)sj_srv_bt_pred_integ_hook, &orig,
                            "btRigidBody::predictIntegratedTransform")) {
    g_srv_orig_bt_pred_integ = (srv_bt_pred_integ_fn)orig;
    n++;
  }
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->bullet.create_pred_cont, sig_pred_c, sizeof(sig_pred_c), 8,
                            (uintptr_t)sj_srv_bt_create_pred_contacts_hook, &orig,
                            "btDiscreteDynamicsWorld::createPredictiveContacts")) {
    g_srv_orig_bt_create_pred = (srv_bt_create_pred_fn)orig;
    n++;
  }
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->bullet.uf_sort_islands, sig_uf, sizeof(sig_uf), 6,
                            (uintptr_t)sj_srv_bt_uf_sort_islands_hook, &orig,
                            "btUnionFind::sortIslands")) {
    g_srv_orig_bt_uf_sort = (srv_bt_uf_sort_fn)orig;
    n++;
  }
  return n;
}

/* =========================================================================
** Opt 18: Bullet Integration & Activation Fast (bt-integ-fast, MSVC x64)
**   - Fused btDiscreteDynamicsWorld::integrateTransforms (0x376740)
**   - btRigidBody::updateInertiaTensor identity-basis fast path (0x374720)
**   - Fused btDiscreteDynamicsWorld::updateActivationState (0x376500)
** ========================================================================= */

SJ_SRV_API int sj_srv_bt_integrate_body_zero_angvel(uint8_t *body, float dt,
                                                    int use_ccd)
{
  uint32_t wx, wy, wz;
  float nx, ny, nz;

  /* Require non-static/non-kinematic (m_collisionFlags +0xe8). */
  if ((*(const uint32_t *)(body + 0xe8) & 3u) != 0u)
    return 0;

  /* Require CCD inactive on this body (m_ccdMotionThreshold +0x120). */
  if (use_ccd) {
    float ccd = *(const float *)(body + 0x120);
    if ((ccd * ccd) != 0.0f)
      return 0;
  }

  /* Check m_angularVelocity (+0x170..+0x178) == (0, 0, 0) (both +0.0f and -0.0f). */
  memcpy(&wx, body + 0x170, 4);
  memcpy(&wy, body + 0x174, 4);
  memcpy(&wz, body + 0x178, 4);
  if (((wx | wy | wz) & 0x7fffffffu) != 0u)
    return 0;

  /* Predicted origin: m_worldTransform.origin (+0x40) + m_linearVelocity (+0x160) * dt. */
  nx = *(const float *)(body + 0x40) + *(const float *)(body + 0x160) * dt;
  ny = *(const float *)(body + 0x44) + *(const float *)(body + 0x164) * dt;
  nz = *(const float *)(body + 0x48) + *(const float *)(body + 0x168) * dt;

  /* Inlined proceedToTransform (0x375390 -> 0x374da0 for non-kinematic):
     1. m_interpolationWorldTransform (+0x50..+0x8f) = newTransform
     2. m_interpolationLinearVelocity (+0x90) = m_linearVelocity (+0x160)
     3. m_interpolationAngularVelocity (+0xa0) = m_angularVelocity (+0x170)
     4. m_worldTransform.origin (+0x40..+0x4f) = newOrigin (basis unchanged -> skip updateInertiaTensor!) */
  memcpy(body + 0x50, body + 0x10, 48u);
  *(float *)(body + 0x80) = nx;
  *(float *)(body + 0x84) = ny;
  *(float *)(body + 0x88) = nz;
  *(uint32_t *)(body + 0x8c) = 0u;
  memcpy(body + 0x90, body + 0x160, 16u);
  memcpy(body + 0xa0, body + 0x170, 16u);
  *(float *)(body + 0x40) = nx;
  *(float *)(body + 0x44) = ny;
  *(float *)(body + 0x48) = nz;
  *(uint32_t *)(body + 0x4c) = 0u;
  return 1;
}

SJ_SRV_API int sj_srv_bt_update_inertia_tensor_fast(uint8_t *body)
{
  uint32_t b00, b01, b02, b10, b11, b12, b20, b21, b22;
  float ix, iy, iz;

  /* m_worldTransform.basis rows at +0x10, +0x20, +0x30 (MSVC x64). */
  memcpy(&b00, body + 0x10, 4);
  memcpy(&b01, body + 0x14, 4);
  memcpy(&b02, body + 0x18, 4);
  memcpy(&b10, body + 0x20, 4);
  memcpy(&b11, body + 0x24, 4);
  memcpy(&b12, body + 0x28, 4);
  memcpy(&b20, body + 0x30, 4);
  memcpy(&b21, body + 0x34, 4);
  memcpy(&b22, body + 0x38, 4);

  if (b00 != 0x3f800000u || b11 != 0x3f800000u || b22 != 0x3f800000u)
    return 0;
  if (((b01 | b02 | b10 | b12 | b20 | b21) & 0x7fffffffu) != 0u)
    return 0;

  /* m_invInertiaLocal at +0x1c0..+0x1c8 (MSVC x64). */
  ix = *(const float *)(body + 0x1c0);
  iy = *(const float *)(body + 0x1c4);
  iz = *(const float *)(body + 0x1c8);
  if (!(fabsf(ix) <= FLT_MAX && fabsf(iy) <= FLT_MAX && fabsf(iz) <= FLT_MAX))
    return 0;

  /* m_invInertiaTensorWorld at +0x130..+0x15f (diagonal +0x130, +0x144, +0x158). */
  memset(body + 0x130, 0, 48u);
  *(float *)(body + 0x130) = ix;
  *(float *)(body + 0x144) = iy;
  *(float *)(body + 0x158) = iz;
  return 1;
}

static inline void sj_srv_bt_set_act_state_inline(uint8_t *body, int32_t new_state)
{
  int32_t cur = *(const int32_t *)(body + 0xf4);
  if ((uint32_t)(cur - 4) > 1u)
    *(int32_t *)(body + 0xf4) = new_state;
}

SJ_SRV_API void sj_srv_bt_update_activation_body(uint8_t *body, float dt,
                                                 uint8_t disable_deact,
                                                 float deact_time)
{
  int32_t state = *(const int32_t *)(body + 0xf4);

  if (((uint32_t)(state - 2) & ~2u) != 0u) {
    float vx = *(const float *)(body + 0x160);
    float vy = *(const float *)(body + 0x164);
    float vz = *(const float *)(body + 0x168);
    float lt = *(const float *)(body + 0x20c);
    float lv2 = vx * vx + vy * vy + vz * vz;
    if (lt * lt > lv2) {
      float wx = *(const float *)(body + 0x170);
      float wy = *(const float *)(body + 0x174);
      float wz = *(const float *)(body + 0x178);
      float at = *(const float *)(body + 0x210);
      float av2 = wx * wx + wy * wy + wz * wz;
      if (at * at > av2) {
        *(float *)(body + 0xf8) += dt;
      } else {
        *(float *)(body + 0xf8) = 0.0f;
        sj_srv_bt_set_act_state_inline(body, 0);
        state = *(const int32_t *)(body + 0xf4);
      }
    } else {
      *(float *)(body + 0xf8) = 0.0f;
      sj_srv_bt_set_act_state_inline(body, 0);
      state = *(const int32_t *)(body + 0xf4);
    }
  }

  if (state == 4)
    return;

  if (!disable_deact && !(deact_time == 0.0f)) {
    if ((uint32_t)(state - 2) <= 1u || *(const float *)(body + 0xf8) > deact_time) {
      if ((*(const uint32_t *)(body + 0xe8) & 3u) != 0u) {
        sj_srv_bt_set_act_state_inline(body, 2);
      } else if (state == 1) {
        sj_srv_bt_set_act_state_inline(body, 3);
      } else if (*(const int32_t *)(body + 0xf4) == 2) {
        *(int32_t *)(body + 0x128) += 2;
        memset(body + 0x160, 0, 32u);
      }
      return;
    }
  }
  sj_srv_bt_set_act_state_inline(body, 1);
}

typedef void (*srv_bt_integ_tr_fn)(void *world, float dt);
typedef void (*srv_bt_upd_inert_fn)(void *body);
typedef void (*srv_bt_upd_act_fn)(void *world, float dt);
typedef void (*srv_bt_proceed_fn)(void *body, const uint8_t *tr);

static srv_bt_integ_tr_fn  g_srv_orig_bt_integ_tr   = NULL;
static srv_bt_upd_inert_fn g_srv_orig_bt_upd_inert  = NULL;
static srv_bt_upd_act_fn   g_srv_orig_bt_upd_act    = NULL;

static void sj_srv_bt_integrate_transforms_hook(void *world_ptr, float dt)
{
  uint8_t *w = (uint8_t *)world_ptr;
  int32_t n = *(const int32_t *)(w + 0x144);
  uint8_t **bodies;
  int32_t i;
  int use_ccd;

  if (n <= 0)
    return;
  if (w[0x17b] != 0u && *(const int32_t *)(w + 0x1ac) > 0) {
    g_srv_orig_bt_integ_tr(world_ptr, dt);
    return;
  }

  bodies = *(uint8_t ***)(w + 0x150);
  use_ccd = (w[0x40] != 0u) ? 1 : 0;

  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    int32_t act;
    if (i + 2 < n)
      __builtin_prefetch(bodies[i + 2], 1, 1);
    *(float *)(body + 0x118) = 1.0f; /* m_hitFraction = 1.0f */
    act = *(const int32_t *)(body + 0xf4);
    if (act == 5 || act == 2 || ((*(const uint32_t *)(body + 0xe8)) & 3u) != 0u)
      continue;
    if (sj_srv_bt_integrate_body_zero_angvel(body, dt, use_ccd))
      continue;
    {
      uint8_t pred_tr[64];
      if (g_srv_orig_bt_pred_integ)
        g_srv_orig_bt_pred_integ(body, dt, pred_tr);
      else
        ((srv_bt_pred_integ_fn)(g_srv_base + g_srv_rvas->bullet.predict_integrated))(body, dt, pred_tr);
      ((srv_bt_proceed_fn)(g_srv_base + g_srv_rvas->bullet.proceed_to_tr))(body, pred_tr);
    }
  }
}

static void sj_srv_bt_update_inertia_hook(void *body_ptr)
{
  if (sj_srv_bt_update_inertia_tensor_fast((uint8_t *)body_ptr))
    return;
  g_srv_orig_bt_upd_inert(body_ptr);
}

static void sj_srv_bt_update_activation_hook(void *world_ptr, float dt)
{
  uint8_t *w = (uint8_t *)world_ptr;
  int32_t n = *(const int32_t *)(w + 0x144);
  uint8_t **bodies;
  uint8_t disable_deact;
  float deact_time;
  int32_t i;

  if (n <= 0)
    return;
  bodies = *(uint8_t ***)(w + 0x150);
  disable_deact = *(const uint8_t *)(g_srv_base + g_srv_rvas->bullet.disable_deact_b);
  deact_time = *(const float *)(g_srv_base + g_srv_rvas->bullet.deact_time_f32);

  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    if (i + 2 < n)
      __builtin_prefetch(bodies[i + 2], 1, 1);
    if (!body)
      continue;
    sj_srv_bt_update_activation_body(body, dt, disable_deact, deact_time);
  }
}

static int sj_srv_install_opt18_bt_integ_fast(void)
{
  static const uint8_t sig_integ[16] = {
    0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x48,
    0x89, 0x68, 0x10, 0x48, 0x89, 0x70, 0x18, 0x57
  };
  static const uint8_t sig_proceed[5] = {
    0xe9, 0x0b, 0xfa, 0xff, 0xff
  };
  static const uint8_t sig_inert[16] = {
    0x48, 0x8b, 0xc4, 0x48, 0x81, 0xec, 0xd8, 0x00,
    0x00, 0x00, 0x0f, 0x29, 0x70, 0xe8, 0x0f, 0x29
  };
  static const uint8_t sig_act[16] = {
    0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x7c,
    0x24, 0x20, 0x41, 0x54, 0x48, 0x83, 0xec, 0x60
  };
  uintptr_t orig = 0;
  int n = 0;

  if (sj_srv_verify_bytes(g_srv_rvas->bullet.proceed_to_tr, sig_proceed, sizeof(sig_proceed),
                          "btRigidBody::proceedToTransform") &&
      sj_srv_install_detour(g_srv_rvas->bullet.integ_transforms, sig_integ, sizeof(sig_integ), 11,
                            (uintptr_t)sj_srv_bt_integrate_transforms_hook, &orig,
                            "btDDW::integrateTransforms")) {
    g_srv_orig_bt_integ_tr = (srv_bt_integ_tr_fn)orig;
    n++;
  }
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->bullet.update_inertia, sig_inert, sizeof(sig_inert), 10,
                            (uintptr_t)sj_srv_bt_update_inertia_hook, &orig,
                            "btRigidBody::updateInertiaTensor")) {
    g_srv_orig_bt_upd_inert = (srv_bt_upd_inert_fn)orig;
    n++;
  }
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->bullet.update_act_state, sig_act, sizeof(sig_act), 10,
                            (uintptr_t)sj_srv_bt_update_activation_hook, &orig,
                            "btDDW::updateActivationState")) {
    g_srv_orig_bt_upd_act = (srv_bt_upd_act_fn)orig;
    n++;
  }
  return n;
}

/* =========================================================================
** Opt 19: Physics SetShape & Compound Inertia Fast (phys-setshape-fast)
**   - 19A: cPhysicsComponent::SetShape (0x09bc0b) 39B duplicate inertia /
**          setMassProps / updateInertiaTensor elimination (inline CF_STATIC_OBJECT)
**   - 19B: btCompoundShape::calculateLocalInertia (vtable slot 7) cached
**          m_localAabbMin (+0x40), m_localAabbMax (+0x50), m_collisionMargin (+0x6c)
** ========================================================================= */

#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
SJ_SRV_API uint32_t sj_srv_phys_setshape_fix_flags(uint32_t cur_flags, float mass)
{
  uint32_t flags = cur_flags & ~1u;
  if (mass == 0.0f)
    flags |= 1u;
  return flags;
}
#endif

SJ_SRV_API void sj_srv_bt_compound_calc_inertia(const float local_aabb_min[3],
                                                const float local_aabb_max[3],
                                                float margin, float mass,
                                                float out_inertia[3])
{
  float hx = (local_aabb_max[0] - local_aabb_min[0]) * 0.5f + margin;
  float hy = (local_aabb_max[1] - local_aabb_min[1]) * 0.5f + margin;
  float hz = (local_aabb_max[2] - local_aabb_min[2]) * 0.5f + margin;
  float cx = (local_aabb_max[0] + local_aabb_min[0]) * 0.5f;
  float cy = (local_aabb_max[1] + local_aabb_min[1]) * 0.5f;
  float cz = (local_aabb_max[2] + local_aabb_min[2]) * 0.5f;
  float ax_min = cx - hx, ax_max = cx + hx;
  float ay_min = cy - hy, ay_max = cy + hy;
  float az_min = cz - hz, az_max = cz + hz;
  float lx = (ax_max - ax_min) * 0.5f;
  float ly = (ay_max - ay_min) * 0.5f;
  float lz = (az_max - az_min) * 0.5f;
  float m12 = mass / 12.0f;
  float lx2, ly2, lz2;

  lx = lx + lx;
  ly = ly + ly;
  lz = lz + lz;
  lx2 = lx * lx;
  ly2 = ly * ly;
  lz2 = lz * lz;
  out_inertia[0] = m12 * (ly2 + lz2);
  out_inertia[1] = m12 * (lx2 + lz2);
  out_inertia[2] = m12 * (lx2 + ly2);
}

typedef void (*srv_bt_comp_calc_iner_fn)(const void *shape, float mass, float *out_inertia);
static srv_bt_comp_calc_iner_fn g_srv_orig_bt_comp_calc_iner = NULL;

static void sj_srv_bt_compound_calc_inertia_hook(const void *shape, float mass,
                                                 float *out_inertia)
{
  const uint8_t *s = (const uint8_t *)shape;
  const uintptr_t *vt = *(const uintptr_t *const *)s;
  int32_t n_children = *(const int32_t *)(s + 0x1c);

  if (n_children > 0 &&
      vt[1] == (g_srv_base + g_srv_rvas->bullet.comp_get_aabb) &&
      vt[11] == (g_srv_base + g_srv_rvas->bullet.comp_get_margin)) {
    sj_srv_bt_compound_calc_inertia((const float *)(s + 0x40),
                                    (const float *)(s + 0x50),
                                    *(const float *)(s + 0x6c),
                                    mass, out_inertia);
    return;
  }
  g_srv_orig_bt_comp_calc_iner(shape, mass, out_inertia);
}

static int sj_srv_install_opt19_phys_setshape_fast(void)
{
  static const uint8_t exp_dup_tmpl[39] = {
    0x48, 0x8b, 0x8b, 0x88, 0x00, 0x00, 0x00, /* mov rcx, [rbx+0x88] */
    0x48, 0x8b, 0x01,                         /* mov rax, [rcx] */
    0xff, 0x50, 0x38,                         /* call [rax+0x38] */
    0x48, 0x8b, 0x4b, 0x78,                   /* mov rcx, [rbx+0x78] */
    0x4c, 0x8d, 0x44, 0x24, 0x20,             /* lea r8, [rsp+0x20] */
    0x0f, 0x28, 0xcf,                         /* movaps xmm1, xmm7 */
    0xe8, 0x00, 0x00, 0x00, 0x00,             /* call btRigidBody::setMassProps (masked) */
    0x48, 0x8b, 0x4b, 0x78,                   /* mov rcx, [rbx+0x78] */
    0xe8, 0x00, 0x00, 0x00, 0x00              /* call btRigidBody::updateInertiaTensor (computed) */
  };
  static const uint8_t mask_dup[39] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff,
    0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff,
    0xff, 0x00, 0x00, 0x00, 0x00,
    0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff
  };
  uint8_t exp_dup[39];
  int32_t rel_upd_iner;
  static const uint8_t patch_dup[39] = {
    0x48, 0x8b, 0x4b, 0x78,                   /* mov rcx, [rbx+0x78] */
    0x8b, 0x81, 0xe8, 0x00, 0x00, 0x00,       /* mov eax, [rcx+0xe8] */
    0x83, 0xe0, 0xfe,                         /* and eax, -2 */
    0x66, 0x0f, 0xef, 0xc0,                   /* pxor xmm0, xmm0 */
    0x0f, 0x2e, 0xf8,                         /* ucomiss xmm7, xmm0 */
    0x7a, 0x05,                               /* jp +5 (NaN -> clear bit 0) */
    0x75, 0x03,                               /* jne +3 */
    0x83, 0xc8, 0x01,                         /* or eax, 1 */
    0x89, 0x81, 0xe8, 0x00, 0x00, 0x00,       /* mov [rcx+0xe8], eax */
    0x90, 0x90, 0x90, 0x90, 0x90, 0x90        /* 6 NOPs */
  };
  uintptr_t orig = 0;
  int n = 0;

  memcpy(exp_dup, exp_dup_tmpl, sizeof(exp_dup));
  rel_upd_iner = (int32_t)((intptr_t)g_srv_rvas->bullet.update_inertia -
                           (intptr_t)(g_srv_rvas->bullet.phys_setshape_dup + 39));
  memcpy(exp_dup + 35, &rel_upd_iner, 4);

  if (sj_srv_patch_bytes_masked(g_srv_rvas->bullet.phys_setshape_dup, exp_dup, mask_dup,
                                sizeof(exp_dup), 0, patch_dup, sizeof(patch_dup),
                                "cPhysics::SetShape_dup"))
    n++;

  if (sj_srv_verify_vtable_slot(g_srv_rvas->bullet.comp_shape_vtbl, 1,
                                g_srv_rvas->bullet.comp_get_aabb, "btCompound::getAabb") &&
      sj_srv_verify_vtable_slot(g_srv_rvas->bullet.comp_shape_vtbl, 11,
                                g_srv_rvas->bullet.comp_get_margin, "btCompound::getMargin") &&
      sj_srv_patch_vtable_slot(g_srv_rvas->bullet.comp_shape_vtbl, 7,
                               g_srv_rvas->bullet.comp_calc_iner,
                               (uintptr_t)sj_srv_bt_compound_calc_inertia_hook,
                               &orig, "btCompound::calcLocalInertia")) {
    g_srv_orig_bt_comp_calc_iner = (srv_bt_comp_calc_iner_fn)orig;
    n++;
  }
  return n;
}

/* =========================================================================
** Opt 20: Bullet Physics Wave 5 (bt-phys-w5, MSVC x64)
**   - 20A: btDiscreteDynamicsWorld::predictUnconstrainedMotion (vtable slot 22)
**          powf skip + memo + inline zero-angVel predictIntegratedTransform
**   - 20B: cEntityManager::UpdateEntityPosition (0x117810) root fast path +
**          SpatialHash::UpdateEntityPosition (0x116880) O(1) same-cell skip
**   - 20C: btDbvtBroadphase::collide cleanup loop (0x391c88 -> 0x391d17)
**          SSE2 AABB overlap + branchless modular increment (eliminates idiv)
** ========================================================================= */

SJ_SRV_API int sj_srv_bt_predict_unconstrained_body(uint8_t *body, float dt,
                                                    SjSrvBtDampCache *dc)
{
  float avx, avy, avz, lin_damp, ang_damp;

  if (!body || !dc)
    return 0;
  /* MSVC m_additionalDamping (+0x1f8) -> delegate to stock applyDamping. */
  if (body[0x1f8] != 0u)
    return 0;
  if (!(dt >= 0.0f && dt < 1e30f))
    return 0;
  avx = *(const float *)(body + 0x170);
  avy = *(const float *)(body + 0x174);
  avz = *(const float *)(body + 0x178);
  if (avx != 0.0f || avy != 0.0f || avz != 0.0f)
    return 0;

  /* MSVC m_linearDamping (+0x1f0), m_angularDamping (+0x1f4). */
  lin_damp = *(const float *)(body + 0x1f0);
  ang_damp = *(const float *)(body + 0x1f4);
  if (!(lin_damp >= 0.0f && lin_damp <= 1.0f) ||
      !(ang_damp >= 0.0f && ang_damp <= 1.0f))
    return 0;

  if (lin_damp != 0.0f) {
    float f = sj_srv_bt_damping_factor_cached(dc, lin_damp, dt);
    *(float *)(body + 0x160) *= f;
    *(float *)(body + 0x164) *= f;
    *(float *)(body + 0x168) *= f;
  }
  return sj_srv_bt_predict_integrated_zero_angvel(body, dt, body + 0x50);
}

/* Opt 25 (Opt 74B-1): Check whether every child in MSVC ent+0x88..0x90 is a
   transformless, lightless classified child (e.g., inventoryitem_classified)
   skipped by UpdateWorldTransform (0x089573: ch+0x1d8 == NULL) and free of
   grandchildren, platform children, light/scene node (+0x1e8), and platform_walk tag. */
SJ_SRV_API int sj_srv_ent_children_all_classified(const uint8_t *ent)
{
  void *const *cbeg;
  void *const *cend;
  void *const *it;
  if (!ent) return 0;
  cbeg = *(void *const *const *)(ent + 0x88);
  cend = *(void *const *const *)(ent + 0x90);
  if (cbeg == cend) return 1;
  if (!cbeg || cend < cbeg) return 0;
  for (it = cbeg; it < cend; it++) {
    const uint8_t *ch = (const uint8_t *)(*it);
    const SjMsvcTagSet *ts;
    if (!ch || ch[0x20c] != 0u)
      return 0;
    if (*(const void *const *)(ch + 0x1d8) != NULL) /* mTransform */
      return 0;
    if (*(const void *const *)(ch + 0x88) != *(const void *const *)(ch + 0x90)) /* grandchildren */
      return 0;
    if (*(const void *const *)(ch + 0xb0) != *(const void *const *)(ch + 0xb8)) /* platform children */
      return 0;
    if (*(const void *const *)(ch + 0x1e8) != NULL) /* mLight / mSceneNode */
      return 0;
    ts = (const SjMsvcTagSet *)(ch + 0x150);
    if (ts->count > 0u) {
      if (!ts->data || sj_srv_tagset_has_tag(ts->data, ts->count, SRV_TAG_HASH_PLATFORM_WALK))
        return 0;
    }
  }
  return 1;
}

SJ_SRV_API int sj_srv_em_update_pos_can_fast(const uint8_t *ent,
                                             uint8_t em_wake_enabled,
                                             float dx, float dy, float dz)
{
  const SjMsvcTagSet *ts;
  if (!ent)
    return 0;
  /* MSVC cEntity: platform children (+0xb0/+0xb8), children (+0x88/+0x90). */
  if (*(const void *const *)(ent + 0xb0) != *(const void *const *)(ent + 0xb8))
    return 0;
  if (*(const void *const *)(ent + 0x88) != *(const void *const *)(ent + 0x90) &&
      !sj_srv_ent_children_all_classified(ent))
    return 0;
  /* MSVC map/ocean node (+0x1e8) & inactive byte (+0x1c4). */
  if (*(const void *const *)(ent + 0x1e8) != NULL && ent[0x1c4] == 0u)
    return 0;
  if (em_wake_enabled != 0u) {
    float dist_sq = dx * dx + dy * dy + dz * dz;
    if (!(dist_sq <= 1.0f))
      return 0;
  }
  ts = (const SjMsvcTagSet *)(ent + 0x150);
  if (ts->count > 0u) {
    if (!ts->data || sj_srv_tagset_has_tag(ts->data, ts->count, SRV_TAG_HASH_PLATFORM_WALK))
      return 0;
  }
  return 1;
}

SJ_SRV_API int sj_srv_bt_dbvt_aabb_overlap_sse2(const float a_min[4],
                                                const float a_max[4],
                                                const float b_min[4],
                                                const float b_max[4])
{
  __m128 amin = _mm_loadu_ps(a_min);
  __m128 amax = _mm_loadu_ps(a_max);
  __m128 bmin = _mm_loadu_ps(b_min);
  __m128 bmax = _mm_loadu_ps(b_max);
  __m128 sep = _mm_or_ps(_mm_cmpnge_ps(amax, bmin),
                         _mm_cmpnge_ps(bmax, amin));
  return (_mm_movemask_ps(sep) & 0x7) == 0 ? 1 : 0;
}

SJ_SRV_API int32_t sj_srv_bt_dbvt_next_idx(int32_t idx, int32_t cnt)
{
  if (cnt <= 0)
    return 0;
  idx++;
  return (idx >= cnt) ? 0 : idx;
}

typedef void (*srv_bt_pred_uncon_fn)(void *world, float dt);
typedef void (*srv_em_upd_pos_fn)(void *em, void *ent,
                                  const float *old_pos, const float *new_pos);
typedef void (*srv_sh_upd_pos_fn)(void *sh, void *ent, const float *xz);

static srv_bt_pred_uncon_fn g_srv_orig_bt_pred_uncon = NULL;
static srv_em_upd_pos_fn    g_srv_orig_em_upd_pos    = NULL;
static srv_sh_upd_pos_fn    g_srv_orig_sh_upd_pos    = NULL;
static SjSrvBtDampCache     g_srv_bt_pred_damp_cache;

static void sj_srv_bt_predict_uncon_hook(void *world, float dt)
{
  uint8_t *w = (uint8_t *)world;
  int32_t n, i;
  uint8_t **bodies;
  srv_bt_apply_damp_fn apply_damp;
  srv_bt_pred_integ_fn pred_tr;

  if (!w) {
    g_srv_orig_bt_pred_uncon(world, dt);
    return;
  }
  n = *(const int32_t *)(w + 0x144);
  if (n <= 0)
    return;
  bodies = *(uint8_t ***)(w + 0x150);
  if (!bodies)
    return;
  apply_damp = g_srv_orig_bt_apply_damp
      ? g_srv_orig_bt_apply_damp
      : (srv_bt_apply_damp_fn)(g_srv_base + g_srv_rvas->bullet.apply_damping);
  pred_tr = g_srv_orig_bt_pred_integ
      ? g_srv_orig_bt_pred_integ
      : (srv_bt_pred_integ_fn)(g_srv_base + g_srv_rvas->bullet.predict_integrated);

  for (i = 0; i < n; i++) {
    uint8_t *body = bodies[i];
    if (i + 2 < n)
      __builtin_prefetch(bodies[i + 2], 1, 1);
    if (!body || ((*(const uint32_t *)(body + 0xe8)) & 3u) != 0u)
      continue;
    if (!sj_srv_bt_predict_unconstrained_body(body, dt, &g_srv_bt_pred_damp_cache)) {
      apply_damp(body, dt);
      pred_tr(body, dt, body + 0x50);
    }
  }
}

static void sj_srv_sh_update_ent_pos_hook(void *sh_ptr, void *ent, const float *xz)
{
  const uint8_t *sh = (const uint8_t *)sh_ptr;
  float cell_sz;
  int32_t cx, cz;
  const uint8_t *head, *node, *lb;

  if (!sh || !ent || !xz) {
    g_srv_orig_sh_upd_pos(sh_ptr, ent, xz);
    return;
  }
  cell_sz = *(const float *)(sh + 0x38);
  cx = (int32_t)floorf(xz[0] / cell_sz);
  cz = (int32_t)floorf(xz[1] / cell_sz);

  /* MSVC std::map<cEntity*, pair<int,int>> lookup at sh+0x28 (_Tree head). */
  head = *(const uint8_t *const *)(sh + 0x28);
  if (head) {
    lb = head;
    node = *(const uint8_t *const *)(head + 0x08);
    while (node[0x29] == 0u) {
      if (*(const void *const *)(node + 0x18) < ent) {
        node = *(const uint8_t *const *)(node + 0x10);
      } else {
        lb = node;
        node = *(const uint8_t *const *)(node + 0x00);
      }
    }
    if (lb != head && *(const void *const *)(lb + 0x18) == ent) {
      uint64_t packed = *(const uint64_t *)(lb + 0x20);
      if ((int32_t)packed == cx && (int32_t)(packed >> 32) == cz)
        return; /* Same SpatialHash cell -> O(1) instant return! */
    }
  }
  g_srv_fe_cell_epoch++;
  g_srv_orig_sh_upd_pos(sh_ptr, ent, xz);
}

static void sj_srv_em_update_ent_pos_hook(void *em, void *ent,
                                          const float *old_pos,
                                          const float *new_pos)
{
  static const float k_eps = 1.1920928955078125e-07f; /* FLT_EPSILON */
  uint8_t *m = (uint8_t *)em;
  uint8_t *e = (uint8_t *)ent;
  float dx, dy, dz;

  if (!m || !e || !old_pos || !new_pos) {
    g_srv_fe_cell_epoch++;
    g_srv_orig_em_upd_pos(em, ent, old_pos, new_pos);
    return;
  }
  if (e[0x1c9] == 0u)
    return;
  dx = new_pos[0] - old_pos[0];
  dy = new_pos[1] - old_pos[1];
  dz = new_pos[2] - old_pos[2];
  if (fabsf(dx) <= k_eps && fabsf(dy) <= k_eps && fabsf(dz) <= k_eps)
    return;

  sj_srv_fe_on_pos_change(old_pos[0], old_pos[2], new_pos[0], new_pos[2],
                          g_srv_fe_last_cell_sz);
  if (g_srv_orig_sh_upd_pos &&
      sj_srv_em_update_pos_can_fast(e, m[0x268], dx, dy, dz)) {
    void *sh = *(void **)(m + 0x208);
    if (sh) {
      float xz[2];
      xz[0] = *(const float *)(e + 0x200);
      xz[1] = *(const float *)(e + 0x208);
      sj_srv_sh_update_ent_pos_hook(sh, ent, xz);
      return;
    }
  }
  g_srv_orig_em_upd_pos(em, ent, old_pos, new_pos);
}

static void sj_srv_bt_dbvt_cleanup_pairs(uint8_t *bp, uint8_t *pc_arr,
                                         void *disp, int32_t num_clean)
{
  typedef void (*rem_pair_fn)(void *pc, void *p0, void *p1, void *disp);
  int32_t cnt = *(const int32_t *)(pc_arr + 0x04);
  int32_t cid = *(const int32_t *)(bp + 0x114);
  int32_t done = 0;
  int32_t idx;

  if (cnt <= 0) {
    *(int32_t *)(bp + 0x114) = 0;
    return;
  }
  if (num_clean <= 0) {
    *(int32_t *)(bp + 0x114) = (cid + num_clean) % cnt;
    return;
  }

  idx = cid % cnt;
  if (idx < 0) idx += cnt;

  while (done < num_clean) {
    uint8_t *pairs = *(uint8_t **)(pc_arr + 0x10);
    uint8_t *pair = pairs + (size_t)idx * 0x20u;
    uint8_t *p0 = *(uint8_t **)(pair + 0x00);
    uint8_t *p1 = *(uint8_t **)(pair + 0x08);
    const uint8_t *n0 = *(const uint8_t *const *)(p0 + 0x40);
    const uint8_t *n1 = *(const uint8_t *const *)(p1 + 0x40);
    int32_t next_idx = sj_srv_bt_dbvt_next_idx(idx, cnt);
    if (done + 1 < num_clean) {
      uint8_t *npair = pairs + (size_t)next_idx * 0x20u;
      __builtin_prefetch(npair, 0, 1);
      __builtin_prefetch(*(void *const *)(npair + 0x00), 0, 1);
      __builtin_prefetch(*(void *const *)(npair + 0x08), 0, 1);
    }
    if (sj_srv_bt_dbvt_aabb_overlap_sse2(
            (const float *)(n0 + 0x00), (const float *)(n0 + 0x10),
            (const float *)(n1 + 0x00), (const float *)(n1 + 0x10))) {
      done++;
      idx = next_idx;
    } else {
      void *pc = *(void **)(bp + 0xe0);
      void *const *pc_vtbl = *(void *const *const *)pc;
      /* MSVC btOverlappingPairCache::removeOverlappingPair is vtbl slot 2 (+0x10). */
      ((rem_pair_fn)pc_vtbl[2])(pc, p0, p1, disp);
      num_clean--;
      cnt = *(const int32_t *)(pc_arr + 0x04);
      if (done >= num_clean || cnt <= 0)
        break;
      cid = *(const int32_t *)(bp + 0x114);
      idx = (cid + done) % cnt;
      if (idx < 0) idx += cnt;
    }
  }
  if (cnt <= 0) {
    *(int32_t *)(bp + 0x114) = 0;
  } else {
    cid = *(const int32_t *)(bp + 0x114);
    *(int32_t *)(bp + 0x114) = (cid + num_clean) % cnt;
  }
}

static int sj_srv_install_opt20_bt_phys_w5(void)
{
  static const uint8_t sig_pred_u[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x18, 0x56, 0x48, 0x83,
    0xec, 0x30, 0x33, 0xdb, 0x0f, 0x29, 0x74, 0x24
  };
  static const uint8_t sig_em_pos[16] = {
    0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83,
    0xec, 0x30, 0x80, 0xba, 0xc9, 0x01, 0x00, 0x00
  };
  static const uint8_t sig_sh_pos[16] = {
    0x48, 0x89, 0x54, 0x24, 0x10, 0x53, 0x55, 0x56,
    0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57
  };
  static const uint8_t sig_dbvt_cln[16] = {
    0x85, 0xf6, 0x7e, 0x6a, 0x0f, 0x1f, 0x40, 0x00,
    0x8b, 0x87, 0x14, 0x01, 0x00, 0x00, 0x03, 0xc3
  };
  uintptr_t orig = 0;
  int n = 0;

  memset(&g_srv_bt_pred_damp_cache, 0, sizeof(g_srv_bt_pred_damp_cache));

  /* 20A: btDiscreteDynamicsWorld::predictUnconstrainedMotion (vtable 0x4b9470 slot 22) */
  if (sj_srv_verify_bytes(g_srv_rvas->bullet.pred_uncon, sig_pred_u, sizeof(sig_pred_u),
                          "btDDW::predictUnconstrainedMotion") &&
      sj_srv_patch_vtable_slot(g_srv_rvas->bullet.ddw_vtable, 22, g_srv_rvas->bullet.pred_uncon,
                               (uintptr_t)sj_srv_bt_predict_uncon_hook, &orig,
                               "btDDW::predictUnconVt")) {
    g_srv_orig_bt_pred_uncon = (srv_bt_pred_uncon_fn)orig;
    n++;
  }

  /* 20B: SpatialHash::UpdateEntityPosition + cEntityManager::UpdateEntityPosition */
  orig = 0;
  if (sj_srv_install_detour(g_srv_rvas->spatial.sh_upd_ent_pos, sig_sh_pos, sizeof(sig_sh_pos), 10,
                            (uintptr_t)sj_srv_sh_update_ent_pos_hook, &orig,
                            "SpatialHash::UpdateEntityPosition")) {
    g_srv_orig_sh_upd_pos = (srv_sh_upd_pos_fn)orig;
    orig = 0;
    if (sj_srv_install_detour(g_srv_rvas->spatial.em_upd_ent_pos, sig_em_pos, sizeof(sig_em_pos), 10,
                              (uintptr_t)sj_srv_em_update_ent_pos_hook, &orig,
                              "cEntityManager::UpdateEntityPosition")) {
      g_srv_orig_em_upd_pos = (srv_em_upd_pos_fn)orig;
      n++;
    }
  }

  /* 20C: btDbvtBroadphase::collide SSE2 cleanup mid-jmp trampoline (0x391c88 -> 0x391d17) */
  if (sj_srv_verify_bytes(g_srv_rvas->bullet.dbvt_clean_site, sig_dbvt_cln,
                          sizeof(sig_dbvt_cln), "btDbvt::cleanup_site")) {
    uint8_t *stub = sj_srv_alloc_island_bytes(64);
    if (stub) {
      uint8_t *site = (uint8_t *)(g_srv_base + g_srv_rvas->bullet.dbvt_clean_site);
      intptr_t rel = (intptr_t)(stub - (site + 5));
      if (rel >= INT32_MIN && rel <= INT32_MAX) {
        uintptr_t fn_addr = (uintptr_t)sj_srv_bt_dbvt_cleanup_pairs;
        uintptr_t end_addr = g_srv_base + g_srv_rvas->bullet.dbvt_clean_end;
        int32_t rel32 = (int32_t)rel;
        uint8_t jmp8[8];
        memset(stub, 0x90, 64);
        /* Win64 ABI trampoline: save rbx, align rsp & reserve 32B shadow space,
           call sj_srv_bt_dbvt_cleanup_pairs(rdi, rbp, r13, esi), restore & jmp end. */
        stub[0] = 0x53;                                     /* push rbx */
        stub[1] = 0x48; stub[2] = 0x89; stub[3] = 0xe3;     /* mov rbx, rsp */
        stub[4] = 0x48; stub[5] = 0x83; stub[6] = 0xe4; stub[7] = 0xf0; /* and rsp, -16 */
        stub[8] = 0x48; stub[9] = 0x83; stub[10] = 0xec; stub[11] = 0x20; /* sub rsp, 0x20 */
        stub[12] = 0x48; stub[13] = 0x89; stub[14] = 0xf9;  /* mov rcx, rdi */
        stub[15] = 0x48; stub[16] = 0x89; stub[17] = 0xea;  /* mov rdx, rbp */
        stub[18] = 0x4d; stub[19] = 0x89; stub[20] = 0xe8;  /* mov r8, r13 */
        stub[21] = 0x41; stub[22] = 0x89; stub[23] = 0xf1;  /* mov r9d, esi */
        stub[24] = 0x48; stub[25] = 0xb8;                   /* movabs rax, fn_addr */
        memcpy(stub + 26, &fn_addr, sizeof(fn_addr));
        stub[34] = 0xff; stub[35] = 0xd0;                   /* call rax */
        stub[36] = 0x48; stub[37] = 0x89; stub[38] = 0xdc;  /* mov rsp, rbx */
        stub[39] = 0x5b;                                    /* pop rbx */
        stub[40] = 0xff; stub[41] = 0x25;                   /* jmp [rip+0] -> end_addr */
        stub[42] = 0x00; stub[43] = 0x00; stub[44] = 0x00; stub[45] = 0x00;
        memcpy(stub + 46, &end_addr, sizeof(end_addr));
        FlushInstructionCache(GetCurrentProcess(), stub, 64);

        jmp8[0] = 0xe9;
        memcpy(jmp8 + 1, &rel32, 4);
        jmp8[5] = 0x90; jmp8[6] = 0x90; jmp8[7] = 0x90;
        if (sj_srv_patch_bytes(g_srv_rvas->bullet.dbvt_clean_site, sig_dbvt_cln,
                               sizeof(sig_dbvt_cln), 0, jmp8, sizeof(jmp8),
                               "btDbvt::cleanup_midjmp"))
          n++;
      }
    }
  }
  return n;
}

/* =========================================================================
** Opt 21: Physics In-Place Collision Mask/Group Update (phys-mask-inplace,
**         R30B Opt 73A) — eliminates RemoveFromWorld + AddToWorld O(N) pair
**         teardown & btDbvt remove/reinsert churn on mask/group toggles.
** ========================================================================= */

SJ_SRV_API int sj_srv_phys_mask_pair_matches(int16_t g0, int16_t m0,
                                             int16_t g1, int16_t m1)
{
  return ((((uint16_t)g0 & (uint16_t)m1) != 0u) &&
          (((uint16_t)g1 & (uint16_t)m0) != 0u)) ? 1 : 0;
}

SJ_SRV_API int sj_srv_phys_mask_inplace_plan(int16_t old_grp, int16_t old_msk,
                                             int16_t new_grp, int16_t new_msk,
                                             int *out_bits_cleared,
                                             int *out_bits_added)
{
  uint16_t og = (uint16_t)old_grp, om = (uint16_t)old_msk;
  uint16_t ng = (uint16_t)new_grp, nm = (uint16_t)new_msk;
  int cleared = (((og & (uint16_t)~ng) != 0u) || ((om & (uint16_t)~nm) != 0u)) ? 1 : 0;
  int added   = (((ng & (uint16_t)~og) != 0u) || ((nm & (uint16_t)~om) != 0u)) ? 1 : 0;
  if (out_bits_cleared) *out_bits_cleared = cleared;
  if (out_bits_added)   *out_bits_added = added;
  return (cleared || added) ? 1 : 0;
}

/* Stack-based SSE2 btDbvt::collideTV matching 0x3905d0..0x390839 (btDbvtNode:
   +0x00=min[4], +0x10=max[4], +0x28=childs[0]/data, +0x30=childs[1]). */
SJ_SRV_API int sj_srv_bt_dbvt_collide_tv_sse2(const uint8_t *root,
                                              const uint8_t *self_proxy,
                                              const uint8_t *self_leaf,
                                              const float q_min[4],
                                              const float q_max[4],
                                              int32_t prev_gid,
                                              int check_filter,
                                              void **out_other_proxies,
                                              int max_out)
{
  const uint8_t *stack[256];
  int sp = 0;
  int cnt = 0;
  uint16_t s_grp, s_msk;
  int32_t self_uid;
  __m128 qmin, qmax;

  if (!root || !self_proxy || !q_min || !q_max)
    return 0;

  s_grp = *(const uint16_t *)(self_proxy + 0x08);
  s_msk = *(const uint16_t *)(self_proxy + 0x0a);
  self_uid = *(const int32_t *)(self_proxy + 0x18);
  qmin = _mm_loadu_ps(q_min);
  qmax = _mm_loadu_ps(q_max);

  stack[sp++] = root;
  while (sp > 0) {
    const uint8_t *nd = stack[--sp];
    __m128 nmin = _mm_loadu_ps((const float *)(nd + 0x00));
    __m128 nmax = _mm_loadu_ps((const float *)(nd + 0x10));
    __m128 sep = _mm_or_ps(_mm_cmpnge_ps(qmax, nmin),
                           _mm_cmpnge_ps(nmax, qmin));
    if ((_mm_movemask_ps(sep) & 0x7) != 0)
      continue;

    if (*(const void *const *)(nd + 0x30) != NULL) {
      if (sp + 2 > 256)
        return -1;
      stack[sp++] = *(const uint8_t *const *)(nd + 0x28);
      stack[sp++] = *(const uint8_t *const *)(nd + 0x30);
    } else if (nd != self_leaf) {
      uint8_t *other = *(uint8_t *const *)(nd + 0x28);
      if (!other || other == self_proxy)
        continue;
      {
        int32_t other_uid = *(const int32_t *)(other + 0x18);
        if (other_uid > prev_gid && self_uid <= other_uid)
          continue;
      }
      if (check_filter) {
        uint16_t o_grp = *(const uint16_t *)(other + 0x08);
        uint16_t o_msk = *(const uint16_t *)(other + 0x0a);
        if ((s_grp & o_msk) == 0u || (o_grp & s_msk) == 0u)
          continue;
      }
      if (cnt >= max_out)
        return -1;
      out_other_proxies[cnt++] = other;
    }
  }
  return cnt;
}

typedef void *(*sj_srv_add_pair_fn)(void *pc, void *p0, void *p1);

static void sj_srv_bt_dbvt_collide_fallback(const uint8_t *root,
                                            uint8_t *self_proxy,
                                            const uint8_t *self_leaf,
                                            int16_t old_grp, int16_t old_msk,
                                            void *pc, sj_srv_add_pair_fn add_fn)
{
  const uint8_t *stack_buf[512];
  const uint8_t **stack = stack_buf;
  int sp = 0, cap = 512, heap = 0;
  __m128 qmin = _mm_loadu_ps((const float *)(self_leaf + 0x00));
  __m128 qmax = _mm_loadu_ps((const float *)(self_leaf + 0x10));

  stack[sp++] = root;
  while (sp > 0) {
    const uint8_t *nd = stack[--sp];
    __m128 nmin = _mm_loadu_ps((const float *)(nd + 0x00));
    __m128 nmax = _mm_loadu_ps((const float *)(nd + 0x10));
    __m128 sep = _mm_or_ps(_mm_cmpnge_ps(qmax, nmin),
                           _mm_cmpnge_ps(nmax, qmin));
    if ((_mm_movemask_ps(sep) & 0x7) != 0)
      continue;
    if (*(const void *const *)(nd + 0x30) != NULL) {
      if (sp + 2 > cap) {
        int ncap = cap * 2;
        const uint8_t **ns = heap
            ? (const uint8_t **)realloc(stack, (size_t)ncap * sizeof(void *))
            : (const uint8_t **)malloc((size_t)ncap * sizeof(void *));
        if (!ns)
          break;
        if (!heap)
          memcpy(ns, stack_buf, (size_t)sp * sizeof(void *));
        stack = ns;
        cap = ncap;
        heap = 1;
      }
      stack[sp++] = *(const uint8_t *const *)(nd + 0x28);
      stack[sp++] = *(const uint8_t *const *)(nd + 0x30);
    } else if (nd != self_leaf) {
      uint8_t *other = *(uint8_t *const *)(nd + 0x28);
      if (other && other != self_proxy) {
        int16_t o_grp = *(const int16_t *)(other + 0x08);
        int16_t o_msk = *(const int16_t *)(other + 0x0a);
        if (!sj_srv_phys_mask_pair_matches(old_grp, old_msk, o_grp, o_msk))
          (void)add_fn(pc, self_proxy, other);
      }
    }
  }
  if (heap)
    free(stack);
}

static int sj_srv_phys_update_proxy_inplace(uint8_t *comp, uint8_t *body,
                                            uint8_t *proxy, int stays_in_world)
{
  uint8_t *pw, *dw, *bp, *pc;
  void *disp;
  const uint8_t *leaf;
  int16_t old_grp, old_msk, new_grp, new_msk;
  int bits_cleared = 0, bits_added = 0;

  if (!stays_in_world || !g_srv_orig_bt_add || !g_srv_orig_bt_rm)
    return 0;
  if (*(void *const *)(comp + 0x90) != NULL)
    return 0; /* mConstraint present -> stock path */
  if ((*(const int32_t *)(body + 0xe8) & 1) != 0)
    return 0; /* CF_STATIC_OBJECT (+0xe8 on MSVC!) -> stock path */

  pw = *(uint8_t **)(comp + 0x40);
  if (!pw) return 0;
  dw = *(uint8_t **)(pw + 0x30);
  if (!dw) return 0;
  bp = *(uint8_t **)(dw + 0x60);
  if (!bp || *(void **)bp != (void *)(g_srv_base + g_srv_rvas->bullet.dbvt_bp_vtbl))
    return 0;
  pc = *(uint8_t **)(bp + 0xe0);
  if (!pc || *(void **)pc != (void *)(g_srv_base + g_srv_rvas->bullet.cache_vtable))
    return 0;
  if (*(void *const *)(pc + 0x28) != NULL)
    return 0; /* custom m_overlapFilterCallback -> stock path */
  disp = *(void **)(dw + 0x28);
  if (!disp) return 0;
  leaf = *(const uint8_t *const *)(proxy + 0x40);
  if (!leaf) return 0;

  old_grp = *(const int16_t *)(proxy + 0x08);
  old_msk = *(const int16_t *)(proxy + 0x0a);
  new_grp = *(const int16_t *)(comp + 0xb0);
  new_msk = (int16_t)((uint16_t)(*(const int16_t *)(comp + 0xac)) &
                      (uint16_t)(*(const int16_t *)(comp + 0xae)));

  *(int16_t *)(proxy + 0x08) = new_grp;
  *(int16_t *)(proxy + 0x0a) = new_msk;

  if (!sj_srv_phys_mask_inplace_plan(old_grp, old_msk, new_grp, new_msk,
                                     &bits_cleared, &bits_added))
    return 1;

  if (bits_cleared) {
    SjSrvBtHashedCache *cache = (SjSrvBtHashedCache *)pc;
    if (cache->m_size > 0) {
      SjSrvBtAdj *adj = sj_srv_bt_get_sidecar(pc, 1);
      if (!adj) {
        *(int16_t *)(proxy + 0x08) = old_grp;
        *(int16_t *)(proxy + 0x0a) = old_msk;
        return 0;
      }
      if (!adj->valid || adj->tracked_size != cache->m_size) {
        if (!sj_srv_bt_rebuild_sidecar(adj, cache)) {
          *(int16_t *)(proxy + 0x08) = old_grp;
          *(int16_t *)(proxy + 0x0a) = old_msk;
          return 0;
        }
      }
      {
        int32_t uid = sj_srv_bt_proxy_uid(proxy);
        int32_t node = sj_srv_adj_head(adj, uid);
        void *rem_stack[256];
        void **rem_list = rem_stack;
        size_t rem_cnt = 0u, rem_cap = 256u, ri;
        int rem_heap = 0;

        while (node != -1) {
          int32_t next = adj->links[node].next;
          int32_t idx = node >> 1;
          if (idx < 0 || idx >= cache->m_size) {
            adj->valid = 0;
            if (rem_heap) free(rem_list);
            *(int16_t *)(proxy + 0x08) = old_grp;
            *(int16_t *)(proxy + 0x0a) = old_msk;
            return 0;
          }
          {
            void *p0 = cache->m_data[idx].p0;
            void *p1 = cache->m_data[idx].p1;
            uint8_t *other = (uint8_t *)((p0 == proxy) ? p1 : p0);
            if (other) {
              int16_t o_grp = *(const int16_t *)(other + 0x08);
              int16_t o_msk = *(const int16_t *)(other + 0x0a);
              if (!sj_srv_phys_mask_pair_matches(new_grp, new_msk, o_grp, o_msk)) {
                if (rem_cnt == rem_cap) {
                  size_t ncap = rem_cap * 2u;
                  void **nl = rem_heap
                      ? (void **)realloc(rem_list, ncap * sizeof(void *))
                      : (void **)malloc(ncap * sizeof(void *));
                  if (!nl) {
                    if (rem_heap) free(rem_list);
                    *(int16_t *)(proxy + 0x08) = old_grp;
                    *(int16_t *)(proxy + 0x0a) = old_msk;
                    return 0;
                  }
                  if (!rem_heap)
                    memcpy(nl, rem_stack, rem_cnt * sizeof(void *));
                  rem_list = nl;
                  rem_cap = ncap;
                  rem_heap = 1;
                }
                rem_list[rem_cnt++] = other;
              }
            }
          }
          node = next;
        }
        if (rem_cnt > 0u) {
          int32_t *g_overlap = (int32_t *)(g_srv_base + g_srv_rvas->bullet.g_overlapping);
          for (ri = 0u; ri < rem_cnt; ri++) {
            int32_t prev_sz = cache->m_size;
            (void)sj_srv_bt_rm_hook(pc, proxy, rem_list[ri], disp);
            if (cache->m_size < prev_sz)
              *g_overlap -= 1;
          }
        }
        if (rem_heap)
          free(rem_list);
      }
    }
  }

  if (bits_added) {
    int32_t stage = *(const int32_t *)(proxy + 0x58);
    int defer = (bp[0x11d] != 0u) ? 1 : 0;
    if (!defer || stage >= 2) {
      const uint8_t *roots[2];
      void *cand[512];
      int t_start = defer ? 1 : 0;
      int t;
      /* MSVC vtable slot 1 (+0x08) = btHashedOverlappingPairCache::addOverlappingPair */
      sj_srv_add_pair_fn add_fn =
          (sj_srv_add_pair_fn)(*(void *const *const *)pc)[0x08 / sizeof(void *)];
      roots[0] = *(const uint8_t *const *)(bp + 0x08);
      roots[1] = *(const uint8_t *const *)(bp + 0x68);
      for (t = t_start; t < 2; t++) {
        int r, k;
        if (!roots[t]) continue;
        r = sj_srv_bt_dbvt_collide_tv_sse2(
            roots[t], proxy, leaf,
            (const float *)(leaf + 0x00), (const float *)(leaf + 0x10),
            INT32_MAX, 1, cand, 512);
        if (r >= 0) {
          for (k = 0; k < r; k++) {
            uint8_t *other = (uint8_t *)cand[k];
            int16_t o_grp = *(const int16_t *)(other + 0x08);
            int16_t o_msk = *(const int16_t *)(other + 0x0a);
            if (!sj_srv_phys_mask_pair_matches(old_grp, old_msk, o_grp, o_msk))
              (void)add_fn(pc, proxy, other);
          }
        } else {
          sj_srv_bt_dbvt_collide_fallback(roots[t], proxy, leaf,
                                          old_grp, old_msk, pc, add_fn);
        }
      }
    }
  }
  return 1;
}

static inline void sj_srv_phys_apply_filter_change(uint8_t *comp)
{
  typedef void (*phys_world_fn)(void *comp);
  uint8_t *body = *(uint8_t **)(comp + 0x78);
  uint8_t *proxy;
  uint8_t *ent;
  int stays;

  if (!body) return;
  proxy = *(uint8_t **)(body + 0xc8);
  if (!proxy) return;
  ent = *(uint8_t **)(comp + 0x18);
  /* Exact MSVC stays_in_world check verified @ 0x099f09..0x099f35:
     (comp+0xa6 != 0 || ent[0x1c4] == 0 || comp[0xa5] != 0) && ent->parent (+0xa0) == NULL */
  stays = (ent &&
           (*(const uint16_t *)(comp + 0xa6) != 0u ||
            ent[0x1c4] == 0u ||
            comp[0xa5] != 0u) &&
           *(void *const *)(ent + 0xa0) == NULL) ? 1 : 0;

  if (sj_srv_phys_update_proxy_inplace(comp, body, proxy, stays))
    return;

  ((phys_world_fn)(g_srv_base + g_srv_rvas->bullet.phys_rem_from_world))(comp);
  if (stays)
    ((phys_world_fn)(g_srv_base + g_srv_rvas->bullet.phys_add_to_world))(comp);
}

static void sj_srv_phys_cpp_set_cmask_hook(void *comp_ptr, uint16_t mask)
{
  uint8_t *comp = (uint8_t *)comp_ptr;
  if (*(const uint16_t *)(comp + 0xac) == mask)
    return;
  *(uint16_t *)(comp + 0xb4) |= 4u;
  *(uint16_t *)(comp + 0xac) = mask;
  sj_srv_phys_apply_filter_change(comp);
}

static void sj_srv_phys_cpp_set_collides_hook(void *comp_ptr, uint16_t mask)
{
  uint8_t *comp = (uint8_t *)comp_ptr;
  if (*(const uint16_t *)(comp + 0xae) == mask)
    return;
  *(uint16_t *)(comp + 0xae) = mask;
  sj_srv_phys_apply_filter_change(comp);
}

static void sj_srv_phys_cpp_set_cgroup_hook(void *comp_ptr, uint16_t grp)
{
  uint8_t *comp = (uint8_t *)comp_ptr;
  if (*(const uint16_t *)(comp + 0xb0) == grp)
    return;
  *(uint16_t *)(comp + 0xb4) |= 8u;
  *(uint16_t *)(comp + 0xb0) = grp;
  sj_srv_phys_apply_filter_change(comp);
}

static int sj_srv_install_opt21_phys_mask_inplace(void)
{
  static const uint8_t sig_cm_srv[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9, 0x66,0x39,0x91,0xac,0x00,0x00,0x00
  };
  static const uint8_t sig_cm_cli[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x20, 0x0f,0xb7,0xfa, 0x48,0x8b,0xd9
  };
  static const uint8_t sig_co[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9, 0x66,0x39,0x91,0xae,0x00,0x00,0x00
  };
  static const uint8_t sig_cg_srv[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9, 0x66,0x39,0x91,0xb0,0x00,0x00,0x00
  };
  static const uint8_t sig_cg_cli[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x20, 0x0f,0xb7,0xfa, 0x48,0x8b,0xd9
  };
  static const uint8_t sig_add[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0x51,0x78, 0x48,0x8b,0xd9, 0x48,0x85,0xd2
  };
  static const uint8_t sig_rem[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0x41,0x78, 0x48,0x8b,0xd9, 0x48,0x85,0xc0
  };
  const uint8_t *sig_cm = g_srv_rvas->is_client ? sig_cm_cli : sig_cm_srv;
  const uint8_t *sig_cg = g_srv_rvas->is_client ? sig_cg_cli : sig_cg_srv;
  size_t len_cm = g_srv_rvas->is_client ? 10u : 9u;
  size_t len_cg = g_srv_rvas->is_client ? 10u : 9u;
  uintptr_t o1 = 0, o2 = 0, o3 = 0;
  int n = 0;

  if (!sj_srv_verify_bytes(g_srv_rvas->bullet.phys_add_to_world, sig_add, sizeof(sig_add), "cPhys::AddToWorld") ||
      !sj_srv_verify_bytes(g_srv_rvas->bullet.phys_rem_from_world, sig_rem, sizeof(sig_rem), "cPhys::RemoveFromWorld"))
    return 0;

  if (sj_srv_install_detour(g_srv_rvas->bullet.phys_set_cmask_cpp, sig_cm, 16, len_cm,
                            (uintptr_t)sj_srv_phys_cpp_set_cmask_hook, &o1,
                            "cPhys::SetCollisionMask"))
    n++;
  if (sj_srv_install_detour(g_srv_rvas->bullet.phys_set_collides_cpp, sig_co, sizeof(sig_co), 9,
                            (uintptr_t)sj_srv_phys_cpp_set_collides_hook, &o2,
                            "cPhys::SetCollidesMask"))
    n++;
  if (sj_srv_install_detour(g_srv_rvas->bullet.phys_set_cgroup_cpp, sig_cg, 16, len_cg,
                            (uintptr_t)sj_srv_phys_cpp_set_cgroup_hook, &o3,
                            "cPhys::SetCollisionGroup"))
    n++;
  return n;
}

/* =========================================================================
** Opt 22: Bullet SynchronizeMotionStates Fast (bt-sync-motion-fast,
**         R29B Opt 72A-4) — stationary-body skip + inline translation-only
**         4x4 affine local/world/inverse matrix update for root rigid bodies.
** ========================================================================= */

SJ_SRV_API int sj_srv_bt_sync_motion_can_skip_pos(float px, float py, float pz,
                                                  const float tr_lpos[3],
                                                  const float tr_wpos[3],
                                                  uint16_t dirty_flags,
                                                  const void *parent,
                                                  const void *plat_beg,
                                                  const void *plat_end)
{
  uint32_t ux, uy, uz, lx, ly, lz, wx, wy, wz;
  if (!tr_lpos || !tr_wpos || dirty_flags != 0u || parent != NULL || plat_beg != plat_end)
    return 0;
  memcpy(&ux, &px, 4); memcpy(&uy, &py, 4); memcpy(&uz, &pz, 4);
  memcpy(&lx, &tr_lpos[0], 4); memcpy(&ly, &tr_lpos[1], 4); memcpy(&lz, &tr_lpos[2], 4);
  memcpy(&wx, &tr_wpos[0], 4); memcpy(&wy, &tr_wpos[1], 4); memcpy(&wz, &tr_wpos[2], 4);
  return (ux == lx && uy == ly && uz == lz &&
          ux == wx && uy == wy && uz == wz) ? 1 : 0;
}

SJ_SRV_API int sj_srv_bt_transform_translate_only(uint8_t *tr, const float pos[3],
                                                  float out_old_wpos[3])
{
  float px, py, pz;
  float *lmat, *imat, *wmat, *iwmat;
  uint16_t flags;
  float ix, iy, iz;

  if (!tr || !pos || !out_old_wpos)
    return 0;
  px = pos[0]; py = pos[1]; pz = pos[2];
  if (!isfinite(px) || !isfinite(py) || !isfinite(pz))
    return 0;

  lmat  = (float *)(tr + 0x90);
  imat  = (float *)(tr + 0xd0);
  wmat  = (float *)(tr + 0x110);
  iwmat = (float *)(tr + 0x150);

  if (lmat[12] != 0.0f || lmat[13] != 0.0f || lmat[14] != 0.0f || lmat[15] != 1.0f ||
      imat[12] != 0.0f || imat[13] != 0.0f || imat[14] != 0.0f || imat[15] != 1.0f)
    return 0;

  /* Exact match to cTransformComponent::SetPosition_inner (0x0896b0..0x089722). */
  flags = *(const uint16_t *)(tr + 0x1ba);
  if (px != *(const float *)(tr + 0x38)) flags |= 0x02u;
  if (py != *(const float *)(tr + 0x3c)) flags |= 0x04u;
  if (pz != *(const float *)(tr + 0x40)) flags |= 0x08u;
  if ((flags & 0x0eu) != 0u) flags |= 0x01u;
  *(uint16_t *)(tr + 0x1ba) = flags;

  out_old_wpos[0] = *(const float *)(tr + 0x50);
  out_old_wpos[1] = *(const float *)(tr + 0x54);
  out_old_wpos[2] = *(const float *)(tr + 0x58);

  *(float *)(tr + 0x38) = px;
  *(float *)(tr + 0x3c) = py;
  *(float *)(tr + 0x40) = pz;
  *(float *)(tr + 0x50) = px;
  *(float *)(tr + 0x54) = py;
  *(float *)(tr + 0x58) = pz;

  /* Row-major M_local (+0x90): translation stored at [3, 7, 11] (verified @ 0x088eda). */
  lmat[3]  = px;
  lmat[7]  = py;
  lmat[11] = pz;
  memcpy(wmat, lmat, 64u);

  /* M_inv_local (+0xd0): -A^-1 * pos stored at [3, 7, 11], copied to M_inv_world (+0x150). */
  ix = -(imat[0] * px + imat[1] * py + imat[2]  * pz);
  iy = -(imat[4] * px + imat[5] * py + imat[6]  * pz);
  iz = -(imat[8] * px + imat[9] * py + imat[10] * pz);
  imat[3]  = ix;
  imat[7]  = iy;
  imat[11] = iz;
  memcpy(iwmat, imat, 64u);
  return 1;
}

static inline void sj_srv_bt_sync_setpos_fast(uint8_t *tr, uint8_t *ent,
                                              const float pos[3],
                                              void (*set_pos)(void *, const float[3]))
{
  typedef void (*tr_listener_fn)(void *listener, const float *mat);
  typedef void (*em_upd_pos_fn)(void *em, void *ent, const float *old_pos, const float *new_pos);

  if (ent &&
      *(void *const *)(ent + 0xa0) == NULL && /* no parent */
      (*(void *const *)(ent + 0x88) == *(void *const *)(ent + 0x90) ||
       sj_srv_ent_children_all_classified(ent)) && /* Opt 25: classified-child passthrough */
      *(void *const *)(ent + 0xb0) == *(void *const *)(ent + 0xb8) && /* no platform children */
      *(void *const *)(ent + 0xd8) == *(void *const *)(ent + 0xe0) && /* no followers */
      *(void *const *)(ent + 0x1f0) == (void *)(tr + 0x20)) { /* standard pos provider */
    uint8_t *sim = *(uint8_t **)(ent + 0xf0);
    uint8_t *em = sim ? *(uint8_t **)(sim + 0x78) : NULL;
    float old_wpos[3];
    if (em && sj_srv_bt_transform_translate_only(tr, pos, old_wpos)) {
      void *listener = *(void **)(ent + 0x118);
      /* Exact match to 0x0ffcd0 (UpdateCachedPos) + 0x10c400 (MarkSleepDirty). */
      *(float *)(ent + 0x200) = pos[0];
      *(float *)(ent + 0x204) = pos[1];
      *(float *)(ent + 0x208) = pos[2];
      sj_srv_fe_on_pos_change(old_wpos[0], old_wpos[2], pos[0], pos[2],
                              g_srv_fe_last_cell_sz);
      em[0x269] = 1u;
      if (listener)
        ((tr_listener_fn)(g_srv_base + g_srv_rvas->bullet.tr_set_listener))(listener, (const float *)(tr + 0x90));
      ((em_upd_pos_fn)(g_srv_base + g_srv_rvas->spatial.em_upd_ent_pos))(em, ent, old_wpos, (const float *)(tr + 0x50));
      return;
    }
  }
  set_pos(tr, pos);
}

static void sj_srv_bt_sync_motion_states_hook(void *world)
{
  typedef void (*sync_single_fn)(void *world, void *body);
  typedef void (*tr_setpos_fn)(void *tr, const float pos[3]);
  uint8_t *w = (uint8_t *)world;
  void *motion_vtbl = (void *)(g_srv_base + g_srv_rvas->bullet.phys_motion_vtbl);
  uint8_t threaded = *(const uint8_t *)(g_srv_base + g_srv_rvas->bullet.phys_threaded_flag);
  sync_single_fn sync_single = (sync_single_fn)(g_srv_base + g_srv_rvas->bullet.sync_single_motion);
  tr_setpos_fn set_pos = (tr_setpos_fn)(g_srv_base + g_srv_rvas->bullet.tr_setpos_inner);
  float local_time = *(const float *)(w + 0x170);
  int lat_comp = (w[0x1a4] != 0u);
  float fts = *(const float *)(w + 0x174);
  int use_base_dt = (lat_comp && fts != 0.0f);
  float base_dt = use_base_dt ? (local_time - fts) : local_time;

  if (w[0x17a] != 0u) {
    int n = *(const int32_t *)(w + 0x0c);
    int i;
    for (i = 0; i < n; i++) {
      uint8_t **arr = *(uint8_t ***)(w + 0x18);
      uint8_t *body = arr[i];
      uint8_t *ms;
      if (i + 2 < n)
        __builtin_prefetch(arr[i + 2], 0, 1);
      if ((body[0x108] & 0x02u) == 0u) continue;
      ms = *(uint8_t **)(body + 0x218);
      if (!ms || (body[0xe8] & 0x03u) != 0u) continue;
      if (!threaded && *(void **)ms == motion_vtbl) {
        uint8_t *tr = *(uint8_t **)(ms + 0x08);
        if (tr) {
          float dt = use_base_dt ? base_dt : (local_time * *(const float *)(body + 0x118));
          float pos[3];
          uint8_t *ent = *(uint8_t **)(tr + 0x18);
          /* Win64 MSVC btRigidBody: interpOrigin=+0x80, interpLinVel=+0x90 (verified @ 0x37618b). */
          pos[0] = *(const float *)(body + 0x80) + dt * *(const float *)(body + 0x90);
          pos[1] = *(const float *)(body + 0x84) + dt * *(const float *)(body + 0x94);
          pos[2] = *(const float *)(body + 0x88) + dt * *(const float *)(body + 0x98);
          if (ent && sj_srv_bt_sync_motion_can_skip_pos(
                  pos[0], pos[1], pos[2],
                  (const float *)(tr + 0x38), (const float *)(tr + 0x50),
                  *(const uint16_t *)(tr + 0x1ba),
                  *(void *const *)(ent + 0xa0),
                  *(void *const *)(ent + 0xb0),
                  *(void *const *)(ent + 0xb8)))
            continue;
          sj_srv_bt_sync_setpos_fast(tr, ent, pos, set_pos);
        }
      } else {
        sync_single(world, body);
      }
      n = *(const int32_t *)(w + 0x0c);
    }
  } else {
    int n = *(const int32_t *)(w + 0x144);
    int i;
    for (i = 0; i < n; i++) {
      uint8_t **arr = *(uint8_t ***)(w + 0x150);
      uint8_t *body = arr[i];
      int32_t act = *(const int32_t *)(body + 0xf4);
      uint8_t *ms;
      if (i + 2 < n)
        __builtin_prefetch(arr[i + 2], 0, 1);
      if (act == 2 || act == 5) continue;
      ms = *(uint8_t **)(body + 0x218);
      if (!ms || (body[0xe8] & 0x03u) != 0u) continue;
      if (!threaded && *(void **)ms == motion_vtbl) {
        uint8_t *tr = *(uint8_t **)(ms + 0x08);
        if (tr) {
          float dt = use_base_dt ? base_dt : (local_time * *(const float *)(body + 0x118));
          float pos[3];
          uint8_t *ent = *(uint8_t **)(tr + 0x18);
          pos[0] = *(const float *)(body + 0x80) + dt * *(const float *)(body + 0x90);
          pos[1] = *(const float *)(body + 0x84) + dt * *(const float *)(body + 0x94);
          pos[2] = *(const float *)(body + 0x88) + dt * *(const float *)(body + 0x98);
          if (ent && sj_srv_bt_sync_motion_can_skip_pos(
                  pos[0], pos[1], pos[2],
                  (const float *)(tr + 0x38), (const float *)(tr + 0x50),
                  *(const uint16_t *)(tr + 0x1ba),
                  *(void *const *)(ent + 0xa0),
                  *(void *const *)(ent + 0xb0),
                  *(void *const *)(ent + 0xb8)))
            continue;
          sj_srv_bt_sync_setpos_fast(tr, ent, pos, set_pos);
        }
      } else {
        sync_single(world, body);
      }
      n = *(const int32_t *)(w + 0x144);
    }
  }
}

static int sj_srv_install_opt22_bt_sync_motion(void)
{
  static const uint8_t sig_sms[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x74,0x24,0x10,
    0x57, 0x48,0x83,0xec,0x20, 0x33
  };
  static const uint8_t sig_ssm[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x70, 0x48,0x83,0xba,0x18,0x02,0x00,0x00,0x00, 0x48,0x8b
  };
  static const uint8_t sig_pos[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x30,
    0xf3,0x0f,0x10,0x41,0x38, 0x33
  };
  static const uint8_t sig_lst[12] = {
    0x8b,0x02, 0x89,0x41,0x0c, 0x8b,0x42,0x04, 0x89,0x41,0x10, 0x8b
  };
  uintptr_t orig = 0;

  if (!sj_srv_verify_vtable_slot(g_srv_rvas->bullet.ddw_vtable, 7, g_srv_rvas->bullet.sync_motion_states, "btDDW::syncMotionStates_vt") ||
      !sj_srv_verify_bytes(g_srv_rvas->bullet.sync_single_motion, sig_ssm, sizeof(sig_ssm), "btDDW::syncSingleMotion") ||
      !sj_srv_verify_bytes(g_srv_rvas->bullet.tr_setpos_inner, sig_pos, sizeof(sig_pos), "cTransform::SetPos_inner") ||
      !sj_srv_verify_bytes(g_srv_rvas->bullet.tr_set_listener, sig_lst, sizeof(sig_lst), "cTransform::SetListener"))
    return 0;

  return sj_srv_install_detour(g_srv_rvas->bullet.sync_motion_states, sig_sms, sizeof(sig_sms), 15,
                               (uintptr_t)sj_srv_bt_sync_motion_states_hook, &orig,
                               "btDDW::synchronizeMotionStates");
}

/* =========================================================================
** Opt 23: ReplicaManager3::SetVisibilityMask Fast (rm3-vismask-fast,
**         R29B Opt 72B-2) — ctzll bit iteration + empty OrderedList elision.
** ========================================================================= */

SJ_SRV_API int sj_srv_rm3_vismask_plan(uint64_t new_mask, uint64_t changed_bits,
                                       const uint32_t slot_sizes[64],
                                       int *out_removes, int *out_inserts,
                                       int *out_skipped_empty)
{
  uint64_t rem = changed_bits;
  int removes = 0, inserts = 0, skipped = 0;
  while (rem != 0ULL) {
    int b = __builtin_ctzll(rem);
    uint64_t bit = 1ULL << b;
    rem &= rem - 1ULL;
    if ((new_mask & bit) != 0ULL) {
      if (slot_sizes && slot_sizes[b] == 0u)
        skipped++;
      else
        removes++;
    } else {
      inserts++;
    }
  }
  if (out_removes)       *out_removes = removes;
  if (out_inserts)       *out_inserts = inserts;
  if (out_skipped_empty) *out_skipped_empty = skipped;
  return removes + inserts;
}

typedef void (*srv_rm3_set_vismask_fn)(void *rm_ptr, void *replica,
                                       uint64_t new_mask, uint64_t changed_bits);
typedef void (*srv_rm3_remove_all_maps_fn)(void *rm_ptr, void *replica);
static srv_rm3_set_vismask_fn     g_srv_orig_rm3_set_vismask = NULL;
static srv_rm3_remove_all_maps_fn g_srv_orig_rm3_remove_all_maps = NULL;

static void sj_srv_rm3_set_vismask_hook(void *rm_ptr, void *replica,
                                        uint64_t new_mask, uint64_t changed_bits)
{
  typedef uint8_t (*vis_rem_fn)(void *list, void **rep_ptr);
  typedef void (*vis_ins_fn)(void *list, void **rep_ptr, void **rep_ptr2);
  uint8_t *rm = (uint8_t *)rm_ptr;
  uint8_t *rep = (uint8_t *)replica;
  vis_rem_fn rem_fn;
  vis_ins_fn ins_fn;
  uint64_t rem;
  void *rep_local;

  /* Unified Client Opt 2 / Server Opt 23 dispatch:
     On pure client (when ClientVis is enabled), short-circuit dead OrderedList
     writes unless draining stale host entries after a host -> client transition. */
  if (g_srv_rvas->is_client) {
    if (g_srv_client_vis_opt_enabled && sj_srv_is_pure_client()) {
      if (g_srv_opt2_host_dirty) {
        if (sj_srv_opt2_rm_has_any_entries(rm_ptr)) {
          g_srv_orig_rm3_set_vismask(rm_ptr, replica, new_mask, changed_bits);
          return;
        }
        g_srv_opt2_host_dirty = 0;
      }
      *(uint64_t *)(rep + 0x190) = new_mask;
      return;
    }
    g_srv_opt2_host_dirty = 1;
    if (!g_srv_rm3_vismask_opt_enabled) {
      g_srv_orig_rm3_set_vismask(rm_ptr, replica, new_mask, changed_bits);
      return;
    }
  }

  rem_fn = (vis_rem_fn)(g_srv_base + g_srv_rvas->rm3.vis_remove);
  ins_fn = (vis_ins_fn)(g_srv_base + g_srv_rvas->rm3.vis_insert);
  rem = changed_bits;
  rep_local = replica;

  *(uint64_t *)(rep + 0x190) = new_mask;
  while (rem != 0ULL) {
    int b = __builtin_ctzll(rem);
    uint64_t bit = 1ULL << b;
    uint8_t *slot = rm + 0x8a8u + (size_t)b * 0x28u;
    rem &= rem - 1ULL;
    if ((new_mask & bit) != 0ULL) {
      if (*(const uint32_t *)(slot + 0x08) != 0u)
        (void)rem_fn(slot, &rep_local);
    } else {
      ins_fn(slot, &rep_local, &rep_local);
    }
  }
}

static void sj_srv_rm3_remove_all_maps_hook(void *rm_ptr, void *replica)
{
  if (g_srv_client_vis_opt_enabled && sj_srv_is_pure_client()) {
    if (g_srv_opt2_host_dirty) {
      if (sj_srv_opt2_rm_has_any_entries(rm_ptr)) {
        g_srv_orig_rm3_remove_all_maps(rm_ptr, replica);
        return;
      }
      g_srv_opt2_host_dirty = 0;
    }
    return;
  }
  g_srv_opt2_host_dirty = 1;
  g_srv_orig_rm3_remove_all_maps(rm_ptr, replica);
}

static int sj_srv_install_opt23_rm3_vismask(int want_rm3_vismask,
                                            int want_client_vis,
                                            int *out_vismask,
                                            int *out_clivis)
{
  static const uint8_t sig_vm[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x6c,0x24,0x18,
    0x48,0x89,0x74,0x24,0x20, 0x57
  };
  static const uint8_t sig_rm_maps[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x54,0x24,0x10,
    0x57, 0x48,0x83,0xec,0x20, 0x48
  };
  static const uint8_t sig_rem[12] = {
    0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x74,0x24,0x10, 0x48,0x89
  };
  static const uint8_t sig_ins[12] = {
    0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x6c,0x24,0x10, 0x48,0x89
  };
  uintptr_t orig_vm = 0, orig_rm = 0;
  int vis_ready = 0, clivis_ready = 0;
  int vm_ok = 0, rm_ok = 0;

  if (want_rm3_vismask &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.vis_remove, sig_rem, sizeof(sig_rem), "RM3::VisRemove") &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.vis_insert, sig_ins, sizeof(sig_ins), "RM3::VisInsert")) {
    vis_ready = 1;
  }
  if (want_client_vis && g_srv_rvas->is_client && g_srv_rvas->rm3.remove_all_maps &&
      sj_srv_verify_bytes(g_srv_rvas->rm3.remove_all_maps, sig_rm_maps, sizeof(sig_rm_maps),
                          "RemoveReplicaFromAllMaps")) {
    clivis_ready = 1;
  }

  if (vis_ready || clivis_ready) {
    if (sj_srv_install_detour(g_srv_rvas->rm3.set_vismask, sig_vm, sizeof(sig_vm), 15,
                              (uintptr_t)sj_srv_rm3_set_vismask_hook, &orig_vm,
                              "RM3::SetVisibilityMask")) {
      g_srv_orig_rm3_set_vismask = (srv_rm3_set_vismask_fn)orig_vm;
      vm_ok = 1;
    }
  }
  if (vm_ok && clivis_ready) {
    if (sj_srv_install_detour(g_srv_rvas->rm3.remove_all_maps, sig_rm_maps, sizeof(sig_rm_maps), 10,
                              (uintptr_t)sj_srv_rm3_remove_all_maps_hook, &orig_rm,
                              "RemoveReplicaFromAllMaps")) {
      g_srv_orig_rm3_remove_all_maps = (srv_rm3_remove_all_maps_fn)orig_rm;
      rm_ok = 1;
    }
  }

  g_srv_rm3_vismask_opt_enabled = (vm_ok && vis_ready) ? 1 : 0;
  g_srv_client_vis_opt_enabled  = (vm_ok && rm_ok) ? 1 : 0;
  if (out_vismask) *out_vismask = g_srv_rm3_vismask_opt_enabled;
  if (out_clivis)  *out_clivis  = g_srv_client_vis_opt_enabled;
  return (g_srv_rm3_vismask_opt_enabled || g_srv_client_vis_opt_enabled);
}

/* =========================================================================
** Opt 26 (Opt 74D-2): Mutation-Safe Epoch Invalidation Hooks for FindEntities v5
**                     64-Slot Packed Cell Snapshot Cache
** ========================================================================= */
typedef void (*srv_tagset_mut_fn)(void *ts, const void *hs);
typedef void (*srv_ent_ucp_fn)(void *ent);
typedef void (*srv_em_flush_fn)(void *em);

static srv_tagset_mut_fn g_srv_orig_ts_add_w7 = NULL;
static srv_tagset_mut_fn g_srv_orig_ts_rem_w7 = NULL;
static srv_ent_ucp_fn    g_srv_orig_ent_ucp_w7 = NULL;
static srv_em_flush_fn   g_srv_orig_em_flush_w7 = NULL;

static void sj_srv_ts_add_hook_w7(void *ts, const void *hs)
{
  uint32_t old_cnt = ts ? *(const uint32_t *)((const uint8_t *)ts + 0x40) : 0u;
  g_srv_orig_ts_add_w7(ts, hs);
  if (ts && *(const uint32_t *)((const uint8_t *)ts + 0x40) != old_cnt) {
    /* Opt 29 (Opt 75B-1): Monotonic bloom OR instead of global epoch bump! */
    if (hs) {
      sj_srv_fe_on_add_tag(*(const uint32_t *)hs);
    } else {
      g_srv_fe_cell_epoch++;
      g_srv_fe_added_bloom = 0ULL;
    }
  }
}

static void sj_srv_ts_rem_hook_w7(void *ts, const void *hs)
{
  /* Opt 29 (Opt 75B-1): RemoveTag NEVER bumps cell_epoch (bloom stays superset). */
  g_srv_orig_ts_rem_w7(ts, hs);
  sj_srv_fe_on_remove_tag();
}

static void sj_srv_ent_ucp_hook_w7(void *ent_ptr)
{
  const uint8_t *e = (const uint8_t *)ent_ptr;
  float ox = e ? *(const float *)(e + 0x200) : 0.0f;
  float oy = e ? *(const float *)(e + 0x204) : 0.0f;
  float oz = e ? *(const float *)(e + 0x208) : 0.0f;
  g_srv_orig_ent_ucp_w7(ent_ptr);
  if (e) {
    float nx = *(const float *)(e + 0x200);
    float ny = *(const float *)(e + 0x204);
    float nz = *(const float *)(e + 0x208);
    if (nx != ox || ny != oy || nz != oz)
      sj_srv_fe_on_pos_change(ox, oz, nx, nz, g_srv_fe_last_cell_sz);
  }
}

static void sj_srv_em_flush_hook_w7(void *em)
{
  g_srv_fe_cell_epoch++;
  g_srv_fe_added_bloom = 0ULL;
  g_srv_orig_em_flush_w7(em);
  g_srv_fe_cell_epoch++;
  g_srv_fe_added_bloom = 0ULL;
}

static int sj_srv_install_opt26_fe_v5(void)
{
  static const uint8_t sig_add_srv[16] = {
    0x48,0x89,0x5c,0x24,0x10, 0x48,0x89,0x6c,0x24,0x18,
    0x57, 0x41,0x54, 0x41,0x55, 0x48
  };
  static const uint8_t sig_add_cli[16] = {
    0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x6c,0x24,0x10,
    0x48,0x89,0x74,0x24,0x18, 0x57
  };
  const uint8_t *sig_add = g_srv_rvas->is_client ? sig_add_cli : sig_add_srv;
  static const uint8_t sig_rem[16] = {
    0x4c,0x8b,0x41,0x30, 0x8b,0x41,0x40, 0x44,0x8b,0x12,
    0x4d,0x8d,0x0c,0x80, 0x4c,0x8b
  };
  static const uint8_t sig_ucp[16] = {
    0x40,0x53, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9,
    0x48,0x8b,0x89,0xf0,0x01,0x00,0x00
  };
  static const uint8_t sig_fl[16] = {
    0x40,0x56, 0x48,0x83,0xec,0x50, 0x48,0x8b,0xf1,
    0x4c,0x8d,0x05,0x00,0x00,0x00,0x00
  };
  static const uint8_t mask_fl[16] = {
    0xff,0xff, 0xff,0xff,0xff,0xff, 0xff,0xff,0xff,
    0xff,0xff,0xff,0x00,0x00,0x00,0x00
  };
  uintptr_t o_add = 0, o_rem = 0, o_ucp = 0, o_fl = 0;
  int n = 0;

  if (sj_srv_install_detour(g_srv_rvas->spatial.tagset_add_tag, sig_add, 16, 10,
                            (uintptr_t)sj_srv_ts_add_hook_w7, &o_add,
                            "cTagSet::AddTag_inval")) {
    g_srv_orig_ts_add_w7 = (srv_tagset_mut_fn)o_add;
    n++;
  }
  if (sj_srv_install_detour(g_srv_rvas->spatial.tagset_rem_tag, sig_rem, sizeof(sig_rem), 10,
                            (uintptr_t)sj_srv_ts_rem_hook_w7, &o_rem,
                            "cTagSet::RemoveTag_inval")) {
    g_srv_orig_ts_rem_w7 = (srv_tagset_mut_fn)o_rem;
    n++;
  }
  if (sj_srv_install_detour(g_srv_rvas->spatial.ent_upd_cached_pos, sig_ucp, sizeof(sig_ucp), 9,
                            (uintptr_t)sj_srv_ent_ucp_hook_w7, &o_ucp,
                            "cEnt::UpdateCachedPos_inval")) {
    g_srv_orig_ent_ucp_w7 = (srv_ent_ucp_fn)o_ucp;
    n++;
  }
  if (sj_srv_install_detour_masked(g_srv_rvas->core.em_flush_pending, sig_fl, mask_fl,
                                   sizeof(sig_fl), 9,
                                   (uintptr_t)sj_srv_em_flush_hook_w7, &o_fl,
                                   "cEM::FlushPending_inval")) {
    g_srv_orig_em_flush_w7 = (srv_em_flush_fn)o_fl;
    n++;
  }
  if (n == 4 && g_srv_orig_sh_upd_pos && g_srv_orig_em_upd_pos)
    g_srv_fe_inval_hooks_ok = 1;
  return n;
}

/* =========================================================================
** Client Coordination Helpers & Unified Dual-Profile Initialization
** ========================================================================= */

void sj_dst_opt_win64_server_set_sim_gc_cb(sj_dst_opt_sim_gc_cb_fn cb)
{
  g_srv_sim_gc_client_cb = cb;
}

void sj_dst_opt_win64_server_on_rm3_dtor(void)
{
  g_srv_opt2_host_dirty = 0;
  sj_srv_rm3_preser_on_reset();
}

int sj_dst_opt_win64_server_rm3_deref_hooks_active(void)
{
  return g_srv_opt31_deref_hooked;
}

void sj_dst_opt_win64_engine_init(uintptr_t exe_base, uint32_t timestamp,
                                  int is_client, lua_State *L_or_null,
                                  sj_dst_opt_srv_log_fn log_fn)
{
  const SjWin64EngineRvas *R;
  int want_bullet, want_slab, want_jit_reset, want_mat4, want_strhash;
  int want_postupd, want_getent, want_spatial, want_luna, want_direct, want_loadlua;
  int want_anim_cache, want_proxies, want_rm3, want_rm3_v3, want_rm3_full, want_em_upd, want_nv_fast;
  int want_bt_step, want_bt_integ, want_phys_shape, want_bt_w5;
  int want_phys_mask, want_bt_sync, want_rm3_vismask, want_client_vis, want_fe_v5, want_rm3_preser;
  int opt1_adj = 0, opt1_defer = 0, opt1_phys = 0, opt1_sub = 0, opt1_slab = 0;
  int opt2_upd_gc = 0, opt2_jit = 0, opt3_mul = 0, opt3_tr = 0, opt4_hash = 0;
  int opt5_pu = 0, opt6_ge = 0, opt7_sh = 0, opt8_fe = 0;
  int opt9_luna = 0, opt10_db = 0, opt10_reg = 0, opt10_phys_act = 0, opt11_zlib = 0;
  int opt12_bld = 0, opt12_anm = 0, opt13_prx = 0;
  int opt14_clean = 0, opt14_ser = 0, opt14_post = 0, opt14_tags = 0, opt14_bsw = 0;
  int opt15_upd = 0, opt15_wupd = 0, opt16_nv = 0, opt17_btstep = 0;
  int opt18_btinteg = 0, opt19_shape = 0, opt20_btw5 = 0;
  int opt21_pmask = 0, opt22_btsync = 0, opt23_vismask = 0, opt23_clivis = 0, opt26_fev5 = 0;
  int opt31_preser = 0;
  const char *sub_env;

  R = sj_dst_win64_rvas_for_timestamp(timestamp, is_client ? 1 : 0);
  if (!exe_base || !R)
    return;

  g_srv_rvas = R;
  g_srv_base = exe_base;
  g_srv_verified = 1;
  g_srv_log = log_fn;
  g_srv_jit_reset_enabled = 0;
  g_srv_client_vis_opt_enabled = 0;
  g_srv_rm3_vismask_opt_enabled = 0;
  g_srv_opt2_host_dirty = 0;
  g_srv_opt6_getent_hooked = 0;
  g_srv_opt31_deref_hooked = 0;
  g_srv_phys_update_active_hooked = 0;
  g_srv_phys_suppress_wake_lua = 0;
  g_srv_phys_in_direct_bridge = 0;
  g_orig_srv_phys_update_active = NULL;
  sj_srv_pw_ro_reset();

  if (sj_srv_env_is_disabled("STARVEJIT_DST_ENGINE_OPT")) {
    if (g_srv_log)
      g_srv_log("%s engine opts: disabled (STARVEJIT_DST_ENGINE_OPT=0)",
                R->is_client ? "Client" : "Server");
    return;
  }

  sj_srv_init_luna_tables();

  want_bullet     = !sj_srv_env_is_disabled("STARVEJIT_DST_BULLET_OPT");
  want_slab       = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_BULLET_SLAB");
#ifdef STARVEJIT_HAS_JIT_FRAME_BUDGET
  want_jit_reset  = !sj_srv_env_is_disabled("STARVEJIT_DST_JIT_FRAME_BUDGET");
#else
  want_jit_reset  = 0;
#endif
  want_mat4       = !sj_srv_env_is_disabled("STARVEJIT_DST_MAT4_OPT");
  want_strhash    = !sj_srv_env_is_disabled("STARVEJIT_DST_STRHASH_OPT");
  want_postupd    = !sj_srv_env_is_disabled("STARVEJIT_DST_POSTUPDATE_OPT");
  want_getent     = !sj_srv_env_is_disabled("STARVEJIT_DST_GETENT_OPT");
  want_spatial    = !sj_srv_env_is_disabled("STARVEJIT_DST_SPATIAL_OPT");
  want_luna       = !sj_srv_env_is_disabled("STARVEJIT_DST_LUNA_THUNK_OPT");
  want_direct     = !sj_srv_env_is_disabled("STARVEJIT_DST_DIRECT_BRIDGE");
  want_loadlua    = !sj_srv_env_is_disabled("STARVEJIT_DST_LOADLUA_OPT");
  want_anim_cache = !sj_srv_env_is_disabled("STARVEJIT_DST_ANIM_CACHE_OPT");
  want_proxies    = !sj_srv_env_is_disabled("STARVEJIT_DST_PROXY_FAST_OPT");
  want_rm3        = !sj_srv_env_is_disabled("STARVEJIT_DST_RM3_CLEAN_OPT");
  want_rm3_v3     = want_rm3 && !sj_srv_env_is_disabled("STARVEJIT_DST_RM3_SER_V3_OPT");
  want_rm3_full   = want_rm3_v3 && !sj_srv_env_is_disabled("STARVEJIT_DST_RM3_FULL_OPT");
  want_em_upd     = !sj_srv_env_is_disabled("STARVEJIT_DST_EM_UPDATE_OPT");
  want_nv_fast    = !sj_srv_env_is_disabled("STARVEJIT_DST_NV_SET_FAST_OPT");
  want_bt_step    = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_BT_STEP_FAST_OPT");
  want_bt_integ   = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_BT_INTEG_FAST_OPT");
  want_phys_shape = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_PHYS_SETSHAPE_OPT");
  want_bt_w5      = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_BT_PHYS_W5_OPT");
  want_phys_mask  = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_PHYS_MASK_INPLACE_OPT");
  want_bt_sync    = want_bullet && !sj_srv_env_is_disabled("STARVEJIT_DST_BT_SYNC_MOTION_OPT");
  want_rm3_vismask = want_rm3 && !sj_srv_env_is_disabled("STARVEJIT_DST_RM3_VISMASK_OPT");
  want_client_vis  = R->is_client && !sj_srv_env_is_disabled("STARVEJIT_DST_CLIENT_VIS_OPT");
  want_rm3_preser  = want_rm3 && !sj_srv_env_is_disabled("STARVEJIT_DST_RM3_PRESER_OPT");
  want_fe_v5      = want_spatial && !sj_srv_env_is_disabled("STARVEJIT_DST_FINDENTS_V5_OPT");
#if defined(STARVEJIT_HAS_JIT_FRAME_BUDGET) && defined(STARVEJIT_HAS_R32_BRIDGE_HELPERS)
  g_srv_idle_prefault_on = !sj_srv_env_is_disabled("STARVEJIT_DST_IDLE_PREFAULT_OPT");
#endif

  g_srv_bt_max_substeps = R->is_client ? 0 : 1;
  g_srv_bt_max_substeps_explicit = 0;
  sub_env = getenv("STARVEJIT_DST_BT_MAX_SUBSTEPS");
  if (sub_env && sub_env[0] != '\0') {
    char *endp = NULL;
    long val = strtol(sub_env, &endp, 10);
    if (endp != sub_env && val > 0 && val <= 16) {
      g_srv_bt_max_substeps = (int)val;
      g_srv_bt_max_substeps_explicit = 1;
    } else {
      g_srv_bt_max_substeps = 0;
      g_srv_bt_max_substeps_explicit = 1;
    }
  }

  if (want_bullet)
    sj_srv_install_opt1_bullet(want_slab, &opt1_adj, &opt1_defer,
                               &opt1_phys, &opt1_sub, &opt1_slab);
  /* Always install UpdateGC on client so Opt 3 pacing / host-dirty tracking
     stays decoupled from STARVEJIT_DST_JIT_FRAME_BUDGET. */
  if (want_jit_reset || R->is_client) {
    opt2_upd_gc = sj_srv_install_opt2_jit_reset();
    g_srv_jit_reset_enabled = (want_jit_reset && opt2_upd_gc) ? 1 : 0;
    opt2_jit = g_srv_jit_reset_enabled;
  }
  if (want_mat4)
    sj_srv_install_opt3_mat4(&opt3_mul, &opt3_tr);
  if (want_strhash)
    opt4_hash = sj_srv_install_opt4_strhash();
  if (want_postupd)
    opt5_pu = sj_srv_install_opt5_postupdate();
  if (want_getent)
    opt6_ge = sj_srv_install_opt6_get_entity();
  if (want_spatial)
    sj_srv_install_opt7_8_spatial(&opt7_sh, &opt8_fe);
  if (want_luna)
    opt9_luna = sj_srv_install_opt9_luna_thunks();
  if (want_direct) {
    opt10_db = sj_srv_verify_direct_bridge();
    if (opt10_db) {
      opt10_phys_act = sj_srv_install_phys_update_active();
      if (L_or_null)
        opt10_reg = sj_dst_opt_win64_server_register_direct(L_or_null);
    }
  }
  if (want_loadlua)
    opt11_zlib = sj_srv_install_opt11_loadlua();
  if (want_anim_cache)
    sj_srv_install_opt12_anim_cache(&opt12_bld, &opt12_anm);
  if (want_proxies)
    opt13_prx = sj_srv_install_opt13_proxies();
  if (want_rm3)
    sj_srv_install_opt14_rm3(want_rm3_v3, want_rm3_full,
                             &opt14_clean, &opt14_ser, &opt14_post,
                             &opt14_tags, &opt14_bsw);
  if (want_em_upd)
    sj_srv_install_opt15_em_updates(&opt15_upd, &opt15_wupd);
  if (want_nv_fast)
    opt16_nv = sj_srv_install_opt16_nv_fast();
  if (want_bt_step)
    opt17_btstep = sj_srv_install_opt17_bt_step_fast();
  if (want_bt_integ)
    opt18_btinteg = sj_srv_install_opt18_bt_integ_fast();
  if (want_phys_shape)
    opt19_shape = sj_srv_install_opt19_phys_setshape_fast();
  if (want_bt_w5)
    opt20_btw5 = sj_srv_install_opt20_bt_phys_w5();
  if (want_phys_mask)
    opt21_pmask = sj_srv_install_opt21_phys_mask_inplace();
  if (want_bt_sync)
    opt22_btsync = sj_srv_install_opt22_bt_sync_motion();
  if (want_rm3_vismask || want_client_vis)
    sj_srv_install_opt23_rm3_vismask(want_rm3_vismask, want_client_vis,
                                     &opt23_vismask, &opt23_clivis);
  if (want_rm3_preser)
    opt31_preser = sj_srv_install_opt31_rm3_preser(opt14_clean);
  if (want_fe_v5)
    opt26_fev5 = sj_srv_install_opt26_fe_v5();

  sj_srv_seal_island();

  if (g_srv_log) {
    char sub_buf[32];
    if (!want_bullet || g_srv_bt_max_substeps <= 0)
      snprintf(sub_buf, sizeof(sub_buf), "off");
    else if (!opt1_sub)
      snprintf(sub_buf, sizeof(sub_buf), "SKIP");
    else if (!R->is_client && !g_srv_bt_max_substeps_explicit && g_srv_bt_max_substeps < 2)
      snprintf(sub_buf, sizeof(sub_buf), "%d(60Hz>=2)", g_srv_bt_max_substeps);
    else
      snprintf(sub_buf, sizeof(sub_buf), "%d", g_srv_bt_max_substeps);

    g_srv_log("%s engine opts (Win64 Unified Wave 8): Bullet(adj=%s,defer=%s,phys=%s,sub=%s,slab=%s,step=%d/4,integ=%d/3,shape=%d/2,w5=%d/3,mask=%d/3,sync=%s) "
              "JitReset=%s Mat4(mul=%s,tr=%s) StrHash=%s PostUpd=%s(ent=%s) GetEnt=%s "
              "Spatial=%s FindEnt=%s(v5.5=%d/4,snap=%s) LunaThunk=%d/%d DirectBridge=%s(reg=%d) LoadLuaV2=%s "
              "AnimCache(b=%s,a=%s) Proxies=%d/9 RM3(clean=%s,ser=%s,post=%s,tags=%s,bsw=%d/4,vis=%s,clivis=%s,preser=%s) EM(upd=%s,wupd=%s) NvFast=%s PhysAct=%s",
              R->is_client ? "Client" : "Server",
              !want_bullet ? "OFF" : (opt1_adj   ? "ON" : "SKIP"),
              !want_bullet ? "OFF" : (opt1_defer ? "ON" : "SKIP"),
              !want_bullet ? "OFF" : (opt1_phys  ? "ON" : "SKIP"),
              sub_buf,
              !want_slab   ? "OFF" : (opt1_slab  ? "ON" : "SKIP"),
              opt17_btstep,
              opt18_btinteg,
              opt19_shape,
              opt20_btw5,
              opt21_pmask,
              !want_bt_sync ? "OFF" : (opt22_btsync ? "ON" : "SKIP"),
              !want_jit_reset ? "OFF" : (opt2_jit ? "ON" : "SKIP"),
              !want_mat4   ? "OFF" : (opt3_mul   ? "ON" : "SKIP"),
              !want_mat4   ? "OFF" : (opt3_tr    ? "ON" : "SKIP"),
              !want_strhash ? "OFF" : (opt4_hash ? "ON" : "SKIP"),
              !want_postupd ? "OFF" : (opt5_pu   ? "ON" : "SKIP"),
              g_srv_pu_ent_driven_ok ? "ON" : "OFF",
              !want_getent  ? "OFF" : (opt6_ge   ? "ON" : "SKIP"),
              !want_spatial ? "OFF" : (opt7_sh   ? "ON" : "SKIP"),
              !want_spatial ? "OFF" : (opt8_fe   ? "ON" : "SKIP"),
              opt26_fev5,
              g_srv_fe_inval_hooks_ok ? "ON" : "OFF",
              opt9_luna, SJ_SRV_LUNA_NCLASSES,
              !want_direct  ? "OFF" : (opt10_db  ? "READY" : "SKIP"),
              opt10_reg,
              !want_loadlua ? "OFF" : (opt11_zlib ? "ON" : "SKIP"),
              !want_anim_cache ? "OFF" : (opt12_bld ? "ON" : "SKIP"),
              !want_anim_cache ? "OFF" : (opt12_anm ? "ON" : "SKIP"),
              opt13_prx,
              !want_rm3      ? "OFF" : (opt14_clean ? "ON" : "SKIP"),
              !want_rm3_v3   ? "OFF" : (opt14_ser   ? "ON" : "SKIP"),
              !want_rm3_v3   ? "OFF" : (opt14_post  ? "ON" : "SKIP"),
              !want_rm3_full ? "OFF" : (opt14_tags  ? "ON" : "SKIP"),
              opt14_bsw,
              !want_rm3_vismask ? "OFF" : (opt23_vismask ? "ON" : "SKIP"),
              !want_client_vis  ? "OFF" : (opt23_clivis  ? "ON" : "SKIP"),
              !want_rm3_preser  ? "OFF" : (opt31_preser  ? "ON" : "SKIP"),
              !want_em_upd ? "OFF" : (opt15_upd ? "ON" : "SKIP"),
              !want_em_upd ? "OFF" : (opt15_wupd ? "ON" : "SKIP"),
              !want_nv_fast ? "OFF" : (opt16_nv ? "ON" : "SKIP"),
              !want_direct ? "OFF" : (opt10_phys_act ? "ON" : "SKIP"));
  }
}

#ifdef STARVEJIT_WIN64_SRV_UNIT_TEST
static SjWin64EngineRvas g_srv_ut_mock_rvas;

SJ_SRV_API void sj_srv_ut_setup_phys_mocks(const SjSrvUtPhysMockFns *fns)
{
  sj_srv_pw_ro_reset();
  g_srv_phys_suppress_wake_lua = 0;
  g_srv_phys_in_direct_bridge = 0;
  if (!fns) {
    g_srv_rvas = &g_sj_win64_rvas_srv_765779;
    g_srv_base = 0;
    g_orig_srv_phys_update_active = NULL;
    g_srv_phys_update_active_hooked = 0;
    return;
  }
  memset(&g_srv_ut_mock_rvas, 0, sizeof(g_srv_ut_mock_rvas));
  g_srv_ut_mock_rvas.direct.fn_fol_set_offset = (uintptr_t)fns->fol_set_offset;
  g_srv_ut_mock_rvas.direct.fn_phys_set_pos   = (uintptr_t)fns->phys_set_pos;
  g_srv_ut_mock_rvas.direct.fn_phys_clr_hist  = (uintptr_t)fns->phys_clr_hist;
  g_srv_ut_mock_rvas.direct.fn_phys_set_active  = (uintptr_t)fns->phys_set_active;
  g_srv_ut_mock_rvas.direct.fn_phys_set_dontrem = (uintptr_t)fns->phys_set_dontrem;
  g_srv_ut_mock_rvas.direct.fn_phys_set_shape   = (uintptr_t)fns->phys_set_shape;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = 0;
  g_orig_srv_phys_update_active = fns->phys_orig_update_active;
  g_srv_phys_update_active_hooked = fns->update_active_hooked ? 1 : 0;
}

SJ_SRV_API void sj_srv_ut_call_phys_update_active_hook(void *comp, uint8_t notify_lua)
{
  sj_srv_phys_update_active_hook(comp, notify_lua);
}

SJ_SRV_API int sj_srv_ut_phys_can_skip_wake_readonly(const uint8_t *comp)
{
  return sj_srv_phys_can_skip_wake_readonly(comp);
}

SJ_SRV_API int32_t sj_srv_ut_dir_fol_set_offset(void *proxy, double x, double y, double z)
{
  return sj_srv_dir_fol_set_offset(proxy, x, y, z);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_teleport(void *proxy, double x, double y, double z)
{
  return sj_srv_dir_phys_teleport(proxy, x, y, z);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_set_active(void *proxy, int32_t b)
{
  return sj_srv_dir_phys_set_active(proxy, b);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_set_dontrem(void *proxy, int32_t b)
{
  return sj_srv_dir_phys_set_dontrem(proxy, b);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_set_sphere(void *proxy, double r)
{
  return sj_srv_dir_phys_set_sphere(proxy, r);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_set_capsule(void *proxy, double r, double h)
{
  return sj_srv_dir_phys_set_capsule(proxy, r, h);
}

SJ_SRV_API int32_t sj_srv_ut_dir_phys_set_cylinder(void *proxy, double r, double h)
{
  return sj_srv_dir_phys_set_cylinder(proxy, r, h);
}

SJ_SRV_API cTValue *sj_srv_ut_tab_getstr_fast(const GCtab *t, const GCstr *key)
{
  return sj_srv_lj_tab_getstr_fast(t, key);
}

SJ_SRV_API int sj_srv_ut_fe_parse_tag_tv(const TValue *tv, uint32_t *out, int max_n)
{
  return sj_srv_fe_parse_tag_tv(tv, out, max_n);
}

SJ_SRV_API int sj_srv_ut_pf_parse_flags_tab(const GCtab *t, uint8_t flags[6])
{
  return sj_srv_pf_parse_flags_tab(t, flags);
}

SJ_SRV_API void sj_srv_ut_set_fol_stop_mock(void *fn_fol_stop)
{
  g_srv_ut_mock_rvas.direct.fn_fol_stop = (uintptr_t)fn_fol_stop;
}

SJ_SRV_API int32_t sj_srv_ut_dir_fol_stop(void *proxy)
{
  return sj_srv_dir_fol_stop(proxy);
}

SJ_SRV_API void sj_srv_ut_set_ent_mocks(void *fn_tr_set_pos,
                                        void *fn_ent_retire,
                                        void *fn_ent_set_parent)
{
  g_srv_ut_mock_rvas.direct.fn_tr_set_pos       = (uintptr_t)fn_tr_set_pos;
  g_srv_ut_mock_rvas.direct.fn_ent_retire       = (uintptr_t)fn_ent_retire;
  g_srv_ut_mock_rvas.proxies.ent_set_parent_cpp = (uintptr_t)fn_ent_set_parent;
}

SJ_SRV_API int32_t sj_srv_ut_dir_tr_set_pos(void *proxy, double x, double y, double z)
{
  return sj_srv_dir_tr_set_pos(proxy, x, y, z);
}

SJ_SRV_API int32_t sj_srv_ut_dir_ent_retire(void *proxy)
{
  return sj_srv_dir_ent_retire_r27(proxy);
}

SJ_SRV_API int32_t sj_srv_ut_dir_ent_set_parent(void *self_proxy, void *parent_proxy)
{
  return sj_srv_dir_ent_set_parent_r28(self_proxy, parent_proxy);
}

SJ_SRV_API int sj_srv_ut_ent_has_phys_waker(const uint8_t *ent)
{
  return sj_srv_ent_has_phys_waker(ent);
}

SJ_SRV_API int sj_srv_ut_pw_ro_is_inited(const lua_State *L)
{
  return (g_srv_pw_ro_L == L && g_srv_pw_ro_ents != NULL) ? 1 : 0;
}

SJ_SRV_API void sj_srv_ut_set_v117_mocks(void *fn_anim_set_haunted,
                                         void *fn_tr_set_rot,
                                         void *fn_tr_set_facingmodel)
{
  g_srv_ut_mock_rvas.direct.fn_anim_set_haunted   = (uintptr_t)fn_anim_set_haunted;
  g_srv_ut_mock_rvas.direct.fn_tr_set_rot         = (uintptr_t)fn_tr_set_rot;
  g_srv_ut_mock_rvas.direct.fn_tr_set_facingmodel = (uintptr_t)fn_tr_set_facingmodel;
}

SJ_SRV_API int32_t sj_srv_ut_dir_anim_set_haunted(void *proxy, int32_t b)
{
  return sj_srv_dir_anim_set_haunted(proxy, b);
}

SJ_SRV_API int32_t sj_srv_ut_dir_tr_set_rot(void *proxy, double deg)
{
  return sj_srv_dir_tr_set_rot(proxy, deg);
}

SJ_SRV_API int32_t sj_srv_ut_dir_tr_set_facing_model(void *proxy, int32_t mode)
{
  return sj_srv_dir_tr_set_facing_model(proxy, mode);
}

SJ_SRV_API int sj_srv_ut_setpos_safe(const uint8_t *tr, const uint8_t *phys,
                                     float nx, float ny, float nz)
{
  return sj_srv_setpos_safe(tr, phys, nx, ny, nz);
}

SJ_SRV_API void sj_srv_ut_setup_luna_ent_retire(void *tag_ptr, const void *reg_ptr,
                                                void *fn_ent_retire,
                                                lua_CFunction fallback_orig)
{
  memset(&g_srv_luna[0], 0, sizeof(g_srv_luna[0]));
  g_srv_luna[0].class_name = "Entity";
  g_srv_luna[0].tag_rva    = (uintptr_t)tag_ptr;
  g_srv_luna[0].orig_thunk = fallback_orig;
  g_srv_luna_fast.ent_retire = (uintptr_t)reg_ptr;
  g_srv_ut_mock_rvas.direct.fn_ent_retire = (uintptr_t)fn_ent_retire;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = 0;
}

SJ_SRV_API int sj_srv_ut_luna_thunk0(lua_State *L)
{
  return sj_srv_luna_thunk_dispatch(L, 0);
}

SJ_SRV_API void sj_srv_ut_call_post_update_components(void *mgr,
                                                      const SjMsvcPtrVec *filter,
                                                      void *noop_fn,
                                                      void *se_vtbl,
                                                      void *fol_vtbl)
{
  int saved_ok = g_srv_pu_ent_driven_ok;
  g_srv_ut_mock_rvas.core.comp_postupdate_noop = (uintptr_t)noop_fn;
  g_srv_ut_mock_rvas.core.vtbl_soundemitter    = (uintptr_t)se_vtbl;
  g_srv_ut_mock_rvas.core.vtbl_follower        = (uintptr_t)fol_vtbl;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = 0;
  g_srv_pu_ent_driven_ok = 1;
  sj_srv_post_update_components(mgr, filter);
  g_srv_pu_ent_driven_ok = saved_ok;
}

SJ_SRV_API int sj_srv_ut_luna_mt_matches_slot0(lua_State *L, const GCtab *mt)
{
  return sj_srv_luna_mt_matches(L, &g_srv_luna[0], mt);
}

SJ_SRV_API void sj_srv_ut_luna_slot0_poison_reg_node(const void *bad_node)
{
  g_srv_luna[0].cached_reg_node = (const Node *)bad_node;
}

SJ_SRV_API int sj_srv_ut_source_is_stock_script(const char *src, const char *rel)
{
  return sj_srv_source_is_stock_script(src, rel);
}

SJ_SRV_API int sj_srv_ut_call_find_ents_reg_hook(void *proxy, lua_State *L,
                                                 void *mock_em_fereg,
                                                 void *mock_orig_fn,
                                                 void *mock_vec_reserve,
                                                 int preset_in_use)
{
  int rc;
  g_srv_ut_mock_rvas.proxies.em_find_ents_reg = (uintptr_t)mock_em_fereg;
  g_srv_orig_find_ents_reg = (srv_proxy_mfn_t)mock_orig_fn;
  g_srv_vec_reserve = (srv_vec_reserve_fn)mock_vec_reserve;
  g_srv_rvas = &g_srv_ut_mock_rvas;
  g_srv_base = 0;
  g_srv_fereg_in_use = preset_in_use;
  rc = sj_srv_sim_find_ents_reg_hook(proxy, L);
  g_srv_fereg_in_use = 0;
  return rc;
}

SJ_SRV_API int sj_srv_ut_fereg_is_in_use(void)
{
  return g_srv_fereg_in_use;
}

SJ_SRV_API void sj_srv_ut_fereg_get_alloc_counts(uint64_t *allocs, uint64_t *frees)
{
  if (allocs) *allocs = g_srv_ut_fereg_allocs;
  if (frees)  *frees  = g_srv_ut_fereg_frees;
}

SJ_SRV_API void sj_srv_ut_call_spatial_query_impl(void *sh, const float *center2,
                                                  float radius, void *ctx,
                                                  uint8_t (*visitor)(void *, void *),
                                                  uint8_t (*cell_circle_fn)(void *, const float *, float, float, float, float, float))
{
  srv_cell_circle_fn saved_cc = g_srv_cell_circle_fn;
  srv_vec_insert_n_fn saved_ins = g_srv_vec_insert_n;
  g_srv_cell_circle_fn = cell_circle_fn;
  g_srv_vec_insert_n = NULL;
  sj_srv_spatial_query_impl(sh, center2, radius, ctx, visitor);
  g_srv_cell_circle_fn = saved_cc;
  g_srv_vec_insert_n = saved_ins;
}

SJ_SRV_API void sj_srv_ut_pw_ro_setup_direct(lua_State *L, const GCtab *ents,
                                             const void *stock_fn, const void *class_idx)
{
  if (!L) {
    sj_srv_pw_ro_reset();
    return;
  }
  sj_srv_pw_ro_reset();
  lua_pushliteral(L, "Ents");
  g_srv_pw_ro_str_ents = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "OnPhysicsWake");
  g_srv_pw_ro_str_onpw = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "components");
  g_srv_pw_ro_str_comps = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "__index");
  g_srv_pw_ro_str_index = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  lua_pushliteral(L, "_");
  g_srv_pw_ro_str_under = strV(L->top - 1);
  (void)luaL_ref(L, LUA_REGISTRYINDEX);
  g_srv_pw_ro_L = L;
  g_srv_pw_ro_ents = ents;
  g_srv_pw_ro_stock_fn = stock_fn;
  g_srv_pw_ro_class_idx = class_idx;
  g_srv_pw_ro_stock_bad = 0;
}

SJ_SRV_API int sj_srv_ut_pw_ro_chain_lacks_onpw(const GCtab *t)
{
  return sj_srv_pw_ro_chain_lacks_key(t, g_srv_pw_ro_str_onpw, 6);
}
#endif /* STARVEJIT_WIN64_SRV_UNIT_TEST */

void sj_dst_opt_win64_server_init(uintptr_t exe_base, uint32_t timestamp,
                                  lua_State *L_or_null,
                                  sj_dst_opt_srv_log_fn log_fn)
{
  int is_client = (timestamp == SJ_DST_WIN64_CLI_TIMESTAMP_765779) ? 1 : 0;
  sj_dst_opt_win64_engine_init(exe_base, timestamp, is_client, L_or_null, log_fn);
}
