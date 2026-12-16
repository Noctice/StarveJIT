/*
** StarveJIT Linux x86-64 DST Dedicated Server Injector (PR-7 / VER-2)
**
** Loaded via LD_PRELOAD=libstarvejit_dst.so when launching DST Dedicated Server
** (dontstarve_dedicated_server_nullrenderer_x64).
**
** Because DST statically links a stripped copy of PUC-Rio Lua 5.1 directly into
** the PIE executable, this library:
**   1. Locates the main PIE executable via dl_iterate_phdr and verifies its
**      GNU Build-ID (safely no-oping in any other process, such as crash
**      reporters or shell wrappers).
**   2. Allocates a nearby executable trampoline island within +/-2GB of .text.
**   3. Verifies the endbr64 prologue at every target entrypoint and patches
**      each statically-linked Lua 5.1 C API function with a 9-byte
**      (endbr64 + jmp rel32) detour redirecting directly into StarveJIT.
**   4. Preserves Klei's custom Lua 5.1 extensions:
**        - lua_setfuncsource / lua_getfuncsource
**        - luaL_checkboolean / luaL_optboolean
**        - Custom io (VFS + unsafedata/ write sandbox) & restricted os library
**        - Custom luaL_loadfile (VFS reader feeding StarveJIT's lua_load)
**        - Custom lua_gc(L, 8, flag) auto-GC toggle
*/

#define _GNU_SOURCE
#include <dlfcn.h>
#include <elf.h>
#include <execinfo.h>
#include <link.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "sj_dst_bindings.h"
#include "sj_dst_plugins.h"
#include "sj_dst_opt_linux.h"
#include "sj_reporter_linux.h"
#ifdef STARVEJIT_ORACLE_TRACE
#include "sj_dst_oracle_sj.h"
#define DST_OFF_LL_REQUIRE 0x43a5f0UL
#endif

/* DST Dedicated Server Linux x86-64 build 765779 GNU Build-ID */
static const uint8_t DST_BUILD_ID_765779[20] = {
  0xf8, 0xa0, 0xfb, 0x2c, 0xa6, 0xc3, 0x6a, 0x0f, 0x98, 0x18,
  0x6e, 0x6e, 0xb3, 0xf9, 0xf3, 0x5d, 0x97, 0x78, 0xb7, 0x6e
};

static uintptr_t g_pie_base = 0;
static uintptr_t g_tramp_base = 0;
static size_t g_tramp_size = 0;
static int g_dst_hooked = 0;

/* Klei original library openers & VFS file loader (pure Lua 5.1 C API -> ABI-safe on StarveJIT) */
#define DST_OFF_LUAOPEN_IO      0x430c60UL
#define DST_OFF_LUAOPEN_OS      0x431340UL
#define DST_OFF_LUAOPEN_PACKAGE 0x43b1f0UL
#define DST_OFF_LUAL_LOADFILE   0x42f370UL
/* Klei native debug.traceback (db_errorfb) and engine error-flag getter. */
#define DST_OFF_DB_ERRORFB      0x435fd0UL
#define DST_OFF_LUA_GETERROR    0x423b10UL
/* Klei custom thread-local PCG32 srand/rand shared by WorldSim and math.random */
#define DST_OFF_KLEI_SRAND   0x34af10UL
#define DST_OFF_KLEI_RAND    0x34af50UL
/* Klei native cProfiler::Push / cScopedProfile::ctor / cProfiler::Pop & simluaproxy.cpp */
#define DST_OFF_PROF_PUSH    0x34aec0UL
#define DST_OFF_PROF_SCOPED  0x34aee0UL
#define DST_OFF_PROF_POP     0x34aa40UL
#define DST_OFF_SIMLUA_FILE  0x449d30UL
/* Klei lua_gc, lua_set_gc_time_budget, and cSimulation::UpdateGC LUA_GCCOLLECT return site */
#define DST_OFF_LUA_GC               0x421370UL
#define DST_OFF_SET_GC_TIME_BUDGET   0x425a40UL
#define DST_OFF_UPDATEGC_COLLECT_RET 0x19ccf3UL

static float g_dst_gc_budget_sec = 0.001f;
static int g_dst_gc_budget_armed = 0;
static uintptr_t g_updategc_collect_ret = 0;

static void sj_dst_prof_push(void *self, const char *name, const char *file, int line)
{
  unsigned char cat = (line == 198 && file == (const char *)(g_pie_base + DST_OFF_SIMLUA_FILE)) ? 1 : 0;
  (void)self;
  starvejit_profiler_zone_push(name, file, line, cat);
}

static void sj_dst_prof_pop(void *self)
{
  (void)self;
  starvejit_profiler_zone_pop();
}

typedef const char *(*dst_geterror_fn)(void);

static int sj_dst_has_error(void)
{
  if (!g_pie_base) return 0;
  return ((dst_geterror_fn)(g_pie_base + DST_OFF_LUA_GETERROR))() != NULL;
}

static int sj_dst_pcall_checked(lua_State *L, int nargs, int nresults, int errfunc)
{
  int rc;
#ifdef STARVEJIT_ORACLE_TRACE
  int tr_active = sj_oracle_is_active();
  int tr_depth = 0;
  int tr_saved_call = 0;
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
  starvejit_profiler_lua_enter(L);
  rc = lua_pcall(L, nargs, nresults, errfunc);
  starvejit_profiler_lua_leave(L);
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
  if (chunkname && strstr(chunkname, "worldgen") != NULL)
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
static void sj_direct_reentry_cb_linux(lua_State *L, void *retaddr)
{
  Dl_info dli;
  char msg[512];
  long pid = (long)getpid();
  if (retaddr && dladdr(retaddr, &dli)) {
    const char *fname = dli.dli_fname ? dli.dli_fname : "<unknown>";
    const char *slash = strrchr(fname, '/');
    const char *mod = slash ? (slash + 1) : fname;
    uintptr_t off = (uintptr_t)retaddr - (uintptr_t)dli.dli_fbase;
    if (dli.dli_sname) {
      snprintf(msg, sizeof(msg),
               "[StarveJIT pid=%ld] WARNING [STARVEJIT-6S]: unexpected Lua C-API re-entry from Direct-Bridge leaf at %s+0x%lx (%s+0x%lx, ra=%p, L=%p) — deferred trace flush armed\n",
               pid, mod, (unsigned long)off, dli.dli_sname,
               (unsigned long)((uintptr_t)retaddr - (uintptr_t)dli.dli_saddr),
               retaddr, (void *)L);
    } else {
      snprintf(msg, sizeof(msg),
               "[StarveJIT pid=%ld] WARNING [STARVEJIT-6S]: unexpected Lua C-API re-entry from Direct-Bridge leaf at %s+0x%lx (ra=%p, L=%p) — deferred trace flush armed\n",
               pid, mod, (unsigned long)off, retaddr, (void *)L);
    }
  } else {
    snprintf(msg, sizeof(msg),
             "[StarveJIT pid=%ld] WARNING [STARVEJIT-6S]: unexpected Lua C-API re-entry from Direct-Bridge leaf at pie+0x%lx (ra=%p, L=%p) — deferred trace flush armed\n",
             pid,
             (retaddr && g_pie_base) ? (unsigned long)((uintptr_t)retaddr - g_pie_base) : 0UL,
             retaddr, (void *)L);
  }
  fputs(msg, stderr);
  fflush(stderr);
  sj_report_append_log_linux(msg);
  sj_telemetry_sync_lua(L);
}
#endif

static int sj_dst_lua_pcall(lua_State *L)
{
  int status;
  luaL_checkany(L, 1);
  status = sj_dst_pcall_checked(L, lua_gettop(L) - 1, LUA_MULTRET, 0);
  lua_pushboolean(L, (status == 0));
  lua_insert(L, 1);
  return lua_gettop(L);
}

static int sj_dst_lua_xpcall(lua_State *L)
{
  int status;
  luaL_checkany(L, 2);
  lua_settop(L, 2);
  lua_insert(L, 1);  /* put error function under function to be called */
  status = sj_dst_pcall_checked(L, 0, LUA_MULTRET, 1);
  lua_pushboolean(L, (status == 0));
  lua_replace(L, 1);
  return lua_gettop(L);
}

/* --- Klei custom wrappers ------------------------------------------------ */

static int g_dst_debug = 0;

static void sj_segv_handler(int sig, siginfo_t *si, void *uctx)
{
  ucontext_t *uc = (ucontext_t *)uctx;
  uintptr_t rip = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
  uintptr_t rsp = (uintptr_t)uc->uc_mcontext.gregs[REG_RSP];
  void *bt[24];
  int n;
  Dl_info dli;

  fprintf(stderr, "\n[StarveJIT-DBG] Signal %d at addr=%p RIP=0x%lx (pie+0x%lx) RSP=0x%lx\n",
          sig, si->si_addr, (unsigned long)rip,
          (unsigned long)(rip - g_pie_base), (unsigned long)rsp);
  if (dladdr((void *)rip, &dli)) {
    fprintf(stderr, "[StarveJIT-DBG] dladdr: %s fbase=0x%lx (+0x%lx) sym=%s (+0x%lx)\n",
            dli.dli_fname ? dli.dli_fname : "?",
            (unsigned long)dli.dli_fbase,
            (unsigned long)(rip - (uintptr_t)dli.dli_fbase),
            dli.dli_sname ? dli.dli_sname : "?",
            dli.dli_saddr ? (unsigned long)(rip - (uintptr_t)dli.dli_saddr) : 0UL);
  }
  fflush(stderr);
  /* Print raw stack return addresses if backtrace might crash on assembly frame */
  {
    const uint8_t *code = (const uint8_t *)rip;
    fprintf(stderr, "[StarveJIT-DBG] bytes@RIP:");
    for (int k = 0; k < 16; k++) fprintf(stderr, " %02x", code[k]);
    fprintf(stderr, "\n");
    fflush(stderr);
  }
  n = backtrace(bt, 24);
  for (int i = 0; i < n; i++) {
    uintptr_t a = (uintptr_t)bt[i];
    Dl_info bi;
    if (dladdr(bt[i], &bi) && bi.dli_sname) {
      fprintf(stderr, "  #%d 0x%lx %s (%s+0x%lx)\n", i, (unsigned long)a,
              bi.dli_fname ? bi.dli_fname : "?", bi.dli_sname,
              (unsigned long)(a - (uintptr_t)bi.dli_saddr));
    } else {
      fprintf(stderr, "  #%d 0x%lx (pie+0x%lx)\n", i, (unsigned long)a,
              (unsigned long)(a - g_pie_base));
    }
  }
  fflush(stderr);
  _exit(139);
}

static lua_State *sj_dst_newstate(lua_Alloc f, void *ud)
{
  lua_State *L = NULL;
  const char *own_alloc_env = getenv("STARVEJIT_DST_OWN_ALLOC");
  const char *jit_env = getenv("STARVEJIT_DST_JIT");
  const char *auto_gc_env = getenv("STARVEJIT_DST_AUTO_GC");
  int jit_on = !(jit_env && strcmp(jit_env, "0") == 0);
  int own_alloc = (!own_alloc_env || strcmp(own_alloc_env, "0") != 0);
  int auto_gc = (auto_gc_env && auto_gc_env[0] && strcmp(auto_gc_env, "0") != 0);
  char patches[128];

  {
    const char *eopt = getenv("STARVEJIT_DST_ENGINE_OPT");
    const char *db = getenv("STARVEJIT_DST_DIRECT_BRIDGE");
    const char *nomo = getenv("STARVEJIT_NO_MALLOPT");
    int has_opt = !(eopt && strcmp(eopt, "0") == 0);
    int has_db = !(db && strcmp(db, "0") == 0);
    int has_mo = !(nomo && nomo[0] && strcmp(nomo, "0") != 0);
    snprintf(patches, sizeof(patches), "%s%s%s%s%s",
             has_opt ? "linux_server_opts" : "disabled",
             has_db ? ",direct_bridge" : "",
             has_mo ? ",mallopt" : "",
             "", "");
  }
  sj_report_start_linux(jit_on, own_alloc, auto_gc, g_pie_base,
                        g_tramp_base, g_tramp_size, patches);

  if (g_dst_debug) fprintf(stderr, "[StarveJIT-DBG] sj_dst_newstate(f=%p, ud=%p)\n", (void*)f, ud);

  /* Default to StarveJIT's own allocator (luaL_newstate) unless explicitly
     opted out with STARVEJIT_DST_OWN_ALLOC=0: Klei's 0x1a4c60 realloc wrapper
     performs new[] + unconditional memcpy + delete[] on every allocation. */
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
  if (L) {
    const char *allow_bc = getenv("STARVEJIT_DST_ALLOW_BYTECODE");
    int allow_bc_on = (allow_bc && allow_bc[0] && strcmp(allow_bc, "0") != 0);
    starvejit_set_disallow_bytecode(L, !allow_bc_on);
  }
#endif
#ifdef STARVEJIT_HAS_RODATA_RANGE
  if (L && g_pie_base)
    starvejit_set_rodata_range(L, g_pie_base + 0x43d000UL, 0x0d68e8UL);
#endif
#ifdef STARVEJIT_HAS_DIRECT_CFUNC
  if (L && g_pie_base)
    sj_dst_opt_linux_register_direct(L);
#endif

  if (L && !getenv("STARVEJIT_DST_AUTO_GC")) {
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
  if (g_dst_debug) fprintf(stderr, "[StarveJIT-DBG] sj_dst_newstate -> L=%p\n", (void*)L);
  return L;
}

static void sj_dst_openlibs(lua_State *L)
{
  static const luaL_Reg sj_libs[] = {
    { LUA_TABLIBNAME,  luaopen_table },
    { LUA_STRLIBNAME,  luaopen_string },
    { LUA_MATHLIBNAME, luaopen_math },
    { LUA_DBLIBNAME,   luaopen_debug },
    /* Omit luaopen_bit: Klei's native Luna<Bit> provides unsigned _G.bit;
       opening LuaJIT's signed bit would leak into package.loaded["bit"]. */
    { LUA_STARVEJITLIBNAME, luaopen_starvejit },
    { NULL, NULL }
  };
  const luaL_Reg *lib;
  lua_CFunction dst_open_io = (lua_CFunction)(g_pie_base + DST_OFF_LUAOPEN_IO);
  lua_CFunction dst_open_os = (lua_CFunction)(g_pie_base + DST_OFF_LUAOPEN_OS);
  lua_CFunction dst_open_package = (lua_CFunction)(g_pie_base + DST_OFF_LUAOPEN_PACKAGE);
  lua_CFunction dst_db_errorfb = (lua_CFunction)(g_pie_base + DST_OFF_DB_ERRORFB);
  sj_dst_loadfile_fn dst_lual_loadfile = (sj_dst_loadfile_fn)(g_pie_base + DST_OFF_LUAL_LOADFILE);

  if (g_dst_debug) fprintf(stderr, "[StarveJIT-DBG] sj_dst_openlibs(L=%p)\n", (void*)L);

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

  if (g_dst_debug) fprintf(stderr, "[StarveJIT-DBG] opening DST io & os\n");

  /* Open Klei's native sandboxed io and restricted os libraries on top of
     StarveJIT's hooked Lua 5.1 C API. */
  lua_pushcfunction(L, dst_open_io);
  lua_pushliteral(L, LUA_IOLIBNAME);
  lua_call(L, 1, 0);

  lua_pushcfunction(L, dst_open_os);
  lua_pushliteral(L, LUA_OSLIBNAME);
  lua_call(L, 1, 0);

  /* Dedicated Server defaults to plugins OFF unless STARVEJIT_DST_PLUGINS=1. */
  sj_dst_plugins_init(L, 0, NULL);

  {
    const char *jit_env = getenv("STARVEJIT_DST_JIT");
    if (jit_env && strcmp(jit_env, "0") == 0) {
      luaJIT_setmode(L, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF);
    }
  }

#ifdef STARVEJIT_HAS_DIRECT_REENTRY_CB
  starvejit_set_direct_reentry_cb(L, sj_direct_reentry_cb_linux);
#endif
  sj_telemetry_sync_lua(L);

  if (g_dst_debug && !g_sj_crash_installed) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = sj_segv_handler;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
    fprintf(stderr, "[StarveJIT-DBG] sj_dst_openlibs done\n");
  }
  sj_telemetry_install_signals_linux();
}

static lua_CFunction g_orig_panic = NULL;

static int sj_dst_panic_wrap(lua_State *L)
{
  int top = lua_gettop(L);
  const char *pmsg = (top > 0 && lua_type(L, -1) == LUA_TSTRING)
                       ? lua_tostring(L, -1) : "(non-string)";
  sj_telemetry_record_panic(L, pmsg);
  if (g_dst_debug) {
    void *bt[20];
    int n = backtrace(bt, 20);
    fprintf(stderr, "[StarveJIT-DBG] PANIC: %s (top=%d)\n", pmsg, top);
    for (int k = 1; k <= top; k++) {
      int t = lua_type(L, k);
      fprintf(stderr, "  stack[%d] = %s (%s)\n", k, lua_typename(L, t),
              t == LUA_TSTRING ? lua_tostring(L, k) : "");
    }
    for (int i = 0; i < n; i++) {
      uintptr_t a = (uintptr_t)bt[i];
      Dl_info bi;
      if (dladdr(bt[i], &bi) && bi.dli_sname) {
        fprintf(stderr, "  #%d %s (%s+0x%lx)\n", i,
                bi.dli_fname ? bi.dli_fname : "?", bi.dli_sname,
                (unsigned long)(a - (uintptr_t)bi.dli_saddr));
      } else {
        fprintf(stderr, "  #%d pie+0x%lx\n", i, (unsigned long)(a - g_pie_base));
      }
    }
    fflush(stderr);
  }
  if (g_orig_panic) return g_orig_panic(L);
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
    fprintf(stderr, "[StarveJIT-DBG] lua_pcall failed rc=%d err=%s\n",
            rc, msg ? msg : "(non-string)");
  }
  return rc;
}

static void sj_dst_lua_close(lua_State *L)
{
#ifdef STARVEJIT_ORACLE_TRACE
  sj_oracle_flush();
#endif
  sj_dst_opt_on_lua_close(L);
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

/* StarveJIT-safe replacement for DST's debug.getsize(val) helper (0x1c8960),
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
  /* NOTE: DST's original 0x1c8960 intentionally/historically leaves `debug` on
     the stack (+1), which balances a matching extra pop in AccountManager::Register
     (0xa5008: lua_setfield(L, LUA_GLOBALSINDEX, "Account")). Preserve exact stack! */
}

/* --- Hook table for DST Dedicated Server 765779 -------------------------- */

typedef struct HookEntry {
  uintptr_t offset;
  void *target;
  const char *name;
} HookEntry;

static const HookEntry g_hooks_765779[] = {
  /* DST C++ helpers touching PUC-Rio Lua 5.1 internals */
  { 0x1c54f0, (void *)sj_dst_set_io_sandboxed,       "dst_set_io_sandboxed" },
  { 0x1c8960, (void *)sj_dst_register_debug_getsize, "dst_register_debug_getsize" },

  /* DST native C++ cProfiler::Push / cScopedProfile / cProfiler::Pop */
  { DST_OFF_PROF_PUSH,   (void *)sj_dst_prof_push,   "dst_profiler_push" },
  { DST_OFF_PROF_SCOPED, (void *)sj_dst_prof_push,   "dst_profiler_scoped_push" },
  { DST_OFF_PROF_POP,    (void *)sj_dst_prof_pop,    "dst_profiler_pop" },

  /* lapi.o */
  { 0x41ffc0, (void *)lua_checkstack,        "lua_checkstack" },
  { 0x420060, (void *)lua_xmove,             "lua_xmove" },
  { 0x4200d0, (void *)sj_dst_atpanic_hook,   "lua_atpanic" },
  { 0x4200f0, (void *)lua_newthread,         "lua_newthread" },
  { 0x420140, (void *)lua_gettop,            "lua_gettop" },
  { 0x420160, (void *)lua_settop,            "lua_settop" },
  { 0x4201c0, (void *)lua_remove,            "lua_remove" },
  { 0x420210, (void *)lua_insert,            "lua_insert" },
  { 0x420250, (void *)lua_replace,           "lua_replace" },
  { 0x420320, (void *)lua_pushvalue,         "lua_pushvalue" },
  { 0x420350, (void *)lua_type,              "lua_type" },
  { 0x420370, (void *)lua_typename,          "lua_typename" },
  { 0x420390, (void *)lua_iscfunction,       "lua_iscfunction" },
  { 0x4203c0, (void *)lua_isnumber,          "lua_isnumber" },
  { 0x420420, (void *)lua_isstring,          "lua_isstring" },
  { 0x420450, (void *)lua_rawequal,          "lua_rawequal" },
  { 0x4204a0, (void *)lua_equal,             "lua_equal" },
  { 0x420500, (void *)lua_lessthan,          "lua_lessthan" },
  { 0x420550, (void *)lua_tonumber,          "lua_tonumber" },
  { 0x4205b0, (void *)lua_tointeger,         "lua_tointeger" },
  { 0x420610, (void *)lua_toboolean,         "lua_toboolean" },
  { 0x420650, (void *)lua_tolstring,         "lua_tolstring" },
  { 0x4206f0, (void *)lua_objlen,            "lua_objlen" },
  { 0x420760, (void *)lua_tocfunction,       "lua_tocfunction" },
  { 0x420790, (void *)lua_touserdata,        "lua_touserdata" },
  { 0x4207c0, (void *)lua_tothread,          "lua_tothread" },
  { 0x4207e0, (void *)lua_topointer,         "lua_topointer" },
  { 0x420840, (void *)lua_pushnil,           "lua_pushnil" },
  { 0x420860, (void *)lua_pushnumber,        "lua_pushnumber" },
  { 0x420880, (void *)lua_pushinteger,       "lua_pushinteger" },
  { 0x4208b0, (void *)lua_pushlstring,       "lua_pushlstring" },
  { 0x420920, (void *)lua_pushstring,        "lua_pushstring" },
  { 0x420970, (void *)lua_pushvfstring,      "lua_pushvfstring" },
  { 0x4209c0, (void *)lua_pushfstring,       "lua_pushfstring" },
  { 0x420ab0, (void *)lua_pushcclosure,      "lua_pushcclosure" },
  { 0x420b80, (void *)lua_pushboolean,       "lua_pushboolean" },
  { 0x420ba0, (void *)lua_pushlightuserdata, "lua_pushlightuserdata" },
  { 0x420bc0, (void *)lua_pushthread,        "lua_pushthread" },
  { 0x420bf0, (void *)lua_gettable,          "lua_gettable" },
#ifdef STARVEJIT_ORACLE_TRACE
  { 0x420c20, (void *)sj_trace_lua_getfield, "lua_getfield" },
#else
  { 0x420c20, (void *)lua_getfield,          "lua_getfield" },
#endif
  { 0x420cb0, (void *)lua_rawget,            "lua_rawget" },
  { 0x420ce0, (void *)lua_rawgeti,           "lua_rawgeti" },
  { 0x420d20, (void *)lua_createtable,       "lua_createtable" },
#ifdef STARVEJIT_ORACLE_TRACE
  { 0x420d90, (void *)sj_trace_lua_getmetatable, "lua_getmetatable" },
  { 0x420df0, (void *)sj_trace_lua_getfenv,      "lua_getfenv" },
#else
  { 0x420d90, (void *)lua_getmetatable,      "lua_getmetatable" },
  { 0x420df0, (void *)lua_getfenv,           "lua_getfenv" },
#endif
  { 0x420e60, (void *)lua_settable,          "lua_settable" },
#ifdef STARVEJIT_ORACLE_TRACE
  { 0x420e90, (void *)sj_trace_lua_setfield, "lua_setfield" },
#else
  { 0x420e90, (void *)lua_setfield,          "lua_setfield" },
#endif
  { 0x420f20, (void *)lua_rawset,            "lua_rawset" },
  { 0x420fa0, (void *)lua_rawseti,           "lua_rawseti" },
#ifdef STARVEJIT_ORACLE_TRACE
  { 0x421020, (void *)sj_trace_lua_setmetatable, "lua_setmetatable" },
  { 0x421100, (void *)sj_trace_lua_setfenv,      "lua_setfenv" },
  { 0x4211a0, (void *)sj_trace_lua_call,         "lua_call" },
#else
  { 0x421020, (void *)lua_setmetatable,      "lua_setmetatable" },
  { 0x421100, (void *)lua_setfenv,           "lua_setfenv" },
  { 0x4211a0, (void *)lua_call,              "lua_call" },
#endif
  { 0x421200, (void *)sj_dst_pcall_hook,     "lua_pcall" },
  { 0x4212b0, (void *)sj_dst_load_hook,      "lua_load" },
#ifdef STARVEJIT_ORACLE_TRACE
  { 0x421320, (void *)sj_trace_lua_dump,     "lua_dump" },
#else
  { 0x421320, (void *)lua_dump,              "lua_dump" },
#endif
  { 0x421360, (void *)lua_status,            "lua_status" },
  { 0x421370, (void *)sj_dst_gc,             "lua_gc" },
#ifdef STARVEJIT_ORACLE_TRACE
  { 0x4214c0, (void *)sj_trace_lua_error,    "lua_error" },
#else
  { 0x4214c0, (void *)lua_error,             "lua_error" },
#endif
  { 0x4214e0, (void *)lua_next,              "lua_next" },
  { 0x421520, (void *)lua_concat,            "lua_concat" },
  { 0x4215c0, (void *)lua_newuserdata,       "lua_newuserdata" },
  { 0x421650, (void *)lua_getupvalue,        "lua_getupvalue" },
  { 0x4216c0, (void *)lua_setupvalue,        "lua_setupvalue" },
  { 0x421770, (void *)starvejit_setfuncsource, "lua_setfuncsource" },
  { 0x4217d0, (void *)starvejit_getfuncsource, "lua_getfuncsource" },

  /* lgc.o */
  { DST_OFF_SET_GC_TIME_BUDGET, (void *)sj_dst_set_gc_time_budget, "lua_set_gc_time_budget" },

  /* ldebug.o */
  { 0x422170, (void *)lua_sethook,           "lua_sethook" },
  { 0x4221a0, (void *)lua_gethook,           "lua_gethook" },
  { 0x4221b0, (void *)lua_gethookmask,       "lua_gethookmask" },
  { 0x4221c0, (void *)lua_gethookcount,      "lua_gethookcount" },
  { 0x4221d0, (void *)lua_getstack,          "lua_getstack" },
  { 0x422260, (void *)lua_getlocal,          "lua_getlocal" },
  { 0x4222c0, (void *)lua_setlocal,          "lua_setlocal" },
  { 0x422320, (void *)lua_getinfo,           "lua_getinfo" },

  /* lstate.o */
  { 0x429a50, (void *)sj_dst_newstate,       "lua_newstate" },
  { 0x429cb0, (void *)sj_dst_lua_close,      "lua_close" },
  { 0x429d40, (void *)sj_dst_is_io_sandboxed, "lua_is_io_sandboxed" },

  /* lauxlib.o (excluding Klei's VFS luaL_loadfile at 0x42f370, which calls hooked lua_load) */
  { 0x42e2e0, (void *)luaL_where,            "luaL_where" },
#ifdef STARVEJIT_ORACLE_TRACE
  { 0x42e380, (void *)sj_trace_lual_error,   "luaL_error" },
  { 0x4239f0, (void *)sj_trace_lua_resume,   "lua_resume" },
#else
  { 0x42e380, (void *)luaL_error,            "luaL_error" },
#endif
  { 0x42e470, (void *)luaL_argerror,         "luaL_argerror" },
  { 0x42e570, (void *)luaL_typerror,         "luaL_typerror" },
  { 0x42e5c0, (void *)luaL_newmetatable,     "luaL_newmetatable" },
  { 0x42e640, (void *)luaL_checkudata,       "luaL_checkudata" },
  { 0x42e6e0, (void *)luaL_checkstack,       "luaL_checkstack" },
  { 0x42e730, (void *)luaL_checktype,        "luaL_checktype" },
  { 0x42e780, (void *)luaL_checkany,         "luaL_checkany" },
  { 0x42e7d0, (void *)luaL_checklstring,     "luaL_checklstring" },
  { 0x42e820, (void *)luaL_optlstring,       "luaL_optlstring" },
  { 0x42e890, (void *)luaL_checkoption,      "luaL_checkoption" },
  { 0x42e930, (void *)luaL_checknumber,      "luaL_checknumber" },
  { 0x42e9b0, (void *)luaL_optnumber,        "luaL_optnumber" },
  { 0x42ea00, (void *)luaL_checkinteger,     "luaL_checkinteger" },
  { 0x42ea60, (void *)starvejit_dst_checkboolean, "luaL_checkboolean" },
  { 0x42eab0, (void *)starvejit_dst_optboolean,   "luaL_optboolean" },
  { 0x42eaf0, (void *)luaL_optinteger,       "luaL_optinteger" },
  { 0x42eb30, (void *)luaL_getmetafield,     "luaL_getmetafield" },
  { 0x42ebc0, (void *)luaL_callmeta,         "luaL_callmeta" },
  { 0x42ec30, (void *)luaL_findtable,        "luaL_findtable" },
  { 0x42ed70, (void *)luaL_openlib,          "luaL_openlib" },
  { 0x42ef00, (void *)luaL_register,         "luaL_register" },
  { 0x42ef10, (void *)luaL_prepbuffer,       "luaL_prepbuffer" },
  { 0x42ef50, (void *)luaL_addlstring,       "luaL_addlstring" },
  { 0x42efc0, (void *)luaL_pushresult,       "luaL_pushresult" },
  { 0x42eff0, (void *)luaL_gsub,             "luaL_gsub" },
  { 0x42f110, (void *)luaL_addvalue,         "luaL_addvalue" },
  { 0x42f1f0, (void *)luaL_buffinit,         "luaL_buffinit" },
  { 0x42f210, (void *)luaL_ref,              "luaL_ref" },
  { 0x42f300, (void *)luaL_unref,            "luaL_unref" },
#ifdef STARVEJIT_ORACLE_TRACE
  { 0x42f660, (void *)sj_trace_lual_loadbuffer, "luaL_loadbuffer" },
  { 0x42f6b0, (void *)sj_trace_lual_loadstring, "luaL_loadstring" },
#else
  { 0x42f660, (void *)sj_dst_loadbuffer_hook,  "luaL_loadbuffer" },
  { 0x42f6b0, (void *)sj_dst_loadstring_hook,  "luaL_loadstring" },
#endif
  { 0x42f720, (void *)sj_dst_openlibs,       "luaL_openlibs" },
};

/* --- ELF Build-ID discovery ---------------------------------------------- */

typedef struct MainExeInfo {
  uintptr_t base;
  int has_build_id;
  uint8_t build_id[20];
} MainExeInfo;

static int find_main_exe_cb(struct dl_phdr_info *info, size_t size, void *data)
{
  MainExeInfo *out = (MainExeInfo *)data;
  int i;
  (void)size;

  if (info->dlpi_name && info->dlpi_name[0] != '\0')
    return 0;  /* Only inspect the main executable. */

  out->base = (uintptr_t)info->dlpi_addr;
  for (i = 0; i < info->dlpi_phnum; i++) {
    const Elf64_Phdr *ph = &info->dlpi_phdr[i];
    if (ph->p_type != PT_NOTE) continue;

    const uint8_t *p = (const uint8_t *)(info->dlpi_addr + ph->p_vaddr);
    const uint8_t *end = p + ph->p_memsz;
    while (p + sizeof(Elf64_Nhdr) <= end) {
      const Elf64_Nhdr *nh = (const Elf64_Nhdr *)p;
      const uint8_t *name = p + sizeof(Elf64_Nhdr);
      const uint8_t *desc = name + ((nh->n_namesz + 3u) & ~3u);
      const uint8_t *next = desc + ((nh->n_descsz + 3u) & ~3u);
      if (next > end) break;
      if (nh->n_type == NT_GNU_BUILD_ID &&
          nh->n_namesz == 4 && memcmp(name, "GNU\0", 4) == 0 &&
          nh->n_descsz == 20) {
        memcpy(out->build_id, desc, 20);
        out->has_build_id = 1;
        break;
      }
      p = next;
    }
  }
  return 1;
}

/* Allocate a RWX trampoline page within +/-1.5GB of near_addr for rel32 jumps. */
static uint8_t *alloc_near_trampoline(uintptr_t near_addr, size_t sz)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  uintptr_t step = 0x200000UL;  /* 2 MB step */
  uintptr_t max_off = 0x60000000UL;  /* 1.5 GB */
  uintptr_t off;
  size_t map_sz = (sz + (size_t)pagesz - 1) & ~((size_t)pagesz - 1);

  for (off = step; off <= max_off; off += step) {
    uintptr_t candidates[2];
    int n = 0, k;
    candidates[n++] = (near_addr + off) & ~((uintptr_t)pagesz - 1);
    if (near_addr > off + 0x100000UL)
      candidates[n++] = (near_addr - off) & ~((uintptr_t)pagesz - 1);

    for (k = 0; k < n; k++) {
      void *mem = mmap((void *)candidates[k], map_sz,
                       PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
      if (mem == MAP_FAILED) continue;
      intptr_t diff = (intptr_t)((uintptr_t)mem - near_addr);
      if (diff >= -0x70000000L && diff <= 0x70000000L) {
        return (uint8_t *)mem;
      }
      munmap(mem, map_sz);
    }
  }
  return NULL;
}

__attribute__((constructor))
static void starvejit_dst_inject_init(void)
{
  MainExeInfo exe;
  size_t nhooks = sizeof(g_hooks_765779) / sizeof(g_hooks_765779[0]);
  long pagesz = sysconf(_SC_PAGESIZE);
  uintptr_t min_addr = UINTPTR_MAX, max_addr = 0;
  uintptr_t prot_start, prot_end;
  uint8_t *tramp;
  size_t i;

  if (getenv("STARVEJIT_DST_DISABLE")) return;

  memset(&exe, 0, sizeof(exe));
  dl_iterate_phdr(find_main_exe_cb, &exe);
  if (!exe.has_build_id) return;

  if (memcmp(exe.build_id, DST_BUILD_ID_765779, 20) != 0) {
    /* Not the matched DST Dedicated Server binary (e.g., child helper process). */
    return;
  }

  g_pie_base = exe.base;

#if defined(__GLIBC__)
  {
    const char *no_mo = getenv("STARVEJIT_NO_MALLOPT");
    if (!(no_mo && no_mo[0] && strcmp(no_mo, "0") != 0)) {
      /* Round 32B: Retain glibc brk arena across GC/entity cleanup bursts to
         eliminate repetitive minor page faults & kernel cycles on spawns. */
      (void)mallopt(M_TRIM_THRESHOLD, 128 * 1024 * 1024);
      (void)mallopt(M_TOP_PAD, 32 * 1024 * 1024);
      (void)mallopt(M_MMAP_THRESHOLD, 64 * 1024 * 1024);
    }
  }
#endif

  /* Verify every target function starts with endbr64 (f3 0f 1e fa) before
     modifying any executable bytes. */
  {
    const uintptr_t extra_offs[6] = {
      DST_OFF_LUAOPEN_IO, DST_OFF_LUAOPEN_OS, DST_OFF_LUAOPEN_PACKAGE,
      DST_OFF_DB_ERRORFB, DST_OFF_LUA_GETERROR, DST_OFF_LUAL_LOADFILE
    };
    const char *extra_names[6] = {
      "luaopen_io", "luaopen_os", "luaopen_package",
      "db_errorfb", "lua_geterror", "luaL_loadfile"
    };
    for (i = 0; i < 6; i++) {
      const uint8_t *p = (const uint8_t *)(g_pie_base + extra_offs[i]);
      if (p[0] != 0xf3 || p[1] != 0x0f || p[2] != 0x1e || p[3] != 0xfa) {
        fprintf(stderr,
                "[StarveJIT] Abort inject: unexpected prologue at %s (0x%lx)\n",
                extra_names[i], (unsigned long)extra_offs[i]);
        g_pie_base = 0;
        return;
      }
    }
  }
  for (i = 0; i < nhooks; i++) {
    uintptr_t addr = g_pie_base + g_hooks_765779[i].offset;
    const uint8_t *p = (const uint8_t *)addr;
    if (p[0] != 0xf3 || p[1] != 0x0f || p[2] != 0x1e || p[3] != 0xfa) {
      fprintf(stderr,
              "[StarveJIT] Abort inject: unexpected prologue at %s (0x%lx)\n",
              g_hooks_765779[i].name, (unsigned long)g_hooks_765779[i].offset);
      g_pie_base = 0;
      return;
    }
    if (addr < min_addr) min_addr = addr;
    if (addr + 16 > max_addr) max_addr = addr + 16;
  }

  tramp = alloc_near_trampoline(g_pie_base + 0x420000UL, nhooks * 16);
  if (!tramp) {
    fprintf(stderr, "[StarveJIT] Abort inject: failed to mmap near trampoline\n");
    return;
  }

  for (i = 0; i < nhooks; i++) {
    uint8_t *site = (uint8_t *)(g_pie_base + g_hooks_765779[i].offset);
    uint8_t *stub = tramp + i * 16;
    uintptr_t target = (uintptr_t)g_hooks_765779[i].target;
    uintptr_t pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1);
    uintptr_t pend = (((uintptr_t)site + 16) + (uintptr_t)pagesz - 1) & ~((uintptr_t)pagesz - 1);
    intptr_t rel;
    int32_t rel32;

    if (mprotect((void *)pstart, pend - pstart,
                 PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
      perror("[StarveJIT] mprotect RWX failed");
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

    /* Patch site+4 (preserving endbr64 at site[0..3]): jmp rel32 to stub */
    rel = (intptr_t)(stub - (site + 9));
    rel32 = (int32_t)rel;
    site[4] = 0xe9;
    memcpy(site + 5, &rel32, sizeof(rel32));

    __builtin___clear_cache((char *)site, (char *)(site + 16));
    mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
  }

  (void)min_addr;
  (void)max_addr;
  (void)prot_start;
  (void)prot_end;
  mprotect(tramp, ((nhooks * 16 + (size_t)pagesz - 1) & ~((size_t)pagesz - 1)),
           PROT_READ | PROT_EXEC);
  g_tramp_base = (uintptr_t)tramp;
  g_tramp_size = nhooks * 16;

  g_dst_hooked = 1;
  {
    const uint8_t *call_site = (const uint8_t *)(g_pie_base + DST_OFF_UPDATEGC_COLLECT_RET - 5);
    if (call_site[0] == 0xe8) {
      int32_t disp = 0;
      uintptr_t target;
      memcpy(&disp, call_site + 1, sizeof(disp));
      target = (g_pie_base + DST_OFF_UPDATEGC_COLLECT_RET) + (intptr_t)disp;
      if (target == g_pie_base + DST_OFF_LUA_GC)
        g_updategc_collect_ret = g_pie_base + DST_OFF_UPDATEGC_COLLECT_RET;
    }
  }
  starvejit_profiler_set_host_info("DST-Server-Linux", g_pie_base);
  /* Strictly read-only ELF .rodata PT_LOAD segment (0x43d000..0x5138e8),
     never covering writable .data/.bss. */
  starvejit_profiler_set_static_range(g_pie_base + 0x43d000UL, 0x0d68e8UL);
  /* Route StarveJIT's math.random / math.randomseed through Klei's thread-local
     PCG32 PRNG (shared with DST C++ WorldSim) for 100% worldgen seed parity. */
  starvejit_set_prng_hooks(
      (void (*)(unsigned int))(g_pie_base + DST_OFF_KLEI_SRAND),
      (unsigned int (*)(void))(g_pie_base + DST_OFF_KLEI_RAND),
      4294967295.0);
  if (getenv("STARVEJIT_DST_DEBUG")) {
    struct sigaction sa;
    g_dst_debug = 1;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = sj_segv_handler;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
  }
  {
    const char *jit_env = getenv("STARVEJIT_DST_JIT");
    int jit_on = !(jit_env && strcmp(jit_env, "0") == 0);
    fprintf(stderr,
            "[StarveJIT] Injected into DST Dedicated Server (build 765779): "
            "%zu Lua 5.1 C API entrypoints redirected -> StarveJIT (JIT=%s)\n",
            nhooks, jit_on ? "ON" : "OFF");
  }
  sj_dst_opt_linux_init(g_pie_base);
#ifdef STARVEJIT_ORACLE_TRACE
  sj_oracle_init_ex(1);
  if (sj_oracle_is_active()) {
    /* Install passthrough trampolines on Klei's native VFS luaL_loadfile and
       ll_require so LOADFILE and REQUIRE match Vanilla Oracle 100%. */
    typedef struct {
      const char *name;
      uintptr_t rva;
      uint8_t sig_len;
      uint8_t sig[16];
      void *hook_fn;
      void **tramp_out;
      int enabled;
    } SjPassHook;
    SjPassHook ph[2] = {
      { "luaL_loadfile", DST_OFF_LUAL_LOADFILE, 10,
        { 0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55,0x53 },
        (void *)sj_trace_klei_loadfile_hook, (void **)&g_sj_tramp_klei_loadfile,
        sj_oracle_wants_load_or_dump() },
      { "ll_require", DST_OFF_LL_REQUIRE, 13,
        { 0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x31,0xd2,0xbe,0x01,0x00,0x00,0x00 },
        (void *)sj_trace_klei_require_hook, (void **)&g_sj_tramp_klei_require,
        sj_oracle_wants(SJ_ORACLE_EV_COMPAT) },
    };
    uint8_t *pt = alloc_near_trampoline(g_pie_base + 0x430000UL, 256);
    if (pt) {
      size_t k, installed = 0;
      for (k = 0; k < 2; k++) {
        uint8_t *site = (uint8_t *)(g_pie_base + ph[k].rva);
        uint8_t *slot = pt + k * 64u;
        uint8_t *dstub = slot;
        uint8_t *otramp = slot + 16u;
        size_t stolen = (size_t)ph[k].sig_len - 4u;
        uintptr_t haddr = (uintptr_t)ph[k].hook_fn;
        uintptr_t resume_addr = (uintptr_t)(site + ph[k].sig_len);
        if (!ph[k].enabled) continue;
        if (memcmp(site, ph[k].sig, ph[k].sig_len) != 0) continue;
        dstub[0] = 0xff; dstub[1] = 0x25;
        dstub[2] = dstub[3] = dstub[4] = dstub[5] = 0x00;
        memcpy(dstub + 6, &haddr, sizeof(haddr));
        otramp[0] = 0xf3; otramp[1] = 0x0f; otramp[2] = 0x1e; otramp[3] = 0xfa;
        memcpy(otramp + 4, site + 4, stolen);
        otramp[4 + stolen + 0] = 0xff; otramp[4 + stolen + 1] = 0x25;
        otramp[4 + stolen + 2] = otramp[4 + stolen + 3] = 0x00;
        otramp[4 + stolen + 4] = otramp[4 + stolen + 5] = 0x00;
        memcpy(otramp + 4 + stolen + 6, &resume_addr, sizeof(resume_addr));
        *ph[k].tramp_out = (void *)otramp;
        installed++;
      }
      if (installed > 0) {
        size_t msz = (256u + (size_t)pagesz - 1u) & ~((size_t)pagesz - 1u);
        mprotect(pt, msz, PROT_READ | PROT_EXEC);
        __builtin___clear_cache((char *)pt, (char *)(pt + msz));
        for (k = 0; k < 2; k++) {
          uint8_t *site = (uint8_t *)(g_pie_base + ph[k].rva);
          uint8_t *dstub = pt + k * 64u;
          uintptr_t ps, pe;
          int32_t r32;
          size_t b;
          if (!ph[k].enabled || !*ph[k].tramp_out) continue;
          ps = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1u);
          pe = (((uintptr_t)site + ph[k].sig_len) + (uintptr_t)pagesz - 1u) & ~((uintptr_t)pagesz - 1u);
          if (mprotect((void *)ps, pe - ps, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) continue;
          r32 = (int32_t)((intptr_t)(dstub - (site + 9)));
          site[4] = 0xe9;
          memcpy(site + 5, &r32, sizeof(r32));
          for (b = 9u; b < (size_t)ph[k].sig_len; b++) site[b] = 0x90;
          __builtin___clear_cache((char *)site, (char *)(site + ph[k].sig_len));
          mprotect((void *)ps, pe - ps, PROT_READ | PROT_EXEC);
        }
      }
    }
    fprintf(stderr, "[StarveJIT-Trace] Oracle trace active (mask=0x%x, hook=%s, ring=%u)\n",
            g_sj_oracle.mask, sj_oracle_hook_enabled() ? "ON" : "OFF", g_sj_oracle.ring_cap);
  }
#endif
}

#ifdef STARVEJIT_ORACLE_TRACE
__attribute__((destructor))
static void starvejit_dst_trace_fini(void)
{
  sj_oracle_shutdown();
}
#endif
