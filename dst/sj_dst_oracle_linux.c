/*
** StarveJIT Real-DST Vanilla Passthrough Oracle — Linux x86-64 (Build 765779)
**
** Loaded via LD_PRELOAD=build/libdst_oracle.so against the real, unmodified
** DST Dedicated Server (`dontstarve_dedicated_server_nullrenderer_x64`).
**
** Guarantees:
**   - 100% passthrough to Klei's original unmodified PUC-Rio Lua 5.1.4 VM
**     via exact stolen-prologue trampolines (NEVER replaces the VM!).
**   - 100% invisible to Lua obfuscators & anti-tamper checks by default:
**     never wraps Lua functions in Lua, never modifies _G / metatables /
**     C closure identities, never installs lua_sethook unless explicitly
**     opted in via STARVEJIT_ORACLE_HOOK=1.
**   - Verifies GNU Build-ID (Build 765779) and EVERY target function's exact
**     machine-code prologue before modifying a single byte (safely no-ops in
**     child/helper processes or when neither STARVEJIT_ORACLE_LOG nor
**     STARVEJIT_ORACLE_DUMP_CHUNKS is set).
**   - All internal Lua C API helper calls (lua_gettop, lua_type, lua_tolstring,
**     lua_getstack, lua_getinfo, lua_getlocal, lua_getupvalue, etc.) invoke
**     Klei's UNHOOKED native functions directly to avoid infinite recursion.
*/

#define _GNU_SOURCE
#include <elf.h>
#include <link.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "sj_dst_oracle_trace.h"

/* DST Dedicated Server Linux x86-64 Build 765779 GNU Build-ID */
static const uint8_t DST_BUILD_ID_765779[20] = {
  0xf8, 0xa0, 0xfb, 0x2c, 0xa6, 0xc3, 0x6a, 0x0f, 0x98, 0x18,
  0x6e, 0x6e, 0xb3, 0xf9, 0xf3, 0x5d, 0x97, 0x78, 0xb7, 0x6e
};

/* Verified Build 765779 Linux RVAs — hooked functions */
#define OFF_LUAL_LOADBUFFER   0x42f660UL
#define OFF_LUAL_LOADSTRING   0x42f6b0UL
#define OFF_LUAL_LOADFILE     0x42f370UL
#define OFF_LUA_LOAD          0x4212b0UL
#define OFF_LUA_PCALL         0x421200UL
#define OFF_LUA_ERROR         0x4214c0UL
#define OFF_LUA_CALL          0x4211a0UL
#define OFF_LUA_DUMP          0x421320UL
#define OFF_LUA_GETFIELD      0x420c20UL
#define OFF_LUA_SETFIELD      0x420e90UL
#define OFF_LUA_SETFENV       0x421100UL
#define OFF_LUA_GETFENV       0x420df0UL
#define OFF_LUA_SETMETATABLE  0x421020UL
#define OFF_LUA_GETMETATABLE  0x420d90UL
#define OFF_LUA_GC            0x421370UL
#define OFF_LUA_RESUME        0x4239f0UL
#define OFF_LL_REQUIRE        0x43a5f0UL
#define OFF_LUA_NEWSTATE      0x429a50UL
#define OFF_LUA_CLOSE         0x429cb0UL

/* Verified Build 765779 Linux RVAs — UNHOOKED helper functions */
#define OFF_LUA_GETTOP        0x420140UL
#define OFF_LUA_SETTOP        0x420160UL
#define OFF_LUA_TYPE          0x420350UL
#define OFF_LUA_TONUMBER      0x420550UL
#define OFF_LUA_TOBOOLEAN     0x420610UL
#define OFF_LUA_TOLSTRING     0x420650UL
#define OFF_LUA_GETUPVALUE    0x421650UL
#define OFF_LUA_SETHOOK       0x422170UL
#define OFF_LUA_GETSTACK      0x4221d0UL
#define OFF_LUA_GETLOCAL      0x422260UL
#define OFF_LUA_GETINFO       0x422320UL
#define OFF_LUAG_ERRORMSG     0x4227b0UL

/* Function pointer types matching PUC-Rio Lua 5.1.4 C ABI */
typedef const char *(*pfn_lua_Reader)(void *L, void *ud, size_t *sz);
typedef int         (*pfn_lua_Writer)(void *L, const void *p, size_t sz, void *ud);
typedef void       *(*pfn_lua_Alloc)(void *ud, void *ptr, size_t osize, size_t nsize);
typedef void        (*pfn_lua_Hook)(void *L, SjOracleDebug *ar);

typedef int         (*pfn_luaL_loadbuffer)(void *L, const char *buff, size_t sz, const char *name);
typedef int         (*pfn_luaL_loadstring)(void *L, const char *s);
typedef int         (*pfn_luaL_loadfile)(void *L, const char *filename);
typedef int         (*pfn_lua_load)(void *L, pfn_lua_Reader reader, void *dt, const char *chunkname);
typedef int         (*pfn_lua_pcall)(void *L, int nargs, int nresults, int errfunc);
typedef int         (*pfn_lua_error)(void *L);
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

/* Original trampolines (populated at attach time) */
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

/* Unhooked Klei native helpers */
static SjOracleLuaApi    g_api               = { 0 };
static pfn_luaG_errormsg g_orig_luaG_errormsg = NULL;
static pfn_lua_sethook   g_orig_lua_sethook   = NULL;

static uintptr_t g_pie_base = 0;

/* Safely read a string/tag from top of stack without mutating non-strings! */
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

/* --- Opt-in C-level lua_sethook callback (ONLY when STARVEJIT_ORACLE_HOOK=1) --- */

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

/* --- Tee reader for direct lua_load() & tee writer for lua_dump() -------- */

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
  if (p && chunk_sz > 0) {
    sj_oracle_teebuf_append(&tr->buf, p, chunk_sz);
  }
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
    /* Restore call_depth in case an inner lua_call longjmped past hook_lua_call */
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
  /* Call Klei's native luaG_errormsg directly (zero trampoline frame on stack). */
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

/* --- ELF Build-ID discovery & near trampoline builder -------------------- */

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
  if (info->dlpi_name && info->dlpi_name[0] != '\0') return 0;

  out->base = (uintptr_t)info->dlpi_addr;
  for (i = 0; i < info->dlpi_phnum; i++) {
    const Elf64_Phdr *ph = &info->dlpi_phdr[i];
    const uint8_t *p, *end;
    if (ph->p_type != PT_NOTE) continue;
    p = (const uint8_t *)(info->dlpi_addr + ph->p_vaddr);
    end = p + ph->p_memsz;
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

static uint8_t *alloc_near_trampoline(uintptr_t near_addr, size_t sz)
{
  long pagesz = sysconf(_SC_PAGESIZE);
  uintptr_t step = 0x200000UL;
  uintptr_t max_off = 0x60000000UL;
  uintptr_t off;
  size_t map_sz = (sz + (size_t)pagesz - 1u) & ~((size_t)pagesz - 1u);

  for (off = step; off <= max_off; off += step) {
    uintptr_t candidates[2];
    int n = 0, k;
    candidates[n++] = (near_addr + off) & ~((uintptr_t)pagesz - 1u);
    if (near_addr > off + 0x100000UL)
      candidates[n++] = (near_addr - off) & ~((uintptr_t)pagesz - 1u);
    for (k = 0; k < n; k++) {
      void *mem = mmap((void *)candidates[k], map_sz,
                       PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
      if (mem == MAP_FAILED) continue;
      {
        intptr_t diff = (intptr_t)((uintptr_t)mem - near_addr);
        if (diff >= -0x70000000L && diff <= 0x70000000L)
          return (uint8_t *)mem;
      }
      munmap(mem, map_sz);
    }
  }
  return NULL;
}

/* Hook descriptor table — exact stolen prologues verified against Build 765779 */
typedef struct LinuxOracleHook {
  const char *name;
  uintptr_t rva;
  uint8_t sig_len;        /* total bytes verified starting at +0 (4 + stolen_after_endbr) */
  int8_t  reloc_off;      /* offset of rel32 disp inside stolen[0..], or -1 if none */
  uintptr_t reloc_target; /* expected RVA target of rel32 instruction, or 0 */
  int direct_only;        /* 1 = no trampoline needed (e.g. lua_error -> luaG_errormsg) */
  uint8_t sig[20];
  void *hook_fn;
  void **tramp_out;
  int enabled;
} LinuxOracleHook;

static void write_abs_jmp(uint8_t *dst, uintptr_t target)
{
  dst[0] = 0xff; dst[1] = 0x25;
  dst[2] = 0x00; dst[3] = 0x00; dst[4] = 0x00; dst[5] = 0x00;
  memcpy(dst + 6, &target, sizeof(target));
}

__attribute__((destructor))
static void oracle_linux_fini(void)
{
  sj_oracle_shutdown();
}

__attribute__((constructor))
static void oracle_linux_init(void)
{
  MainExeInfo exe;
  long pagesz;
  uint8_t *island;
  size_t island_sz;
  size_t i, active_count = 0;
  int want_load, want_call, want_dump, want_field, want_compat, want_gc, want_hook;

  sj_oracle_init_ex(0);
  if (!sj_oracle_is_active()) return;

  memset(&exe, 0, sizeof(exe));
  dl_iterate_phdr(find_main_exe_cb, &exe);
  if (!exe.has_build_id || memcmp(exe.build_id, DST_BUILD_ID_765779, 20) != 0)
    return;

  g_pie_base = exe.base;

  /* 1. Verify endbr64 prologue of all unhooked Klei native helpers first. */
  {
    const uintptr_t helpers[] = {
      OFF_LUA_GETTOP, OFF_LUA_SETTOP, OFF_LUA_TYPE, OFF_LUA_TONUMBER,
      OFF_LUA_TOBOOLEAN, OFF_LUA_TOLSTRING, OFF_LUA_GETUPVALUE,
      OFF_LUA_SETHOOK, OFF_LUA_GETSTACK, OFF_LUA_GETLOCAL,
      OFF_LUA_GETINFO, OFF_LUAG_ERRORMSG
    };
    for (i = 0; i < sizeof(helpers) / sizeof(helpers[0]); i++) {
      const uint8_t *p = (const uint8_t *)(g_pie_base + helpers[i]);
      if (p[0] != 0xf3 || p[1] != 0x0f || p[2] != 0x1e || p[3] != 0xfa) {
        fprintf(stderr, "[StarveJIT-Oracle] Abort: helper prologue mismatch at 0x%lx\n",
                (unsigned long)helpers[i]);
        return;
      }
    }
  }

  /* Bind unhooked Klei helpers (NEVER hooked, zero recursion). */
  g_api.gettop     = (int (*)(void *))(g_pie_base + OFF_LUA_GETTOP);
  g_api.settop     = (void (*)(void *, int))(g_pie_base + OFF_LUA_SETTOP);
  g_api.type       = (int (*)(void *, int))(g_pie_base + OFF_LUA_TYPE);
  g_api.tonumber   = (double (*)(void *, int))(g_pie_base + OFF_LUA_TONUMBER);
  g_api.toboolean  = (int (*)(void *, int))(g_pie_base + OFF_LUA_TOBOOLEAN);
  g_api.tolstring  = (const char *(*)(void *, int, size_t *))(g_pie_base + OFF_LUA_TOLSTRING);
  g_api.getstack   = (int (*)(void *, int, SjOracleDebug *))(g_pie_base + OFF_LUA_GETSTACK);
  g_api.getinfo    = (int (*)(void *, const char *, SjOracleDebug *))(g_pie_base + OFF_LUA_GETINFO);
  g_api.getlocal   = (const char *(*)(void *, const SjOracleDebug *, int))(g_pie_base + OFF_LUA_GETLOCAL);
  g_api.getupvalue = (const char *(*)(void *, int, int))(g_pie_base + OFF_LUA_GETUPVALUE);
  g_orig_luaG_errormsg = (pfn_luaG_errormsg)(g_pie_base + OFF_LUAG_ERRORMSG);
  g_orig_lua_sethook   = (pfn_lua_sethook)(g_pie_base + OFF_LUA_SETHOOK);

  want_load   = sj_oracle_wants_load_or_dump();
  want_call   = sj_oracle_wants(SJ_ORACLE_EV_CALL);
  want_dump   = sj_oracle_wants_dump();
  want_field  = sj_oracle_wants(SJ_ORACLE_EV_FIELD);
  want_compat = sj_oracle_wants(SJ_ORACLE_EV_COMPAT);
  want_gc     = want_compat || sj_oracle_wants(SJ_ORACLE_EV_TICK);
  want_hook   = sj_oracle_hook_enabled();

  LinuxOracleHook hooks[] = {
    { "luaL_loadbuffer",  OFF_LUAL_LOADBUFFER,  17, -1, 0, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x48,0x83,0xec,0x28,0x64,0x48,0x8b,0x04,0x25,0x28,0x00,0x00,0x00 },
      (void *)hook_luaL_loadbuffer,  (void **)&tramp_luaL_loadbuffer,  want_load },
    { "luaL_loadstring",  OFF_LUAL_LOADSTRING,   9, -1, 0, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x49,0x89,0xf4 },
      (void *)hook_luaL_loadstring,  (void **)&tramp_luaL_loadstring,  want_load },
    { "luaL_loadfile",    OFF_LUAL_LOADFILE,    10, -1, 0, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x55,0x53 },
      (void *)hook_luaL_loadfile,    (void **)&tramp_luaL_loadfile,    want_load },
    { "lua_load",         OFF_LUA_LOAD,         11, -1, 0, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x41,0x54,0x49,0x89,0xcc },
      (void *)hook_lua_load,         (void **)&tramp_lua_load,         want_load },
    { "lua_pcall",        OFF_LUA_PCALL,        10, -1, 0, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x55,0x4c,0x63,0xce,0x89,0xd5 },
      (void *)hook_lua_pcall,        (void **)&tramp_lua_pcall,        1 },
    { "lua_error",        OFF_LUA_ERROR,        13,  5, OFF_LUAG_ERRORMSG, 1,
      { 0xf3,0x0f,0x1e,0xfa, 0x48,0x83,0xec,0x08,0xe8,0xe3,0x12,0x00,0x00 },
      (void *)hook_lua_error,        NULL,                             1 },
    { "lua_call",         OFF_LUA_CALL,         15, -1, 0, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x55,0x48,0x63,0xc6,0x48,0xc7,0xc6,0xf0,0xff,0xff,0xff },
      (void *)hook_lua_call,         (void **)&tramp_lua_call,         want_call },
    { "lua_dump",         OFF_LUA_DUMP,         12, -1, 0, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x48,0x8b,0x47,0x10,0x83,0x78,0xf8,0x06 },
      (void *)hook_lua_dump,         (void **)&tramp_lua_dump,         want_dump },
    { "lua_getfield",     OFF_LUA_GETFIELD,     10, -1, 0, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x48,0x89,0xd5 },
      (void *)hook_lua_getfield,     (void **)&tramp_lua_getfield,     want_field },
    { "lua_setfield",     OFF_LUA_SETFIELD,     10, -1, 0, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x55,0x48,0x89,0xd5 },
      (void *)hook_lua_setfield,     (void **)&tramp_lua_setfield,     want_field },
    { "lua_setfenv",      OFF_LUA_SETFENV,      10, -1, 0, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0x53,0x48,0x89,0xfb },
      (void *)hook_lua_setfenv,      (void **)&tramp_lua_setfenv,      want_compat },
    { "lua_getfenv",      OFF_LUA_GETFENV,      12,  4, 0x41fe50UL, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x49,0x89,0xf8,0xe8,0x54,0xf0,0xff,0xff },
      (void *)hook_lua_getfenv,      (void **)&tramp_lua_getfenv,      want_compat },
    { "lua_setmetatable", OFF_LUA_SETMETATABLE, 13,  5, 0x41fe50UL, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x53,0x48,0x89,0xfb,0xe8,0x23,0xee,0xff,0xff },
      (void *)hook_lua_setmetatable, (void **)&tramp_lua_setmetatable, want_compat },
    { "lua_getmetatable", OFF_LUA_GETMETATABLE, 12,  4, 0x41fe50UL, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x49,0x89,0xf8,0xe8,0xb4,0xf0,0xff,0xff },
      (void *)hook_lua_getmetatable, (void **)&tramp_lua_getmetatable, want_compat },
    { "lua_gc",           OFF_LUA_GC,           10, -1, 0, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x55,0x53,0x48,0x83,0xec,0x08 },
      (void *)hook_lua_gc,           (void **)&tramp_lua_gc,           want_gc },
    { "lua_resume",       OFF_LUA_RESUME,       12, -1, 0, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x55,0x48,0x89,0xfd,0x48,0x83,0xec,0x10 },
      (void *)hook_lua_resume,       (void **)&tramp_lua_resume,       want_compat },
    { "ll_require",       OFF_LL_REQUIRE,       13, -1, 0, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x41,0x55,0x31,0xd2,0xbe,0x01,0x00,0x00,0x00 },
      (void *)hook_ll_require,       (void **)&tramp_ll_require,       want_compat },
    { "lua_newstate",     OFF_LUA_NEWSTATE,     11, -1, 0, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x41,0x54,0xb9,0x78,0x02,0x00,0x00 },
      (void *)hook_lua_newstate,     (void **)&tramp_lua_newstate,     want_hook },
    { "lua_close",        OFF_LUA_CLOSE,        13,  5, 0x4298c0UL, 0,
      { 0xf3,0x0f,0x1e,0xfa, 0x55,0x53,0x48,0x8d,0x1d,0x03,0xfc,0xff,0xff },
      (void *)hook_lua_close,        (void **)&tramp_lua_close,        1 },
  };
  size_t nhooks = sizeof(hooks) / sizeof(hooks[0]);

  /* 2. Verify EVERY enabled hook's exact stolen prologue BEFORE patching anything. */
  for (i = 0; i < nhooks; i++) {
    const uint8_t *site;
    if (!hooks[i].enabled) continue;
    site = (const uint8_t *)(g_pie_base + hooks[i].rva);
    if (memcmp(site, hooks[i].sig, hooks[i].sig_len) != 0) {
      fprintf(stderr,
              "[StarveJIT-Oracle] Abort: prologue mismatch at %s (rva=0x%lx)\n",
              hooks[i].name, (unsigned long)hooks[i].rva);
      return;
    }
    active_count++;
  }
  if (active_count == 0) return;

  /* 3. Allocate near trampoline island (64 bytes per hook: 16B detour + 48B orig tramp). */
  pagesz = sysconf(_SC_PAGESIZE);
  island_sz = ((nhooks * 64u) + (size_t)pagesz - 1u) & ~((size_t)pagesz - 1u);
  island = alloc_near_trampoline(g_pie_base + 0x420000UL, island_sz);
  if (!island) {
    fprintf(stderr, "[StarveJIT-Oracle] Abort: failed to mmap near trampoline\n");
    return;
  }

  /* 4. Build all detour stubs & original-function trampolines and validate rel32 bounds. */
  for (i = 0; i < nhooks; i++) {
    uint8_t *site;
    uint8_t *slot = island + i * 64u;
    uint8_t *detour_stub = slot;
    uint8_t *orig_tramp  = slot + 16u;
    size_t stolen_len;
    intptr_t rel;

    if (!hooks[i].enabled) continue;
    site = (uint8_t *)(g_pie_base + hooks[i].rva);
    stolen_len = (size_t)hooks[i].sig_len - 4u;

    rel = (intptr_t)(detour_stub - (site + 9));
    if (rel < INT32_MIN || rel > INT32_MAX) {
      fprintf(stderr, "[StarveJIT-Oracle] Abort: rel32 overflow for %s\n", hooks[i].name);
      munmap(island, island_sz);
      return;
    }

    /* Detour stub: jmp qword ptr [rip+0]; <hook_fn> */
    write_abs_jmp(detour_stub, (uintptr_t)hooks[i].hook_fn);
    detour_stub[14] = 0x90;
    detour_stub[15] = 0x90;

    if (!hooks[i].direct_only) {
      /* Original trampoline: endbr64 + stolen bytes (relocated) + abs jmp to site+sig_len */
      orig_tramp[0] = 0xf3; orig_tramp[1] = 0x0f; orig_tramp[2] = 0x1e; orig_tramp[3] = 0xfa;
      memcpy(orig_tramp + 4, site + 4, stolen_len);

      if (hooks[i].reloc_off >= 0) {
        size_t roff = (size_t)hooks[i].reloc_off;
        uintptr_t target = g_pie_base + hooks[i].reloc_target;
        uintptr_t tramp_next_ip = (uintptr_t)(orig_tramp + 4u + roff + 4u);
        intptr_t new_disp = (intptr_t)(target - tramp_next_ip);
        int32_t d32;
        if (new_disp < INT32_MIN || new_disp > INT32_MAX) {
          fprintf(stderr, "[StarveJIT-Oracle] Abort: trampoline reloc overflow for %s\n", hooks[i].name);
          munmap(island, island_sz);
          return;
        }
        d32 = (int32_t)new_disp;
        memcpy(orig_tramp + 4u + roff, &d32, sizeof(d32));
      }

      write_abs_jmp(orig_tramp + 4u + stolen_len, (uintptr_t)(site + hooks[i].sig_len));
      if (hooks[i].tramp_out) *hooks[i].tramp_out = (void *)orig_tramp;
    }
  }

  /* 5. Mark island RX (W^X) BEFORE redirecting host sites. */
  mprotect(island, island_sz, PROT_READ | PROT_EXEC);
  __builtin___clear_cache((char *)island, (char *)(island + island_sz));

  /* 6. Patch each active hook site (+4..+8 = jmp rel32 to detour_stub; NOP-pad remainder). */
  for (i = 0; i < nhooks; i++) {
    uint8_t *site;
    uint8_t *detour_stub = island + i * 64u;
    uintptr_t pstart, pend;
    int32_t rel32;
    size_t k;

    if (!hooks[i].enabled) continue;
    site = (uint8_t *)(g_pie_base + hooks[i].rva);
    pstart = ((uintptr_t)site) & ~((uintptr_t)pagesz - 1u);
    pend = (((uintptr_t)site + hooks[i].sig_len) + (uintptr_t)pagesz - 1u) & ~((uintptr_t)pagesz - 1u);

    if (mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
      perror("[StarveJIT-Oracle] mprotect RWX failed");
      return;
    }

    rel32 = (int32_t)((intptr_t)(detour_stub - (site + 9)));
    site[4] = 0xe9;
    memcpy(site + 5, &rel32, sizeof(rel32));
    for (k = 9u; k < (size_t)hooks[i].sig_len; k++) site[k] = 0x90;

    __builtin___clear_cache((char *)site, (char *)(site + hooks[i].sig_len));
    mprotect((void *)pstart, pend - pstart, PROT_READ | PROT_EXEC);
  }

  fprintf(stderr,
          "[StarveJIT-Oracle] Attached to Vanilla DST Server Linux (build 765779): "
          "%zu passthrough hooks -> untouched PUC-Rio Lua 5.1.4 (mask=0x%x, hook=%s, ring=%u)\n",
          active_count, g_sj_oracle.mask,
          want_hook ? "ON" : "OFF", g_sj_oracle.ring_cap);
}
