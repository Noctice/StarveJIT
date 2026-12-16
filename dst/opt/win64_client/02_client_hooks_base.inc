#ifndef SJ_BULLET_ADJ_UNIT_TEST

/* =========================================================================
** Win64 DST Client Engine Hooks (dontstarve_steam_x64.exe build 765779)
** ========================================================================= */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <emmintrin.h>
#include <stdio.h>
#include "lua.h"
#include "luajit.h"
#include "../../sj_dst_opt_win64.h"
#include "../../sj_dst_opt_win64_server.h"

/* --- Shared state & env helpers ----------------------------------------- */

static uintptr_t         g_opt_exe_base = 0;
static sj_dst_opt_log_fn g_opt_log = NULL;
static int64_t           g_qpc_freq = 0;

static int sj_opt_env_is_disabled(const char *name)
{
  const char *v = getenv(name);
  return (v && strcmp(v, "0") == 0);
}

static inline int sj_is_pure_client(void)
{
  /* cNetworkManager *g_net_mgr = *(uint8_t**)(exe + 0x5faaf0); isServer = [0x309] */
  uint8_t *net_mgr = *(uint8_t *const *)(g_opt_exe_base + 0x5faaf0UL);
  return (net_mgr != NULL && net_mgr[0x309] == 0);
}

static inline int sj_client_done_loading_map(void)
{
  /* cNetworkManager::m_doneLoadingMap = [0x500] (set by TheNet:DoneLoadingMap
     at 0x1401c8605; cleared on ctor/reset/disconnect at 0x1401c7cc8 & 0x1401c9758). */
  uint8_t *net_mgr = *(uint8_t *const *)(g_opt_exe_base + 0x5faaf0UL);
  return (net_mgr != NULL && net_mgr[0x500] != 0);
}

#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
static int     g_sj_test_qpc_override = 0;
static int64_t g_sj_test_qpc_now = 0;
#endif

static inline int64_t sj_qpc_now(void)
{
#ifdef STARVEJIT_WIN64_CLI_UNIT_TEST
  if (g_sj_test_qpc_override)
    return g_sj_test_qpc_now;
#endif
  LARGE_INTEGER li;
  QueryPerformanceCounter(&li);
  return (int64_t)li.QuadPart;
}

/* --- Near Trampoline Island + Safe Detour / Vtable / Byte Patchers ------ */

#define SJ_OPT_ISLAND_SIZE  65536U
#define SJ_OPT_DETOUR_SLOT  64U

static uint8_t *g_opt_island = NULL;
static size_t   g_opt_island_used = 0;
static size_t   g_opt_island_cap = 0;

static uint8_t *sj_opt_alloc_near_island(uintptr_t near_addr, size_t sz)
{
  SYSTEM_INFO si;
  uintptr_t gran, map_sz, off;
  const uintptr_t max_off = 0x60000000UL; /* +/- 1.5 GB */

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
        g_opt_island_cap = (size_t)map_sz;
        return (uint8_t *)mem;
      }
      VirtualFree(mem, 0, MEM_RELEASE);
    }
  }
  return NULL;
}

static int sj_opt_verify_bytes(uintptr_t rva, const uint8_t *expected,
                               size_t len, const char *name)
{
  const uint8_t *p = (const uint8_t *)(g_opt_exe_base + rva);
  if (memcmp(p, expected, len) != 0) {
    if (g_opt_log) {
      g_opt_log("EngineOpt skip %s: signature mismatch at rva=0x%llx "
                "(got %02x %02x %02x %02x %02x %02x %02x %02x)",
                name, (unsigned long long)rva,
                p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]);
    }
    return 0;
  }
  return 1;
}

static int sj_opt_verify_vtable_slot(uintptr_t vtable_rva, size_t slot_idx,
                                     uintptr_t expected_fn_rva, const char *name)
{
  uintptr_t *slot = (uintptr_t *)(g_opt_exe_base + vtable_rva) + slot_idx;
  uintptr_t expected = g_opt_exe_base + expected_fn_rva;
  if (*slot != expected) {
    if (g_opt_log) {
      g_opt_log("EngineOpt skip %s: vtable[0x%llx][%zu] mismatch "
                "(expected 0x%llx got 0x%llx)",
                name, (unsigned long long)vtable_rva, slot_idx,
                (unsigned long long)expected, (unsigned long long)*slot);
    }
    return 0;
  }
  return 1;
}

static int sj_opt_patch_vtable_slot(uintptr_t vtable_rva, size_t slot_idx,
                                    uintptr_t expected_fn_rva, uintptr_t new_fn,
                                    uintptr_t *out_orig, const char *name)
{
  uintptr_t *slot = (uintptr_t *)(g_opt_exe_base + vtable_rva) + slot_idx;
  uintptr_t expected = g_opt_exe_base + expected_fn_rva;
  DWORD old_prot = 0;

  if (!sj_opt_verify_vtable_slot(vtable_rva, slot_idx, expected_fn_rva, name))
    return 0;
  if (!VirtualProtect(slot, sizeof(uintptr_t), PAGE_READWRITE, &old_prot)) {
    if (g_opt_log)
      g_opt_log("EngineOpt skip %s: VirtualProtect vtable failed (err=%lu)",
                name, (unsigned long)GetLastError());
    return 0;
  }
  *slot = new_fn;
  VirtualProtect(slot, sizeof(uintptr_t), old_prot, &old_prot);
  if (out_orig)
    *out_orig = expected;
  return 1;
}

/* Install a call-original detour for a Win64 function whose first `stolen_len`
   bytes are complete, RIP-free instructions (5 <= stolen_len <= 16). */
static int sj_opt_install_detour(uintptr_t rva, const uint8_t *expected,
                                 size_t verify_len, size_t stolen_len,
                                 uintptr_t hook_fn, uintptr_t *out_orig,
                                 const char *name)
{
  uint8_t *site = (uint8_t *)(g_opt_exe_base + rva);
  uint8_t *entry_stub;
  uint8_t *orig_stub;
  uintptr_t resume_addr;
  intptr_t rel;
  int32_t rel32;
  DWORD old_prot = 0;

  if (stolen_len < 5 || stolen_len > 16 || verify_len < stolen_len)
    return 0;
  if (!sj_opt_verify_bytes(rva, expected, verify_len, name))
    return 0;

  if (!g_opt_island) {
    g_opt_island = sj_opt_alloc_near_island(g_opt_exe_base + 0x280000UL,
                                            SJ_OPT_ISLAND_SIZE);
    if (!g_opt_island) {
      if (g_opt_log)
        g_opt_log("EngineOpt skip %s: VirtualAlloc near island failed", name);
      return 0;
    }
  }
  if (g_opt_island_used + SJ_OPT_DETOUR_SLOT > g_opt_island_cap) {
    if (g_opt_log)
      g_opt_log("EngineOpt skip %s: trampoline island exhausted", name);
    return 0;
  }

  entry_stub = g_opt_island + g_opt_island_used;
  orig_stub  = entry_stub + 16; /* 16..47: up to 16B stolen + 14B abs jmp */
  rel = (intptr_t)(entry_stub - (site + 5));
  if (rel < INT32_MIN || rel > INT32_MAX) {
    if (g_opt_log)
      g_opt_log("EngineOpt skip %s: rel32 out of range", name);
    return 0;
  }
  rel32 = (int32_t)rel;

  /* Entry redirect stub: jmp qword ptr [rip+0]; <hook_fn> */
  entry_stub[0] = 0xff;
  entry_stub[1] = 0x25;
  entry_stub[2] = 0x00;
  entry_stub[3] = 0x00;
  entry_stub[4] = 0x00;
  entry_stub[5] = 0x00;
  memcpy(entry_stub + 6, &hook_fn, sizeof(hook_fn));
  entry_stub[14] = 0x90;
  entry_stub[15] = 0x90;

  /* Call-original trampoline: <stolen prologue> + jmp qword ptr [rip+0]; <site+stolen_len> */
  memcpy(orig_stub, site, stolen_len);
  orig_stub[stolen_len + 0] = 0xff;
  orig_stub[stolen_len + 1] = 0x25;
  orig_stub[stolen_len + 2] = 0x00;
  orig_stub[stolen_len + 3] = 0x00;
  orig_stub[stolen_len + 4] = 0x00;
  orig_stub[stolen_len + 5] = 0x00;
  resume_addr = (uintptr_t)(site + stolen_len);
  memcpy(orig_stub + stolen_len + 6, &resume_addr, sizeof(resume_addr));

  /* Publish orig trampoline BEFORE patching target entry. */
  FlushInstructionCache(GetCurrentProcess(), entry_stub, SJ_OPT_DETOUR_SLOT);
  *out_orig = (uintptr_t)orig_stub;

  if (!VirtualProtect(site, stolen_len, PAGE_EXECUTE_READWRITE, &old_prot)) {
    if (g_opt_log)
      g_opt_log("EngineOpt skip %s: VirtualProtect RWX failed (err=%lu)",
                name, (unsigned long)GetLastError());
    *out_orig = 0;
    return 0;
  }

  site[0] = 0xe9;
  memcpy(site + 1, &rel32, sizeof(rel32));
  if (stolen_len > 5)
    memset(site + 5, 0x90, stolen_len - 5);

  FlushInstructionCache(GetCurrentProcess(), site, stolen_len);
  VirtualProtect(site, stolen_len, old_prot, &old_prot);
  g_opt_island_used += SJ_OPT_DETOUR_SLOT;
  return 1;
}

static void sj_opt_seal_island(void)
{
  DWORD old_prot = 0;
  if (g_opt_island && g_opt_island_used > 0) {
    VirtualProtect(g_opt_island, g_opt_island_cap, PAGE_EXECUTE_READ, &old_prot);
    FlushInstructionCache(GetCurrentProcess(), g_opt_island, g_opt_island_used);
  }
}

/* Note: Bullet physics (Opt 1 / Opt 9A), RM3 visibility short-circuit (Opt 2 /
   Opt 23), Matrix4x4 SSE2 (Opt 4), PostUpdateComponents (Opt 5 / Opt 30), and
   cSimulation::UpdateGC JIT budget reset (Opt 6) are unified in
   sj_dst_opt_win64_server.c via sj_dst_opt_win64_engine_init().
   This file installs ONLY client-only optimizations (Opt 3 NetPace+PhysDefer,
   Opt 7 BloomCull, Opt 8 UniformCache+BoneTrim) with zero hook overlap. */

#endif /* !SJ_BULLET_ADJ_UNIT_TEST */
