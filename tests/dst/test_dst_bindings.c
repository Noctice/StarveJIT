/*
** StarveJIT PR-7 DST Bindings & Sandboxing Test Suite
*/

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define sj_test_getcwd _getcwd
#define sj_test_chdir  _chdir
#else
#include <unistd.h>
#define sj_test_getcwd getcwd
#define sj_test_chdir  chdir
#endif

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "sj_dst_bindings.h"

typedef struct CrashRecord {
  int called;
  char err[256];
  char tb[2048];
} CrashRecord;

/* Mock Klei engine error-flag state (mirrors DST's lua_geterror/lua_seterror
   + luaD_pcall/luaB_pcall/luaB_xpcall contract tested by crash.py). */
static char g_mock_errbuf[4096];
static const char *g_mock_errptr = NULL;

static int mock_pcall_checked(lua_State *L, int nargs, int nresults, int errfunc)
{
  int rc = lua_pcall(L, nargs, nresults, errfunc);
  if (rc == 0 && g_mock_errptr != NULL)
    rc = LUA_ERRRUN;
  /* Debug inspection must not mutate non-string stack slots (e.g. numbers). */
  if (rc != 0) {
    const char *msg = (lua_gettop(L) > 0 && lua_type(L, -1) == LUA_TSTRING)
                        ? lua_tostring(L, -1) : NULL;
    (void)msg;
  }
  return rc;
}

static int mock_lua_pcall(lua_State *L)
{
  int status;
  luaL_checkany(L, 1);
  status = mock_pcall_checked(L, lua_gettop(L) - 1, LUA_MULTRET, 0);
  lua_pushboolean(L, (status == 0));
  lua_insert(L, 1);
  return lua_gettop(L);
}

static int mock_lua_xpcall(lua_State *L)
{
  int status;
  luaL_checkany(L, 2);
  lua_settop(L, 2);
  lua_insert(L, 1);
  status = mock_pcall_checked(L, 0, LUA_MULTRET, 1);
  lua_pushboolean(L, (status == 0));
  lua_replace(L, 1);
  return lua_gettop(L);
}

static int mock_db_errorfb(lua_State *L)
{
  int arg = 0;
  lua_State *L1 = L;
  if (lua_type(L, 1) == LUA_TTHREAD) {
    L1 = lua_tothread(L, 1);
    arg = 1;
  }
  int level = (L1 == L) ? 1 : 0;
  if (lua_isnumber(L, arg + 2)) {
    level = (int)lua_tointeger(L, arg + 2);
    lua_pop(L, 1);
  }
  if (lua_gettop(L) == arg) {
    lua_pushliteral(L, "");
  } else if (!lua_isstring(L, arg + 1)) {
    return 1;
  } else {
    lua_pushliteral(L, "\n");
  }
  lua_pushliteral(L, "LUA ERROR stack traceback:");
  lua_Debug ar;
  int firstpart = 1;
  while (lua_getstack(L1, level++, &ar)) {
    if (level > 12 && firstpart) {
      if (!lua_getstack(L1, level + 10, &ar)) {
        level--;
      } else {
        lua_pushliteral(L, "\n\t...");
        while (lua_getstack(L1, level + 10, &ar)) level++;
      }
      firstpart = 0;
      continue;
    }
    lua_pushliteral(L, "\n        ");
    lua_getinfo(L1, "Snl", &ar);
    lua_pushfstring(L, "%s", ar.source[0] == '@' ? ar.source + 1 : ar.source);
    if (ar.currentline > 0) lua_pushfstring(L, "(%d,1)", ar.currentline);
    if (*ar.namewhat != '\0') lua_pushfstring(L, " in function '%s'", ar.name);
    else if (*ar.what == 'm') lua_pushliteral(L, " in main chunk");
    else if (*ar.what == 'C' || *ar.what == 't') lua_pushliteral(L, " ?");
    lua_concat(L, lua_gettop(L) - arg);
  }
  lua_concat(L, lua_gettop(L) - arg);
  if (g_mock_errptr == NULL) {
    const char *s = (lua_type(L, -1) == LUA_TSTRING)
                      ? lua_tostring(L, -1) : "(traceback did not produce a string)";
    snprintf(g_mock_errbuf, sizeof(g_mock_errbuf), "%s", s);
    g_mock_errptr = g_mock_errbuf;
  }
  return 1;
}

static int mock_reset_error(lua_State *L)
{
  (void)L;
  g_mock_errptr = NULL;
  return 0;
}

static int mock_has_error(lua_State *L)
{
  lua_pushboolean(L, g_mock_errptr != NULL);
  return 1;
}

/* Mock Klei VFS luaL_loadfile (mirrors DST's VFS lookup + hashbang/bytecode
   blocking + hooked lua_load chunk loading for virtual Steam UGC paths). */
static int g_mock_vfs_calls = 0;
static int g_mock_vfs_nil_calls = 0;

static int mock_klei_vfs_loadfile(lua_State *L, const char *filename)
{
  typedef struct VfsEntry {
    const char *path;
    const char *content;
  } VfsEntry;
  static const VfsEntry entries[] = {
    {
      "../mods/workshop-3435352667/main/ia_preparedfoods.lua",
      "return { tropical_bouillabaisse = true, surfnturf = 42 }\n"
    },
    {
      "../mods/workshop-3435352667/main/ia_multret.lua",
      "return 'alpha', nil, 99, 'omega'\n"
    },
    {
      "../mods/workshop-3435352667/main/ia_empty.lua",
      "local _ = 1\n"
    },
    {
      "../mods/workshop-3435352667/main/ia_nested_a.lua",
      "local b = dofile('../mods/workshop-3435352667/main/ia_nested_b.lua')\n"
      "return 'A:' .. b\n"
    },
    {
      "../mods/workshop-3435352667/main/ia_nested_b.lua",
      "return 'B_OK'\n"
    },
    {
      "unsafedata/ia_cache.txt",
      "return { cached = 'unsafedata_ok' }\n"
    },
    {
      "../mods/workshop-3435352667/main/ia_syntax_err.lua",
      "local broken = ((\n"
    },
    {
      "../mods/workshop-3435352667/main/ia_runtime_err.lua",
      "error('VFS_RUNTIME_BOOM')\n"
    },
    {
      "../mods/workshop-3435352667/main/ia_compiled.luac",
      "\x1bLuaQ_blocked"
    },
    {
      "../mods/workshop-3435352667/main/ia_hashbang.lua",
      "#!/usr/bin/env lua\nreturn 1\n"
    },
    { NULL, NULL }
  };
  const VfsEntry *e;
  char chunkname[256];

  g_mock_vfs_calls++;
  if (filename == NULL) {
    g_mock_vfs_nil_calls++;
    return luaL_loadbuffer(L, "return 'STDIN_VFS_OK'\n", 22, "=stdin");
  }

  for (e = entries; e->path != NULL; e++) {
    if (strcmp(e->path, filename) == 0) {
      if ((unsigned char)e->content[0] == 0x1b) {
        lua_pushfstring(L, "@%s - Compiled Lua blocked.", filename);
        return 1;
      }
      if (e->content[0] == '#') {
        lua_pushfstring(L, "@%s - Hashbang blocked.", filename);
        return 1;
      }
      snprintf(chunkname, sizeof(chunkname), "@%s", filename);
      return luaL_loadbuffer(L, e->content, strlen(e->content), chunkname);
    }
  }

  lua_pushfstring(L, "cannot open %s: No such file or directory", filename);
  return LUA_ERRFILE;
}

static void test_crash_cb(lua_State *L, const char *err_msg,
                          const char *traceback, void *ud)
{
  CrashRecord *rec = (CrashRecord *)ud;
  (void)L;
  rec->called++;
  snprintf(rec->err, sizeof(rec->err), "%s", err_msg ? err_msg : "");
  snprintf(rec->tb, sizeof(rec->tb), "%s", traceback ? traceback : "");
}

int main(int argc, char **argv)
{
  const char *data_root;
  const char *mods_root;
  lua_State *L;
  StarveJITDSTConfig cfg;
  CrashRecord crash;
  int rc;

  if (argc < 3) {
    fprintf(stderr, "Usage: %s <data_root> <mods_root>\n", argv[0]);
    return 2;
  }
  data_root = argv[1];
  mods_root = argv[2];

  L = luaL_newstate();
  assert(L != NULL);
  luaL_openlibs(L);

  memset(&crash, 0, sizeof(crash));
  memset(&cfg, 0, sizeof(cfg));
  cfg.data_root = data_root;
  cfg.mods_root = mods_root;
  cfg.sandbox_io_os = 1;
  cfg.crash_handler = test_crash_cb;
  cfg.crash_userdata = &crash;
  assert(starvejit_dst_open(L, &cfg) == 0);

  /* 1. Verify kleiloadlua (source + .luac + chunkname + missing + syntax err),
        kleifileexists, kleiregistermods, sandboxed io.open, restricted os.* */
  const char *lua_tests =
    "assert(kleifileexists('scripts/hello.lua') == true)\n"
    "assert(kleifileexists('scripts\\\\hello.lua') == true)\n"
    "assert(kleifileexists('scripts/nonexistent.lua') == false)\n"
    "assert(kleifileexists('../mods/testmod/modmain.lua') == true)\n"
    "assert(kleifileexists('/etc/passwd') == false)\n"
    "assert(kleifileexists('../outside.lua') == false)\n"
    "\n"
    "-- kleiloadlua on source .lua with chunkname override\n"
    "local fn1 = kleiloadlua('scripts/hello.lua', nil, 'scripts/custom_name.lua')\n"
    "assert(type(fn1) == 'function')\n"
    "assert(debug.getinfo(fn1, 'S').source == '@scripts/custom_name.lua')\n"
    "assert(fn1(20) == 62)\n"
    "\n"
    "-- kleiloadlua on compiled \\x1bLuaQ .luac modmain\n"
    "local fn2 = kleiloadlua('../mods/testmod/modmain.lua', 'testmod', 'mods/testmod/modmain.lua')\n"
    "assert(type(fn2) == 'function', 'expected function, got ' .. tostring(fn2))\n"
    "assert(debug.getinfo(fn2, 'S').source == '@mods/testmod/modmain.lua')\n"
    "assert(fn2(10, nil, 32) == 42)\n"
    "\n"
    "-- kleiloadlua missing file -> nil; syntax error -> string\n"
    "assert(kleiloadlua('scripts/does_not_exist.lua') == nil)\n"
    "local bad = kleiloadlua('scripts/bad_syntax.lua')\n"
    "assert(type(bad) == 'string')\n"
    "\n"
    "-- kleiregistermods\n"
    "kleiregistermods({ { modname = 'testmod' } })\n"
    "\n"
    "-- Sandboxed io.open (matching live DST error semantics)\n"
    "local ok_abs, err_abs = pcall(io.open, '/etc/passwd', 'r')\n"
    "assert(not ok_abs and tostring(err_abs):find('invalid filepath', 1, true))\n"
    "local ok_trav, err_trav = pcall(io.open, '../etc/passwd', 'r')\n"
    "assert(not ok_trav and tostring(err_trav):find('invalid filepath', 1, true))\n"
    "local ok_wbad, err_wbad = pcall(io.open, 'scripts/evil.txt', 'w')\n"
    "assert(not ok_wbad and tostring(err_wbad):find('invalid filepath', 1, true))\n"
    "-- Overlong paths (> PATH_MAX) must fail cleanly instead of silently truncating\n"
    "local overlong_w = 'unsafedata/' .. string.rep('./', 2100) .. 'overlong.txt'\n"
    "local ok_olw, err_olw = pcall(io.open, overlong_w, 'w')\n"
    "assert(not ok_olw and tostring(err_olw):find('invalid filepath', 1, true))\n"
    "local overlong_r = 'scripts/' .. string.rep('./', 2100) .. 'hello.lua'\n"
    "local ok_olr, err_olr = pcall(io.open, overlong_r, 'r')\n"
    "assert(not ok_olr and tostring(err_olr):find('invalid filepath', 1, true))\n"
    "assert(kleifileexists(overlong_r) == false)\n"
    "assert(kleiloadlua(overlong_r) == nil)\n"
    "\n"
    "-- Allowed read in data_root & allowed write in unsafedata/\n"
    "local rf = assert(io.open('scripts/hello.lua', 'r'))\n"
    "local content = rf:read('*a'); rf:close()\n"
    "assert(#content > 0)\n"
    "local wf = assert(io.open('unsafedata/test_out.txt', 'w'))\n"
    "wf:write('starvejit_ok'); wf:close()\n"
    "local wf2 = assert(io.open('unsafedata/test_out.txt', 'r'))\n"
    "assert(wf2:read('*a') == 'starvejit_ok'); wf2:close()\n"
    "\n"
    "-- Restricted io/os surface matching official DST\n"
    "assert(io.popen == nil and io.tmpfile == nil)\n"
    "assert(os.execute == nil and os.remove == nil and os.rename == nil and os.getenv == nil)\n"
    "assert(type(os.clock) == 'function' and type(os.time) == 'function' and type(os.date) == 'function')\n"
    "\n"
    "-- Stealth check\n"
    "assert(_G.jit == nil and _G.ffi == nil and package.loaded.jit == nil)\n"
    "assert(type(starvejit) == 'table')\n";

  rc = luaL_loadstring(L, lua_tests);
  if (rc != 0) {
    fprintf(stderr, "load failed: %s\n", lua_tostring(L, -1));
    return 1;
  }
  rc = starvejit_dst_pcall(L, 0, 0);
  if (rc != 0) {
    fprintf(stderr, "test script failed: %s\n", lua_tostring(L, -1));
    return 1;
  }
  assert(crash.called == 0);

  /* 2. Verify registered mods retrieval */
  starvejit_dst_get_registered_mods(L);
  assert(lua_istable(L, -1));
  lua_rawgeti(L, -1, 1);
  lua_getfield(L, -1, "modname");
  assert(strcmp(lua_tostring(L, -1), "testmod") == 0);
  lua_pop(L, 3);

  /* 3. Verify Klei checkboolean / optboolean helpers */
  lua_pushboolean(L, 1);
  assert(starvejit_dst_checkboolean(L, -1) == 1);
  assert(starvejit_dst_optboolean(L, -1, 0) == 1);
  lua_pop(L, 1);
  lua_pushnil(L);
  assert(starvejit_dst_optboolean(L, -1, 1) == 1);
  lua_pop(L, 1);

  /* 4. Verify crash-reporter debug.traceback integration (including tail call!) */
  const char *crash_lua =
    "local function boom() error('DST_CRASH_MARKER') end\n"
    "local function middle() return boom() end\n"
    "local function top() middle() end\n"
    "top()\n";
  assert(luaL_loadbuffer(L, crash_lua, strlen(crash_lua), "@crash_test.lua") == 0);
  rc = starvejit_dst_pcall(L, 0, 0);
  assert(rc != 0);
  assert(crash.called == 1);
  assert(strstr(crash.err, "DST_CRASH_MARKER") != NULL);
  assert(strstr(crash.tb, "stack traceback:") != NULL);
  assert(strstr(crash.tb, "(tail call)") != NULL);
  assert(strstr(crash.tb, "crash_test.lua") != NULL);
  lua_pop(L, 1);

  /* 5. Verify Klei debug.traceback error-flag & Lua 5.1 pcall/xpcall parity */
  lua_getglobal(L, "debug");
  lua_pushcfunction(L, mock_db_errorfb);
  lua_setfield(L, -2, "traceback");
  lua_pop(L, 1);
  lua_pushcfunction(L, mock_lua_pcall);
  lua_setglobal(L, "pcall");
  lua_pushcfunction(L, mock_lua_xpcall);
  lua_setglobal(L, "xpcall");
  lua_pushcfunction(L, mock_reset_error);
  lua_setglobal(L, "__mock_reset_err");
  lua_pushcfunction(L, mock_has_error);
  lua_setglobal(L, "__mock_has_err");

  const char *error_flag_tests =
    "-- Non-string error(42, 0) must preserve numeric type\n"
    "local ok_n, val_n = pcall(function() error(42, 0) end)\n"
    "assert(ok_n == false and type(val_n) == 'number' and val_n == 42)\n"
    "assert(__mock_has_err() == false)\n"
    "\n"
    "-- Non-string debug.traceback returns object unchanged without flagging error\n"
    "local tbl = { k = 1 }\n"
    "assert(debug.traceback(tbl) == tbl and __mock_has_err() == false)\n"
    "assert(debug.traceback(nil) == nil and __mock_has_err() == false)\n"
    "assert(debug.traceback(false) == false and __mock_has_err() == false)\n"
    "\n"
    "-- Unwinding Lua error thrown inside C debug.traceback('a', {}) does not flag error\n"
    "local ok_u, err_u = pcall(debug.traceback, 'a', {})\n"
    "assert(ok_u == false and tostring(err_u):find('concatenate', 1, true))\n"
    "assert(__mock_has_err() == false)\n"
    "\n"
    "-- Large multret (50 values) through C pcall & xpcall\n"
    "local big = {}\n"
    "for i = 1, 50 do big[i] = i end\n"
    "local r1 = { pcall(unpack, big) }\n"
    "assert(r1[1] == true and #r1 == 51 and r1[51] == 50)\n"
    "local r2 = { xpcall(function() return unpack(big) end, function(e) return e end) }\n"
    "assert(r2[1] == true and #r2 == 51 and r2[51] == 50)\n"
    "\n"
    "-- Lua 5.1 xpcall semantics: nil errfunc succeeds on ok, 'error in error handling' on err\n"
    "local ok_x1, v_x1 = xpcall(function() return 'ok' end, nil)\n"
    "assert(ok_x1 == true and v_x1 == 'ok')\n"
    "local ok_x2, v_x2 = xpcall(function() error('boom') end, nil)\n"
    "assert(ok_x2 == false and v_x2 == 'error in error handling')\n"
    "local ok_x3, v_x3 = xpcall(function(a) return a end, function(e) return e end, 99)\n"
    "assert(ok_x3 == true and v_x3 == nil)\n"
    "\n"
    "-- Caught debug.traceback flags engine error without invoking xpcall errhandler\n"
    "local eh_ran = false\n"
    "local ok_tb, val_tb = xpcall(function() return debug.traceback('caught_err') end,\n"
    "                             function(e) eh_ran = true; return 'MOD:' .. tostring(e) end)\n"
    "assert(ok_tb == false and eh_ran == false and __mock_has_err() == true)\n"
    "assert(tostring(val_tb):find('LUA ERROR stack traceback:', 1, true))\n"
    "__mock_reset_err()\n"
    "\n"
    "-- Returning number after debug.traceback preserves number type\n"
    "local ok_rn, val_rn = pcall(function() debug.traceback('num_after_tb'); return 99 end)\n"
    "assert(ok_rn == false and type(val_rn) == 'number' and val_rn == 99 and __mock_has_err() == true)\n"
    "__mock_reset_err()\n"
    "\n"
    "-- Deep 30-frame stack with tail calls triggers ellipsis cleanly\n"
    "local function deep(n)\n"
    "  if n <= 0 then return debug.traceback('deep_marker') end\n"
    "  local r = deep(n - 1)\n"
    "  return r\n"
    "end\n"
    "local ok_d, val_d = pcall(deep, 30)\n"
    "assert(ok_d == false and __mock_has_err() == true)\n"
    "assert(tostring(val_d):find('...', 1, true) and tostring(val_d):find('deep_marker', 1, true))\n"
    "__mock_reset_err()\n";

  assert(luaL_loadbuffer(L, error_flag_tests, strlen(error_flag_tests), "@error_flag_tests.lua") == 0);
  rc = mock_pcall_checked(L, 0, 0, 0);
  if (rc != 0) {
    fprintf(stderr, "error_flag_tests failed: %s\n", lua_tostring(L, -1));
    return 1;
  }
  assert(g_mock_errptr == NULL);

  /* 6. Verify VFS dofile/loadfile routing (STARVEJIT-3D / STARVEJIT-3F) and
        package.preload sync for Klei's native luaopen_package. */
  {
    FILE *raw_fp = fopen("../mods/workshop-3435352667/main/ia_preparedfoods.lua", "rb");
    assert(raw_fp == NULL); /* Virtual UGC path MUST NOT exist on raw filesystem. */
  }
  starvejit_dst_install_vfs_file_funcs(L, mock_klei_vfs_loadfile);
  g_mock_vfs_calls = 0;
  g_mock_vfs_nil_calls = 0;

  const char *vfs_tests =
    "-- Stealth & Lua 5.1 parity: zero upvalues, C functions\n"
    "local di_do = debug.getinfo(dofile, 'Su')\n"
    "local di_ld = debug.getinfo(loadfile, 'Su')\n"
    "assert(di_do.what == 'C' and di_do.nups == 0, 'dofile info mismatch')\n"
    "assert(di_ld.what == 'C' and di_ld.nups == 0, 'loadfile info mismatch')\n"
    "\n"
    "-- Virtual Steam UGC path (Island Adventures STARVEJIT-3D/3F repro)\n"
    "local foods = dofile('../mods/workshop-3435352667/main/ia_preparedfoods.lua')\n"
    "assert(type(foods) == 'table' and foods.tropical_bouillabaisse == true and foods.surfnturf == 42)\n"
    "local fn_foods, err_foods = loadfile('../mods/workshop-3435352667/main/ia_preparedfoods.lua')\n"
    "assert(type(fn_foods) == 'function' and err_foods == nil)\n"
    "assert(debug.getinfo(fn_foods, 'S').source == '@../mods/workshop-3435352667/main/ia_preparedfoods.lua')\n"
    "assert(fn_foods().surfnturf == 42)\n"
    "\n"
    "-- unsafedata/*.txt via VFS dofile (ia_unsafe_require path)\n"
    "local cache = dofile('unsafedata/ia_cache.txt')\n"
    "assert(cache.cached == 'unsafedata_ok')\n"
    "\n"
    "-- Multiple return values (incl. nil hole, 0 values, and extra ignored args)\n"
    "local r1, r2, r3, r4 = dofile('../mods/workshop-3435352667/main/ia_multret.lua')\n"
    "assert(r1 == 'alpha' and r2 == nil and r3 == 99 and r4 == 'omega')\n"
    "local e1, e2, e3, e4 = dofile('../mods/workshop-3435352667/main/ia_multret.lua', 'extra1', 'extra2')\n"
    "assert(e1 == 'alpha' and e2 == nil and e3 == 99 and e4 == 'omega')\n"
    "local nempty = select('#', dofile('../mods/workshop-3435352667/main/ia_empty.lua'))\n"
    "assert(nempty == 0)\n"
    "\n"
    "-- Nested recursive dofile\n"
    "assert(dofile('../mods/workshop-3435352667/main/ia_nested_a.lua') == 'A:B_OK')\n"
    "\n"
    "-- nil / omitted filename forwards NULL to VFS luaL_loadfile (stdin)\n"
    "assert(dofile() == 'STDIN_VFS_OK')\n"
    "assert(dofile(nil) == 'STDIN_VFS_OK')\n"
    "local fn_nil = assert(loadfile(nil))\n"
    "assert(fn_nil() == 'STDIN_VFS_OK')\n"
    "\n"
    "-- Non-string argument raises Lua 5.1 arg error\n"
    "local ok_badarg, err_badarg = pcall(dofile, true)\n"
    "assert(not ok_badarg and tostring(err_badarg):find('bad argument #1', 1, true))\n"
    "\n"
    "-- Missing file: loadfile -> (nil, err), dofile -> error\n"
    "local fn_miss, err_miss = loadfile('../mods/workshop-3435352667/main/missing.lua')\n"
    "assert(fn_miss == nil and tostring(err_miss):find('cannot open', 1, true))\n"
    "local ok_miss, err_dmiss = pcall(dofile, '../mods/workshop-3435352667/main/missing.lua')\n"
    "assert(not ok_miss and tostring(err_dmiss):find('cannot open', 1, true))\n"
    "\n"
    "-- Syntax error: loadfile -> (nil, err), dofile -> error\n"
    "local fn_syn, err_syn = loadfile('../mods/workshop-3435352667/main/ia_syntax_err.lua')\n"
    "assert(fn_syn == nil and type(err_syn) == 'string')\n"
    "local ok_syn, err_dsyn = pcall(dofile, '../mods/workshop-3435352667/main/ia_syntax_err.lua')\n"
    "assert(not ok_syn and type(err_dsyn) == 'string')\n"
    "\n"
    "-- Klei blocked compiled bytecode & hashbang status propagation\n"
    "local fn_bc, err_bc = loadfile('../mods/workshop-3435352667/main/ia_compiled.luac')\n"
    "assert(fn_bc == nil and tostring(err_bc):find('Compiled Lua blocked', 1, true))\n"
    "local ok_bc, err_dbc = pcall(dofile, '../mods/workshop-3435352667/main/ia_compiled.luac')\n"
    "assert(not ok_bc and tostring(err_dbc):find('Compiled Lua blocked', 1, true))\n"
    "local fn_hb, err_hb = loadfile('../mods/workshop-3435352667/main/ia_hashbang.lua')\n"
    "assert(fn_hb == nil and tostring(err_hb):find('Hashbang blocked', 1, true))\n"
    "local ok_hb, err_dhb = pcall(dofile, '../mods/workshop-3435352667/main/ia_hashbang.lua')\n"
    "assert(not ok_hb and tostring(err_dhb):find('Hashbang blocked', 1, true))\n"
    "\n"
    "-- Runtime error inside dofile chunk propagates cleanly\n"
    "local ok_rt, err_rt = pcall(dofile, '../mods/workshop-3435352667/main/ia_runtime_err.lua')\n"
    "assert(not ok_rt and tostring(err_rt):find('VFS_RUNTIME_BOOM', 1, true))\n"
    "\n"
    "-- Mod saving original dofile/loadfile and overriding globals works cleanly\n"
    "local saved_dofile = dofile\n"
    "local saved_loadfile = loadfile\n"
    "dofile = function() return 'OVERRIDDEN' end\n"
    "loadfile = function() return function() return 'LD_OVERRIDDEN' end end\n"
    "assert(dofile('x') == 'OVERRIDDEN')\n"
    "assert(saved_dofile('../mods/workshop-3435352667/main/ia_nested_b.lua') == 'B_OK')\n"
    "assert(saved_loadfile('../mods/workshop-3435352667/main/ia_nested_b.lua')() == 'B_OK')\n"
    "dofile = saved_dofile\n"
    "loadfile = saved_loadfile\n";

  assert(luaL_loadbuffer(L, vfs_tests, strlen(vfs_tests), "@vfs_tests.lua") == 0);
  rc = lua_pcall(L, 0, 0, 0);
  if (rc != 0) {
    fprintf(stderr, "vfs_tests failed: %s\n", lua_tostring(L, -1));
    return 1;
  }
  assert(g_mock_vfs_calls >= 18);
  assert(g_mock_vfs_nil_calls == 3);

  /* Verify starvejit_dst_sync_package_preload() links a detached package.preload
     (as created by Klei's PUC-Rio luaopen_package) to StarveJIT's _PRELOAD table
     while preserving pre-existing entries and stealth guarantees. */
  {
    int top_before = lua_gettop(L);
    const char *preload_setup =
      "package.preload = { custom_mod = function() return 'CUSTOM_MOD_OK' end }\n";
    assert(luaL_dostring(L, preload_setup) == 0);
    starvejit_dst_sync_package_preload(L);
    assert(lua_gettop(L) == top_before);

    const char *preload_verify =
      "assert(require('custom_mod') == 'CUSTOM_MOD_OK')\n"
      "local ok_u, util = pcall(require, 'starvejit.util')\n"
      "assert(ok_u and type(util) == 'table')\n"
      "assert(package.preload.jit == nil and package.preload.ffi == nil)\n";
    rc = luaL_dostring(L, preload_verify);
    if (rc != 0) {
      fprintf(stderr, "preload_verify failed: %s\n", lua_tostring(L, -1));
      return 1;
    }
  }

  /* 7. B20/B21/2B-12: Verify starvejit_dst_open() is idempotent, defaults NULL
        cfg/mods_root to "../mods", and preserves explicit cfg->mods_root = ""
        as the ../mods/ mapping disable sentinel. */
  {
    assert(starvejit_dst_open(L, &cfg) == 0);
    rc = luaL_dostring(L,
      "local rf = assert(io.open('scripts/hello.lua', 'r'))\n"
      "local content = rf:read('*a'); rf:close()\n"
      "assert(#content > 0)\n"
      "local ok_abs, err_abs = pcall(io.open, '/etc/passwd', 'r')\n"
      "assert(not ok_abs and tostring(err_abs):find('invalid filepath', 1, true))\n"
    );
    if (rc != 0) {
      fprintf(stderr, "idempotent starvejit_dst_open failed: %s\n", lua_tostring(L, -1));
      return 1;
    }

    {
      char saved_cwd[PATH_MAX];
      assert(sj_test_getcwd(saved_cwd, sizeof(saved_cwd)) != NULL);
      assert(sj_test_chdir(data_root) == 0);

      lua_State *L_def = luaL_newstate();
      assert(L_def != NULL);
      luaL_openlibs(L_def);
      assert(starvejit_dst_open(L_def, NULL) == 0);
      rc = luaL_dostring(L_def,
        "assert(kleifileexists('scripts/hello.lua') == true)\n"
        "assert(kleifileexists('../mods/testmod/modmain.lua') == true)\n"
      );
      if (rc != 0) {
        sj_test_chdir(saved_cwd);
        fprintf(stderr, "NULL cfg default mods_root failed: %s\n", lua_tostring(L_def, -1));
        return 1;
      }

      StarveJITDSTConfig null_mods_cfg;
      memset(&null_mods_cfg, 0, sizeof(null_mods_cfg));
      null_mods_cfg.data_root = "";
      null_mods_cfg.mods_root = NULL;
      null_mods_cfg.sandbox_io_os = 1;
      assert(starvejit_dst_open(L_def, &null_mods_cfg) == 0);
      rc = luaL_dostring(L_def,
        "assert(kleifileexists('scripts/hello.lua') == true)\n"
        "assert(kleifileexists('../mods/testmod/modmain.lua') == true)\n"
        "local rf = assert(io.open('scripts/hello.lua', 'r'))\n"
        "assert(#rf:read('*a') > 0); rf:close()\n"
      );
      if (rc != 0) {
        sj_test_chdir(saved_cwd);
        fprintf(stderr, "NULL mods_root default failed: %s\n", lua_tostring(L_def, -1));
        return 1;
      }

      StarveJITDSTConfig disabled_mods_cfg;
      memset(&disabled_mods_cfg, 0, sizeof(disabled_mods_cfg));
      disabled_mods_cfg.data_root = "";
      disabled_mods_cfg.mods_root = "";
      disabled_mods_cfg.sandbox_io_os = 1;
      assert(starvejit_dst_open(L_def, &disabled_mods_cfg) == 0);
      rc = luaL_dostring(L_def,
        "assert(kleifileexists('scripts/hello.lua') == true)\n"
        "assert(kleifileexists('../mods/testmod/modmain.lua') == false)\n"
        "assert(kleiloadlua('../mods/testmod/modmain.lua') == nil)\n"
        "local rf = assert(io.open('scripts/hello.lua', 'r'))\n"
        "assert(#rf:read('*a') > 0); rf:close()\n"
      );
      if (rc != 0) {
        sj_test_chdir(saved_cwd);
        fprintf(stderr, "empty mods_root disable sentinel failed: %s\n", lua_tostring(L_def, -1));
        return 1;
      }
      lua_close(L_def);
      assert(sj_test_chdir(saved_cwd) == 0);
    }
  }

  /* 8. Verify l_dst_errhandler uses rawget for debug/traceback so a throwing
        _G.__index or debug.__index never causes LUA_ERRERR and skips crash_handler. */
  {
    lua_State *L_err = luaL_newstate();
    CrashRecord err_rec;
    StarveJITDSTConfig err_cfg;
    assert(L_err != NULL);
    luaL_openlibs(L_err);
    memset(&err_rec, 0, sizeof(err_rec));
    memset(&err_cfg, 0, sizeof(err_cfg));
    err_cfg.data_root = data_root;
    err_cfg.mods_root = mods_root;
    err_cfg.sandbox_io_os = 1;
    err_cfg.crash_handler = test_crash_cb;
    err_cfg.crash_userdata = &err_rec;
    assert(starvejit_dst_open(L_err, &err_cfg) == 0);

    assert(luaL_dostring(L_err,
      "rawset(_G, 'debug', nil)\n"
      "setmetatable(_G, { __index = function() error('STRICT_G_INDEX_BOOM') end })\n"
    ) == 0);
    assert(luaL_loadstring(L_err, "error('RAWGET_ERRHANDLER_MARKER')") == 0);
    rc = starvejit_dst_pcall(L_err, 0, 0);
    assert(rc == LUA_ERRRUN);
    assert(err_rec.called == 1);
    assert(strstr(err_rec.err, "RAWGET_ERRHANDLER_MARKER") != NULL);
    lua_pop(L_err, 1);

    assert(luaL_dostring(L_err,
      "rawset(_G, 'debug', setmetatable({}, { __index = function() error('DEBUG_INDEX_BOOM') end }))\n"
    ) == 0);
    assert(luaL_loadstring(L_err, "error('RAWGET_DEBUG_MARKER')") == 0);
    rc = starvejit_dst_pcall(L_err, 0, 0);
    assert(rc == LUA_ERRRUN);
    assert(err_rec.called == 2);
    assert(strstr(err_rec.err, "RAWGET_DEBUG_MARKER") != NULL);
    lua_pop(L_err, 1);
    lua_close(L_err);
  }

  lua_close(L);
  printf("DST_BINDINGS_OK\n");
  return 0;
}
