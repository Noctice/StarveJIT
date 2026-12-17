/*
** StarveJIT Windows x86-64 DST Client & Dedicated Server Injector (PLAT-2)
**
** Built as a non-destructive proxy `dbghelp.dll` placed in DST's `bin64/`
** directory (loaded via Wine/Proton per-app DllOverrides or native Windows
** search order). Forwards all 200 dbghelp.dll exports (including
** MiniDumpWriteDump) lazily to `%SystemRoot%\System32\dbghelp.dll`.
**
** Supports BOTH:
**   - dontstarve_steam_x64.exe (DST Client, build 765779)
**   - dontstarve_dedicated_server_nullrenderer_x64.exe (DST Server, build 765779)
**
** Safety guarantees:
**   1. Verifies PE TimeDateStamp + SizeOfImage + AddressOfEntryPoint of the
**      host executable before touching anything (no-ops cleanly in any other
**      process or unmatched DST build).
**   2. Verifies the exact 4-byte machine-code prologue of every single one of
**      the 111 hooked functions before patching a single byte.
**   3. Allocates a near trampoline island within +/-1.5GB of .text and patches
**      each 16-byte-aligned target with a 5-byte `jmp rel32` to a 16-byte
**      `jmp qword ptr [rip+0]; <abs64>` stub.
**   4. Preserves all Klei custom Lua 5.1 extensions:
**        - lua_setfuncsource / lua_getfuncsource
**        - luaL_checkboolean / luaL_optboolean
**        - Custom io (VFS + unsafedata/ write sandbox) & restricted os library
**        - Custom luaL_loadfile (VFS reader feeding hooked StarveJIT lua_load)
**        - Custom lua_gc(L, 8, flag) auto-GC toggle
**        - Custom debug.getsize (preserving exact +1 stack balance)
**        - Klei thread-local PCG32 PRNG (shared with WorldSim)
**   5. Supports environment toggles:
**        - STARVEJIT_DST_DISABLE=1    Bypass StarveJIT injection
**        - STARVEJIT_DST_JIT=0        Disable JIT compiler (interpreter mode)
**        - STARVEJIT_DST_OWN_ALLOC=0  Use DST's allocator instead of StarveJIT's (default: 1)
**        - STARVEJIT_DST_DEBUG=1      Verbose panic/pcall diagnostics
**        - STARVEJIT_DST_LOG=<path>   Override log file path
*/

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "sj_dst_bindings.h"
#include "sj_dst_plugins.h"
#include "sj_dst_opt_win64.h"
#include "sj_dst_opt_win64_server.h"
#include "sj_dst_win64_rvas.h"
#include "dbghelp_proxy.h"
#include "sj_reporter_win64.h"
#ifdef STARVEJIT_ORACLE_TRACE
#include "sj_dst_oracle_sj.h"
#define DST_WIN_RVA_LL_REQUIRE_CLI 0x49a580UL
#define DST_WIN_RVA_LL_REQUIRE_SRV 0x433710UL
#endif

/* --- Lazy-forwarding proxy for real system32\dbghelp.dll ----------------- */

void *g_dbghelp_procs[SJ_DBGHELP_NUM_EXPORTS] = { 0 };
static HMODULE volatile g_real_dbghelp = NULL;
static HMODULE g_self_module = NULL;

void *sj_resolve_dbghelp(uint32_t idx)
{
  HMODULE mod;
  FARPROC fn;

  if (idx >= SJ_DBGHELP_NUM_EXPORTS)
    return NULL;

  mod = (HMODULE)g_real_dbghelp;
  if (!mod) {
    char sysdir[MAX_PATH];
    char path[MAX_PATH + 32];
    UINT n = GetSystemDirectoryA(sysdir, (UINT)sizeof(sysdir));
    if (n == 0 || n >= sizeof(sysdir) - 16)
      return NULL;
    snprintf(path, sizeof(path), "%s\\dbghelp.dll", sysdir);
    HMODULE loaded = LoadLibraryA(path);
    if (!loaded)
      return NULL;
    if (loaded == g_self_module) {
      /* Guard against self-recursion if system32 resolves back to this proxy. */
      FreeLibrary(loaded);
      return NULL;
    }
    HMODULE prev = (HMODULE)InterlockedCompareExchangePointer(
        (PVOID volatile *)&g_real_dbghelp, loaded, NULL);
    if (prev != NULL) {
      FreeLibrary(loaded);
      mod = prev;
    } else {
      mod = loaded;
    }
  }

  fn = GetProcAddress(mod, g_dbghelp_names[idx]);
  if (fn) {
    HMODULE fn_mod = NULL;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)(uintptr_t)fn, &fn_mod) &&
        fn_mod == g_self_module) {
      return NULL;
    }
    InterlockedExchangePointer(&g_dbghelp_procs[idx], (PVOID)fn);
  }
  return (void *)fn;
}

/* --- Target binary profiles (DST build 765779, Windows x86-64) ----------- */

typedef struct DstProfile {
  const char *name;
  int is_client;
  uint32_t timestamp;
  uint32_t size_of_image;
  uint32_t entry_point;
  uintptr_t off_klei_srand;
  uintptr_t off_klei_rand;
  uintptr_t off_simlua_file;
  uintptr_t off_rdata;
  size_t    sz_rdata;
  uintptr_t off_lua_gc;
  uintptr_t off_updategc_collect_ret;
} DstProfile;

static const DstProfile g_profiles[] = {
  {
    "DST Client x64 (build 765779)",
    1,
    0x6b0f537aU,
    0x00773000U,
    0x004acb7cU,
    0x3d2b80UL,  /* klei_srand (PCG32 TLS) */
    0x3d29c0UL,  /* klei_rand  (PCG32 TLS) */
    0x4d5ab8UL,  /* simluaproxy.cpp literal */
    0x4ba000UL,  /* .rdata RVA */
    0x0eff4fUL,  /* .rdata VirtualSize */
    0x483da0UL,  /* lua_gc */
    0x10181bUL   /* cSimulation::UpdateGC LUA_GCCOLLECT return RVA */
  },
  {
    "DST Dedicated Server x64 (build 765779)",
    0,
    0x6b0f53a4U,
    0x006d4000U,
    0x0043a0acU,
    0x36b8b0UL,  /* klei_srand (PCG32 TLS) */
    0x36b6f0UL,  /* klei_rand  (PCG32 TLS) */
    0x45df30UL,  /* simluaproxy.cpp literal */
    0x447000UL,  /* .rdata RVA */
    0x0ccb07UL,  /* .rdata VirtualSize */
    0x41cf20UL,  /* lua_gc */
    0x0f3f9bUL   /* cSimulation::UpdateGC LUA_GCCOLLECT return RVA */
  }
};

static uintptr_t g_exe_base = 0;
static uintptr_t g_tramp_base = 0;
static size_t g_tramp_size = 0;
static const DstProfile *g_profile = NULL;
static const SjWin64EngineRvas *g_rvas = NULL;
static int g_dst_hooked = 0;
static int g_dst_debug = 0;
static lua_CFunction g_orig_panic = NULL;
static float g_dst_gc_budget_sec = 0.001f;
static int g_dst_gc_budget_armed = 0;
static uintptr_t g_updategc_collect_ret = 0;

/* --- Logging ------------------------------------------------------------- */

static void sj_log(const char *fmt, ...)
{
  char msg[1024];
  char line[1152];
  va_list ap;
  DWORD pid = GetCurrentProcessId();

  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);

  snprintf(line, sizeof(line), "[StarveJIT pid=%lu] %s\n",
           (unsigned long)pid, msg);

  fputs(line, stderr);
  fflush(stderr);
  OutputDebugStringA(line);

  {
    wchar_t path[1024];
    FILE *fp = sj_injector_log_path(path, 1024) ? _wfopen(path, L"ab") : NULL;
    if (fp) {
      fputs(line, fp);
      fclose(fp);
    }
  }
}

static void sj_plugin_log_cb(const char *msg)
{
  sj_log("%s", msg);
}

static void sj_win64_plugin_preload_cb(const char *plugin_id, const char *modname)
{
  (void)plugin_id;
  (void)modname;
  if (g_profile && g_profile->is_client)
    sj_dst_opt_win64_yield_draw_anim_frame();
}

static char g_sj_conflict_dlls[128] = { 0 };

/* Detect conflicting third-party proxy/injector DLLs placed directly inside
   <DST>\bin64\ (e.g. old 240FPS / HyperSmooth dinput8.dll, DontStarveLuaJIT2
   winmm.dll / Injector.dll, iphlpapi.dll, version.dll). Checks ONLY the game's
   own executable directory on disk so Windows System32 DLLs never match. */
static void sj_detect_local_bin64_conflicts(void)
{
  static const struct {
    const wchar_t *wname;
    const char *aname;
  } k_proxies[] = {
    { L"dinput8.dll",   "dinput8.dll" },
    { L"winmm.dll",     "winmm.dll" },
    { L"Injector.dll",  "Injector.dll" },
    { L"frida-gum.dll", "frida-gum.dll" },
    { L"iphlpapi.dll",  "iphlpapi.dll" },
    { L"version.dll",   "version.dll" },
  };
  wchar_t exe_dir[MAX_PATH];
  DWORD len = GetModuleFileNameW(NULL, exe_dir, MAX_PATH);
  wchar_t *sep = NULL;
  size_t i, pos = 0;

  g_sj_conflict_dlls[0] = '\0';
  if (len == 0 || len >= MAX_PATH)
    return;
  for (i = 0; i < len; i++) {
    if (exe_dir[i] == L'\\' || exe_dir[i] == L'/')
      sep = &exe_dir[i];
  }
  if (!sep)
    return;
  sep[1] = L'\0';

  for (i = 0; i < sizeof(k_proxies) / sizeof(k_proxies[0]); i++) {
    wchar_t cand[MAX_PATH];
    DWORD attr;
    if (_snwprintf(cand, MAX_PATH, L"%ls%ls", exe_dir, k_proxies[i].wname) < 0)
      continue;
    cand[MAX_PATH - 1] = L'\0';
    attr = GetFileAttributesW(cand);
    if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
      int n = snprintf(g_sj_conflict_dlls + pos, sizeof(g_sj_conflict_dlls) - pos,
                       "%s%s", pos ? ", " : "", k_proxies[i].aname);
      if (n > 0 && pos + (size_t)n < sizeof(g_sj_conflict_dlls))
        pos += (size_t)n;
    }
  }
  if (g_sj_conflict_dlls[0] != '\0') {
    sj_log("WARNING: conflicting local proxy DLL(s) detected in bin64 (%s) — "
           "bypassing colliding Win64 C++ engine/render detours for safety; "
           "please remove %s from bin64",
           g_sj_conflict_dlls, g_sj_conflict_dlls);
  }
}

static volatile LONG g_coload_luajit2_warned = 0;

/* Cold-path-only check for co-loaded DontStarveLuaJIT2 (Injector.dll /
   frida-gum.dll). Never called on any Lua/JIT hot path. */
static const char *sj_detect_coloaded_luajit2(void)
{
  if (GetModuleHandleA("Injector.dll") != NULL)
    return "Injector.dll";
  if (GetModuleHandleA("frida-gum.dll") != NULL)
    return "frida-gum.dll";
  return NULL;
}

static void sj_warn_if_coloaded_luajit2(const char *phase)
{
  const char *mod = sj_detect_coloaded_luajit2();
  if (mod && InterlockedCompareExchange(&g_coload_luajit2_warned, 1, 0) == 0) {
    sj_log("WARNING: co-loaded DontStarveLuaJIT2 detected (%s at %s) — "
           "running two LuaJIT injectors in the same process is unsupported; "
           "skipping StarveJIT plugin_main.lua dispatch to avoid double-executing plugins",
           mod, phase);
  }
}

static int sj_env_is_true(const char *name)
{
  const char *v = getenv(name);
  return (v && v[0] != '\0' && strcmp(v, "0") != 0);
}

static int sj_env_is_false(const char *name)
{
  const char *v = getenv(name);
  return (v && strcmp(v, "0") == 0);
}

/* --- Klei custom wrappers ------------------------------------------------ */

static void sj_build_win64_patches(int is_client, char *buf, size_t sz)
{
  if (sj_env_is_false("STARVEJIT_DST_ENGINE_OPT")) {
    snprintf(buf, sz, "disabled");
    return;
  }
  if (g_sj_conflict_dlls[0] != '\0') {
    snprintf(buf, sz, "bypassed_conflict(%.96s)", g_sj_conflict_dlls);
    return;
  }
  if (is_client) {
    int bullet = !sj_env_is_false("STARVEJIT_DST_BULLET_OPT");
    int vis = !sj_env_is_false("STARVEJIT_DST_CLIENT_VIS_OPT");
    int net = !sj_env_is_false("STARVEJIT_DST_CLIENT_NET_BUDGET_MS");
    snprintf(buf, sz, "%s%s%s%s%s",
             bullet ? "bullet" : "",
             (bullet && (vis || net)) ? "," : "",
             vis ? "client_vis" : "",
             (vis && net) ? "," : "",
             net ? "net_pacing" : "");
    if (!buf[0]) snprintf(buf, sz, "none");
  } else {
    snprintf(buf, sz, "win64_server_opts");
  }
}

static lua_State *sj_dst_newstate(lua_Alloc f, void *ud)
{
  lua_State *L = NULL;
  const char *jit_env = getenv("STARVEJIT_DST_JIT");
  int jit_on = !jit_env || strcmp(jit_env, "0") != 0;
  int own_alloc = !sj_env_is_false("STARVEJIT_DST_OWN_ALLOC");
  int auto_gc = sj_env_is_true("STARVEJIT_DST_AUTO_GC");
  char patches[128];
  sj_build_win64_patches(g_profile ? g_profile->is_client : 0, patches, sizeof(patches));
  sj_report_start(g_profile ? g_profile->is_client : 0, jit_on, own_alloc, auto_gc,
                  g_exe_base, (uintptr_t)g_self_module,
                  g_tramp_base, g_tramp_size, patches);

  if (g_dst_debug)
    sj_log("sj_dst_newstate(f=%p, ud=%p)", (void *)f, ud);

  if (own_alloc) {
    L = luaL_newstate();
  } else {
    L = lua_newstate(f, ud);
    if (!L) L = luaL_newstate();
  }

#ifdef STARVEJIT_HAS_TNEW_PRESIZE
  /* Trained sizes change pairs() order. Even a standalone benchmark
     environment override must not leak into a game state. */
  if (L) starvejit_set_tnew_presize(L, 0);
#endif
#ifdef STARVEJIT_HAS_DISALLOW_BYTECODE
  /* Mirror Klei DST's unconditional LoadHeader rejection of \x1b bytecode
     unless explicitly opted out via STARVEJIT_DST_ALLOW_BYTECODE=1. */
  if (L)
    starvejit_set_disallow_bytecode(L, !sj_env_is_true("STARVEJIT_DST_ALLOW_BYTECODE"));
#endif
#ifdef STARVEJIT_HAS_MSVCR90_STRTOD
  /* Mirror Vanilla Win64 DST's MSVCR90.dll strtod() parse-time rounding
     (STARVEJIT-62) via pure-C zero-dependency implementation. */
  if (L)
    starvejit_set_msvcr90_strtod(L, 1);
#endif
#ifdef STARVEJIT_HAS_RODATA_RANGE
  if (L && g_exe_base && g_profile)
    starvejit_set_rodata_range(L, g_exe_base + g_profile->off_rdata, g_profile->sz_rdata);
#endif
#ifdef STARVEJIT_HAS_DIRECT_CFUNC
  if (L && g_exe_base && g_profile)
    sj_dst_opt_win64_server_register_direct(L);
#endif

  if (L && !sj_env_is_true("STARVEJIT_DST_AUTO_GC")) {
    /* Mirror Klei's persistent L+0xc0 == 0 default (auto-GC disabled unless
       lua_gc(L, 8, 1) / -alternate_gc is requested). */
    starvejit_gc_set_auto(L, 0);
  }
  if (L && jit_env && strcmp(jit_env, "0") == 0) {
    luaJIT_setmode(L, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF);
  }
#ifdef STARVEJIT_ORACLE_TRACE
  sj_trace_on_newstate(L);
#endif
  if (g_dst_debug)
    sj_log("sj_dst_newstate -> L=%p", (void *)L);
  return L;
}

typedef const char *(*dst_geterror_fn)(void);

static int sj_dst_has_error(void)
{
  if (!g_exe_base || !g_rvas) return 0;
  return ((dst_geterror_fn)(g_exe_base + g_rvas->stdlib.lua_geterror))() != NULL;
}

static void sj_dst_prof_push(void *self, const char *name, const char *file, int line)
{
  unsigned char cat = (line == 198 && g_profile &&
                       file == (const char *)(g_exe_base + g_profile->off_simlua_file)) ? 1 : 0;
  (void)self;
  starvejit_profiler_zone_push(name, file, line, cat);
}

static void sj_dst_prof_pop(void *self)
{
  (void)self;
  starvejit_profiler_zone_pop();
}

/* Per-OS-thread C-call nesting depth guard matching PUC-Rio Lua 5.1
   LUAI_MAXCCALLS (200) + error-handler headroom (+25 = 225). Prevents
   recursive GLOBAL.pcall / GLOBAL.xpcall (including across coroutines)
   from exhausting Win64's 1 MiB C stack. Uses native Win32 TLS (zero
   libwinpthread dependency) and always restores depth before returning. */
#define SJ_DST_LUAI_MAXCCALLS     200u
#define SJ_DST_LUAI_MAXCCALLS_ERR (SJ_DST_LUAI_MAXCCALLS + (SJ_DST_LUAI_MAXCCALLS >> 3))

static DWORD g_pcall_depth_tls = TLS_OUT_OF_INDEXES;
static volatile LONG g_pcall_depth_fallback = 0;

static inline DWORD sj_pcall_depth_slot(void)
{
  DWORD slot = g_pcall_depth_tls;
  if (slot == TLS_OUT_OF_INDEXES) {
    DWORD alloc = TlsAlloc();
    if (alloc != TLS_OUT_OF_INDEXES) {
      DWORD prev = (DWORD)InterlockedCompareExchange(
          (LONG volatile *)&g_pcall_depth_tls, (LONG)alloc, (LONG)TLS_OUT_OF_INDEXES);
      if (prev != TLS_OUT_OF_INDEXES) {
        TlsFree(alloc);
        slot = prev;
      } else {
        slot = alloc;
      }
    }
  }
  return slot;
}

static inline uintptr_t sj_pcall_depth_get(void)
{
  DWORD slot = sj_pcall_depth_slot();
  if (slot != TLS_OUT_OF_INDEXES)
    return (uintptr_t)TlsGetValue(slot);
  return (uintptr_t)InterlockedCompareExchange(&g_pcall_depth_fallback, 0, 0);
}

static inline uintptr_t sj_pcall_depth_enter(void)
{
  DWORD slot = sj_pcall_depth_slot();
  if (slot != TLS_OUT_OF_INDEXES) {
    uintptr_t prev = (uintptr_t)TlsGetValue(slot);
    TlsSetValue(slot, (LPVOID)(prev + 1u));
    return prev;
  }
  return (uintptr_t)(InterlockedIncrement(&g_pcall_depth_fallback) - 1);
}

static inline void sj_pcall_depth_leave(uintptr_t prev)
{
  DWORD slot = g_pcall_depth_tls;
  if (slot != TLS_OUT_OF_INDEXES) {
    TlsSetValue(slot, (LPVOID)prev);
  } else {
    InterlockedDecrement(&g_pcall_depth_fallback);
  }
}

static int sj_dst_pcall_checked(lua_State *L, int nargs, int nresults, int errfunc)
{
  uintptr_t depth = sj_pcall_depth_get();
  uintptr_t prev;
  int rc;
#ifdef STARVEJIT_ORACLE_TRACE
  int tr_active = sj_oracle_is_active();
  int tr_depth = 0;
  int tr_saved_call = 0;
#endif
  if (depth >= SJ_DST_LUAI_MAXCCALLS_ERR) {
    int new_top = lua_gettop(L) - (nargs + 1);
    if (new_top < 0) new_top = 0;
    lua_settop(L, new_top);
    lua_pushliteral(L, "C stack overflow");
    return LUA_ERRERR;
  }
#ifdef STARVEJIT_ORACLE_TRACE
  if (tr_active) {
    sj_trace_ensure_hook(L);
    sj_trace_check_reentry(L, "lua_pcall");
    tr_depth = sj_oracle_tls_inc_pcall_depth();
    tr_saved_call = sj_oracle_tls_get_call_depth();
    if (sj_oracle_tls_enter_trace()) {
      sj_oracle_log_pcall_in(tr_depth, nargs, nresults, errfunc);
      sj_oracle_tls_leave_trace();
    }
  }
#endif
  prev = sj_pcall_depth_enter();
  starvejit_profiler_lua_enter(L);
  rc = lua_pcall(L, nargs, nresults, errfunc);
  starvejit_profiler_lua_leave(L);
  sj_pcall_depth_leave(prev);
  if (rc == 0 && sj_dst_has_error())
    rc = LUA_ERRRUN;
#ifdef STARVEJIT_ORACLE_TRACE
  if (tr_active) {
    if (rc != 0) {
      while (sj_oracle_tls_get_call_depth() > tr_saved_call)
        sj_oracle_tls_dec_call_depth();
    }
    if (sj_oracle_tls_enter_trace()) {
      int top_t = (L && lua_gettop(L) > 0) ? lua_type(L, -1) : SJ_ORACLE_TNONE;
      sj_oracle_log_pcall_out_ex((void *)L, &g_sj_trace_api,
                                 tr_depth, nargs, nresults, errfunc, rc,
                                 rc != 0 ? sj_trace_peek_err(L) : NULL, top_t);
      sj_oracle_tls_leave_trace();
    }
    sj_oracle_tls_dec_pcall_depth();
  }
#endif
  return rc;
}

static int sj_dst_load_hook(lua_State *L, lua_Reader reader, void *dt,
                            const char *chunkname)
{
#ifdef STARVEJIT_HAS_TNEW_PRESIZE
  if (L && chunkname && strstr(chunkname, "worldgen") != NULL)
    starvejit_set_tnew_presize(L, 0);
#endif
#ifdef STARVEJIT_ORACLE_TRACE
  int rc = sj_trace_lua_load_wrap(L, reader, dt, chunkname);
#else
  int rc = lua_load(L, reader, dt, chunkname);
#endif
  sj_telemetry_on_chunk_load(L);
  if (rc == 0 && sj_dst_has_error())
    rc = LUA_ERRRUN;
  return rc;
}

#ifndef STARVEJIT_ORACLE_TRACE
static int sj_dst_loadbuffer_hook(lua_State *L, const char *buff, size_t sz,
                                  const char *name)
{
  int rc = luaL_loadbuffer(L, buff, sz, name);
  sj_telemetry_on_chunk_load(L);
  return rc;
}

static int sj_dst_loadstring_hook(lua_State *L, const char *s)
{
  int rc = luaL_loadstring(L, s);
  sj_telemetry_on_chunk_load(L);
  return rc;
}
#endif

#ifdef STARVEJIT_HAS_DIRECT_REENTRY_CB
static void sj_direct_reentry_cb_win64(lua_State *L, void *retaddr)
{
  HMODULE mod = NULL;
  char mod_path[MAX_PATH];
  const char *mod_name = "<unknown>";
  if (retaddr &&
      GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                         GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         (LPCSTR)retaddr, &mod) && mod != NULL) {
    DWORD n = GetModuleFileNameA(mod, mod_path, (DWORD)sizeof(mod_path));
    if (n > 0 && n < sizeof(mod_path)) {
      const char *slash = strrchr(mod_path, '\\');
      const char *fslash = strrchr(mod_path, '/');
      if (fslash && (!slash || fslash > slash)) slash = fslash;
      mod_name = slash ? (slash + 1) : mod_path;
    }
    sj_log("WARNING [STARVEJIT-6S]: unexpected Lua C-API re-entry from Direct-Bridge leaf at %s+0x%llx (ra=%p, L=%p) — deferred trace flush armed",
           mod_name, (unsigned long long)((uintptr_t)retaddr - (uintptr_t)mod),
           retaddr, (void *)L);
  } else {
    sj_log("WARNING [STARVEJIT-6S]: unexpected Lua C-API re-entry from Direct-Bridge leaf at <unknown> (ra=%p, L=%p) — deferred trace flush armed",
           retaddr, (void *)L);
  }
  sj_telemetry_sync_lua(L);
}
#endif

static int sj_dst_lua_pcall(lua_State *L)
{
  int status;
  luaL_checkany(L, 1);
  if (sj_pcall_depth_get() >= SJ_DST_LUAI_MAXCCALLS) {
    lua_settop(L, 0);
    lua_pushboolean(L, 0);
    lua_pushliteral(L, "C stack overflow");
    return 2;
  }
  status = sj_dst_pcall_checked(L, lua_gettop(L) - 1, LUA_MULTRET, 0);
  lua_pushboolean(L, (status == 0));
  lua_insert(L, 1);
  return lua_gettop(L);
}

static int sj_dst_lua_xpcall(lua_State *L)
{
  int status;
  uintptr_t depth;
  luaL_checkany(L, 2);
  lua_settop(L, 2);
  depth = sj_pcall_depth_get();
  if (depth >= SJ_DST_LUAI_MAXCCALLS) {
    if (depth >= SJ_DST_LUAI_MAXCCALLS_ERR) {
      lua_settop(L, 0);
      lua_pushboolean(L, 0);
      lua_pushliteral(L, "error in error handling");
      return 2;
    }
    {
      uintptr_t prev;
      lua_pushvalue(L, 2); /* errfunc */
      lua_pushliteral(L, "C stack overflow");
      /* Invoke errfunc without sj_dst_has_error() override: Klei's
         debug.traceback (db_errorfb) unconditionally calls lua_seterror(), so
         sj_dst_pcall_checked() would flip rc=0 to LUA_ERRRUN and discard the
         traceback string with "error in error handling". */
      prev = sj_pcall_depth_enter();
      starvejit_profiler_lua_enter(L);
      status = lua_pcall(L, 1, 1, 0);
      starvejit_profiler_lua_leave(L);
      sj_pcall_depth_leave(prev);
    }
    if (status != 0) {
      lua_settop(L, 0);
      lua_pushboolean(L, 0);
      lua_pushliteral(L, "error in error handling");
      return 2;
    }
    lua_pushboolean(L, 0);
    lua_insert(L, -2);
    return 2;
  }
  lua_insert(L, 1);  /* put error function under function to be called */
  status = sj_dst_pcall_checked(L, 0, LUA_MULTRET, 1);
  lua_pushboolean(L, (status == 0));
  lua_replace(L, 1);
  return lua_gettop(L);
}

static void sj_dst_openlibs(lua_State *L)
{
  static const luaL_Reg sj_libs[] = {
    { LUA_TABLIBNAME,       luaopen_table },
    { LUA_STRLIBNAME,       luaopen_string },
    { LUA_MATHLIBNAME,      luaopen_math },
    { LUA_DBLIBNAME,        luaopen_debug },
    /* Omit luaopen_bit: Klei's native Luna<Bit> provides unsigned _G.bit;
       opening LuaJIT's signed bit would leak into package.loaded["bit"]. */
    { LUA_STARVEJITLIBNAME, luaopen_starvejit },
    { NULL, NULL }
  };
  const luaL_Reg *lib;
  lua_CFunction dst_open_io = (lua_CFunction)(g_exe_base + g_rvas->stdlib.luaopen_io);
  lua_CFunction dst_open_os = (lua_CFunction)(g_exe_base + g_rvas->stdlib.luaopen_os);
  lua_CFunction dst_open_package = (lua_CFunction)(g_exe_base + g_rvas->stdlib.luaopen_package);
  lua_CFunction dst_db_errorfb = (lua_CFunction)(g_exe_base + g_rvas->stdlib.db_errorfb);
  sj_dst_loadfile_fn dst_lual_loadfile = (sj_dst_loadfile_fn)(g_exe_base + g_rvas->stdlib.lual_loadfile);
  const char *jit_env = getenv("STARVEJIT_DST_JIT");

  if (g_dst_debug)
    sj_log("sj_dst_openlibs(L=%p)", (void *)L);

  lua_pushcfunction(L, luaopen_base);
  lua_pushliteral(L, "");
  lua_call(L, 1, 0);

  /* Open Klei's native package library so package.loaders[2] (loader_Lua) uses
     Klei's VFS and package.loadlib / C loaders keep DST's native DLL sandbox,
     then link package.preload to StarveJIT's registry _PRELOAD table. */
  lua_pushcfunction(L, dst_open_package);
  lua_pushliteral(L, LUA_LOADLIBNAME);
  lua_call(L, 1, 0);
  starvejit_dst_sync_package_preload(L);

  for (lib = sj_libs; lib->func; lib++) {
    lua_pushcfunction(L, lib->func);
    lua_pushstring(L, lib->name);
    lua_call(L, 1, 0);
  }

  /* Restore Klei's native debug.traceback (db_errorfb) which flags DST's engine
     error buffer, route pcall/xpcall through sj_dst_pcall_hook to mirror
     Klei's luaD_pcall error-flag check, and route dofile/loadfile through
     Klei's VFS luaL_loadfile (instead of raw C fopen). */
  lua_getfield(L, LUA_GLOBALSINDEX, LUA_DBLIBNAME);
  if (lua_istable(L, -1)) {
    lua_pushcfunction(L, dst_db_errorfb);
    lua_setfield(L, -2, "traceback");
  }
  lua_pop(L, 1);

  lua_pushcfunction(L, sj_dst_lua_pcall);
  lua_setfield(L, LUA_GLOBALSINDEX, "pcall");
  lua_pushcfunction(L, sj_dst_lua_xpcall);
  lua_setfield(L, LUA_GLOBALSINDEX, "xpcall");
  starvejit_dst_install_vfs_file_funcs(L, dst_lual_loadfile);
#ifdef STARVEJIT_ORACLE_TRACE
  sj_trace_install_openlibs_hooks(L);
#endif

  /* Open Klei's native sandboxed io and restricted os libraries on top of
     StarveJIT's hooked Lua 5.1 C API. */
  lua_pushcfunction(L, dst_open_io);
  lua_pushliteral(L, LUA_IOLIBNAME);
  lua_call(L, 1, 0);

  lua_pushcfunction(L, dst_open_os);
  lua_pushliteral(L, LUA_OSLIBNAME);
  lua_call(L, 1, 0);

  sj_warn_if_coloaded_luajit2("openlibs");
  if (g_sj_conflict_dlls[0] != '\0') {
    lua_getfield(L, LUA_GLOBALSINDEX, LUA_STARVEJITLIBNAME);
    if (lua_istable(L, -1)) {
      lua_pushstring(L, g_sj_conflict_dlls);
      lua_setfield(L, -2, "conflict_dlls");
    }
    lua_pop(L, 1);
  }
  sj_dst_plugins_set_preload_cb(sj_win64_plugin_preload_cb);
  sj_dst_plugins_init(L, g_profile ? g_profile->is_client : 0, sj_plugin_log_cb);

  if (jit_env && strcmp(jit_env, "0") == 0) {
    luaJIT_setmode(L, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF);
  }
#ifdef STARVEJIT_HAS_DIRECT_REENTRY_CB
  starvejit_set_direct_reentry_cb(L, sj_direct_reentry_cb_win64);
#endif
  sj_telemetry_set_lua_state_win64(L);
  sj_telemetry_sync_lua(L);

  if (g_dst_debug)
    sj_log("sj_dst_openlibs done");
}

static int sj_dst_panic_wrap(lua_State *L)
{
  int top = lua_gettop(L);
  const char *msg = (top > 0 && lua_type(L, -1) == LUA_TSTRING)
                      ? lua_tostring(L, -1) : NULL;
  sj_telemetry_record_panic(L, msg);
  if (g_dst_debug) {
    sj_log("PANIC: %s (top=%d)", msg ? msg : "(non-string)", top);
  }
  if (g_orig_panic)
    return g_orig_panic(L);
  return 0;
}

static lua_CFunction sj_dst_atpanic_hook(lua_State *L, lua_CFunction panicf)
{
  lua_CFunction prev = g_orig_panic;
  if (panicf != sj_dst_panic_wrap)
    g_orig_panic = panicf;
  lua_atpanic(L, sj_dst_panic_wrap);
  return prev;
}

static int sj_dst_pcall_hook(lua_State *L, int nargs, int nresults, int errfunc)
{
  int rc = sj_dst_pcall_checked(L, nargs, nresults, errfunc);
  if (rc != 0 && g_dst_debug) {
    const char *msg = (lua_gettop(L) > 0 && lua_type(L, -1) == LUA_TSTRING)
                        ? lua_tostring(L, -1) : NULL;
    sj_log("lua_pcall failed rc=%d err=%s", rc, msg ? msg : "(non-string)");
  }
  return rc;
}

static void sj_dst_lua_close(lua_State *L)
{
#ifdef STARVEJIT_ORACLE_TRACE
  sj_oracle_flush();
#endif
  if (g_profile) {
    if (g_profile->is_client)
      sj_dst_opt_win64_on_lua_close(L);
    sj_dst_opt_win64_server_on_lua_close(L);
  }
  sj_telemetry_clear_lua_state_win64(L);
  lua_close(L);
}

static void sj_dst_set_gc_time_budget(float budget_sec)
{
  g_dst_gc_budget_sec = budget_sec;
  g_dst_gc_budget_armed = 1;
}

static __attribute__((noinline)) int sj_dst_gc(lua_State *L, int what, int data)
{
  uintptr_t ret_addr = (uintptr_t)__builtin_return_address(0);
  int rc;
  sj_telemetry_on_gc_tick(L);
  /* Klei extension: what == 8 toggles persistent automatic GC gate (L+0xc0). */
  if (what == 8) {
    starvejit_gc_set_auto(L, data ? 1 : 0);
    rc = 0;
  } else if (what == LUA_GCSTEP && data == 0 && g_dst_gc_budget_armed) {
    float budget = g_dst_gc_budget_sec;
    g_dst_gc_budget_armed = 0;
    rc = starvejit_gc_step_budget(L, budget);
  } else if (what == LUA_GCCOLLECT && g_updategc_collect_ret &&
             ret_addr == g_updategc_collect_ret &&
             starvejit_gc_update_collect_guard(L, g_dst_gc_budget_sec)) {
    rc = 0;
  } else {
    rc = lua_gc(L, what, data);
  }
#ifdef STARVEJIT_ORACLE_TRACE
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_compat_gc(what, data, rc);
    sj_oracle_tls_leave_trace();
  }
#endif
  return rc;
}

static const char SJ_IO_SANDBOX_KEY = 0;

static int sj_dst_is_io_sandboxed(lua_State *L)
{
  int res = 1;  /* Default: enforce DST's unsafedata/ write sandbox. */
  if (!L) return 1;
  lua_pushlightuserdata(L, (void *)&SJ_IO_SANDBOX_KEY);
  lua_rawget(L, LUA_REGISTRYINDEX);
  if (lua_isboolean(L, -1))
    res = lua_toboolean(L, -1);
  lua_pop(L, 1);
  return res;
}

static void sj_dst_set_io_sandboxed(lua_State *L, int enabled)
{
  if (!L) return;
  lua_pushlightuserdata(L, (void *)&SJ_IO_SANDBOX_KEY);
  lua_pushboolean(L, enabled ? 1 : 0);
  lua_rawset(L, LUA_REGISTRYINDEX);
}

/* StarveJIT-safe replacement for DST's debug.getsize(val) helper,
   which otherwise inspects PUC-Rio Lua 5.1 internal TValue/Table structs. */
static int l_sj_debug_getsize(lua_State *L)
{
  int t = lua_type(L, 1);
  size_t sz = 0;
  if (t == LUA_TSTRING) {
    size_t len = 0;
    lua_tolstring(L, 1, &len);
    sz = 24 + len + 1;
  } else if (t == LUA_TTABLE) {
    sz = 64 + lua_objlen(L, 1) * 8;
  } else if (t == LUA_TUSERDATA) {
    sz = 48 + lua_objlen(L, 1);
  } else if (t == LUA_TFUNCTION) {
    sz = 48;
  } else if (t == LUA_TTHREAD) {
    sz = 128;
  }
  lua_pushinteger(L, (lua_Integer)sz);
  return 1;
}

static void sj_dst_register_debug_getsize(lua_State *L)
{
  lua_getfield(L, LUA_GLOBALSINDEX, "debug");
  if (lua_istable(L, -1)) {
    lua_pushcfunction(L, l_sj_debug_getsize);
    lua_setfield(L, -2, "getsize");
  }
  /* NOTE: DST's original helper (0x139940 client / 0x129010 server) pushes
     `debug` and an unused table, sets debug.getsize, and pops only 1 item,
     leaving `debug` (+1) on the stack to balance a matching pop in the caller.
     Preserve exact stack balance! */
}

/* --- Verified 111-entry hook table (Client + Server build 765779) --------
**
** Note: lua_gethook and lua_gethookcount are intentionally omitted because
** MSVC /OPT:ICF folded them with unrelated C++ member getters in the binary,
** and DST C++ never calls either function (debug.gethook is supplied directly
** by StarveJIT's luaopen_debug).
*/

typedef struct WinHookEntry {
  uintptr_t client_rva;
  uintptr_t server_rva;
  uint8_t sig[4];
  void *target;
  const char *name;
} WinHookEntry;

static const WinHookEntry g_hooks_765779[] = {
  /* DST C++ helpers touching PUC-Rio Lua 5.1 internals */
  { 0x129f80, 0x11cec0, {0x88, 0x91, 0xc1, 0x00}, (void *)sj_dst_set_io_sandboxed,       "dst_set_io_sandboxed" },
  { 0x139940, 0x129010, {0x40, 0x53, 0x48, 0x83}, (void *)sj_dst_register_debug_getsize, "dst_register_debug_getsize" },

  /* DST native C++ cProfiler::Push / cProfiler::Pop (also covers cScopedProfile & TheSim:ProfilerPush/Pop) */
  { 0x3cb200, 0x364700, {0x40, 0x55, 0x56, 0x41}, (void *)sj_dst_prof_push,              "dst_profiler_push" },
  { 0x3cb410, 0x364910, {0x40, 0x57, 0x48, 0x83}, (void *)sj_dst_prof_pop,               "dst_profiler_pop" },

  /* lapi.obj */
  { 0x482b00, 0x41bc80, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_checkstack,        "lua_checkstack" },
  { 0x482ba0, 0x41bd20, {0x4c, 0x8b, 0xda, 0x4c}, (void *)lua_xmove,             "lua_xmove" },
  { 0x482c10, 0x41bd90, {0x4c, 0x8b, 0x41, 0x20}, (void *)sj_dst_atpanic_hook,   "lua_atpanic" },
  { 0x482c30, 0x41bdb0, {0x40, 0x53, 0x48, 0x83}, (void *)lua_newthread,         "lua_newthread" },
  { 0x482c80, 0x41be00, {0x48, 0x8b, 0x41, 0x10}, (void *)lua_gettop,            "lua_gettop" },
  { 0x482c90, 0x41be10, {0x4c, 0x8b, 0xc1, 0x85}, (void *)lua_settop,            "lua_settop" },
  { 0x482cf0, 0x41be70, {0x48, 0x83, 0xec, 0x28}, (void *)lua_remove,            "lua_remove" },
  { 0x482d40, 0x41bec0, {0x48, 0x83, 0xec, 0x28}, (void *)lua_insert,            "lua_insert" },
  { 0x482da0, 0x41bf20, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_replace,           "lua_replace" },
  { 0x482e70, 0x41bff0, {0x48, 0x83, 0xec, 0x28}, (void *)lua_pushvalue,         "lua_pushvalue" },
  { 0x482ea0, 0x41c020, {0x48, 0x83, 0xec, 0x28}, (void *)lua_type,              "lua_type" },
  { 0x482ed0, 0x41c050, {0x83, 0xfa, 0xff, 0x75}, (void *)lua_typename,          "lua_typename" },
  { 0x482ef0, 0x41c070, {0x48, 0x83, 0xec, 0x28}, (void *)lua_iscfunction,       "lua_iscfunction" },
  { 0x482f20, 0x41c0a0, {0x48, 0x83, 0xec, 0x38}, (void *)lua_isnumber,          "lua_isnumber" },
  { 0x482f50, 0x41c0d0, {0x48, 0x83, 0xec, 0x28}, (void *)lua_isstring,          "lua_isstring" },
  { 0x482f90, 0x41c110, {0x40, 0x53, 0x48, 0x83}, (void *)lua_rawequal,          "lua_rawequal" },
  { 0x482fe0, 0x41c160, {0x40, 0x53, 0x48, 0x83}, (void *)lua_equal,             "lua_equal" },
  { 0x483040, 0x41c1c0, {0x40, 0x53, 0x48, 0x83}, (void *)lua_lessthan,          "lua_lessthan" },
  { 0x483090, 0x41c210, {0x48, 0x83, 0xec, 0x38}, (void *)lua_tonumber,          "lua_tonumber" },
  { 0x4830d0, 0x41c250, {0x48, 0x83, 0xec, 0x38}, (void *)lua_tointeger,         "lua_tointeger" },
  { 0x483100, 0x41c280, {0x48, 0x83, 0xec, 0x28}, (void *)lua_toboolean,         "lua_toboolean" },
  { 0x483130, 0x41c2b0, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_tolstring,         "lua_tolstring" },
  { 0x4831e0, 0x41c360, {0x40, 0x53, 0x48, 0x83}, (void *)lua_objlen,            "lua_objlen" },
  { 0x483260, 0x41c3e0, {0x48, 0x83, 0xec, 0x28}, (void *)lua_tocfunction,       "lua_tocfunction" },
  { 0x483290, 0x41c410, {0x48, 0x83, 0xec, 0x28}, (void *)lua_touserdata,        "lua_touserdata" },
  { 0x4832d0, 0x41c450, {0x48, 0x83, 0xec, 0x28}, (void *)lua_tothread,          "lua_tothread" },
  { 0x4832f0, 0x41c470, {0x48, 0x83, 0xec, 0x28}, (void *)lua_topointer,         "lua_topointer" },
  { 0x483360, 0x41c4e0, {0x48, 0x8b, 0x41, 0x10}, (void *)lua_pushnil,           "lua_pushnil" },
  { 0x483380, 0x41c500, {0x48, 0x8b, 0x41, 0x10}, (void *)lua_pushnumber,        "lua_pushnumber" },
  { 0x4833a0, 0x41c520, {0x48, 0x8b, 0x41, 0x10}, (void *)lua_pushinteger,       "lua_pushinteger" },
  { 0x4833c0, 0x41c540, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_pushlstring,       "lua_pushlstring" },
  { 0x483430, 0x41c5b0, {0x48, 0x83, 0xec, 0x28}, (void *)lua_pushstring,        "lua_pushstring" },
  { 0x483480, 0x41c600, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_pushvfstring,      "lua_pushvfstring" },
  { 0x4834e0, 0x41c660, {0x48, 0x89, 0x54, 0x24}, (void *)lua_pushfstring,       "lua_pushfstring" },
  { 0x483530, 0x41c6b0, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_pushcclosure,      "lua_pushcclosure" },
  { 0x483610, 0x41c790, {0x4c, 0x8b, 0x41, 0x10}, (void *)lua_pushboolean,       "lua_pushboolean" },
  { 0x483630, 0x41c7b0, {0x48, 0x8b, 0x41, 0x10}, (void *)lua_pushlightuserdata, "lua_pushlightuserdata" },
  { 0x483650, 0x41c7d0, {0x48, 0x8b, 0x41, 0x10}, (void *)lua_pushthread,        "lua_pushthread" },
  { 0x483680, 0x41c800, {0x48, 0x83, 0xec, 0x28}, (void *)lua_gettable,          "lua_gettable" },
#ifdef STARVEJIT_ORACLE_TRACE
  { 0x4836b0, 0x41c830, {0x48, 0x89, 0x5c, 0x24}, (void *)sj_trace_lua_getfield, "lua_getfield" },
#else
  { 0x4836b0, 0x41c830, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_getfield,          "lua_getfield" },
#endif
  { 0x483720, 0x41c8a0, {0x40, 0x53, 0x48, 0x83}, (void *)lua_rawget,            "lua_rawget" },
  { 0x483760, 0x41c8e0, {0x40, 0x53, 0x48, 0x83}, (void *)lua_rawgeti,           "lua_rawgeti" },
  { 0x4837a0, 0x41c920, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_createtable,       "lua_createtable" },
#ifdef STARVEJIT_ORACLE_TRACE
  { 0x483810, 0x41c990, {0x48, 0x83, 0xec, 0x28}, (void *)sj_trace_lua_getmetatable, "lua_getmetatable" },
  { 0x483870, 0x41c9f0, {0x48, 0x83, 0xec, 0x28}, (void *)sj_trace_lua_getfenv,      "lua_getfenv" },
#else
  { 0x483810, 0x41c990, {0x48, 0x83, 0xec, 0x28}, (void *)lua_getmetatable,      "lua_getmetatable" },
  { 0x483870, 0x41c9f0, {0x48, 0x83, 0xec, 0x28}, (void *)lua_getfenv,           "lua_getfenv" },
#endif
  { 0x4838f0, 0x41ca70, {0x40, 0x53, 0x48, 0x83}, (void *)lua_settable,          "lua_settable" },
#ifdef STARVEJIT_ORACLE_TRACE
  { 0x483920, 0x41caa0, {0x48, 0x89, 0x5c, 0x24}, (void *)sj_trace_lua_setfield, "lua_setfield" },
#else
  { 0x483920, 0x41caa0, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_setfield,          "lua_setfield" },
#endif
  { 0x4839a0, 0x41cb20, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_rawset,            "lua_rawset" },
  { 0x483a20, 0x41cba0, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_rawseti,           "lua_rawseti" },
#ifdef STARVEJIT_ORACLE_TRACE
  { 0x483aa0, 0x41cc20, {0x40, 0x53, 0x48, 0x83}, (void *)sj_trace_lua_setmetatable, "lua_setmetatable" },
  { 0x483b60, 0x41cce0, {0x48, 0x89, 0x5c, 0x24}, (void *)sj_trace_lua_setfenv,      "lua_setfenv" },
  { 0x483c00, 0x41cd80, {0x48, 0x89, 0x5c, 0x24}, (void *)sj_trace_lua_call,         "lua_call" },
#else
  { 0x483aa0, 0x41cc20, {0x40, 0x53, 0x48, 0x83}, (void *)lua_setmetatable,      "lua_setmetatable" },
  { 0x483b60, 0x41cce0, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_setfenv,           "lua_setfenv" },
  { 0x483c00, 0x41cd80, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_call,              "lua_call" },
#endif
  { 0x483c60, 0x41cde0, {0x48, 0x89, 0x5c, 0x24}, (void *)sj_dst_pcall_hook,     "lua_pcall" },
  { 0x483cf0, 0x41ce70, {0x48, 0x89, 0x5c, 0x24}, (void *)sj_dst_load_hook,      "lua_load" },
#ifdef STARVEJIT_ORACLE_TRACE
  { 0x483d40, 0x41cec0, {0x48, 0x83, 0xec, 0x38}, (void *)sj_trace_lua_dump,     "lua_dump" },
#else
  { 0x483d40, 0x41cec0, {0x48, 0x83, 0xec, 0x38}, (void *)lua_dump,              "lua_dump" },
#endif
  { 0x483d90, 0x41cf10, {0x0f, 0xb6, 0x41, 0x0a}, (void *)lua_status,            "lua_status" },
  { 0x483da0, 0x41cf20, {0x48, 0x89, 0x5c, 0x24}, (void *)sj_dst_gc,             "lua_gc" },
#ifdef STARVEJIT_ORACLE_TRACE
  { 0x483f60, 0x41d0e0, {0x48, 0x83, 0xec, 0x28}, (void *)sj_trace_lua_error,    "lua_error" },
#else
  { 0x483f60, 0x41d0e0, {0x48, 0x83, 0xec, 0x28}, (void *)lua_error,             "lua_error" },
#endif
  { 0x483f70, 0x41d0f0, {0x40, 0x53, 0x48, 0x83}, (void *)lua_next,              "lua_next" },
  { 0x483fb0, 0x41d130, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_concat,            "lua_concat" },
  { 0x484050, 0x41d1d0, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_newuserdata,       "lua_newuserdata" },
  { 0x4840d0, 0x41d250, {0x48, 0x83, 0xec, 0x28}, (void *)lua_getupvalue,        "lua_getupvalue" },
  { 0x484160, 0x41d2e0, {0x40, 0x57, 0x48, 0x83}, (void *)lua_setupvalue,        "lua_setupvalue" },
  { 0x4842d0, 0x41d450, {0x48, 0x89, 0x5c, 0x24}, (void *)starvejit_setfuncsource, "lua_setfuncsource" },
  { 0x484340, 0x41d4c0, {0x48, 0x83, 0xec, 0x28}, (void *)starvejit_getfuncsource, "lua_getfuncsource" },

  /* lauxlib.obj (excluding Klei's VFS luaL_loadfile and static tag_error) */
  { 0x484380, 0x41d500, {0x40, 0x53, 0x48, 0x81}, (void *)luaL_where,            "luaL_where" },
#ifdef STARVEJIT_ORACLE_TRACE
  { 0x484410, 0x41d590, {0x48, 0x89, 0x54, 0x24}, (void *)sj_trace_lual_error,   "luaL_error" },
#else
  { 0x484410, 0x41d590, {0x48, 0x89, 0x54, 0x24}, (void *)luaL_error,            "luaL_error" },
#endif
  { 0x484470, 0x41d5f0, {0x48, 0x89, 0x5c, 0x24}, (void *)luaL_newmetatable,     "luaL_newmetatable" },
  { 0x4844f0, 0x41d670, {0x48, 0x89, 0x5c, 0x24}, (void *)luaL_checkstack,       "luaL_checkstack" },
  { 0x484530, 0x41d6b0, {0x48, 0x89, 0x5c, 0x24}, (void *)luaL_getmetafield,     "luaL_getmetafield" },
  { 0x4845b0, 0x41d730, {0x48, 0x89, 0x5c, 0x24}, (void *)luaL_callmeta,         "luaL_callmeta" },
  { 0x484630, 0x41d7b0, {0x48, 0x89, 0x5c, 0x24}, (void *)luaL_findtable,        "luaL_findtable" },
  { 0x484810, 0x41d990, {0x40, 0x57, 0x48, 0x83}, (void *)luaL_prepbuffer,       "luaL_prepbuffer" },
  { 0x484870, 0x41d9f0, {0x4d, 0x85, 0xc0, 0x0f}, (void *)luaL_addlstring,       "luaL_addlstring" },
  { 0x484910, 0x41da90, {0x40, 0x57, 0x48, 0x83}, (void *)luaL_pushresult,       "luaL_pushresult" },
  { 0x484960, 0x41dae0, {0x48, 0x89, 0x74, 0x24}, (void *)luaL_addvalue,         "luaL_addvalue" },
  { 0x484a20, 0x41dba0, {0x48, 0x8d, 0x42, 0x18}, (void *)luaL_buffinit,         "luaL_buffinit" },
  { 0x484a40, 0x41dbc0, {0x48, 0x89, 0x5c, 0x24}, (void *)luaL_ref,              "luaL_ref" },
  { 0x484b10, 0x41dc90, {0x45, 0x85, 0xc0, 0x78}, (void *)luaL_unref,            "luaL_unref" },
#ifdef STARVEJIT_ORACLE_TRACE
  { 0x484ee0, 0x41e060, {0x48, 0x83, 0xec, 0x38}, (void *)sj_trace_lual_loadbuffer, "luaL_loadbuffer" },
  { 0x484f10, 0x41e090, {0x40, 0x57, 0x48, 0x83}, (void *)sj_trace_lual_loadstring, "luaL_loadstring" },
#else
  { 0x484ee0, 0x41e060, {0x48, 0x83, 0xec, 0x38}, (void *)sj_dst_loadbuffer_hook,  "luaL_loadbuffer" },
  { 0x484f10, 0x41e090, {0x40, 0x57, 0x48, 0x83}, (void *)sj_dst_loadstring_hook,  "luaL_loadstring" },
#endif
  { 0x484f60, 0x41e0e0, {0x40, 0x53, 0x55, 0x41}, (void *)luaL_argerror,         "luaL_argerror" },
  { 0x4850e0, 0x41e260, {0x48, 0x89, 0x5c, 0x24}, (void *)luaL_checkudata,       "luaL_checkudata" },
  { 0x4851a0, 0x41e320, {0x48, 0x89, 0x5c, 0x24}, (void *)luaL_checktype,        "luaL_checktype" },
  { 0x4851e0, 0x41e360, {0x48, 0x89, 0x5c, 0x24}, (void *)luaL_checkany,         "luaL_checkany" },
  { 0x485220, 0x41e3a0, {0x48, 0x89, 0x6c, 0x24}, (void *)luaL_checklstring,     "luaL_checklstring" },
  { 0x4852b0, 0x41e430, {0x48, 0x89, 0x5c, 0x24}, (void *)luaL_optlstring,       "luaL_optlstring" },
  { 0x485330, 0x41e4b0, {0x48, 0x89, 0x5c, 0x24}, (void *)luaL_checknumber,      "luaL_checknumber" },
  { 0x485390, 0x41e510, {0x48, 0x89, 0x5c, 0x24}, (void *)luaL_optnumber,        "luaL_optnumber" },
  { 0x485400, 0x41e580, {0x48, 0x89, 0x5c, 0x24}, (void *)luaL_checkinteger,     "luaL_checkinteger" },
  { 0x485450, 0x41e5d0, {0x48, 0x89, 0x74, 0x24}, (void *)starvejit_dst_checkboolean, "luaL_checkboolean" },
  { 0x4854d0, 0x41e650, {0x48, 0x89, 0x5c, 0x24}, (void *)starvejit_dst_optboolean,   "luaL_optboolean" },
  { 0x485520, 0x41e6a0, {0x48, 0x89, 0x5c, 0x24}, (void *)luaL_optinteger,       "luaL_optinteger" },
  { 0x485590, 0x41e710, {0x48, 0x89, 0x5c, 0x24}, (void *)luaL_openlib,          "luaL_openlib" },
  { 0x485710, 0x41e890, {0x4c, 0x8b, 0xdc, 0x48}, (void *)luaL_gsub,             "luaL_gsub" },
  { 0x485b70, 0x41ecf0, {0x48, 0x89, 0x5c, 0x24}, (void *)luaL_checkoption,      "luaL_checkoption" },
  { 0x485c30, 0x41edb0, {0x45, 0x33, 0xc9, 0xe9}, (void *)luaL_register,         "luaL_register" },

  /* lgc.obj */
  { 0x486fc0, 0x420150, {0xf3, 0x0f, 0x11, 0x05}, (void *)sj_dst_set_gc_time_budget, "lua_set_gc_time_budget" },

  /* ldebug.obj */
  { 0x485c90, 0x41ee10, {0x41, 0x8b, 0xc0, 0x48}, (void *)lua_sethook,           "lua_sethook" },
  { 0x485cd0, 0x41ee50, {0x0f, 0xb6, 0x41, 0x64}, (void *)lua_gethookmask,       "lua_gethookmask" },
  { 0x485ce0, 0x41ee70, {0x4c, 0x8b, 0x49, 0x28}, (void *)lua_getstack,          "lua_getstack" },
  { 0x485e10, 0x41efa0, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_getlocal,          "lua_getlocal" },
  { 0x485e80, 0x41f010, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_setlocal,          "lua_setlocal" },
  { 0x486d40, 0x41fed0, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_getinfo,           "lua_getinfo" },

  /* ldo.obj */
  { 0x489390, 0x422520, {0x48, 0x89, 0x5c, 0x24}, (void *)lua_yield,             "lua_yield" },
#ifdef STARVEJIT_ORACLE_TRACE
  { 0x489ac0, 0x422c50, {0x40, 0x53, 0x48, 0x83}, (void *)sj_trace_lua_resume,   "lua_resume" },
#else
  { 0x489ac0, 0x422c50, {0x40, 0x53, 0x48, 0x83}, (void *)lua_resume,            "lua_resume" },
#endif

  /* lstate.obj & linit.obj */
  { 0x48a060, 0x4231f0, {0x48, 0x89, 0x5c, 0x24}, (void *)sj_dst_newstate,       "lua_newstate" },
  { 0x48a240, 0x4233d0, {0x48, 0x89, 0x5c, 0x24}, (void *)sj_dst_lua_close,      "lua_close" },
  { 0x48a2d0, 0x423460, {0x8a, 0x81, 0xc1, 0x00}, (void *)sj_dst_is_io_sandboxed,"lua_is_io_sandboxed" },
  { 0x48a2e0, 0x423470, {0x48, 0x89, 0x5c, 0x24}, (void *)sj_dst_openlibs,       "luaL_openlibs" }
};

/* --- PE matching & near trampoline allocation ---------------------------- */

static const DstProfile *match_host_pe(uintptr_t base)
{
  const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
  const IMAGE_NT_HEADERS64 *nt;
  size_t i;

  if (!dos || dos->e_magic != IMAGE_DOS_SIGNATURE)
    return NULL;
  nt = (const IMAGE_NT_HEADERS64 *)(base + (uintptr_t)dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE ||
      nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64)
    return NULL;

  for (i = 0; i < sizeof(g_profiles) / sizeof(g_profiles[0]); i++) {
    if (nt->FileHeader.TimeDateStamp == g_profiles[i].timestamp &&
        nt->OptionalHeader.SizeOfImage == g_profiles[i].size_of_image &&
        nt->OptionalHeader.AddressOfEntryPoint == g_profiles[i].entry_point) {
      return &g_profiles[i];
    }
  }
  return NULL;
}

static uint8_t *alloc_near_trampoline(uintptr_t near_addr, size_t sz)
{
  SYSTEM_INFO si;
  uintptr_t gran, map_sz, off;
  const uintptr_t max_off = 0x60000000UL;  /* +/- 1.5 GB */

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
      if (VirtualQuery((LPCVOID)cand, &mbi, sizeof(mbi)) == 0)
        continue;
      if (mbi.State != MEM_FREE)
        continue;
      if (mbi.RegionSize < map_sz)
        continue;

      void *mem = VirtualAlloc((LPVOID)cand, map_sz,
                               MEM_RESERVE | MEM_COMMIT,
                               PAGE_EXECUTE_READWRITE);
      if (!mem)
        continue;
      intptr_t diff = (intptr_t)((uintptr_t)mem - near_addr);
      if (diff >= -0x70000000LL && diff <= 0x70000000LL) {
        return (uint8_t *)mem;
      }
      VirtualFree(mem, 0, MEM_RELEASE);
    }
  }
  return NULL;
}

static void starvejit_dst_inject_init(void)
{
  HMODULE hExe;
  const DstProfile *prof;
  size_t nhooks = sizeof(g_hooks_765779) / sizeof(g_hooks_765779[0]);
  uint8_t *tramp;
  DWORD old_prot = 0;
  size_t i;

  if (sj_env_is_true("STARVEJIT_DST_DISABLE")) {
    sj_log("Bypassed (STARVEJIT_DST_DISABLE)");
    return;
  }

  hExe = GetModuleHandleA(NULL);
  if (!hExe)
    return;

  g_exe_base = (uintptr_t)hExe;
  prof = match_host_pe(g_exe_base);
  if (!prof) {
    /* Not a matched DST binary (e.g., CrashReporter.exe or other process). */
    return;
  }
  g_profile = prof;
  g_rvas = sj_dst_win64_rvas_for_timestamp(prof->timestamp, prof->is_client);
  if (!g_rvas) {
    sj_log("Abort inject (%s): missing Win64 RVA profile", prof->name);
    g_exe_base = 0; g_profile = NULL;
    return;
  }

  /* 1. Verify exact machine-code prologues for Klei stdlib/VFS entrypoints and
        EVERY hook site before modifying anything. */
  {
    typedef struct StdlibSigCheck {
      const char *name;
      uintptr_t rva;
      uint8_t sig[4];
      size_t len;
    } StdlibSigCheck;
    const StdlibSigCheck checks[6] = {
      { "stdlib.luaopen_io",      g_rvas->stdlib.luaopen_io,      {0x48, 0x89, 0x5c, 0x24}, 4 },
      { "stdlib.luaopen_os",      g_rvas->stdlib.luaopen_os,      {0x48, 0x83, 0xec, 0x28}, 4 },
      { "stdlib.luaopen_package", g_rvas->stdlib.luaopen_package, {0x48, 0x89, 0x5c, 0x24}, 4 },
      { "stdlib.db_errorfb",      g_rvas->stdlib.db_errorfb,      {0x48, 0x89, 0x5c, 0x24}, 4 },
      { "stdlib.lua_geterror",    g_rvas->stdlib.lua_geterror,    {0x48, 0x8b, 0x05, 0x00}, 3 },
      { "stdlib.lual_loadfile",   g_rvas->stdlib.lual_loadfile,   {0x40, 0x53, 0x56, 0x57}, 4 }
    };
    for (i = 0; i < 6; i++) {
      const uint8_t *p = (const uint8_t *)(g_exe_base + checks[i].rva);
      if (memcmp(p, checks[i].sig, checks[i].len) != 0) {
        sj_log("Abort inject (%s): unexpected prologue at %s (rva=0x%llx got %02x %02x %02x %02x)",
               prof->name, checks[i].name, (unsigned long long)checks[i].rva,
               p[0], p[1], p[2], p[3]);
        g_exe_base = 0; g_profile = NULL; g_rvas = NULL;
        return;
      }
    }
  }
  for (i = 0; i < nhooks; i++) {
    uintptr_t rva = prof->is_client ? g_hooks_765779[i].client_rva
                                    : g_hooks_765779[i].server_rva;
    const uint8_t *p = (const uint8_t *)(g_exe_base + rva);
    if (memcmp(p, g_hooks_765779[i].sig, 4) != 0) {
      sj_log("Abort inject (%s): unexpected prologue at %s (rva=0x%llx got %02x %02x %02x %02x)",
             prof->name, g_hooks_765779[i].name, (unsigned long long)rva,
             p[0], p[1], p[2], p[3]);
      g_exe_base = 0; g_profile = NULL; g_rvas = NULL;
      return;
    }
  }

  /* 2. Allocate near trampoline island within +/-1.5GB of .text. */
  tramp = alloc_near_trampoline(g_exe_base + 0x420000UL, nhooks * 16);
  if (!tramp) {
    sj_log("Abort inject (%s): failed to VirtualAlloc near trampoline", prof->name);
    return;
  }

  /* 2b. Verify every rel32 displacement is in range and build trampoline stubs
         BEFORE modifying a single byte in the host executable. */
  for (i = 0; i < nhooks; i++) {
    uintptr_t rva = prof->is_client ? g_hooks_765779[i].client_rva
                                    : g_hooks_765779[i].server_rva;
    uint8_t *site = (uint8_t *)(g_exe_base + rva);
    uint8_t *stub = tramp + i * 16;
    uintptr_t target = (uintptr_t)g_hooks_765779[i].target;
    intptr_t rel = (intptr_t)(stub - (site + 5));

    if (rel < INT32_MIN || rel > INT32_MAX) {
      sj_log("Abort inject (%s): rel32 out of range for %s", prof->name, g_hooks_765779[i].name);
      VirtualFree(tramp, 0, MEM_RELEASE);
      return;
    }

    /* Trampoline stub: jmp qword ptr [rip+0]; <uint64_t target>; nop; nop */
    stub[0] = 0xff;
    stub[1] = 0x25;
    stub[2] = 0x00;
    stub[3] = 0x00;
    stub[4] = 0x00;
    stub[5] = 0x00;
    memcpy(stub + 6, &target, sizeof(target));
    stub[14] = 0x90;
    stub[15] = 0x90;
  }

  /* 3. Patch every hook site with a 5-byte `jmp rel32` -> 16-byte abs64 stub.
        Save original 5 bytes so any mid-loop VirtualProtect failure rolls back cleanly. */
  {
    uint8_t saved[sizeof(g_hooks_765779) / sizeof(g_hooks_765779[0])][5];
    for (i = 0; i < nhooks; i++) {
      uintptr_t rva = prof->is_client ? g_hooks_765779[i].client_rva
                                      : g_hooks_765779[i].server_rva;
      uint8_t *site = (uint8_t *)(g_exe_base + rva);
      uint8_t *stub = tramp + i * 16;
      int32_t rel32 = (int32_t)((intptr_t)(stub - (site + 5)));

      memcpy(saved[i], site, 5);
      if (!VirtualProtect(site, 16, PAGE_EXECUTE_READWRITE, &old_prot)) {
        size_t j;
        sj_log("Abort inject (%s): VirtualProtect RWX failed at %s (err=%lu), rolling back %zu hooks",
               prof->name, g_hooks_765779[i].name, (unsigned long)GetLastError(), i);
        for (j = 0; j < i; j++) {
          uintptr_t jrva = prof->is_client ? g_hooks_765779[j].client_rva
                                           : g_hooks_765779[j].server_rva;
          uint8_t *jsite = (uint8_t *)(g_exe_base + jrva);
          DWORD jprot = 0;
          if (VirtualProtect(jsite, 16, PAGE_EXECUTE_READWRITE, &jprot)) {
            memcpy(jsite, saved[j], 5);
            FlushInstructionCache(GetCurrentProcess(), jsite, 16);
            VirtualProtect(jsite, 16, jprot, &jprot);
          }
        }
        VirtualFree(tramp, 0, MEM_RELEASE);
        return;
      }

      site[0] = 0xe9;
      memcpy(site + 1, &rel32, sizeof(rel32));

      FlushInstructionCache(GetCurrentProcess(), site, 16);
      VirtualProtect(site, 16, old_prot, &old_prot);
    }
  }

  VirtualProtect(tramp, nhooks * 16, PAGE_EXECUTE_READ, &old_prot);
  FlushInstructionCache(GetCurrentProcess(), tramp, nhooks * 16);
  g_tramp_base = (uintptr_t)tramp;
  g_tramp_size = nhooks * 16;

  /* 4. Route StarveJIT's math.random / math.randomseed through Klei's
        thread-local PCG32 PRNG (shared with WorldSim) for 100% seed parity. */
  starvejit_set_prng_hooks(
      (void (*)(unsigned int))(g_exe_base + prof->off_klei_srand),
      (unsigned int (*)(void))(g_exe_base + prof->off_klei_rand),
      4294967295.0);

  if (sj_env_is_true("STARVEJIT_DST_DEBUG")) {
    g_dst_debug = 1;
  }

  g_dst_hooked = 1;
  {
    const uint8_t *call_site = (const uint8_t *)(g_exe_base + prof->off_updategc_collect_ret - 5);
    if (call_site[0] == 0xe8) {
      int32_t disp = 0;
      uintptr_t target;
      memcpy(&disp, call_site + 1, sizeof(disp));
      target = (g_exe_base + prof->off_updategc_collect_ret) + (intptr_t)disp;
      if (target == g_exe_base + prof->off_lua_gc)
        g_updategc_collect_ret = g_exe_base + prof->off_updategc_collect_ret;
    }
  }
  starvejit_profiler_set_host_info(prof->is_client ? "DST-Client-Win64" : "DST-Server-Win64",
                                   g_exe_base);
  /* Strictly read-only PE .rdata section, never covering writable .data/.tls. */
  starvejit_profiler_set_static_range(g_exe_base + prof->off_rdata, prof->sz_rdata);
  {
    const char *jit_env = getenv("STARVEJIT_DST_JIT");
    int jit_on = !(jit_env && strcmp(jit_env, "0") == 0);
    sj_log("Injected into %s: %zu Lua 5.1 C API entrypoints redirected -> StarveJIT (JIT=%s)",
           prof->name, nhooks, jit_on ? "ON" : "OFF");
  }
  sj_warn_if_coloaded_luajit2("attach");

#ifdef STARVEJIT_ORACLE_TRACE
  sj_oracle_init_ex(1);
  if (sj_oracle_is_active() && !getenv("STARVEJIT_DST_LOADLUA_OPT")) {
    /* Route Win64 kleiloadlua through Klei's hooked luaL_loadbuffer so LOADBUF
       events align 1:1 with Vanilla dbghelp_oracle.dll from event #1. */
    _putenv("STARVEJIT_DST_LOADLUA_OPT=0");
  }
#endif

  /* 5. Detect conflicting local bin64 proxy DLLs (e.g. old 240FPS/HyperSmooth
        dinput8.dll or residual winmm.dll) before installing C++ engine/render
        detours so colliding C++ hooks are safely bypassed and warned in UI. */
  sj_detect_local_bin64_conflicts();
  if (g_sj_conflict_dlls[0] == '\0') {
    sj_dst_opt_win64_engine_init(g_exe_base, prof->timestamp, prof->is_client, NULL, sj_log);
    sj_dst_opt_win64_server_set_chunk_load_cb(sj_telemetry_on_chunk_load);
    if (prof->is_client)
      sj_dst_opt_win64_install(g_exe_base, prof->is_client, sj_log);
  }

#ifdef STARVEJIT_ORACLE_TRACE
  if (sj_oracle_is_active()) {
    typedef struct {
      uintptr_t rva;
      uint8_t stolen;
      uint8_t sig[16];
      void *hook_fn;
      void **tramp_out;
      int enabled;
    } SjWinPassHook;
    SjWinPassHook ph[2] = {
      { g_rvas->stdlib.lual_loadfile, 11,
        { 0x40,0x53,0x56,0x57, 0x48,0x81,0xec,0x40,0x02,0x00,0x00 },
        (void *)sj_trace_klei_loadfile_hook, (void **)&g_sj_tramp_klei_loadfile,
        sj_oracle_wants_load_or_dump() },
      { prof->is_client ? DST_WIN_RVA_LL_REQUIRE_CLI : DST_WIN_RVA_LL_REQUIRE_SRV, 5,
        { 0x48,0x89,0x5c,0x24,0x08 },
        (void *)sj_trace_klei_require_hook, (void **)&g_sj_tramp_klei_require,
        sj_oracle_wants(SJ_ORACLE_EV_COMPAT) },
    };
    uint8_t *pt = alloc_near_trampoline(g_exe_base + 0x430000UL, 256);
    if (pt) {
      size_t k, installed = 0;
      for (k = 0; k < 2; k++) {
        uint8_t *site = (uint8_t *)(g_exe_base + ph[k].rva);
        uint8_t *slot = pt + k * 64u;
        uint8_t *dstub = slot;
        uint8_t *otramp = slot + 16u;
        uintptr_t haddr = (uintptr_t)ph[k].hook_fn;
        uintptr_t resume_addr = (uintptr_t)(site + ph[k].stolen);
        if (!ph[k].enabled) continue;
        if (memcmp(site, ph[k].sig, ph[k].stolen) != 0) continue;
        dstub[0] = 0xff; dstub[1] = 0x25;
        dstub[2] = dstub[3] = dstub[4] = dstub[5] = 0x00;
        memcpy(dstub + 6, &haddr, sizeof(haddr));
        memcpy(otramp, site, ph[k].stolen);
        otramp[ph[k].stolen + 0] = 0xff; otramp[ph[k].stolen + 1] = 0x25;
        otramp[ph[k].stolen + 2] = otramp[ph[k].stolen + 3] = 0x00;
        otramp[ph[k].stolen + 4] = otramp[ph[k].stolen + 5] = 0x00;
        memcpy(otramp + ph[k].stolen + 6, &resume_addr, sizeof(resume_addr));
        *ph[k].tramp_out = (void *)otramp;
        installed++;
      }
      if (installed > 0) {
        DWORD prot = 0;
        VirtualProtect(pt, 256, PAGE_EXECUTE_READ, &prot);
        FlushInstructionCache(GetCurrentProcess(), pt, 256);
        for (k = 0; k < 2; k++) {
          uint8_t *site = (uint8_t *)(g_exe_base + ph[k].rva);
          uint8_t *dstub = pt + k * 64u;
          DWORD op = 0;
          int32_t r32;
          size_t b;
          if (!ph[k].enabled || !*ph[k].tramp_out) continue;
          if (!VirtualProtect(site, 16, PAGE_EXECUTE_READWRITE, &op)) continue;
          r32 = (int32_t)((intptr_t)(dstub - (site + 5)));
          site[0] = 0xe9;
          memcpy(site + 1, &r32, sizeof(r32));
          for (b = 5u; b < (size_t)ph[k].stolen; b++) site[b] = 0x90;
          FlushInstructionCache(GetCurrentProcess(), site, 16);
          VirtualProtect(site, 16, op, &op);
        }
      }
    }
    sj_log("Oracle trace active (mask=0x%x, hook=%s, ring=%u)",
           g_sj_oracle.mask, sj_oracle_hook_enabled() ? "ON" : "OFF", g_sj_oracle.ring_cap);
  }
#endif
}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved)
{
  if (fdwReason == DLL_PROCESS_ATTACH) {
    g_self_module = (HMODULE)hinstDLL;
    g_pcall_depth_tls = TlsAlloc();
    DisableThreadLibraryCalls(hinstDLL);
    starvejit_dst_inject_init();
  } else if (fdwReason == DLL_PROCESS_DETACH && !lpvReserved) {
#ifdef STARVEJIT_ORACLE_TRACE
    sj_oracle_shutdown();
#endif
    if (g_sj_exception_observer)
      RemoveVectoredExceptionHandler(g_sj_exception_observer);
    if (g_pcall_depth_tls != TLS_OUT_OF_INDEXES) {
      TlsFree(g_pcall_depth_tls);
      g_pcall_depth_tls = TLS_OUT_OF_INDEXES;
    }
  }
  return TRUE;
}
