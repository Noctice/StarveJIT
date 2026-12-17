/*
** StarveJIT Real-DST Vanilla Passthrough Oracle — Windows x86-64 (Build 765779)
**
** Built as a drop-in proxy `dbghelp_oracle.dll` (rename/copy to `dbghelp.dll`
** in DST's `bin64/` directory). Forwards all 200 dbghelp.dll exports lazily
** to `%SystemRoot%\System32\dbghelp.dll` and NEVER spawns CrashReporter.
**
** Supports BOTH Build 765779 Win64 executables:
**   - dontstarve_steam_x64.exe (Client, TimeDateStamp 0x6b0f537a)
**   - dontstarve_dedicated_server_nullrenderer_x64.exe (Server, 0x6b0f53a4)
**
** Guarantees:
**   - 100% passthrough to Klei's untouched PUC-Rio Lua 5.1.4 VM via exact
**     stolen-prologue trampolines (NEVER replaces the VM).
**   - 100% invisible to Lua obfuscators by default (no Lua wrappers, no _G /
**     metatable mutation, no lua_sethook unless STARVEJIT_ORACLE_HOOK=1).
**   - Zero MinGW runtime DLL imports (-static -static-libgcc, Win32 SRWLOCK +
**     Win32 TLS + VEH; zero libwinpthread dependency).
**   - Full Win64 .pdata unwind safety: lua_error invokes Klei's native
**     luaG_errormsg directly with zero trampoline frame on the call stack,
**     and all other trampolines jmp directly back into .exe code before any
**     calls execute.
*/

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../inject/dbghelp_proxy.h"
#include "sj_dst_oracle_trace.h"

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
    {
      HMODULE loaded = LoadLibraryA(path);
      if (!loaded) return NULL;
      if (loaded == g_self_module) {
        FreeLibrary(loaded);
        return NULL;
      }
      {
        HMODULE prev = (HMODULE)InterlockedCompareExchangePointer(
            (PVOID volatile *)&g_real_dbghelp, loaded, NULL);
        if (prev != NULL) {
          FreeLibrary(loaded);
          mod = prev;
        } else {
          mod = loaded;
        }
      }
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

/* --- Target Build 765779 Win64 PE profiles ------------------------------- */

typedef struct OracleWinProfile {
  const char *name;
  int is_client;
  uint32_t timestamp;
  uint32_t size_of_image;
  uint32_t entry_point;
  /* Unhooked Klei native helpers */
  uintptr_t rva_gettop;
  uintptr_t rva_settop;
  uintptr_t rva_type;
  uintptr_t rva_tonumber;
  uintptr_t rva_toboolean;
  uintptr_t rva_tolstring;
  uintptr_t rva_getupvalue;
  uintptr_t rva_sethook;
  uintptr_t rva_getstack;
  uintptr_t rva_getlocal;
  uintptr_t rva_getinfo;
  uintptr_t rva_errormsg;
  uint8_t   lua_error_sig[9];
} OracleWinProfile;

static const OracleWinProfile g_profiles[] = {
  {
    "DST Client Win64 (build 765779)", 1,
    0x6b0f537aU, 0x00773000U, 0x004acb7cU,
    0x482c80UL, 0x482c90UL, 0x482ea0UL, 0x483090UL,
    0x483100UL, 0x483130UL, 0x4840d0UL, 0x485c90UL,
    0x485ce0UL, 0x485e10UL, 0x486d40UL, 0x486ab0UL,
    { 0x48,0x83,0xec,0x28, 0xe8,0x47,0x2b,0x00,0x00 }
  },
  {
    "DST Dedicated Server Win64 (build 765779)", 0,
    0x6b0f53a4U, 0x006d4000U, 0x0043a0acU,
    0x41be00UL, 0x41be10UL, 0x41c020UL, 0x41c210UL,
    0x41c280UL, 0x41c2b0UL, 0x41d250UL, 0x41ee10UL,
    0x41ee70UL, 0x41efa0UL, 0x41fed0UL, 0x41fc40UL,
    { 0x48,0x83,0xec,0x28, 0xe8,0x57,0x2b,0x00,0x00 }
  }
};

/* Function pointer types matching PUC-Rio Lua 5.1.4 Win64 ABI */
typedef const char *(*pfn_lua_Reader)(void *L, void *ud, size_t *sz);
typedef int         (*pfn_lua_Writer)(void *L, const void *p, size_t sz, void *ud);
typedef void       *(*pfn_lua_Alloc)(void *ud, void *ptr, size_t osize, size_t nsize);
typedef void        (*pfn_lua_Hook)(void *L, SjOracleDebug *ar);

typedef int         (*pfn_luaL_loadbuffer)(void *L, const char *buff, size_t sz, const char *name);
typedef int         (*pfn_luaL_loadstring)(void *L, const char *s);
typedef int         (*pfn_luaL_loadfile)(void *L, const char *filename);
typedef int         (*pfn_lua_load)(void *L, pfn_lua_Reader reader, void *dt, const char *chunkname);
typedef int         (*pfn_lua_pcall)(void *L, int nargs, int nresults, int errfunc);
typedef void        (*pfn_lua_call)(void *L, int nargs, int nresults);
typedef int         (*pfn_lua_dump)(void *L, pfn_lua_Writer writer, void *data);
typedef void        (*pfn_lua_getfield)(void *L, int idx, const char *k);
typedef void        (*pfn_lua_setfield)(void *L, int idx, const char *k);
typedef int         (*pfn_lua_setfenv)(void *L, int idx);
typedef void        (*pfn_lua_getfenv)(void *L, int idx);
typedef int         (*pfn_lua_setmetatable)(void *L, int objindex);
typedef int         (*pfn_lua_getmetatable)(void *L, int objindex);
typedef int         (*pfn_lua_gc)(void *L, int what, int data);
typedef int         (*pfn_lua_resume)(void *L, int narg);
typedef int         (*pfn_ll_require)(void *L);
typedef void       *(*pfn_lua_newstate)(pfn_lua_Alloc f, void *ud);
typedef void        (*pfn_lua_close)(void *L);

typedef void        (*pfn_luaG_errormsg)(void *L);
typedef int         (*pfn_lua_sethook)(void *L, pfn_lua_Hook func, int mask, int count);

static pfn_luaL_loadbuffer  tramp_luaL_loadbuffer  = NULL;
static pfn_luaL_loadstring  tramp_luaL_loadstring  = NULL;
static pfn_luaL_loadfile    tramp_luaL_loadfile    = NULL;
static pfn_lua_load         tramp_lua_load         = NULL;
static pfn_lua_pcall        tramp_lua_pcall        = NULL;
static pfn_lua_call         tramp_lua_call         = NULL;
static pfn_lua_dump         tramp_lua_dump         = NULL;
static pfn_lua_getfield     tramp_lua_getfield     = NULL;
static pfn_lua_setfield     tramp_lua_setfield     = NULL;
static pfn_lua_setfenv      tramp_lua_setfenv      = NULL;
static pfn_lua_getfenv      tramp_lua_getfenv      = NULL;
static pfn_lua_setmetatable tramp_lua_setmetatable = NULL;
static pfn_lua_getmetatable tramp_lua_getmetatable = NULL;
static pfn_lua_gc           tramp_lua_gc           = NULL;
static pfn_lua_resume       tramp_lua_resume       = NULL;
static pfn_ll_require       tramp_ll_require       = NULL;
static pfn_lua_newstate     tramp_lua_newstate     = NULL;
static pfn_lua_close        tramp_lua_close        = NULL;

static SjOracleLuaApi    g_api               = { 0 };
static pfn_luaG_errormsg g_orig_luaG_errormsg = NULL;
static pfn_lua_sethook   g_orig_lua_sethook   = NULL;

static void oracle_win_log(const char *fmt, ...)
{
  char msg[512];
  char line[600];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);
  snprintf(line, sizeof(line), "[StarveJIT-Oracle pid=%lu] %s\n",
           (unsigned long)GetCurrentProcessId(), msg);
  fputs(line, stderr);
  fflush(stderr);
  OutputDebugStringA(line);
}

static const char *oracle_peek_err(void *L)
{
  int t;
  if (!L || !g_api.gettop || !g_api.type || g_api.gettop(L) <= 0)
    return "<empty>";
  t = g_api.type(L, -1);
  if (t == SJ_ORACLE_TSTRING && g_api.tolstring) {
    size_t len = 0;
    const char *s = g_api.tolstring(L, -1, &len);
    return s ? s : "";
  }
  return sj_oracle_type_tag(t);
}

static void oracle_lua_hook_cb(void *L, SjOracleDebug *ar)
{
  const char *what = "other";
  if (!ar || !sj_oracle_tls_enter_trace()) return;
  if (g_api.getinfo) (void)g_api.getinfo(L, "nSl", ar);
  switch (ar->event) {
    case SJ_ORACLE_HOOKCALL:    what = "call"; break;
    case SJ_ORACLE_HOOKRET:     what = "ret"; break;
    case SJ_ORACLE_HOOKLINE:    what = "line"; break;
    case SJ_ORACLE_HOOKTAILRET: what = "tailret"; break;
    default: break;
  }
  sj_oracle_log_hook(what,
                     ar->short_src[0] ? ar->short_src : (ar->source ? ar->source : "?"),
                     ar->currentline,
                     ar->name);
  sj_oracle_tls_leave_trace();
}

typedef struct OracleTeeReader {
  pfn_lua_Reader orig_reader;
  void *orig_ud;
  SjOracleTeeBuf buf;
} OracleTeeReader;

static const char *oracle_tee_reader_cb(void *L, void *ud, size_t *sz)
{
  OracleTeeReader *tr = (OracleTeeReader *)ud;
  size_t chunk_sz = 0;
  const char *p = tr->orig_reader(L, tr->orig_ud, &chunk_sz);
  if (sz) *sz = chunk_sz;
  if (p && chunk_sz > 0) sj_oracle_teebuf_append(&tr->buf, p, chunk_sz);
  return p;
}

typedef struct OracleTeeWriter {
  pfn_lua_Writer orig_writer;
  void *orig_ud;
  SjOracleTeeBuf buf;
} OracleTeeWriter;

static int oracle_tee_writer_cb(void *L, const void *p, size_t sz, void *ud)
{
  OracleTeeWriter *tw = (OracleTeeWriter *)ud;
  if (p && sz > 0) sj_oracle_teebuf_append(&tw->buf, p, sz);
  return tw->orig_writer(L, p, sz, tw->orig_ud);
}

/* --- Passthrough hooks --------------------------------------------------- */

static int hook_luaL_loadbuffer(void *L, const char *buff, size_t sz, const char *name)
{
  int rc;
  sj_oracle_tls_inc_in_loadbuf();
  rc = tramp_luaL_loadbuffer(L, buff, sz, name);
  sj_oracle_tls_dec_in_loadbuf();
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_loadbuf(name, buff, sz, rc, rc != 0 ? oracle_peek_err(L) : NULL);
    sj_oracle_tls_leave_trace();
  }
  return rc;
}

static int hook_luaL_loadstring(void *L, const char *s)
{
  size_t sz = s ? strlen(s) : 0u;
  int rc;
  sj_oracle_tls_inc_in_loadbuf();
  rc = tramp_luaL_loadstring(L, s);
  sj_oracle_tls_dec_in_loadbuf();
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_loadbuf(s, s, sz, rc, rc != 0 ? oracle_peek_err(L) : NULL);
    sj_oracle_tls_leave_trace();
  }
  return rc;
}

static int hook_luaL_loadfile(void *L, const char *filename)
{
  char fname_copy[512];
  int rc;
  sj_oracle_copy_key(filename, fname_copy, sizeof(fname_copy));
  sj_oracle_tls_inc_in_loadfile();
  rc = tramp_luaL_loadfile(L, filename);
  sj_oracle_tls_dec_in_loadfile();
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_loadfile(filename ? fname_copy : NULL, rc,
                           rc != 0 ? oracle_peek_err(L) : NULL);
    sj_oracle_tls_leave_trace();
  }
  return rc;
}

static int hook_lua_load(void *L, pfn_lua_Reader reader, void *dt, const char *chunkname)
{
  if (!reader || sj_oracle_tls_get_in_loadbuf() > 0 ||
      sj_oracle_tls_get_in_loadfile() > 0 || !sj_oracle_wants_load_or_dump()) {
    return tramp_lua_load(L, reader, dt, chunkname);
  }
  {
    OracleTeeReader tr;
    char cname_copy[512];
    int rc;
    sj_oracle_copy_key(chunkname, cname_copy, sizeof(cname_copy));
    tr.orig_reader = reader;
    tr.orig_ud = dt;
    sj_oracle_teebuf_init(&tr.buf);
    rc = tramp_lua_load(L, oracle_tee_reader_cb, &tr, chunkname);
    if (sj_oracle_tls_enter_trace()) {
      sj_oracle_log_loadbuf(chunkname ? cname_copy : "?",
                            sj_oracle_teebuf_data(&tr.buf), tr.buf.len,
                            rc, rc != 0 ? oracle_peek_err(L) : NULL);
      sj_oracle_tls_leave_trace();
    }
    sj_oracle_teebuf_free(&tr.buf);
    return rc;
  }
}

static int hook_lua_pcall(void *L, int nargs, int nresults, int errfunc)
{
  int depth = sj_oracle_tls_inc_pcall_depth();
  int saved_call_depth = sj_oracle_tls_get_call_depth();
  int rc;

  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_pcall_in(depth, nargs, nresults, errfunc);
    sj_oracle_tls_leave_trace();
  }

  rc = tramp_lua_pcall(L, nargs, nresults, errfunc);

  if (rc != 0) {
    while (sj_oracle_tls_get_call_depth() > saved_call_depth)
      sj_oracle_tls_dec_call_depth();
  }

  if (sj_oracle_tls_enter_trace()) {
    int top_t = (L && g_api.gettop && g_api.type && g_api.gettop(L) > 0)
                  ? g_api.type(L, -1) : SJ_ORACLE_TNONE;
    sj_oracle_log_pcall_out_ex(L, &g_api, depth, nargs, nresults, errfunc, rc,
                               rc != 0 ? oracle_peek_err(L) : NULL, top_t);
    sj_oracle_tls_leave_trace();
  }

  sj_oracle_tls_dec_pcall_depth();
  return rc;
}

static int hook_lua_error(void *L)
{
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_error_ex(L, &g_api, sj_oracle_tls_get_pcall_depth(), oracle_peek_err(L));
    sj_oracle_tls_leave_trace();
  }
  /* Direct call to Klei luaG_errormsg: 100% Win64 .pdata unwind-clean! */
  g_orig_luaG_errormsg(L);
  return 0;
}

static void hook_lua_call(void *L, int nargs, int nresults)
{
  int depth = sj_oracle_tls_inc_call_depth();
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_call(0, depth, nargs, nresults);
    sj_oracle_tls_leave_trace();
  }
  tramp_lua_call(L, nargs, nresults);
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_call(1, depth, nargs, nresults);
    sj_oracle_tls_leave_trace();
  }
  sj_oracle_tls_dec_call_depth();
}

static int hook_lua_dump(void *L, pfn_lua_Writer writer, void *data)
{
  OracleTeeWriter tw;
  int rc;
  if (!writer || !sj_oracle_wants_dump()) {
    return tramp_lua_dump(L, writer, data);
  }
  tw.orig_writer = writer;
  tw.orig_ud = data;
  sj_oracle_teebuf_init(&tw.buf);
  rc = tramp_lua_dump(L, oracle_tee_writer_cb, &tw);
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_dump(sj_oracle_teebuf_data(&tw.buf), tw.buf.len, rc);
    sj_oracle_tls_leave_trace();
  }
  sj_oracle_teebuf_free(&tw.buf);
  return rc;
}

static void hook_lua_getfield(void *L, int idx, const char *k)
{
  char keybuf[SJ_ORACLE_MAX_KEY_LOG];
  sj_oracle_copy_key(k, keybuf, sizeof(keybuf));
  tramp_lua_getfield(L, idx, k);
  if (sj_oracle_tls_enter_trace()) {
    int vt = (L && g_api.type) ? g_api.type(L, -1) : SJ_ORACLE_TNONE;
    sj_oracle_log_field(0, keybuf, vt);
    sj_oracle_tls_leave_trace();
  }
}

static void hook_lua_setfield(void *L, int idx, const char *k)
{
  char keybuf[SJ_ORACLE_MAX_KEY_LOG];
  int vt = (L && g_api.type) ? g_api.type(L, -1) : SJ_ORACLE_TNONE;
  sj_oracle_copy_key(k, keybuf, sizeof(keybuf));
  tramp_lua_setfield(L, idx, k);
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_field(1, keybuf, vt);
    sj_oracle_tls_leave_trace();
  }
}

static int hook_lua_setfenv(void *L, int idx)
{
  int tt = (L && g_api.type) ? g_api.type(L, idx) : SJ_ORACLE_TNONE;
  int rc = tramp_lua_setfenv(L, idx);
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_compat_fenv(1, tt, rc);
    sj_oracle_tls_leave_trace();
  }
  return rc;
}

static void hook_lua_getfenv(void *L, int idx)
{
  int tt = (L && g_api.type) ? g_api.type(L, idx) : SJ_ORACLE_TNONE;
  tramp_lua_getfenv(L, idx);
  if (sj_oracle_tls_enter_trace()) {
    int pushed = (L && g_api.type && g_api.type(L, -1) != SJ_ORACLE_TNIL) ? 1 : 0;
    sj_oracle_log_compat_fenv(0, tt, pushed);
    sj_oracle_tls_leave_trace();
  }
}

static int hook_lua_setmetatable(void *L, int objindex)
{
  int tt = (L && g_api.type) ? g_api.type(L, objindex) : SJ_ORACLE_TNONE;
  int rc = tramp_lua_setmetatable(L, objindex);
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_compat_mt(1, tt, rc);
    sj_oracle_tls_leave_trace();
  }
  return rc;
}

static int hook_lua_getmetatable(void *L, int objindex)
{
  int tt = (L && g_api.type) ? g_api.type(L, objindex) : SJ_ORACLE_TNONE;
  int rc = tramp_lua_getmetatable(L, objindex);
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_compat_mt(0, tt, rc);
    sj_oracle_tls_leave_trace();
  }
  return rc;
}

static int hook_lua_gc(void *L, int what, int data)
{
  int rc = tramp_lua_gc(L, what, data);
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_compat_gc(what, data, rc);
    sj_oracle_tls_leave_trace();
  }
  return rc;
}

static int hook_lua_resume(void *L, int narg)
{
  int saved_call_depth = sj_oracle_tls_get_call_depth();
  int rc;
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_compat_resume(0, narg, 0, NULL);
    sj_oracle_tls_leave_trace();
  }
  rc = tramp_lua_resume(L, narg);
  if (rc > 1) {
    while (sj_oracle_tls_get_call_depth() > saved_call_depth)
      sj_oracle_tls_dec_call_depth();
  }
  if (sj_oracle_tls_enter_trace()) {
    sj_oracle_log_compat_resume(1, narg, rc, rc > 1 ? oracle_peek_err(L) : NULL);
    sj_oracle_tls_leave_trace();
  }
  return rc;
}

static int hook_ll_require(void *L)
{
  char modname[SJ_ORACLE_MAX_NAME_LOG];
  int nret;
  modname[0] = '\0';
  if (L && g_api.type && g_api.tolstring && g_api.type(L, 1) == SJ_ORACLE_TSTRING) {
    size_t len = 0;
    const char *s = g_api.tolstring(L, 1, &len);
    sj_oracle_copy_key(s, modname, sizeof(modname));
  }
  nret = tramp_ll_require(L);
  if (sj_oracle_tls_enter_trace()) {
    int rt = (L && g_api.type && nret > 0) ? g_api.type(L, -1) : SJ_ORACLE_TNONE;
    sj_oracle_log_compat_require(modname[0] ? modname : "?", rt);
    sj_oracle_tls_leave_trace();
  }
  return nret;
}

static void *hook_lua_newstate(pfn_lua_Alloc f, void *ud)
{
  void *L = tramp_lua_newstate(f, ud);
  if (L && sj_oracle_hook_enabled() && g_orig_lua_sethook) {
    g_orig_lua_sethook(L, oracle_lua_hook_cb, g_sj_oracle.hook_mask, 0);
  }
  return L;
}

static void hook_lua_close(void *L)
{
  sj_oracle_flush();
  tramp_lua_close(L);
}

/* --- PE matching & near-island trampoline allocation --------------------- */

static const OracleWinProfile *match_host_pe(uintptr_t base)
{
  const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
  const IMAGE_NT_HEADERS64 *nt;
  size_t i;

  if (!dos || dos->e_magic != IMAGE_DOS_SIGNATURE) return NULL;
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
  const uintptr_t max_off = 0x60000000ULL;

  GetSystemInfo(&si);
  gran = (uintptr_t)(si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000U);
  map_sz = (sz + gran - 1u) & ~(gran - 1u);

  for (off = gran; off <= max_off; off += gran) {
    uintptr_t candidates[2];
    int n = 0, k;
    candidates[n++] = (near_addr + off) & ~(gran - 1u);
    if (near_addr > off + 0x100000ULL)
      candidates[n++] = (near_addr - off) & ~(gran - 1u);
    for (k = 0; k < n; k++) {
      MEMORY_BASIC_INFORMATION mbi;
      uintptr_t cand = candidates[k];
      if (VirtualQuery((LPCVOID)cand, &mbi, sizeof(mbi)) == 0) continue;
      if (mbi.State != MEM_FREE || mbi.RegionSize < map_sz) continue;
      {
        void *mem = VirtualAlloc((LPVOID)cand, map_sz,
                                 MEM_RESERVE | MEM_COMMIT,
                                 PAGE_EXECUTE_READWRITE);
        if (!mem) continue;
        {
          intptr_t diff = (intptr_t)((uintptr_t)mem - near_addr);
          if (diff >= -0x70000000LL && diff <= 0x70000000LL)
            return (uint8_t *)mem;
        }
        VirtualFree(mem, 0, MEM_RELEASE);
      }
    }
  }
  return NULL;
}

static void write_abs_jmp(uint8_t *dst, uintptr_t target)
{
  dst[0] = 0xff; dst[1] = 0x25;
  dst[2] = 0x00; dst[3] = 0x00; dst[4] = 0x00; dst[5] = 0x00;
  memcpy(dst + 6, &target, sizeof(target));
}

typedef struct WinOracleHook {
  const char *name;
  uintptr_t cli_rva;
  uintptr_t srv_rva;
  uint8_t stolen_len;
  int direct_only;
  uint8_t sig[16];
  void *hook_fn;
  void **tramp_out;
  int enabled;
} WinOracleHook;

static void oracle_win64_attach(void)
{
  HMODULE hExe;
  uintptr_t exe_base;
  const OracleWinProfile *prof;
  uint8_t *island;
  size_t i, active_count = 0;
  DWORD old_prot = 0;
  int want_load, want_call, want_dump, want_field, want_compat, want_gc, want_hook;

  sj_oracle_init_ex(0);
  if (!sj_oracle_is_active()) return;

  hExe = GetModuleHandleA(NULL);
  if (!hExe) return;
  exe_base = (uintptr_t)hExe;
  prof = match_host_pe(exe_base);
  if (!prof) return;

  /* 1. Verify 4-byte prologues of all unhooked Klei native helpers. */
  {
    typedef struct { const char *name; uintptr_t rva; uint8_t sig[4]; } HelperChk;
    const HelperChk checks[] = {
      { "lua_gettop",     prof->rva_gettop,     { 0x48,0x8b,0x41,0x10 } },
      { "lua_settop",     prof->rva_settop,     { 0x4c,0x8b,0xc1,0x85 } },
      { "lua_type",       prof->rva_type,       { 0x48,0x83,0xec,0x28 } },
      { "lua_tonumber",   prof->rva_tonumber,   { 0x48,0x83,0xec,0x38 } },
      { "lua_toboolean",  prof->rva_toboolean,  { 0x48,0x83,0xec,0x28 } },
      { "lua_tolstring",  prof->rva_tolstring,  { 0x48,0x89,0x5c,0x24 } },
      { "lua_getupvalue", prof->rva_getupvalue, { 0x48,0x83,0xec,0x28 } },
      { "lua_sethook",    prof->rva_sethook,    { 0x41,0x8b,0xc0,0x48 } },
      { "lua_getstack",   prof->rva_getstack,   { 0x4c,0x8b,0x49,0x28 } },
      { "lua_getlocal",   prof->rva_getlocal,   { 0x48,0x89,0x5c,0x24 } },
      { "lua_getinfo",    prof->rva_getinfo,    { 0x48,0x89,0x5c,0x24 } },
      { "luaG_errormsg",  prof->rva_errormsg,   { 0x48,0x89,0x5c,0x24 } },
    };
    for (i = 0; i < sizeof(checks) / sizeof(checks[0]); i++) {
      const uint8_t *p = (const uint8_t *)(exe_base + checks[i].rva);
      if (memcmp(p, checks[i].sig, 4) != 0) {
        oracle_win_log("Abort (%s): helper prologue mismatch at %s (rva=0x%llx)",
                       prof->name, checks[i].name, (unsigned long long)checks[i].rva);
        return;
      }
    }
  }

  g_api.gettop     = (int (*)(void *))(exe_base + prof->rva_gettop);
  g_api.settop     = (void (*)(void *, int))(exe_base + prof->rva_settop);
  g_api.type       = (int (*)(void *, int))(exe_base + prof->rva_type);
  g_api.tonumber   = (double (*)(void *, int))(exe_base + prof->rva_tonumber);
  g_api.toboolean  = (int (*)(void *, int))(exe_base + prof->rva_toboolean);
  g_api.tolstring  = (const char *(*)(void *, int, size_t *))(exe_base + prof->rva_tolstring);
  g_api.getstack   = (int (*)(void *, int, SjOracleDebug *))(exe_base + prof->rva_getstack);
  g_api.getinfo    = (int (*)(void *, const char *, SjOracleDebug *))(exe_base + prof->rva_getinfo);
  g_api.getlocal   = (const char *(*)(void *, const SjOracleDebug *, int))(exe_base + prof->rva_getlocal);
  g_api.getupvalue = (const char *(*)(void *, int, int))(exe_base + prof->rva_getupvalue);
  g_orig_luaG_errormsg = (pfn_luaG_errormsg)(exe_base + prof->rva_errormsg);
  g_orig_lua_sethook   = (pfn_lua_sethook)(exe_base + prof->rva_sethook);

  want_load   = sj_oracle_wants_load_or_dump();
  want_call   = sj_oracle_wants(SJ_ORACLE_EV_CALL);
  want_dump   = sj_oracle_wants_dump();
  want_field  = sj_oracle_wants(SJ_ORACLE_EV_FIELD);
  want_compat = sj_oracle_wants(SJ_ORACLE_EV_COMPAT);
  want_gc     = want_compat || sj_oracle_wants(SJ_ORACLE_EV_TICK);
  want_hook   = sj_oracle_hook_enabled();

  WinOracleHook hooks[] = {
    { "luaL_loadbuffer",  0x484ee0, 0x41e060,  9, 0,
      { 0x48,0x83,0xec,0x38, 0x48,0x89,0x54,0x24,0x20 },
      (void *)hook_luaL_loadbuffer,  (void **)&tramp_luaL_loadbuffer,  want_load },
    { "luaL_loadstring",  0x484f10, 0x41e090,  6, 0,
      { 0x40,0x57, 0x48,0x83,0xec,0x30 },
      (void *)hook_luaL_loadstring,  (void **)&tramp_luaL_loadstring,  want_load },
    { "luaL_loadfile",    0x484cc0, 0x41de40, 11, 0,
      { 0x40,0x53, 0x56, 0x57, 0x48,0x81,0xec,0x40,0x02,0x00,0x00 },
      (void *)hook_luaL_loadfile,    (void **)&tramp_luaL_loadfile,    want_load },
    { "lua_load",         0x483cf0, 0x41ce70,  5, 0,
      { 0x48,0x89,0x5c,0x24,0x08 },
      (void *)hook_lua_load,         (void **)&tramp_lua_load,         want_load },
    { "lua_pcall",        0x483c60, 0x41cde0,  5, 0,
      { 0x48,0x89,0x5c,0x24,0x08 },
      (void *)hook_lua_pcall,        (void **)&tramp_lua_pcall,        1 },
    { "lua_error",        0x483f60, 0x41d0e0,  9, 1,
      { 0 }, /* filled from prof->lua_error_sig below */
      (void *)hook_lua_error,        NULL,                             1 },
    { "lua_call",         0x483c00, 0x41cd80,  5, 0,
      { 0x48,0x89,0x5c,0x24,0x08 },
      (void *)hook_lua_call,         (void **)&tramp_lua_call,         want_call },
    { "lua_dump",         0x483d40, 0x41cec0,  8, 0,
      { 0x48,0x83,0xec,0x38, 0x48,0x8b,0x41,0x10 },
      (void *)hook_lua_dump,         (void **)&tramp_lua_dump,         want_dump },
    { "lua_getfield",     0x4836b0, 0x41c830,  5, 0,
      { 0x48,0x89,0x5c,0x24,0x08 },
      (void *)hook_lua_getfield,     (void **)&tramp_lua_getfield,     want_field },
    { "lua_setfield",     0x483920, 0x41caa0,  5, 0,
      { 0x48,0x89,0x5c,0x24,0x08 },
      (void *)hook_lua_setfield,     (void **)&tramp_lua_setfield,     want_field },
    { "lua_setfenv",      0x483b60, 0x41cce0,  5, 0,
      { 0x48,0x89,0x5c,0x24,0x08 },
      (void *)hook_lua_setfenv,      (void **)&tramp_lua_setfenv,      want_compat },
    { "lua_getfenv",      0x483870, 0x41c9f0,  7, 0,
      { 0x48,0x83,0xec,0x28, 0x4c,0x8b,0xd1 },
      (void *)hook_lua_getfenv,      (void **)&tramp_lua_getfenv,      want_compat },
    { "lua_setmetatable", 0x483aa0, 0x41cc20,  6, 0,
      { 0x40,0x53, 0x48,0x83,0xec,0x20 },
      (void *)hook_lua_setmetatable, (void **)&tramp_lua_setmetatable, want_compat },
    { "lua_getmetatable", 0x483810, 0x41c990,  7, 0,
      { 0x48,0x83,0xec,0x28, 0x4c,0x8b,0xd1 },
      (void *)hook_lua_getmetatable, (void **)&tramp_lua_getmetatable, want_compat },
    { "lua_gc",           0x483da0, 0x41cf20,  5, 0,
      { 0x48,0x89,0x5c,0x24,0x08 },
      (void *)hook_lua_gc,           (void **)&tramp_lua_gc,           want_gc },
    { "lua_resume",       0x489ac0, 0x422c50,  6, 0,
      { 0x40,0x53, 0x48,0x83,0xec,0x20 },
      (void *)hook_lua_resume,       (void **)&tramp_lua_resume,       want_compat },
    { "ll_require",       0x49a580, 0x433710,  5, 0,
      { 0x48,0x89,0x5c,0x24,0x08 },
      (void *)hook_ll_require,       (void **)&tramp_ll_require,       want_compat },
    { "lua_newstate",     0x48a060, 0x4231f0,  5, 0,
      { 0x48,0x89,0x5c,0x24,0x10 },
      (void *)hook_lua_newstate,     (void **)&tramp_lua_newstate,     want_hook },
    { "lua_close",        0x48a240, 0x4233d0,  5, 0,
      { 0x48,0x89,0x5c,0x24,0x08 },
      (void *)hook_lua_close,        (void **)&tramp_lua_close,        1 },
  };
  size_t nhooks = sizeof(hooks) / sizeof(hooks[0]);

  memcpy(hooks[5].sig, prof->lua_error_sig, 9);

  /* 2. Verify EVERY enabled hook's exact stolen prologue BEFORE patching anything. */
  for (i = 0; i < nhooks; i++) {
    uintptr_t rva;
    const uint8_t *site;
    if (!hooks[i].enabled) continue;
    rva = prof->is_client ? hooks[i].cli_rva : hooks[i].srv_rva;
    site = (const uint8_t *)(exe_base + rva);
    if (memcmp(site, hooks[i].sig, hooks[i].stolen_len) != 0) {
      oracle_win_log("Abort (%s): prologue mismatch at %s (rva=0x%llx)",
                     prof->name, hooks[i].name, (unsigned long long)rva);
      return;
    }
    active_count++;
  }
  if (active_count == 0) return;

  /* 3. Allocate near trampoline island (64B/hook). */
  island = alloc_near_trampoline(exe_base + 0x420000UL, nhooks * 64u);
  if (!island) {
    oracle_win_log("Abort (%s): VirtualAlloc near trampoline failed", prof->name);
    return;
  }

  /* 4. Build all detour stubs & original trampolines and validate rel32 bounds. */
  for (i = 0; i < nhooks; i++) {
    uintptr_t rva;
    uint8_t *site;
    uint8_t *slot = island + i * 64u;
    uint8_t *detour_stub = slot;
    uint8_t *orig_tramp  = slot + 16u;
    intptr_t rel;

    if (!hooks[i].enabled) continue;
    rva = prof->is_client ? hooks[i].cli_rva : hooks[i].srv_rva;
    site = (uint8_t *)(exe_base + rva);

    rel = (intptr_t)(detour_stub - (site + 5));
    if (rel < INT32_MIN || rel > INT32_MAX) {
      oracle_win_log("Abort (%s): rel32 overflow at %s", prof->name, hooks[i].name);
      VirtualFree(island, 0, MEM_RELEASE);
      return;
    }

    write_abs_jmp(detour_stub, (uintptr_t)hooks[i].hook_fn);
    detour_stub[14] = 0x90;
    detour_stub[15] = 0x90;

    if (!hooks[i].direct_only) {
      memcpy(orig_tramp, site, hooks[i].stolen_len);
      write_abs_jmp(orig_tramp + hooks[i].stolen_len, (uintptr_t)(site + hooks[i].stolen_len));
      if (hooks[i].tramp_out) *hooks[i].tramp_out = (void *)orig_tramp;
    }
  }

  VirtualProtect(island, nhooks * 64u, PAGE_EXECUTE_READ, &old_prot);
  FlushInstructionCache(GetCurrentProcess(), island, nhooks * 64u);

  /* 5. Patch hook sites with full rollback on VirtualProtect error. */
  {
    uint8_t saved[sizeof(hooks) / sizeof(hooks[0])][16];
    for (i = 0; i < nhooks; i++) {
      uintptr_t rva;
      uint8_t *site;
      uint8_t *detour_stub = island + i * 64u;
      int32_t rel32;
      size_t k;

      if (!hooks[i].enabled) continue;
      rva = prof->is_client ? hooks[i].cli_rva : hooks[i].srv_rva;
      site = (uint8_t *)(exe_base + rva);
      memcpy(saved[i], site, hooks[i].stolen_len);

      if (!VirtualProtect(site, 16, PAGE_EXECUTE_READWRITE, &old_prot)) {
        size_t j;
        oracle_win_log("Abort (%s): VirtualProtect failed at %s, rolling back",
                       prof->name, hooks[i].name);
        for (j = 0; j < i; j++) {
          uintptr_t jrva;
          uint8_t *jsite;
          DWORD jprot = 0;
          if (!hooks[j].enabled) continue;
          jrva = prof->is_client ? hooks[j].cli_rva : hooks[j].srv_rva;
          jsite = (uint8_t *)(exe_base + jrva);
          if (VirtualProtect(jsite, 16, PAGE_EXECUTE_READWRITE, &jprot)) {
            memcpy(jsite, saved[j], hooks[j].stolen_len);
            FlushInstructionCache(GetCurrentProcess(), jsite, 16);
            VirtualProtect(jsite, 16, jprot, &jprot);
          }
        }
        VirtualFree(island, 0, MEM_RELEASE);
        return;
      }

      rel32 = (int32_t)((intptr_t)(detour_stub - (site + 5)));
      site[0] = 0xe9;
      memcpy(site + 1, &rel32, sizeof(rel32));
      for (k = 5u; k < (size_t)hooks[i].stolen_len; k++) site[k] = 0x90;

      FlushInstructionCache(GetCurrentProcess(), site, 16);
      VirtualProtect(site, 16, old_prot, &old_prot);
    }
  }

  oracle_win_log("Attached to Vanilla %s: %zu passthrough hooks -> untouched PUC-Rio Lua 5.1.4 "
                 "(mask=0x%x, hook=%s, ring=%u)",
                 prof->name, active_count, g_sj_oracle.mask,
                 want_hook ? "ON" : "OFF", g_sj_oracle.ring_cap);
}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved)
{
  if (fdwReason == DLL_PROCESS_ATTACH) {
    g_self_module = (HMODULE)hinstDLL;
    DisableThreadLibraryCalls(hinstDLL);
    oracle_win64_attach();
  } else if (fdwReason == DLL_PROCESS_DETACH && !lpvReserved) {
    sj_oracle_shutdown();
    if (g_sj_oracle_tls_idx != TLS_OUT_OF_INDEXES) {
      TlsFree(g_sj_oracle_tls_idx);
      g_sj_oracle_tls_idx = TLS_OUT_OF_INDEXES;
    }
  }
  return TRUE;
}
