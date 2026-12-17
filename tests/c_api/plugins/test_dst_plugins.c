/*
** StarveJIT Layer 1 + Layer 2 DST Lua Plugin Host Test Suite (Linux & Win64)
**
** Verifies:
**   1. STARVEJIT_DST_PLUGINS env policy (Client=1 default, Server=0 default,
**      hard kill-switch 0/false/off/no, explicit opt-in 1/true/on/yes).
**   2. Stealth & Lua 5.1 parity: zero _G / package.loaded / package.preload
**      leakage of ffi/jit/io2, require() keeps what=="C", fenv==package,
**      nups==0, exact "to 'require'" bad-arg error, embedded-NUL rejection,
**      1LL/1ULL/1i rejected outside plugin chunks, Klei restricted _G.os
**      preserved while plugins see full os.getenv.
**   3. Isolated Layer 1 FFI inside plugins: ffi.cdef/new/cast/typeof/gc,
**      idempotent luaopen_ffi(L), JIT-compiled FFI array loop, FFI callback,
**      hot MJIT-compiled LJ_TCDATA equality across all 4 bytecode pairs
**      (ISEQP/ISNEP, ISEQN/ISNEN, ISEQV/ISNEV, ISEQS/ISNES incl. nil ptr,
**      int64/uint64, NaN, enum-to-string, and metatype __eq), plus 1LL/1ULL/1i
**      inside plugin_main.lua & ctx.import() with unwind-safe lexer restore.
**   4. Full Layer 2 plugin.json contract: UTF-8 BOM, native section graceful
**      skip, "native": null quiet ignore, native-only graceful skip, malformed
**      / unpaired low-surrogate / reserved / duplicate / symmetric-collision /
**      missing-dep / cyclic-dep rejection, stable topological sort, staged
**      ctx.services:publish (rollback on crash + skip downstream consumers if
**      provider crashes or omits publish).
**   5. Security defenses: path traversal (..), absolute paths, symlink escape
**      (POSIX), raw \x1b, BOM+\x1b, and double-BOM+\x1b bytecode rejection.
**   6. ModManager.LoadMods post-hook via require("mods"), WorldGen guard
**      (ModManager.worldgen & WORLDGEN_MAIN), failedmods & IsModCompatibleWithMode
**      filtering, single-run attempted guard per lua_State, Reset() re-run,
**      and post-init lazy plugin require() preserving plugin_depth.
**   7. UTF-8 io2 open/read/write/seek/lines, invalid mode & negative read
**      rejection (CRT safety), forward-slash normalization in injector getters,
**      ctx.get_config, GLOBAL.setmetatable(env, ...), and require() delegation.
*/

#if !defined(_WIN32)
#define _GNU_SOURCE
#endif

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "sj_dst_plugins.h"

/* Test-only co-load probe exported by dst/sj_dst_plugins.c */
extern void sj_dst_plugins_set_test_coload_probe(const char *(*fn)(void));

/* Captured plugin log buffer for asserting warning/skip messages. */
static char g_log_buf[65536];
static size_t g_log_len = 0;

static void test_log_cb(const char *msg)
{
  size_t n = strlen(msg);
  if (g_log_len + n + 2 < sizeof(g_log_buf)) {
    memcpy(g_log_buf + g_log_len, msg, n);
    g_log_len += n;
    g_log_buf[g_log_len++] = '\n';
    g_log_buf[g_log_len] = '\0';
  }
}

static void reset_log(void)
{
  g_log_len = 0;
  g_log_buf[0] = '\0';
}

/* --- Cross-Platform Env / FS Helpers (Linux & Win64) --------------------- */

static void set_env_var(const char *k, const char *v)
{
#if defined(_WIN32)
  assert(_putenv_s(k, v) == 0);
#else
  assert(setenv(k, v, 1) == 0);
#endif
}

static void unset_env_var(const char *k)
{
#if defined(_WIN32)
  assert(_putenv_s(k, "") == 0);
#else
  assert(unsetenv(k) == 0);
#endif
}

#if defined(_WIN32)
static void to_wide_utf8(const char *s, wchar_t *out, size_t cap)
{
  int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, out, (int)cap);
  assert(n > 0);
}

static void mkdir_p(const char *path)
{
  char tmp[2048];
  char *p;
  wchar_t wtmp[2048];
  snprintf(tmp, sizeof(tmp), "%s", path);
  for (p = tmp; *p; p++) {
    if (*p == '/' || *p == '\\') {
      if (p == tmp || (p == tmp + 2 && tmp[1] == ':')) continue;
      {
        char saved = *p;
        *p = '\0';
        to_wide_utf8(tmp, wtmp, 2048);
        CreateDirectoryW(wtmp, NULL);
        *p = saved;
      }
    }
  }
  to_wide_utf8(tmp, wtmp, 2048);
  CreateDirectoryW(wtmp, NULL);
}

static FILE *open_wb_utf8(const char *path)
{
  wchar_t wpath[2048];
  to_wide_utf8(path, wpath, 2048);
  return _wfopen(wpath, L"wb");
}

static void remove_tree_win32(const wchar_t *dir)
{
  wchar_t pat[2048];
  WIN32_FIND_DATAW fd;
  HANDLE h;
  swprintf(pat, 2048, L"%ls\\*", dir);
  h = FindFirstFileW(pat, &fd);
  if (h != INVALID_HANDLE_VALUE) {
    do {
      wchar_t child[2048];
      if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
        continue;
      swprintf(child, 2048, L"%ls\\%ls", dir, fd.cFileName);
      if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        remove_tree_win32(child);
      } else {
        SetFileAttributesW(child, FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(child);
      }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
  }
  RemoveDirectoryW(dir);
}
#else
static void mkdir_p(const char *path)
{
  char tmp[2048];
  char *p;
  snprintf(tmp, sizeof(tmp), "%s", path);
  for (p = tmp + 1; *p; p++) {
    if (*p == '/') {
      *p = '\0';
      mkdir(tmp, 0755);
      *p = '/';
    }
  }
  mkdir(tmp, 0755);
}

static FILE *open_wb_utf8(const char *path)
{
  return fopen(path, "wb");
}
#endif

static void write_text(const char *path, const char *content)
{
  FILE *fp = open_wb_utf8(path);
  assert(fp != NULL);
  fwrite(content, 1, strlen(content), fp);
  fclose(fp);
}

static void write_bytes(const char *path, const unsigned char *data, size_t len)
{
  FILE *fp = open_wb_utf8(path);
  assert(fp != NULL);
  fwrite(data, 1, len, fp);
  fclose(fp);
}

static void must_dostring(lua_State *L, const char *code)
{
  if (luaL_dostring(L, code) != 0) {
    fprintf(stderr, "Lua error: %s\nPlugin logs:\n%s\n", lua_tostring(L, -1), g_log_buf);
    abort();
  }
}

/* Open StarveJIT standard libs + simulate Klei's restricted _G.os (no getenv). */
static lua_State *new_dst_like_state(int is_client)
{
  const char *joff = getenv("STARVEJIT_TEST_JOFF");
  lua_State *L = luaL_newstate();
  assert(L != NULL);
  luaL_openlibs(L);
  if (joff && joff[0] == '1') {
    luaJIT_setmode(L, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF);
  }

  /* Simulate Klei's restricted _G.os (only clock/date/difftime/time, no getenv). */
  must_dostring(L,
    "local orig_os = os\n"
    "local klei_os = { clock = orig_os.clock, date = orig_os.date, difftime = orig_os.difftime, time = orig_os.time }\n"
    "_G.os = klei_os\n"
    "package.loaded.os = klei_os\n"
  );

  sj_dst_plugins_init(L, is_client, test_log_cb);
  return L;
}

static void test_env_policy(void)
{
  unset_env_var("STARVEJIT_DST_PLUGINS");
  assert(sj_dst_plugins_is_enabled(1) == 1);
  assert(sj_dst_plugins_is_enabled(0) == 0);

  set_env_var("STARVEJIT_DST_PLUGINS", "0");
  assert(sj_dst_plugins_is_enabled(1) == 0);
  assert(sj_dst_plugins_is_enabled(0) == 0);

  set_env_var("STARVEJIT_DST_PLUGINS", "false");
  assert(sj_dst_plugins_is_enabled(1) == 0);

  set_env_var("STARVEJIT_DST_PLUGINS", "OFF");
  assert(sj_dst_plugins_is_enabled(1) == 0);

  set_env_var("STARVEJIT_DST_PLUGINS", "1");
  assert(sj_dst_plugins_is_enabled(1) == 1);
  assert(sj_dst_plugins_is_enabled(0) == 1);

  set_env_var("STARVEJIT_DST_PLUGINS", "true");
  assert(sj_dst_plugins_is_enabled(0) == 1);

  unset_env_var("STARVEJIT_DST_PLUGINS");
}

static void test_luaopen_ffi_idempotent(void)
{
  const void *ffi_ptr1;
  const void *ffi_ptr2;
  lua_State *L = luaL_newstate();
  assert(L != NULL);
  luaL_openlibs(L);

  /* Simulate internal ctype_loadffi(L): open ffi, discard stack ref, then run
  ** minor + full GC cycles and churn 2,000 tables to prove cts->miscmap (and
  ** its cached ffi table) stays rooted with zero UAF / zero CTState leak. */
  lua_pushcfunction(L, luaopen_ffi);
  lua_call(L, 0, 1);
  assert(lua_istable(L, -1));
  ffi_ptr1 = lua_topointer(L, -1);
  lua_pop(L, 1);

  must_dostring(L,
    "collectgarbage('collect')\n"
    "local t = {}\n"
    "for i = 1, 2000 do t[i] = { a = i, b = tostring(i) } end\n"
    "t = nil\n"
    "collectgarbage('collect')\n"
    "collectgarbage('collect')\n"
    "assert(rawget(_G, 'ffi') == nil)\n"
    "assert(package.loaded.ffi == nil)\n"
    "assert(package.preload.ffi == nil)\n"
  );

  /* Second luaopen_ffi(L) must return the exact same cached table! */
  lua_pushcfunction(L, luaopen_ffi);
  lua_call(L, 0, 1);
  assert(lua_istable(L, -1));
  ffi_ptr2 = lua_topointer(L, -1);
  assert(ffi_ptr1 == ffi_ptr2);
  lua_pushcfunction(L, luaopen_ffi);
  lua_call(L, 0, 1);
  assert(lua_rawequal(L, -1, -2) == 1);
  lua_pop(L, 2);

  must_dostring(L,
    "assert(rawget(_G, 'ffi') == nil)\n"
    "assert(package.loaded.ffi == nil)\n"
    "assert(package.preload.ffi == nil)\n"
  );
  lua_close(L);
}

static void assert_stealth_invariants(lua_State *L)
{
  must_dostring(L,
    "assert(rawget(_G, 'ffi') == nil, 'ffi leaked to _G')\n"
    "assert(rawget(_G, 'jit') == nil, 'jit leaked to _G')\n"
    "assert(rawget(_G, 'io2') == nil, 'io2 leaked to _G')\n"
    "assert(package.loaded.ffi == nil, 'ffi leaked to package.loaded')\n"
    "assert(package.preload.ffi == nil, 'ffi leaked to package.preload')\n"
    "assert(package.loaded.jit == nil, 'jit leaked to package.loaded')\n"
    "assert(package.preload.jit == nil, 'jit leaked to package.preload')\n"
    "assert(package.loaded['jit.util'] == nil, 'jit.util leaked')\n"
    "assert(package.loaded['jit.profile'] == nil, 'jit.profile leaked')\n"
    "assert(os.getenv == nil, 'Klei restricted os.getenv was overwritten')\n"
    "local ok_f = pcall(require, 'ffi')\n"
    "assert(not ok_f, 'require(\"ffi\") succeeded outside plugin!')\n"
    "local ok_j = pcall(require, 'jit')\n"
    "assert(not ok_j, 'require(\"jit\") succeeded outside plugin!')\n"
    "local fn_ll = loadstring('return 1LL')\n"
    "assert(fn_ll == nil, '1LL lexer literal leaked outside plugin!')\n"
    "local fn_ull = loadstring('return 1ULL')\n"
    "assert(fn_ull == nil, '1ULL lexer literal leaked outside plugin!')\n"
    "local fn_im = loadstring('return 1i')\n"
    "assert(fn_im == nil, '1i lexer literal leaked outside plugin!')\n"
    "local info = debug.getinfo(require, 'Su')\n"
    "assert(info.what == 'C' and info.linedefined == -1 and info.short_src == '[C]', 'require stealth broken')\n"
    "assert(info.nups == 0, 'require nups must be 0, got ' .. tostring(info.nups))\n"
    "assert(debug.getupvalue(require, 1) == nil, 'require exposed upvalue')\n"
    "assert(debug.getfenv(require) == package, 'require fenv ~= package')\n"
    "local ok_bad, err_bad = pcall(function() return require({}) end)\n"
    "assert(not ok_bad and tostring(err_bad):find(\"to 'require'\", 1, true), 'bad-arg error name wrong: ' .. tostring(err_bad))\n"
  );
}

static const char *g_mock_coload_mod = NULL;

static const char *test_coload_probe(void)
{
  return g_mock_coload_mod;
}

static size_t count_substr(const char *hay, const char *needle)
{
  size_t cnt = 0, nlen = strlen(needle);
  const char *p = hay;
  if (nlen == 0) return 0;
  while ((p = strstr(p, needle)) != NULL) {
    cnt++;
    p += nlen;
  }
  return cnt;
}

static void test_coload_luajit2_skip(void)
{
  /* 1. Co-load present at sj_dst_plugins_init (Injector.dll): skip plugin host & log warning. */
  g_mock_coload_mod = "Injector.dll";
  sj_dst_plugins_set_test_coload_probe(test_coload_probe);
  reset_log();
  {
    lua_State *Lc = new_dst_like_state(1);
    assert(strstr(g_log_buf, "co-loaded DontStarveLuaJIT2 detected (Injector.dll)") != NULL);
    must_dostring(Lc,
      "EXEC_ORDER = {}\n"
      "package.preload['mods'] = function()\n"
      "  ModManager = { mods = {}, failedmods = {}, worldgen = false }\n"
      "  function ModManager:LoadMods()\n"
      "    self.mods = { { modname = 'after_crash' } }\n"
      "  end\n"
      "end\n"
      "require('mods')\n"
      "ModManager:LoadMods()\n"
      "assert(#EXEC_ORDER == 0, 'Co-loaded Injector.dll must skip plugin_main.lua!')\n"
      "assert(_G.ffi == nil and package.loaded.ffi == nil)\n"
    );
    lua_close(Lc);
  }

  /* 2. Co-load present at sj_dst_plugins_init (frida-gum.dll): also skip & log. */
  g_mock_coload_mod = "frida-gum.dll";
  reset_log();
  {
    lua_State *Lf = new_dst_like_state(1);
    assert(strstr(g_log_buf, "co-loaded DontStarveLuaJIT2 detected (frida-gum.dll)") != NULL);
    must_dostring(Lf,
      "EXEC_ORDER = {}\n"
      "package.preload['mods'] = function()\n"
      "  ModManager = { mods = {}, failedmods = {}, worldgen = false }\n"
      "  function ModManager:LoadMods()\n"
      "    self.mods = { { modname = 'after_crash' } }\n"
      "  end\n"
      "end\n"
      "require('mods')\n"
      "ModManager:LoadMods()\n"
      "assert(#EXEC_ORDER == 0, 'Co-loaded frida-gum.dll must skip plugin_main.lua!')\n"
    );
    lua_close(Lf);
  }

  /* 3. Late co-load arriving AFTER sj_dst_plugins_init: dispatch skips & warns once per lua_State. */
  g_mock_coload_mod = NULL;
  reset_log();
  {
    lua_State *Ll = new_dst_like_state(1);
    assert(strstr(g_log_buf, "co-loaded DontStarveLuaJIT2") == NULL);
    g_mock_coload_mod = "Injector.dll";
    must_dostring(Ll,
      "EXEC_ORDER = {}\n"
      "package.preload['mods'] = function()\n"
      "  ModManager = { mods = {}, failedmods = {}, worldgen = false }\n"
      "  function ModManager:LoadMods()\n"
      "    self.mods = { { modname = 'after_crash' } }\n"
      "  end\n"
      "end\n"
      "require('mods')\n"
      "ModManager:LoadMods()\n"
      "ModManager:LoadMods()\n"
      "assert(#EXEC_ORDER == 0, 'Late co-load must skip plugin_main.lua dispatch!')\n"
      "assert(_G.ffi == nil and package.loaded.ffi == nil)\n"
    );
    assert(count_substr(g_log_buf, "skipping plugin_main.lua dispatch") == 1);
    lua_close(Ll);
  }

  /* 4. Clearing probe restores normal standalone Layer 1+2 plugin execution. */
  g_mock_coload_mod = NULL;
  sj_dst_plugins_set_test_coload_probe(NULL);
  reset_log();
  {
    lua_State *Ls = new_dst_like_state(1);
    must_dostring(Ls,
      "EXEC_ORDER = {}\n"
      "package.preload['mods'] = function()\n"
      "  ModManager = { mods = {}, failedmods = {}, worldgen = false }\n"
      "  function ModManager:LoadMods()\n"
      "    self.mods = { { modname = 'after_crash' } }\n"
      "  end\n"
      "end\n"
      "require('mods')\n"
      "ModManager:LoadMods()\n"
      "assert(#EXEC_ORDER == 1 and EXEC_ORDER[1] == 'after_crash')\n"
    );
    assert(strstr(g_log_buf, "co-loaded DontStarveLuaJIT2") == NULL);
    lua_close(Ls);
  }
}

static void run_suite(const char *root)
{
  char game_root[1280];
  char ws_dir[1280];
  char outside_file[1280];
  char utf8_dir[1280];
  char utf8_file[1536];
  char p[1792];

  snprintf(game_root, sizeof(game_root), "%s/steamapps/common/DST", root);
  snprintf(ws_dir, sizeof(ws_dir), "%s/steamapps/workshop/content/322330", root);
  snprintf(outside_file, sizeof(outside_file), "%s/outside_secret.lua", root);
  snprintf(utf8_dir, sizeof(utf8_dir), "%s/\xE4\xB8\xAD\xE6\x96\x87\xE7\x9B\xAE\xE5\xBD\x95", root);
  snprintf(utf8_file, sizeof(utf8_file), "%s/\xE6\xB5\x8B\xE8\xAF\x95\xE6\x96\x87\xE4\xBB\xB6.txt", utf8_dir);

  mkdir_p(game_root);
  mkdir_p(ws_dir);
  mkdir_p(utf8_dir);
  write_text(outside_file, "return 'ESCAPED'\n");

  /* --- Fixture 1: Provider plugin (workshop-1001, listed AFTER consumer!) --- */
  snprintf(p, sizeof(p), "%s/1001", ws_dir);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/1001/plugin.json", ws_dir);
  write_text(p,
    "\xEF\xBB\xBF"
    "{\n"
    "  \"id\": \"test.provider\",\n"
    "  \"version\": \"1.0.0\",\n"
    "  \"lua\": {\n"
    "    \"entry\": \"plugin_main.lua\",\n"
    "    \"requires\": [\"vm.luajit\", \"io2\"],\n"
    "    \"provides\": [\"svc.math_ffi\"]\n"
    "  },\n"
    "  \"native\": { \"entry\": \"ignored.dll\", \"api\": 1 }\n"
    "}\n"
  );
  snprintf(p, sizeof(p), "%s/1001/sub_ll.lua", ws_dir);
  write_text(p,
    "\xEF\xBB\xBF"
    "local ctx = ...\n"
    "local ffi = require('ffi')\n"
    "local a = 10000000000LL\n"
    "local b = 2345678901ULL\n"
    "local c = 3i\n"
    "assert(tostring(a) == '10000000000LL')\n"
    "assert(tostring(b) == '2345678901ULL')\n"
    "assert(c.im == 3 and c.re == 0)\n"
    "return a, b, ctx.has_luajit\n"
  );
  snprintf(p, sizeof(p), "%s/1001/sub_bad_syntax.lua", ws_dir);
  write_text(p, "local x = (((\n");
  snprintf(p, sizeof(p), "%s/1001/sub_err.lua", ws_dir);
  write_text(p, "error('intentional_import_boom')\n");

#if !defined(_WIN32)
  /* Symlink inside mod root pointing OUTSIDE mod root (must be rejected!) */
  snprintf(p, sizeof(p), "%s/1001/escape_link.lua", ws_dir);
  unlink(p);
  assert(symlink(outside_file, p) == 0);
#endif

  /* Binary bytecode payloads: raw \x1b, UTF-8 BOM + \x1b, and double-BOM + \x1b */
  snprintf(p, sizeof(p), "%s/1001/binary.lua", ws_dir);
  {
    const unsigned char bc[8] = { 0x1b, 'L', 'u', 'a', 0x51, 0, 1, 4 };
    write_bytes(p, bc, sizeof(bc));
  }
  snprintf(p, sizeof(p), "%s/1001/bom_binary.lua", ws_dir);
  {
    const unsigned char bc[11] = { 0xEF, 0xBB, 0xBF, 0x1b, 'L', 'u', 'a', 0x51, 0, 1, 4 };
    write_bytes(p, bc, sizeof(bc));
  }
  snprintf(p, sizeof(p), "%s/1001/double_bom_binary.lua", ws_dir);
  {
    const unsigned char bc[12] = { 0xEF, 0xBB, 0xBF, 0xEF, 0xBB, 0xBF, 0x1b, 'L', 'J', 2, 0, 0 };
    write_bytes(p, bc, sizeof(bc));
  }

  snprintf(p, sizeof(p), "%s/1001/plugin_main.lua", ws_dir);
  write_text(p,
    "local ctx = ...\n"
    "-- Verify GLOBAL.setmetatable(env, ...) compatibility (3809326873 / 3844633071)\n"
    "GLOBAL.setmetatable(env, { __index = function(_, k) return GLOBAL.rawget(GLOBAL, k) end })\n"
    "local ffi = require('ffi')\n"
    "local bit = require('bit')\n"
    "local jit_tbl = require('jit')\n"
    "local jit_opt = require('jit.opt')\n"
    "local jit_util = require('jit.util')\n"
    "local tnew = require('table.new')\n"
    "local tclear = require('table.clear')\n"
    "local sbuf = require('string.buffer')\n"
    "assert(type(ffi) == 'table' and ffi.os and ffi.arch and ffi.abi('64bit'))\n"
    "assert(type(bit.band) == 'function' and bit.band(0xFF, 0x0F) == 0x0F)\n"
    "assert(type(jit_tbl) == 'table' and type(jit_tbl.status) == 'function')\n"
    "assert(type(jit_opt) == 'table' and type(jit_opt.start) == 'function')\n"
    "assert(type(jit_util) == 'table' and type(jit_util.funcinfo) == 'function')\n"
    "assert(not pcall(require, 'ffi\\0x'), 'embedded NUL matched ffi!')\n"
    "local tmp = tnew(4, 4); tmp.k = 99; tclear(tmp); assert(next(tmp) == nil)\n"
    "local sb = sbuf.new(); sb:put('ok'); assert(tostring(sb) == 'ok')\n"
    "assert(type(os.getenv) == 'function')\n"
    "assert(ctx.is_client == true and ctx.has_luajit == true)\n"
    "assert(ctx.injector.DS_LUAJIT_get_vm_type_name() == 'luajit')\n"
    "assert(type(ctx.injector.DS_LUAJIT_get_mod_version()) == 'string')\n"
    "assert(ctx.injector.DS_LUAJIT_can_switch_vm() == false)\n"
    "-- Verify forward-slash normalization and no trailing slash on ALL platforms\n"
    "local ws = ctx.injector.DS_LUAJIT_get_workshop_dir()\n"
    "assert(type(ws) == 'string' and #ws > 0 and not ws:find('\\\\', 1, true) and ws:sub(-1) ~= '/')\n"
    "local md = ctx.injector.DS_LUAJIT_get_mod_dir()\n"
    "assert(type(md) == 'string' and #md > 0 and not md:find('\\\\', 1, true) and md:sub(-1) ~= '/')\n"
    "assert(ctx.get_config('flag_a') == true)\n"
    "assert(ctx.get_config('missing_key') == nil)\n"
    "ctx.config.fallback_k = 777\n"
    "assert(ctx.get_config('fallback_k') == 777)\n"
    "-- B09: ctx.get_config() must isolate ordinary mod GetModConfigData from private plugin_depth\n"
    "-- and restore plugin_depth unwind-safely on both normal return and error.\n"
    "if GLOBAL.TEST_B09_PROBE then\n"
    "  assert(ctx.get_config('probe_ffi') == 'ISOLATED_OK')\n"
    "  assert(GLOBAL.require('ffi') == ffi, 'plugin_depth not restored after get_config return!')\n"
    "  local ok_ce, ce = pcall(ctx.get_config, 'boom_key')\n"
    "  assert(not ok_ce and tostring(ce):find('cfg_boom', 1, true), 'expected cfg_boom error')\n"
    "  assert(GLOBAL.require('ffi') == ffi, 'plugin_depth not restored after get_config error!')\n"
    "end\n"
    "-- Test 1LL literal directly in plugin_main.lua\n"
    "local direct_ll = 42LL\n"
    "assert(tonumber(direct_ll) == 42)\n"
    "-- Test ctx.import() with 1LL/1ULL/1i and multi-return\n"
    "local a, b, hl = ctx.import('sub_ll.lua')\n"
    "assert(tonumber(a) == 10000000000 and tonumber(b) == 2345678901 and hl == true)\n"
    "-- Test unwind safety of lexer gate after syntax error & runtime error in ctx.import\n"
    "assert(not pcall(ctx.import, 'sub_bad_syntax.lua'))\n"
    "assert(loadstring('return 1LL') == nil, '1LL leaked after import syntax error')\n"
    "assert(not pcall(ctx.import, 'sub_err.lua'))\n"
    "assert(loadstring('return 1LL') == nil, '1LL leaked after import runtime error')\n"
    "-- Security checks: traversal, absolute, symlink escape (POSIX), raw/BOM/double-BOM bytecode\n"
    "assert(not pcall(ctx.import, '../outside_secret.lua'))\n"
    "assert(not pcall(ctx.import, '/etc/passwd'))\n"
    "assert(not pcall(ctx.import, 'C:/Windows/win.ini'))\n"
    "if not ctx.is_windows then assert(not pcall(ctx.import, 'escape_link.lua')) end\n"
    "assert(not pcall(ctx.import, 'binary.lua'))\n"
    "assert(not pcall(ctx.import, 'bom_binary.lua'))\n"
    "assert(not pcall(ctx.import, 'double_bom_binary.lua'))\n"
    "-- Test UTF-8 io2 service + CRT mode validation + negative read rejection\n"
    "local io2 = ctx.services:get('io2')()\n"
    "assert(type(io2) == 'table' and type(io2.open) == 'function')\n"
    "assert(not pcall(io2.open, GLOBAL.TEST_UTF8_FILE, ''))\n"
    "assert(not pcall(io2.open, GLOBAL.TEST_UTF8_FILE, 'z'))\n"
    "assert(not pcall(io2.open, GLOBAL.TEST_UTF8_FILE, 'r++'))\n"
    "assert(not pcall(io2.popen, 'echo hi', 'invalid'))\n"
    "-- B25: POSIX io2.popen must strip 'b' from 'rb'/'wb' instead of failing with EINVAL\n"
    "if not ctx.is_windows then\n"
    "  local pf = assert(io2.popen('echo sj_popen_rb_ok', 'rb'))\n"
    "  local pout = pf:read('*a')\n"
    "  assert(pout and pout:find('sj_popen_rb_ok', 1, true), 'unexpected popen output: ' .. tostring(pout))\n"
    "  assert(pf:close())\n"
    "end\n"
    "local wf = assert(io2.open(GLOBAL.TEST_UTF8_FILE, 'wb'))\n"
    "assert(io2.type(wf) == 'file')\n"
    "assert(wf:write('line1\\nline2\\n42\\n'))\n"
    "assert(wf:flush())\n"
    "assert(wf:close())\n"
    "assert(io2.type(wf) == 'closed file')\n"
    "local rf = assert(io2.open(GLOBAL.TEST_UTF8_FILE, 'rb'))\n"
    "assert(not pcall(rf.read, rf, -1), 'negative read length must fail cleanly')\n"
    "assert(rf:read('*l') == 'line1')\n"
    "assert(rf:read('*l') == 'line2')\n"
    "assert(rf:read('*n') == 42)\n"
    "assert(rf:seek('set', 0) == 0)\n"
    "assert(rf:read(5) == 'line1')\n"
    "assert(rf:close())\n"
    "-- Test hot MJIT/Trace-JIT LJ_TCDATA equality across ALL 4 equality bytecode pairs!\n"
    "ffi.cdef[[\n"
    "  typedef enum { SJ_E_ONE = 1, SJ_E_TWO = 2 } sj_e_t;\n"
    "  typedef struct { int x; } sj_mt_eq_t;\n"
    "]]\n"
    "local mt_eq_calls = 0\n"
    "local mt_ct = ffi.metatype('sj_mt_eq_t', {\n"
    "  __eq = function(lhs, rhs)\n"
    "    mt_eq_calls = mt_eq_calls + 1\n"
    "    if lhs.x == 999 then return false end -- force false even when lhs == rhs!\n"
    "    return lhs.x == rhs.x\n"
    "  end\n"
    "})\n"
    "local function check_iseqp(p, q)\n"
    "  local r1 = (p == nil)\n"
    "  local r2 = (p ~= nil)\n"
    "  local r3 = (q == nil)\n"
    "  local r4 = (q ~= nil)\n"
    "  local r5 = (p == false)\n"
    "  local r6 = (p ~= false)\n"
    "  return r1 and (not r2) and (not r3) and r4 and (not r5) and r6\n"
    "end\n"
    "local function check_iseqn(z, o, u)\n"
    "  local r1 = (z == 0)\n"
    "  local r2 = (z ~= 0)\n"
    "  local r3 = (o == 0)\n"
    "  local r4 = (o ~= 0)\n"
    "  local r5 = (u == 42)\n"
    "  local r6 = (u ~= 42)\n"
    "  return r1 and (not r2) and (not r3) and r4 and r5 and (not r6)\n"
    "end\n"
    "local function check_iseqs(e1, e2)\n"
    "  local r1 = (e1 == 'SJ_E_ONE')\n"
    "  local r2 = (e1 ~= 'SJ_E_ONE')\n"
    "  local r3 = (e2 == 'SJ_E_ONE')\n"
    "  local r4 = (e2 ~= 'SJ_E_ONE')\n"
    "  return r1 and (not r2) and (not r3) and r4\n"
    "end\n"
    "local function check_iseqv(a1, a2, a3, p1, p2, p3, m1, m2, m999)\n"
    "  local n1 = 1\n"
    "  local ok = (a1 == a2) and not (a1 ~= a2)\n"
    "    and not (a1 == a3) and (a1 ~= a3)\n"
    "    and (a1 == n1) and (n1 == a1)\n"
    "    and (p1 == p2) and not (p1 ~= p2)\n"
    "    and not (p1 == p3) and (p1 ~= p3)\n"
    "    and (m1 == m2) and not (m1 ~= m2)\n"
    "    and not (m999 == m999) and (m999 ~= m999)\n"
    "  return ok\n"
    "end\n"
    "local p_null = ffi.cast('void*', 0)\n"
    "local p_one1 = ffi.cast('void*', 1)\n"
    "local p_one2 = ffi.cast('void*', 1)\n"
    "local p_two  = ffi.cast('void*', 2)\n"
    "local z_ll = 0LL\n"
    "local o_ll1 = 1LL\n"
    "local o_ll2 = 1LL\n"
    "local t_ll = 2LL\n"
    "local u_42 = 42ULL\n"
    "local e_one = ffi.new('sj_e_t', 1)\n"
    "local e_two = ffi.new('sj_e_t', 2)\n"
    "local m1 = mt_ct(7)\n"
    "local m2 = mt_ct(7)\n"
    "local m999 = mt_ct(999)\n"
    "-- Run 80 iterations to trigger BOTH Tier-1 MJIT (hotfunc=4) and Tier-2 Trace JIT!\n"
    "for iter = 1, 80 do\n"
    "  assert(check_iseqp(p_null, p_one1), 'MJIT ISEQP/ISNEP cdata failed at iter ' .. iter)\n"
    "  assert(check_iseqn(z_ll, o_ll1, u_42), 'MJIT ISEQN/ISNEN cdata failed at iter ' .. iter)\n"
    "  assert(check_iseqs(e_one, e_two), 'MJIT ISEQS/ISNES cdata failed at iter ' .. iter)\n"
    "  assert(check_iseqv(o_ll1, o_ll2, t_ll, p_one1, p_one2, p_two, m1, m2, m999),\n"
    "         'MJIT ISEQV/ISNEV cdata failed at iter ' .. iter)\n"
    "end\n"
    "assert(mt_eq_calls == 80 * 4, 'unexpected metatype __eq call count: ' .. tostring(mt_eq_calls))\n"
    "-- Test FFI JIT-compiled loop & FFI callback\n"
    "local arr = ffi.new('int32_t[2000]')\n"
    "for i = 0, 1999 do arr[i] = i + 1 end\n"
    "local sum = 0\n"
    "for i = 0, 1999 do sum = sum + arr[i] end\n"
    "assert(sum == 2001000, 'FFI JIT sum mismatch: ' .. tostring(sum))\n"
    "local cb = ffi.cast('int(*)(int, int)', function(x, y) return x * 3 + y end)\n"
    "local cbsum = 0\n"
    "for i = 1, 200 do cbsum = cbsum + cb(i, 1) end\n"
    "assert(cbsum == 60500, 'FFI callback sum mismatch: ' .. tostring(cbsum))\n"
    "cb:free()\n"
    "-- Test ffi.gc finalizer registration\n"
    "local gced = ffi.gc(ffi.new('int32_t[1]', 9), function() end)\n"
    "assert(gced[0] == 9)\n"
    "-- Verify reserved, undeclared (B24), and nil service publish rejection\n"
    "assert(not pcall(function() ctx.services:publish('vm.luajit', 1) end))\n"
    "assert(not pcall(function() ctx.services:publish('io2', 1) end))\n"
    "assert(not pcall(function() ctx.services:publish('undeclared.hijack', 1) end))\n"
    "assert(not pcall(function() ctx.services:publish('svc.math_ffi', nil) end))\n"
    "-- B10: Unqualified writes to ffi/jit/io2 must remain plugin-local (never leak to _G)\n"
    "ffi = ffi\n"
    "jit = jit_tbl\n"
    "io2 = io2\n"
    "assert(ffi == require('ffi') and jit == jit_tbl and io2 == ctx.services:get('io2')())\n"
    "assert(GLOBAL.rawget(GLOBAL, 'ffi') == nil and GLOBAL.rawget(GLOBAL, 'jit') == nil and GLOBAL.rawget(GLOBAL, 'io2') == nil)\n"
    "-- Register a post-init lazy callback calling plugin-scoped require('lazy_helper')\n"
    "GLOBAL.LAZY_PLUGIN_CB = function()\n"
    "  return require('lazy_helper')\n"
    "end\n"
    "-- Retain ctx to verify post-init services:publish is rejected once staging closes\n"
    "GLOBAL.LATE_PUBLISH_CB = function()\n"
    "  ctx.services:publish('test.provider', { late = true })\n"
    "end\n"
    "-- 2B-11 + Carbon P2-2: Both global reads (__index) and writes (__newindex) from a\n"
    "-- plugin callback inside a coroutine with setfenv(0, custom_env) must target captured _G.\n"
    "GLOBAL.CORO_GLOBAL_CB = function()\n"
    "  SJ_2B11_ORDINARY = 'CAPTURED_G_OK'\n"
    "  return SJ_P2_2_READ_KEY, SJ_2B11_ORDINARY\n"
    "end\n"
    "-- Publish custom service and record execution order\n"
    "ctx.services:publish('svc.math_ffi', { mul = function(x, y) return x * y end })\n"
    "table.insert(GLOBAL.EXEC_ORDER, 'provider')\n"
    "env.ffi = ffi\n"
  );

  /* --- Fixture 2: Consumer plugin (workshop-1002, listed BEFORE provider!) --- */
  snprintf(p, sizeof(p), "%s/1002", ws_dir);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/1002/plugin.json", ws_dir);
  write_text(p,
    "{\n"
    "  \"id\": \"test.consumer\",\n"
    "  \"native\": null,\n"
    "  \"lua\": {\n"
    "    \"entry\": \"plugin_main.lua\",\n"
    "    \"requires\": [\"svc.math_ffi\", \"vm.luajit\"]\n"
    "  }\n"
    "}\n"
  );
  snprintf(p, sizeof(p), "%s/1002/plugin_main.lua", ws_dir);
  write_text(p,
    "local ctx = ...\n"
    "local svc = ctx.services:get('svc.math_ffi')\n"
    "assert(svc and svc.mul(6, 7) == 42)\n"
    "local helper = require('test_mod_helper')\n"
    "assert(helper(require('ffi')) == 'HELPER_OK')\n"
    "assert(not pcall(function() ctx.services:publish('test.consumer', nil) end))\n"
    "ctx.services:publish('test.consumer', false)\n"
    "assert(ctx.services:get('test.consumer') == false)\n"
    "table.insert(GLOBAL.EXEC_ORDER, 'consumer')\n"
  );

  /* --- Fixture 3: Native-only plugin (graceful skip, zero crash) --- */
  snprintf(p, sizeof(p), "%s/mods/native_only_mod", game_root);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/mods/native_only_mod/plugin.json", game_root);
  write_text(p, "{ \"id\": \"test.native_only\", \"native\": { \"dll\": \"foo.dll\" } }\n");

  /* --- Fixture 4: Cyclic pair A <-> B (both skipped cleanly) --- */
  snprintf(p, sizeof(p), "%s/mods/cycle_a", game_root);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/mods/cycle_a/plugin.json", game_root);
  write_text(p, "{ \"id\": \"cycle.a\", \"lua\": { \"entry\": \"p.lua\", \"requires\": [\"cycle.b\"] } }\n");
  snprintf(p, sizeof(p), "%s/mods/cycle_a/p.lua", game_root);
  write_text(p, "table.insert(GLOBAL.EXEC_ORDER, 'CYCLE_A_BAD')\n");

  snprintf(p, sizeof(p), "%s/mods/cycle_b", game_root);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/mods/cycle_b/plugin.json", game_root);
  write_text(p, "{ \"id\": \"cycle.b\", \"lua\": { \"entry\": \"p.lua\", \"requires\": [\"cycle.a\"] } }\n");
  snprintf(p, sizeof(p), "%s/mods/cycle_b/p.lua", game_root);
  write_text(p, "table.insert(GLOBAL.EXEC_ORDER, 'CYCLE_B_BAD')\n");

  /* --- Fixture 5: Missing dep, dup id, symmetric id/provides collision, bad JSON,
  **                unpaired low surrogate, reserved provides, runtime crash --- */
  snprintf(p, sizeof(p), "%s/mods/missing_dep", game_root);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/mods/missing_dep/plugin.json", game_root);
  write_text(p, "{ \"id\": \"test.missing\", \"lua\": { \"entry\": \"p.lua\", \"requires\": [\"nope.svc\"] } }\n");
  snprintf(p, sizeof(p), "%s/mods/missing_dep/p.lua", game_root);
  write_text(p, "table.insert(GLOBAL.EXEC_ORDER, 'MISSING_BAD')\n");

  snprintf(p, sizeof(p), "%s/mods/dup_provider", game_root);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/mods/dup_provider/plugin.json", game_root);
  write_text(p, "{ \"id\": \"test.provider\", \"lua\": { \"entry\": \"p.lua\" } }\n");
  snprintf(p, sizeof(p), "%s/mods/dup_provider/p.lua", game_root);
  write_text(p, "table.insert(GLOBAL.EXEC_ORDER, 'DUP_BAD')\n");

  /* Symmetric collision: test.provider provides 'svc.math_ffi', this mod declares id = 'svc.math_ffi' */
  snprintf(p, sizeof(p), "%s/mods/sym_collide", game_root);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/mods/sym_collide/plugin.json", game_root);
  write_text(p, "{ \"id\": \"svc.math_ffi\", \"lua\": { \"entry\": \"p.lua\" } }\n");
  snprintf(p, sizeof(p), "%s/mods/sym_collide/p.lua", game_root);
  write_text(p, "table.insert(GLOBAL.EXEC_ORDER, 'SYM_COLLIDE_BAD')\n");

  snprintf(p, sizeof(p), "%s/mods/bad_json", game_root);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/mods/bad_json/plugin.json", game_root);
  write_text(p, "{ \"id\": \"bad\", broken }\n");

  snprintf(p, sizeof(p), "%s/mods/bad_surrogate", game_root);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/mods/bad_surrogate/plugin.json", game_root);
  write_text(p, "{ \"id\": \"bad\\uDC00\", \"lua\": { \"entry\": \"p.lua\" } }\n");

  snprintf(p, sizeof(p), "%s/mods/reserved_prov", game_root);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/mods/reserved_prov/plugin.json", game_root);
  write_text(p, "{ \"id\": \"res.bad\", \"lua\": { \"entry\": \"p.lua\", \"provides\": [\"vm.luajit\"] } }\n");

  /* Staged service rollback: publishes 'svc.aborted' THEN crashes -> downstream consumer must skip! */
  snprintf(p, sizeof(p), "%s/mods/crash_plugin", game_root);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/mods/crash_plugin/plugin.json", game_root);
  write_text(p, "{ \"id\": \"test.crash\", \"lua\": { \"entry\": \"p.lua\", \"provides\": [\"svc.aborted\"] } }\n");
  snprintf(p, sizeof(p), "%s/mods/crash_plugin/p.lua", game_root);
  write_text(p,
    "local ctx = ...\n"
    "ctx.services:publish('svc.aborted', { leaked = true })\n"
    "error('plugin_runtime_boom')\n"
  );

  snprintf(p, sizeof(p), "%s/mods/abort_consumer", game_root);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/mods/abort_consumer/plugin.json", game_root);
  write_text(p, "{ \"id\": \"test.abort_consumer\", \"lua\": { \"entry\": \"p.lua\", \"requires\": [\"svc.aborted\"] } }\n");
  snprintf(p, sizeof(p), "%s/mods/abort_consumer/p.lua", game_root);
  write_text(p, "table.insert(GLOBAL.EXEC_ORDER, 'ABORT_CONSUMER_BAD')\n");

  /* Provider declares 'svc.missing_pub' and succeeds without calling publish -> consumer must skip! */
  snprintf(p, sizeof(p), "%s/mods/nopub_prov", game_root);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/mods/nopub_prov/plugin.json", game_root);
  write_text(p, "{ \"id\": \"test.nopub\", \"lua\": { \"entry\": \"p.lua\", \"provides\": [\"svc.missing_pub\"] } }\n");
  snprintf(p, sizeof(p), "%s/mods/nopub_prov/p.lua", game_root);
  write_text(p, "-- intentionally does not publish svc.missing_pub\n");

  snprintf(p, sizeof(p), "%s/mods/nopub_consumer", game_root);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/mods/nopub_consumer/plugin.json", game_root);
  write_text(p, "{ \"id\": \"test.nopub_consumer\", \"lua\": { \"entry\": \"p.lua\", \"requires\": [\"svc.missing_pub\"] } }\n");
  snprintf(p, sizeof(p), "%s/mods/nopub_consumer/p.lua", game_root);
  write_text(p, "table.insert(GLOBAL.EXEC_ORDER, 'NOPUB_CONSUMER_BAD')\n");

  snprintf(p, sizeof(p), "%s/mods/after_crash", game_root);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/mods/after_crash/plugin.json", game_root);
  write_text(p, "{ \"id\": \"test.after_crash\", \"lua\": { \"entry\": \"p.lua\" } }\n");
  snprintf(p, sizeof(p), "%s/mods/after_crash/p.lua", game_root);
  write_text(p,
    "local ctx = ...\n"
    "assert(ctx.services:get('svc.aborted') == nil, 'staged service leaked after provider crash!')\n"
    "table.insert(GLOBAL.EXEC_ORDER, 'after_crash')\n"
  );

  /* --- Fixture 6: Failed mod & incompatible mod (skipped by ModManager hook) --- */
  snprintf(p, sizeof(p), "%s/mods/failed_mod", game_root);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/mods/failed_mod/plugin.json", game_root);
  write_text(p, "{ \"id\": \"test.failed_mod\", \"lua\": { \"entry\": \"p.lua\" } }\n");
  snprintf(p, sizeof(p), "%s/mods/failed_mod/p.lua", game_root);
  write_text(p, "table.insert(GLOBAL.EXEC_ORDER, 'FAILED_MOD_BAD')\n");

  snprintf(p, sizeof(p), "%s/mods/incompat_mod", game_root);
  mkdir_p(p);
  snprintf(p, sizeof(p), "%s/mods/incompat_mod/plugin.json", game_root);
  write_text(p, "{ \"id\": \"test.incompat_mod\", \"lua\": { \"entry\": \"p.lua\" } }\n");
  snprintf(p, sizeof(p), "%s/mods/incompat_mod/p.lua", game_root);
  write_text(p, "table.insert(GLOBAL.EXEC_ORDER, 'INCOMPAT_MOD_BAD')\n");

  /* --- Test Pass 1: Full ModManager.LoadMods hook + Stealth + Staged rollback --- */
  sj_dst_plugins_set_test_paths(game_root, NULL, ws_dir);
  reset_log();
  {
    lua_State *L = new_dst_like_state(1);
    assert_stealth_invariants(L);

    lua_pushstring(L, utf8_file);
    lua_setglobal(L, "TEST_UTF8_FILE");

    must_dostring(L,
      "EXEC_ORDER = {}\n"
      "TEST_B09_PROBE = true\n"
      "package.preload['test_mod_helper'] = function()\n"
      "  local f2 = require('ffi')\n"
      "  assert(type(f2) == 'table')\n"
      "  return function(f) assert(f == f2); return 'HELPER_OK' end\n"
      "end\n"
      "package.preload['lazy_helper'] = function()\n"
      "  local f3 = require('ffi')\n"
      "  assert(type(f3) == 'table' and f3.abi('64bit'))\n"
      "  return 'LAZY_OK'\n"
      "end\n"
      "package.preload['mods'] = function()\n"
      "  KnownModIndex = {\n"
      "    IsModCompatibleWithMode = function(self, name)\n"
      "      return name ~= 'incompat_mod'\n"
      "    end\n"
      "  }\n"
      "  ModManager = { mods = {}, failedmods = {}, worldgen = false }\n"
      "  function ModManager:LoadMods()\n"
      "    local function mk(name, cfg)\n"
      "      local e = { modname = name, MODROOT = name .. '/', require = require }\n"
      "      e.env = e\n"
      "      if cfg then\n"
      "        e.GetModConfigData = function(k)\n"
      "          if k == 'probe_ffi' then\n"
      "            local ok_f = pcall(require, 'ffi')\n"
      "            local ok_j = pcall(require, 'jit')\n"
      "            assert(not ok_f and not ok_j, 'GetModConfigData leaked private ffi/jit!')\n"
      "            return 'ISOLATED_OK'\n"
      "          elseif k == 'boom_key' then\n"
      "            error('cfg_boom')\n"
      "          end\n"
      "          return cfg[k]\n"
      "        end\n"
      "      end\n"
      "      return e\n"
      "    end\n"
      "    self.mods = {\n"
      "      mk('workshop-1002'),\n"
      "      mk('workshop-1001', { flag_a = true }),\n"
      "      mk('native_only_mod'),\n"
      "      mk('cycle_a'),\n"
      "      mk('cycle_b'),\n"
      "      mk('missing_dep'),\n"
      "      mk('dup_provider'),\n"
      "      mk('sym_collide'),\n"
      "      mk('bad_json'),\n"
      "      mk('bad_surrogate'),\n"
      "      mk('reserved_prov'),\n"
      "      mk('crash_plugin'),\n"
      "      mk('abort_consumer'),\n"
      "      mk('nopub_prov'),\n"
      "      mk('nopub_consumer'),\n"
      "      mk('after_crash'),\n"
      "      mk('failed_mod'),\n"
      "      mk('incompat_mod'),\n"
      "    }\n"
      "    self.failedmods = { { name = 'failed_mod', error = 'boom' } }\n"
      "    return 'LOADMODS_RET_OK', 2, 3, 4, 5\n"
      "  end\n"
      "  ORIG_LOADMODS = ModManager.LoadMods\n"
      "  return true\n"
      "end\n"
      "require('mods')\n"
      "assert(ModManager.LoadMods ~= ORIG_LOADMODS, 'ModManager.LoadMods was not hooked')\n"
      "local r1, r2, r3, r4, r5 = ModManager:LoadMods()\n"
      "assert(r1 == 'LOADMODS_RET_OK' and r2 == 2 and r5 == 5)\n"
      "-- B08: ModManager.LoadMods restored to original function after dispatch\n"
      "assert(ModManager.LoadMods == ORIG_LOADMODS, 'ModManager.LoadMods was not restored after dispatch!')\n"
      "assert(#EXEC_ORDER == 3, 'Expected 3 executed plugins, got ' .. tostring(#EXEC_ORDER))\n"
      "assert(EXEC_ORDER[1] == 'provider', 'Expected provider first, got ' .. tostring(EXEC_ORDER[1]))\n"
      "assert(EXEC_ORDER[2] == 'consumer', 'Expected consumer second, got ' .. tostring(EXEC_ORDER[2]))\n"
      "assert(EXEC_ORDER[3] == 'after_crash', 'Expected after_crash third, got ' .. tostring(EXEC_ORDER[3]))\n"
      "-- Verify post-init lazy plugin callback can still require('ffi') inside helper\n"
      "assert(LAZY_PLUGIN_CB() == 'LAZY_OK')\n"
      "-- 2B-11 + Carbon P2-2: Plugin callback in coroutine with setfenv(0, custom_env)\n"
      "-- must both read (__index) and write (__newindex) ordinary globals against original _G\n"
      "SJ_P2_2_READ_KEY = 'FROM_ORIG_G'\n"
      "local custom_env = { marker = true, SJ_P2_2_READ_KEY = 'HIJACKED_ENV', SJ_2B11_ORDINARY = 'HIJACKED_WRITE' }\n"
      "local co_r1, co_r2\n"
      "local co = coroutine.create(function()\n"
      "  setfenv(0, custom_env)\n"
      "  co_r1, co_r2 = CORO_GLOBAL_CB()\n"
      "end)\n"
      "local ok_co, err_co = coroutine.resume(co)\n"
      "assert(ok_co, '2B-11 coroutine failed: ' .. tostring(err_co))\n"
      "assert(co_r1 == 'FROM_ORIG_G', 'Carbon P2-2: __index read hijacked coroutine env: ' .. tostring(co_r1))\n"
      "assert(co_r2 == 'CAPTURED_G_OK', 'Carbon P2-2: __index did not read back write from captured _G: ' .. tostring(co_r2))\n"
      "assert(rawget(_G, 'SJ_2B11_ORDINARY') == 'CAPTURED_G_OK', '2B-11 did not write to captured _G!')\n"
      "assert(rawget(custom_env, 'SJ_2B11_ORDINARY') == 'HIJACKED_WRITE', '2B-11 leaked write into coroutine thread env!')\n"
      "local ok_late, err_late = pcall(LATE_PUBLISH_CB)\n"
      "assert(not ok_late and tostring(err_late):find('after plugin initialization', 1, true),\n"
      "       'Post-init services:publish must fail closed: ' .. tostring(err_late))\n"
      "-- Verify second ModManager:LoadMods() on SAME lua_State does NOT double-run\n"
      "ModManager:LoadMods()\n"
      "assert(#EXEC_ORDER == 3, 'Plugin double-ran or leaked consumer on second LoadMods!')\n"
    );

    assert_stealth_invariants(L);

    /* Verify diagnostic logs recorded every handled edge case */
    assert(strstr(g_log_buf, "native face skipped") != NULL);
    assert(strstr(g_log_buf, "no lua face; skipping gracefully") != NULL);
    assert(strstr(g_log_buf, "dependency cycle") != NULL);
    assert(strstr(g_log_buf, "unavailable service 'nope.svc'") != NULL);
    assert(strstr(g_log_buf, "duplicate plugin id 'test.provider'") != NULL);
    assert(strstr(g_log_buf, "collides with service provided by 'test.provider'") != NULL);
    assert(strstr(g_log_buf, "unpaired UTF-16 low surrogate") != NULL);
    assert(strstr(g_log_buf, "plugin_runtime_boom") != NULL);
    assert(strstr(g_log_buf, "required provider 'test.crash' failed") != NULL);
    assert(strstr(g_log_buf, "required service 'svc.missing_pub' was not published") != NULL);
    /* Verify "native": null on test.consumer did NOT trigger native warning */
    assert(strstr(g_log_buf, "plugin 'test.consumer' (mod 'workshop-1002') declares native section") == NULL);

    lua_close(L);
  }

  /* --- Test Pass 2: WorldGen guards (LoadMods(true) arg, ModManager.worldgen & WORLDGEN_MAIN) --- */
  {
    lua_State *Lw = new_dst_like_state(1);
    must_dostring(Lw,
      "EXEC_ORDER = {}\n"
      "package.preload['mods'] = function()\n"
      "  ModManager = { mods = {}, failedmods = {}, worldgen = false }\n"
      "  function ModManager:LoadMods(wg)\n"
      "    -- B23: Intentionally leave self.worldgen == false to verify LoadMods(true) arg capture\n"
      "    self.worldgen = false\n"
      "    self.mods = { { modname = 'after_crash' } }\n"
      "  end\n"
      "end\n"
      "require('mods')\n"
      "ModManager:LoadMods(true)\n"
      "assert(#EXEC_ORDER == 0, 'WorldGen LoadMods(true) arg must skip plugins even if self.worldgen is false!')\n"
      "WORLDGEN_MAIN = 1\n"
      "ModManager:LoadMods(false)\n"
      "assert(#EXEC_ORDER == 0, 'WORLDGEN_MAIN global must skip plugins!')\n"
    );
    lua_close(Lw);
  }

  /* --- Test Pass 2b: B08 restore preserves an intervening mod wrapper on ModManager.LoadMods --- */
  {
    lua_State *Lwrap = new_dst_like_state(1);
    must_dostring(Lwrap,
      "EXEC_ORDER = {}\n"
      "package.preload['mods'] = function()\n"
      "  ModManager = { mods = {}, failedmods = {}, worldgen = false }\n"
      "  function ModManager:LoadMods()\n"
      "    self.mods = { { modname = 'after_crash' } }\n"
      "  end\n"
      "end\n"
      "require('mods')\n"
      "local prev = ModManager.LoadMods\n"
      "local mod_wrapper = function(self, ...) return prev(self, ...) end\n"
      "ModManager.LoadMods = mod_wrapper\n"
      "ModManager:LoadMods()\n"
      "assert(#EXEC_ORDER == 1 and EXEC_ORDER[1] == 'after_crash')\n"
      "assert(ModManager.LoadMods == mod_wrapper, 'restore clobbered mod wrapper on ModManager.LoadMods!')\n"
    );
    lua_close(Lwrap);
  }

  /* --- Test Pass 2c: 2B-06 early bail keeps LoadMods wrapper armed; 0-mod run restores --- */
  {
    lua_State *Lb6 = new_dst_like_state(1);
    must_dostring(Lb6,
      "EXEC_ORDER = {}\n"
      "package.preload['mods'] = function()\n"
      "  ModManager = { mods = nil, failedmods = {}, worldgen = true }\n"
      "  function ModManager:LoadMods(wg)\n"
      "    if not self.worldgen and self.mods ~= nil then\n"
      "      self.mods = { { modname = 'after_crash' } }\n"
      "    end\n"
      "  end\n"
      "  ORIG_LOADMODS = ModManager.LoadMods\n"
      "end\n"
      "require('mods')\n"
      "assert(ModManager.LoadMods ~= ORIG_LOADMODS)\n"
      "-- Early bail #1: self.worldgen == true must leave wrapper armed\n"
      "ModManager:LoadMods(false)\n"
      "assert(#EXEC_ORDER == 0)\n"
      "assert(ModManager.LoadMods ~= ORIG_LOADMODS, '2B-06 disarmed wrapper on self.worldgen bail!')\n"
      "-- Early bail #2: non-table self.mods must leave wrapper armed\n"
      "ModManager.worldgen = false\n"
      "ModManager:LoadMods(false)\n"
      "assert(#EXEC_ORDER == 0)\n"
      "assert(ModManager.LoadMods ~= ORIG_LOADMODS, '2B-06 disarmed wrapper on non-table self.mods bail!')\n"
      "-- Real LoadMods(false) afterwards must still dispatch and then restore\n"
      "ModManager.mods = {}\n"
      "ModManager:LoadMods(false)\n"
      "assert(#EXEC_ORDER == 1 and EXEC_ORDER[1] == 'after_crash', '2B-06 missed real LoadMods after early bail!')\n"
      "assert(ModManager.LoadMods == ORIG_LOADMODS, '2B-06 did not restore LoadMods after real dispatch!')\n"
    );
    lua_close(Lb6);
  }
  {
    lua_State *Lb6_empty = new_dst_like_state(1);
    must_dostring(Lb6_empty,
      "EXEC_ORDER = {}\n"
      "package.preload['mods'] = function()\n"
      "  ModManager = { mods = {}, failedmods = {}, worldgen = false }\n"
      "  function ModManager:LoadMods() self.mods = {} end\n"
      "  ORIG_LOADMODS = ModManager.LoadMods\n"
      "end\n"
      "require('mods')\n"
      "assert(ModManager.LoadMods ~= ORIG_LOADMODS)\n"
      "ModManager:LoadMods(false)\n"
      "assert(#EXEC_ORDER == 0)\n"
      "assert(ModManager.LoadMods == ORIG_LOADMODS, '2B-06 did not restore LoadMods on 0-mod run!')\n"
    );
    lua_close(Lb6_empty);
  }

  /* --- Test Pass 2d: 2B-07 inherited ModWrangler.LoadMods restored via rawset(..., nil) --- */
  {
    lua_State *Lb7 = new_dst_like_state(1);
    must_dostring(Lb7,
      "EXEC_ORDER = {}\n"
      "PATCH_CALLS = 0\n"
      "package.preload['mods'] = function()\n"
      "  ModWrangler = {}\n"
      "  ModWrangler.__index = ModWrangler\n"
      "  function ModWrangler:LoadMods()\n"
      "    self.mods = { { modname = 'after_crash' } }\n"
      "  end\n"
      "  ModManager = setmetatable({ mods = {}, failedmods = {}, worldgen = false }, ModWrangler)\n"
      "  assert(rawget(ModManager, 'LoadMods') == nil)\n"
      "end\n"
      "require('mods')\n"
      "assert(rawget(ModManager, 'LoadMods') ~= nil, '2B-07 hook not installed')\n"
      "ModManager:LoadMods(false)\n"
      "assert(#EXEC_ORDER == 1 and EXEC_ORDER[1] == 'after_crash')\n"
      "assert(rawget(ModManager, 'LoadMods') == nil, '2B-07 restore left raw shadow on ModManager!')\n"
      "assert(ModManager.LoadMods == ModWrangler.LoadMods)\n"
      "local orig = ModWrangler.LoadMods\n"
      "function ModWrangler:LoadMods(...)\n"
      "  PATCH_CALLS = PATCH_CALLS + 1\n"
      "  return orig(self, ...)\n"
      "end\n"
      "assert(ModManager.LoadMods == ModWrangler.LoadMods)\n"
      "ModManager:LoadMods(false)\n"
      "assert(PATCH_CALLS == 1, '2B-07 ModWrangler.LoadMods class patch was shadowed!')\n"
    );
    lua_close(Lb7);
  }

  /* --- Test Pass 3: Fresh lua_State (simulating DST Reset()) re-runs cleanly --- */
  {
    lua_State *L2 = new_dst_like_state(1);
    lua_pushstring(L2, utf8_file);
    lua_setglobal(L2, "TEST_UTF8_FILE");
    must_dostring(L2,
      "EXEC_ORDER = {}\n"
      "package.preload['test_mod_helper'] = function() return function() return 'HELPER_OK' end end\n"
      "package.preload['mods'] = function()\n"
      "  ModManager = { mods = {}, failedmods = {}, worldgen = false }\n"
      "  function ModManager:LoadMods()\n"
      "    local e1 = { modname = 'workshop-1001', GetModConfigData = function(k) if k == 'flag_a' then return true end return nil end }\n"
      "    e1.env = e1\n"
      "    local e2 = { modname = 'workshop-1002', require = require }\n"
      "    e2.env = e2\n"
      "    self.mods = { e2, e1 }\n"
      "  end\n"
      "end\n"
      "require('mods')\n"
      "ModManager:LoadMods()\n"
      "assert(#EXEC_ORDER == 2 and EXEC_ORDER[1] == 'provider' and EXEC_ORDER[2] == 'consumer')\n"
    );
    assert_stealth_invariants(L2);
    lua_close(L2);
  }

  /* --- Test Pass 4: Kill-switch STARVEJIT_DST_PLUGINS=0 disables everything --- */
  set_env_var("STARVEJIT_DST_PLUGINS", "0");
  {
    lua_State *L3 = new_dst_like_state(1);
    must_dostring(L3,
      "EXEC_ORDER = {}\n"
      "package.preload['mods'] = function()\n"
      "  ModManager = { mods = {}, failedmods = {}, worldgen = false }\n"
      "  function ModManager:LoadMods()\n"
      "    self.mods = { { modname = 'after_crash' } }\n"
      "  end\n"
      "end\n"
      "require('mods')\n"
      "ModManager:LoadMods()\n"
      "assert(#EXEC_ORDER == 0, 'Kill-switch did not disable plugins!')\n"
    );
    assert_stealth_invariants(L3);
    lua_close(L3);
  }
  unset_env_var("STARVEJIT_DST_PLUGINS");

  /* --- Test Pass 5: Dedicated server defaults OFF, opt-in with =1 --- */
  {
    lua_State *L4 = new_dst_like_state(0);
    must_dostring(L4,
      "EXEC_ORDER = {}\n"
      "package.preload['mods'] = function()\n"
      "  ModManager = { mods = {}, failedmods = {}, worldgen = false }\n"
      "  function ModManager:LoadMods()\n"
      "    self.mods = { { modname = 'after_crash' } }\n"
      "  end\n"
      "end\n"
      "require('mods')\n"
      "ModManager:LoadMods()\n"
      "assert(#EXEC_ORDER == 0, 'Dedicated server ran plugins without opt-in!')\n"
    );
    lua_close(L4);
  }

  set_env_var("STARVEJIT_DST_PLUGINS", "1");
  {
    lua_State *L5 = new_dst_like_state(0);
    must_dostring(L5,
      "EXEC_ORDER = {}\n"
      "package.preload['mods'] = function()\n"
      "  ModManager = { mods = {}, failedmods = {}, worldgen = false }\n"
      "  function ModManager:LoadMods()\n"
      "    self.mods = { { modname = 'after_crash' } }\n"
      "  end\n"
      "end\n"
      "require('mods')\n"
      "ModManager:LoadMods()\n"
      "assert(#EXEC_ORDER == 1 and EXEC_ORDER[1] == 'after_crash')\n"
    );
    lua_close(L5);
  }
  unset_env_var("STARVEJIT_DST_PLUGINS");

  test_coload_luajit2_skip();
  sj_dst_plugins_set_test_paths(NULL, NULL, NULL);
}

int main(int argc, char **argv)
{
  const char *root = NULL;
  int own_tmp = 0;
#if defined(_WIN32)
  char win_tmp[600];
#else
  char tmpl[] = "/tmp/sj_test_plugins_XXXXXX";
#endif

  test_env_policy();
  test_luaopen_ffi_idempotent();

  if (argc >= 2 && argv[1][0]) {
    root = argv[1];
  } else {
#if defined(_WIN32)
    char base[512];
    DWORD n = GetTempPathA((DWORD)sizeof(base), base);
    assert(n > 0 && n < sizeof(base));
    snprintf(win_tmp, sizeof(win_tmp), "%ssj_test_plugins_%lu",
             base, (unsigned long)GetCurrentProcessId());
    mkdir_p(win_tmp);
    root = win_tmp;
#else
    root = mkdtemp(tmpl);
    assert(root != NULL);
#endif
    own_tmp = 1;
  }

  run_suite(root);

  if (own_tmp) {
#if defined(_WIN32)
    wchar_t wroot[1024];
    to_wide_utf8(root, wroot, 1024);
    remove_tree_win32(wroot);
#else
    char cmd[512];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
    if (system(cmd) != 0) {
      fprintf(stderr, "warning: failed to clean %s\n", root);
    }
#endif
  }

  printf("DST_PLUGINS_OK\n");
  return 0;
}
