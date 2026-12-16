/*
** StarveJIT DST Lua Plugin Host (Layer 2: DontStarveLuaJIT2 3.6.x Compat)
**
** See sj_dst_plugins.h for contract and safety guarantees.
*/

#if !defined(_WIN32)
#define _GNU_SOURCE
#endif

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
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

#ifndef SJ_ENGINE_VERSION
#define SJ_ENGINE_VERSION "1.2.5"
#endif

#define SJ_PATH_MAX        4096
#define SJ_JSON_MAX_BYTES  (64u * 1024u)
#define SJ_LUA_MAX_BYTES   (16u * 1024u * 1024u)
#define SJ_JSON_MAX_DEPTH  32
#define SJ_PLUGIN_ID_MAX   128
#define SJ_PLUGIN_MAX_DEPS 64

static const char SJ_PLUGINS_REG_KEY = 0;
static const char SJ_IO2_MT_KEY[] = "SJ_IO2_FILE*";
static const char SJ_DISPATCH_BUF_MT[] = "SJ_PLUGIN_DISPATCH_BUF*";

/* Test-only path overrides (empty string = disabled). */
static char g_test_game_root[SJ_PATH_MAX] = { 0 };
static char g_test_ugc_dir[SJ_PATH_MAX] = { 0 };
static char g_test_workshop_dir[SJ_PATH_MAX] = { 0 };

/* Test-only co-load probe override (NULL = use real Win32 GetModuleHandleA). */
typedef const char *(*sj_dst_plugins_coload_probe_fn)(void);
static sj_dst_plugins_coload_probe_fn g_test_coload_probe = NULL;

/* Cold-path-only detection of co-loaded DontStarveLuaJIT2 (Injector.dll /
** frida-gum.dll). Invoked only during per-lua_State init/dispatch (never on
** hot paths) so plugins like bbgoat.dst_fastloading are not double-executed. */
static const char *sj_plugins_detect_coload(void)
{
  if (g_test_coload_probe)
    return g_test_coload_probe();
#if defined(_WIN32)
  if (GetModuleHandleA("Injector.dll") != NULL)
    return "Injector.dll";
  if (GetModuleHandleA("frida-gum.dll") != NULL)
    return "frida-gum.dll";
#endif
  return NULL;
}

void sj_dst_plugins_set_test_coload_probe(sj_dst_plugins_coload_probe_fn fn)
{
  g_test_coload_probe = fn;
}

/* --- Environment Policy -------------------------------------------------- */

static int sj_strcasecmp_ascii(const char *a, const char *b)
{
  while (*a && *b) {
    unsigned char ca = (unsigned char)*a++;
    unsigned char cb = (unsigned char)*b++;
    if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
    if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
    if (ca != cb) return (int)ca - (int)cb;
  }
  return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int sj_dst_plugins_is_enabled(int is_client)
{
  const char *env = getenv("STARVEJIT_DST_PLUGINS");
  if (!env || !env[0])
    return is_client ? 1 : 0;
  if (strcmp(env, "0") == 0 ||
      sj_strcasecmp_ascii(env, "false") == 0 ||
      sj_strcasecmp_ascii(env, "off") == 0 ||
      sj_strcasecmp_ascii(env, "no") == 0)
    return 0;
  if (strcmp(env, "1") == 0 ||
      sj_strcasecmp_ascii(env, "true") == 0 ||
      sj_strcasecmp_ascii(env, "on") == 0 ||
      sj_strcasecmp_ascii(env, "yes") == 0)
    return 1;
  return is_client ? 1 : 0;
}

void sj_dst_plugins_set_test_paths(const char *game_root,
                                   const char *ugc_dir,
                                   const char *workshop_dir)
{
  if (game_root && game_root[0]) {
    snprintf(g_test_game_root, sizeof(g_test_game_root), "%s", game_root);
  } else {
    g_test_game_root[0] = '\0';
  }
  if (ugc_dir && ugc_dir[0]) {
    snprintf(g_test_ugc_dir, sizeof(g_test_ugc_dir), "%s", ugc_dir);
  } else {
    g_test_ugc_dir[0] = '\0';
  }
  if (workshop_dir && workshop_dir[0]) {
    snprintf(g_test_workshop_dir, sizeof(g_test_workshop_dir), "%s", workshop_dir);
  } else {
    g_test_workshop_dir[0] = '\0';
  }
}

static inline int sj_absindex(lua_State *L, int idx)
{
  return (idx < 0 && idx > LUA_REGISTRYINDEX) ? (lua_gettop(L) + 1 + idx) : idx;
}

/* --- Logging ------------------------------------------------------------- */

static sj_dst_plugin_log_fn sj_state_get_log_fn(lua_State *L, int state_idx)
{
  sj_dst_plugin_log_fn fn = NULL;
  state_idx = sj_absindex(L, state_idx);
  lua_getfield(L, state_idx, "log_ud");
  if (lua_islightuserdata(L, -1))
    fn = (sj_dst_plugin_log_fn)(uintptr_t)lua_touserdata(L, -1);
  lua_pop(L, 1);
  return fn;
}

static void sj_plog(sj_dst_plugin_log_fn log_fn, const char *fmt, ...)
{
  char msg[1024];
  char line[1120];
  va_list ap;

  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);

  snprintf(line, sizeof(line), "[StarveJIT-Plugin] %s", msg);
  if (log_fn) {
    log_fn(line);
  } else {
    fprintf(stderr, "%s\n", line);
    fflush(stderr);
  }
}

/* --- Platform UTF-8 / Filesystem / Path Utilities ------------------------ */

static void sj_trim_trailing_slashes(char *path)
{
  size_t len = strlen(path);
  while (len > 1) {
    char c = path[len - 1];
    if (c != '/' && c != '\\') break;
#if defined(_WIN32)
    if (len == 3 && path[1] == ':') break; /* preserve "C:\" or "C:/" */
#endif
    path[--len] = '\0';
  }
}

static void sj_normalize_slashes_forward(char *path)
{
  char *p;
  if (!path) return;
  for (p = path; *p; p++) {
    if (*p == '\\') *p = '/';
  }
  sj_trim_trailing_slashes(path);
}

static void sj_path_dirname(const char *path, char *out, size_t out_cap)
{
  const char *last = NULL;
  const char *p;
  if (!path || !out || out_cap == 0) return;
  for (p = path; *p; p++) {
    if (*p == '/' || *p == '\\') last = p;
  }
  if (!last) {
    out[0] = '\0';
    return;
  }
  {
    size_t n = (size_t)(last - path);
    if (n == 0) {
      snprintf(out, out_cap, "/");
      return;
    }
#if defined(_WIN32)
    if (n == 2 && path[1] == ':') n = 3; /* keep "C:\" */
#endif
    if (n >= out_cap) n = out_cap - 1;
    memcpy(out, path, n);
    out[n] = '\0';
    sj_trim_trailing_slashes(out);
  }
}

static const char *sj_path_basename(const char *path)
{
  const char *last = path;
  const char *p;
  if (!path) return "";
  for (p = path; *p; p++) {
    if (*p == '/' || *p == '\\') last = p + 1;
  }
  return last;
}

static int sj_path_join(char *out, size_t out_cap, const char *a, const char *b)
{
  size_t la = strlen(a);
  size_t lb = strlen(b);
  int has_sep = (la > 0 && (a[la - 1] == '/' || a[la - 1] == '\\'));
  int n;
  if (has_sep)
    n = snprintf(out, out_cap, "%s%s", a, b);
  else
    n = snprintf(out, out_cap, "%s/%s", a, b);
  return (n > 0 && (size_t)n < out_cap && (size_t)n >= la + lb);
}

#if defined(_WIN32)

static int sj_utf8_to_wide(const char *s, wchar_t *out, size_t out_cap)
{
  int n;
  if (!s || !out || out_cap == 0) return 0;
  n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, out, (int)out_cap);
  if (n <= 0 && GetLastError() == ERROR_NO_UNICODE_TRANSLATION) {
    n = MultiByteToWideChar(CP_ACP, 0, s, -1, out, (int)out_cap);
  }
  return n > 0;
}

static int sj_wide_to_utf8(const wchar_t *w, char *out, size_t out_cap)
{
  int n;
  if (!w || !out || out_cap == 0) return 0;
  n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)out_cap, NULL, NULL);
  return n > 0;
}

static FILE *sj_fopen_utf8(const char *path, const char *mode)
{
  wchar_t wpath[SJ_PATH_MAX];
  wchar_t wmode[32];
  if (!sj_utf8_to_wide(path, wpath, SJ_PATH_MAX) ||
      !sj_utf8_to_wide(mode, wmode, 32)) {
    errno = EINVAL;
    return NULL;
  }
  return _wfopen(wpath, wmode);
}

static int sj_dir_exists(const char *path)
{
  wchar_t wpath[SJ_PATH_MAX];
  DWORD attr;
  if (!sj_utf8_to_wide(path, wpath, SJ_PATH_MAX)) return 0;
  attr = GetFileAttributesW(wpath);
  return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0);
}

static int sj_file_exists(const char *path)
{
  wchar_t wpath[SJ_PATH_MAX];
  DWORD attr;
  if (!sj_utf8_to_wide(path, wpath, SJ_PATH_MAX)) return 0;
  attr = GetFileAttributesW(wpath);
  return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

static int sj_canonicalize_path(const char *path, char *out, size_t out_cap)
{
  wchar_t wpath[SJ_PATH_MAX];
  wchar_t wfinal[SJ_PATH_MAX];
  HANDLE h;
  DWORD len;
  const wchar_t *src;
  wchar_t unc_buf[SJ_PATH_MAX];

  if (!sj_utf8_to_wide(path, wpath, SJ_PATH_MAX)) return 0;
  h = CreateFileW(wpath, 0,
                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                  NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
  if (h == INVALID_HANDLE_VALUE) return 0;
  len = GetFinalPathNameByHandleW(h, wfinal, SJ_PATH_MAX,
                                  FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
  CloseHandle(h);
  if (len == 0 || len >= SJ_PATH_MAX) return 0;

  /* Strip Win32 extended-length prefix \\?\ or \\?\UNC\. */
  src = wfinal;
  if (wcsncmp(src, L"\\\\?\\UNC\\", 8) == 0) {
    unc_buf[0] = L'\\';
    unc_buf[1] = L'\\';
    wcsncpy(unc_buf + 2, src + 8, SJ_PATH_MAX - 3);
    unc_buf[SJ_PATH_MAX - 1] = L'\0';
    src = unc_buf;
  } else if (wcsncmp(src, L"\\\\?\\", 4) == 0) {
    src += 4;
  }
  if (!sj_wide_to_utf8(src, out, out_cap)) return 0;
  sj_trim_trailing_slashes(out);
  return 1;
}

static int sj_is_subpath(const char *root, const char *target)
{
  size_t i = 0;
  if (!root || !target || !root[0] || !target[0]) return 0;
  while (root[i]) {
    unsigned char ca = (unsigned char)root[i];
    unsigned char cb = (unsigned char)target[i];
    if (!cb) return 0;
    if (ca == '\\') ca = '/';
    if (cb == '\\') cb = '/';
    if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
    if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
    if (ca != cb) return 0;
    i++;
  }
  if (i > 0 && (root[i - 1] == '/' || root[i - 1] == '\\'))
    return target[i] != '\0';
  return (target[i] == '/' || target[i] == '\\') && target[i + 1] != '\0';
}

static int sj_get_exe_path(char *out, size_t out_cap)
{
  wchar_t wexe[SJ_PATH_MAX];
  DWORD n = GetModuleFileNameW(NULL, wexe, SJ_PATH_MAX);
  if (n == 0 || n >= SJ_PATH_MAX) return 0;
  return sj_wide_to_utf8(wexe, out, out_cap);
}

/* Minimal Win32 command-line tokenizer (avoids shell32/CommandLineToArgvW). */
static void sj_scan_cmdline_opt(const char *flag, char *out, size_t out_cap)
{
  const wchar_t *p = GetCommandLineW();
  int take_next = 0;
  out[0] = '\0';
  if (!p) return;

  while (*p) {
    wchar_t wtok[SJ_PATH_MAX];
    char tok[SJ_PATH_MAX];
    size_t k = 0;
    int in_quotes = 0;

    while (*p == L' ' || *p == L'\t') p++;
    if (!*p) break;

    while (*p) {
      if (*p == L'"') {
        if (in_quotes && p[1] == L'"') {
          if (k + 1 < SJ_PATH_MAX) wtok[k++] = L'"';
          p += 2;
        } else {
          in_quotes = !in_quotes;
          p++;
        }
      } else if (!in_quotes && (*p == L' ' || *p == L'\t')) {
        break;
      } else {
        if (k + 1 < SJ_PATH_MAX) wtok[k++] = *p;
        p++;
      }
    }
    wtok[k] = L'\0';
    if (!sj_wide_to_utf8(wtok, tok, sizeof(tok))) continue;
    if (take_next) {
      snprintf(out, out_cap, "%s", tok);
      sj_trim_trailing_slashes(out);
      return;
    }
    if (strcmp(tok, flag) == 0) {
      take_next = 1;
    }
  }
}

#else /* Linux / POSIX */

static FILE *sj_fopen_utf8(const char *path, const char *mode)
{
  return fopen(path, mode);
}

static int sj_dir_exists(const char *path)
{
  struct stat st;
  return (stat(path, &st) == 0) && S_ISDIR(st.st_mode);
}

static int sj_file_exists(const char *path)
{
  struct stat st;
  return (stat(path, &st) == 0) && S_ISREG(st.st_mode);
}

static int sj_canonicalize_path(const char *path, char *out, size_t out_cap)
{
  char resolved[PATH_MAX];
  if (!realpath(path, resolved)) return 0;
  if (strlen(resolved) >= out_cap) return 0;
  strcpy(out, resolved);
  sj_trim_trailing_slashes(out);
  return 1;
}

static int sj_is_subpath(const char *root, const char *target)
{
  size_t rlen;
  if (!root || !target || !root[0] || !target[0]) return 0;
  rlen = strlen(root);
  if (strncmp(root, target, rlen) != 0) return 0;
  if (rlen == 1 && root[0] == '/') return target[1] != '\0';
  return target[rlen] == '/' && target[rlen + 1] != '\0';
}

static int sj_get_exe_path(char *out, size_t out_cap)
{
  ssize_t n = readlink("/proc/self/exe", out, out_cap - 1);
  if (n <= 0 || (size_t)n >= out_cap) return 0;
  out[n] = '\0';
  return 1;
}

static void sj_scan_cmdline_opt(const char *flag, char *out, size_t out_cap)
{
  FILE *fp = fopen("/proc/self/cmdline", "rb");
  char buf[16384];
  size_t n, i = 0;
  int take_next = 0;
  out[0] = '\0';
  if (!fp) return;
  n = fread(buf, 1, sizeof(buf) - 1, fp);
  fclose(fp);
  buf[n] = '\0';

  while (i < n) {
    const char *tok = buf + i;
    size_t tlen = strlen(tok);
    if (take_next) {
      snprintf(out, out_cap, "%s", tok);
      sj_trim_trailing_slashes(out);
      return;
    }
    if (strcmp(tok, flag) == 0) {
      take_next = 1;
    }
    i += tlen + 1;
  }
}

#endif

/* --- Path & Identifier Validation ---------------------------------------- */

static int sj_is_safe_id(const char *s, size_t max_len)
{
  size_t len, i;
  if (!s || !s[0]) return 0;
  len = strlen(s);
  if (len == 0 || len > max_len) return 0;
  if (strcmp(s, ".") == 0 || strcmp(s, "..") == 0) return 0;
  for (i = 0; i < len; i++) {
    unsigned char c = (unsigned char)s[i];
    if (!((c >= 'A' && c <= 'Z') ||
          (c >= 'a' && c <= 'z') ||
          (c >= '0' && c <= '9') ||
          c == '.' || c == '_' || c == '-')) {
      return 0;
    }
  }
  return 1;
}

static int sj_validate_modname(const char *modname)
{
  size_t len, i;
  if (!modname || !modname[0]) return 0;
  len = strlen(modname);
  if (len == 0 || len > 255) return 0;
  if (strcmp(modname, ".") == 0 || strcmp(modname, "..") == 0) return 0;
  for (i = 0; i < len; i++) {
    unsigned char c = (unsigned char)modname[i];
    if (c < 0x20 || c == '/' || c == '\\' || c == ':') return 0;
  }
  if (strstr(modname, "..") != NULL) return 0;
  return 1;
}

static int sj_validate_relpath(const char *rel)
{
  size_t len, i, seg_start;
  if (!rel || !rel[0]) return 0;
  len = strlen(rel);
  if (len == 0 || len >= 1024) return 0;
  if (rel[0] == '/' || rel[0] == '\\') return 0;

  seg_start = 0;
  for (i = 0; i <= len; i++) {
    unsigned char c = (unsigned char)rel[i];
    if (i < len && (c < 0x20 || c == ':')) return 0;
    if (i == len || c == '/' || c == '\\') {
      size_t seg_len = i - seg_start;
      if (seg_len == 0) return 0; /* empty segment or trailing slash */
      if (seg_len == 1 && rel[seg_start] == '.') return 0;
      if (seg_len == 2 && rel[seg_start] == '.' && rel[seg_start + 1] == '.') return 0;
      seg_start = i + 1;
    }
  }
  return 1;
}

static int sj_extract_workshop_id(const char *modname, char *id_out, size_t id_cap)
{
  const char *p;
  size_t len, i;
  if (!modname || strncmp(modname, "workshop-", 9) != 0) return 0;
  p = modname + 9;
  len = strlen(p);
  if (len == 0 || len >= id_cap) return 0;
  for (i = 0; i < len; i++) {
    if (p[i] < '0' || p[i] > '9') return 0;
  }
  memcpy(id_out, p, len + 1);
  return 1;
}

/* --- DST Game / UGC / Workshop Directory Discovery ----------------------- */

static int sj_resolve_game_root(char *out, size_t out_cap)
{
  char exe[SJ_PATH_MAX];
  char dir[SJ_PATH_MAX];
  const char *base;

  if (g_test_game_root[0]) {
    snprintf(out, out_cap, "%s", g_test_game_root);
    sj_trim_trailing_slashes(out);
    return 1;
  }
  if (!sj_get_exe_path(exe, sizeof(exe))) return 0;
  sj_path_dirname(exe, dir, sizeof(dir));
  base = sj_path_basename(dir);
  if (sj_strcasecmp_ascii(base, "bin64") == 0 ||
      sj_strcasecmp_ascii(base, "bin") == 0) {
    sj_path_dirname(dir, out, out_cap);
  } else {
    snprintf(out, out_cap, "%s", dir);
  }
  sj_trim_trailing_slashes(out);
  return out[0] != '\0';
}

static int sj_resolve_workshop_dir(char *out, size_t out_cap)
{
  char game_root[SJ_PATH_MAX];
  char ugc[SJ_PATH_MAX];
  char cluster[256];
  char shard[256];
  char cand[SJ_PATH_MAX];
  char canon[SJ_PATH_MAX];

  if (g_test_workshop_dir[0]) {
    if (sj_canonicalize_path(g_test_workshop_dir, canon, sizeof(canon))) {
      snprintf(out, out_cap, "%s", canon);
    } else {
      snprintf(out, out_cap, "%s", g_test_workshop_dir);
      sj_trim_trailing_slashes(out);
    }
    return 1;
  }

  /* 1. Explicit -ugc_directory override (or test ugc_dir). */
  if (g_test_ugc_dir[0]) {
    snprintf(ugc, sizeof(ugc), "%s", g_test_ugc_dir);
  } else {
    sj_scan_cmdline_opt("-ugc_directory", ugc, sizeof(ugc));
  }
  if (ugc[0]) {
    if (sj_path_join(cand, sizeof(cand), ugc, "content/322330") &&
        sj_dir_exists(cand)) {
      if (sj_canonicalize_path(cand, canon, sizeof(canon)))
        snprintf(out, out_cap, "%s", canon);
      else
        snprintf(out, out_cap, "%s", cand);
      return 1;
    }
    if (sj_dir_exists(ugc)) {
      if (sj_canonicalize_path(ugc, canon, sizeof(canon)))
        snprintf(out, out_cap, "%s", canon);
      else
        snprintf(out, out_cap, "%s", ugc);
      return 1;
    }
  }

  if (!sj_resolve_game_root(game_root, sizeof(game_root)))
    return 0;

  /* 2. Standard Steam library sibling: <game_root>/../../workshop/content/322330 */
  {
    char common_dir[SJ_PATH_MAX];
    char steamapps_dir[SJ_PATH_MAX];
    sj_path_dirname(game_root, common_dir, sizeof(common_dir));
    sj_path_dirname(common_dir, steamapps_dir, sizeof(steamapps_dir));
    if (steamapps_dir[0] &&
        sj_path_join(cand, sizeof(cand), steamapps_dir, "workshop/content/322330") &&
        sj_dir_exists(cand)) {
      if (sj_canonicalize_path(cand, canon, sizeof(canon)))
        snprintf(out, out_cap, "%s", canon);
      else
        snprintf(out, out_cap, "%s", cand);
      return 1;
    }
  }

  /* 3. Dedicated server cluster/shard UGC directory. */
  sj_scan_cmdline_opt("-cluster", cluster, sizeof(cluster));
  sj_scan_cmdline_opt("-shard", shard, sizeof(shard));
  if (cluster[0] && shard[0] &&
      sj_validate_modname(cluster) && sj_validate_modname(shard)) {
    int n = snprintf(cand, sizeof(cand), "%s/ugc_mods/%s/%s/content/322330",
                     game_root, cluster, shard);
    if (n > 0 && (size_t)n < sizeof(cand) && sj_dir_exists(cand)) {
      if (sj_canonicalize_path(cand, canon, sizeof(canon)))
        snprintf(out, out_cap, "%s", canon);
      else
        snprintf(out, out_cap, "%s", cand);
      return 1;
    }
  }

  /* 4. Unverified fallback path based on game_root. */
  {
    char common_dir[SJ_PATH_MAX];
    char steamapps_dir[SJ_PATH_MAX];
    sj_path_dirname(game_root, common_dir, sizeof(common_dir));
    sj_path_dirname(common_dir, steamapps_dir, sizeof(steamapps_dir));
    if (steamapps_dir[0] &&
        sj_path_join(out, out_cap, steamapps_dir, "workshop/content/322330")) {
      sj_trim_trailing_slashes(out);
      return 1;
    }
  }

  return 0;
}

static int sj_try_mod_dir(const char *cand, char *canon_out, size_t out_cap)
{
  if (!cand || !cand[0]) return 0;
  if (!sj_dir_exists(cand)) return 0;
  return sj_canonicalize_path(cand, canon_out, out_cap);
}

static int sj_resolve_mod_root(const char *modname, char *canon_out, size_t out_cap)
{
  char game_root[SJ_PATH_MAX];
  char ugc[SJ_PATH_MAX];
  char cluster[256];
  char shard[256];
  char wid[64];
  char cand[SJ_PATH_MAX];
  int has_game_root;

  if (!sj_validate_modname(modname)) return 0;

  has_game_root = sj_resolve_game_root(game_root, sizeof(game_root));

  /* 1. Local override inside <game_root>/mods/<modname> (DST checks first). */
  if (has_game_root) {
    int n = snprintf(cand, sizeof(cand), "%s/mods/%s", game_root, modname);
    if (n > 0 && (size_t)n < sizeof(cand) && sj_try_mod_dir(cand, canon_out, out_cap))
      return 1;
  }

  /* Non-workshop mods only live in <game_root>/mods/<modname>. */
  if (!sj_extract_workshop_id(modname, wid, sizeof(wid)))
    return 0;

  /* 2. Explicit -ugc_directory (or test ugc_dir). */
  if (g_test_ugc_dir[0]) {
    snprintf(ugc, sizeof(ugc), "%s", g_test_ugc_dir);
  } else {
    sj_scan_cmdline_opt("-ugc_directory", ugc, sizeof(ugc));
  }
  if (ugc[0]) {
    int n = snprintf(cand, sizeof(cand), "%s/content/322330/%s", ugc, wid);
    if (n > 0 && (size_t)n < sizeof(cand) && sj_try_mod_dir(cand, canon_out, out_cap))
      return 1;
    n = snprintf(cand, sizeof(cand), "%s/%s", ugc, wid);
    if (n > 0 && (size_t)n < sizeof(cand) && sj_try_mod_dir(cand, canon_out, out_cap))
      return 1;
    n = snprintf(cand, sizeof(cand), "%s/%s", ugc, modname);
    if (n > 0 && (size_t)n < sizeof(cand) && sj_try_mod_dir(cand, canon_out, out_cap))
      return 1;
  }

  /* 3. Dedicated server cluster/shard ugc_mods. */
  if (has_game_root) {
    sj_scan_cmdline_opt("-cluster", cluster, sizeof(cluster));
    sj_scan_cmdline_opt("-shard", shard, sizeof(shard));
    if (cluster[0] && shard[0] &&
        sj_validate_modname(cluster) && sj_validate_modname(shard)) {
      int n = snprintf(cand, sizeof(cand), "%s/ugc_mods/%s/%s/content/322330/%s",
                       game_root, cluster, shard, wid);
      if (n > 0 && (size_t)n < sizeof(cand) && sj_try_mod_dir(cand, canon_out, out_cap))
        return 1;
      n = snprintf(cand, sizeof(cand), "%s/ugc_mods/%s/%s/content/322330/%s",
                   game_root, cluster, shard, modname);
      if (n > 0 && (size_t)n < sizeof(cand) && sj_try_mod_dir(cand, canon_out, out_cap))
        return 1;
    }
  }

  /* 4. Test workshop_dir override. */
  if (g_test_workshop_dir[0]) {
    int n = snprintf(cand, sizeof(cand), "%s/%s", g_test_workshop_dir, wid);
    if (n > 0 && (size_t)n < sizeof(cand) && sj_try_mod_dir(cand, canon_out, out_cap))
      return 1;
    n = snprintf(cand, sizeof(cand), "%s/%s", g_test_workshop_dir, modname);
    if (n > 0 && (size_t)n < sizeof(cand) && sj_try_mod_dir(cand, canon_out, out_cap))
      return 1;
  }

  /* 5. Standard Steam client sibling workshop/content/322330/<id>. */
  if (has_game_root) {
    char common_dir[SJ_PATH_MAX];
    char steamapps_dir[SJ_PATH_MAX];
    sj_path_dirname(game_root, common_dir, sizeof(common_dir));
    sj_path_dirname(common_dir, steamapps_dir, sizeof(steamapps_dir));
    if (steamapps_dir[0]) {
      int n = snprintf(cand, sizeof(cand), "%s/workshop/content/322330/%s",
                       steamapps_dir, wid);
      if (n > 0 && (size_t)n < sizeof(cand) && sj_try_mod_dir(cand, canon_out, out_cap))
        return 1;
    }
  }

  return 0;
}

/* --- Strict File Read Inside Canonical Root ------------------------------ */

static char *sj_read_file_in_root(const char *canon_root,
                                  const char *relpath,
                                  size_t max_bytes,
                                  char *canon_target_out,
                                  size_t canon_target_cap,
                                  size_t *out_len,
                                  char *err_buf,
                                  size_t err_cap)
{
  char joined[SJ_PATH_MAX];
  char canon_target[SJ_PATH_MAX];
  FILE *fp;
  char *buf;
  size_t cap = 4096, len = 0;

  if (!sj_validate_relpath(relpath)) {
    snprintf(err_buf, err_cap, "invalid relative path '%s'", relpath ? relpath : "");
    return NULL;
  }
  if (!sj_path_join(joined, sizeof(joined), canon_root, relpath)) {
    snprintf(err_buf, err_cap, "path too long '%s'", relpath);
    return NULL;
  }
  if (!sj_canonicalize_path(joined, canon_target, sizeof(canon_target))) {
    snprintf(err_buf, err_cap, "file not found '%s'", relpath);
    return NULL;
  }
  if (!sj_is_subpath(canon_root, canon_target)) {
    snprintf(err_buf, err_cap, "path escapes mod root '%s'", relpath);
    return NULL;
  }
  if (!sj_file_exists(canon_target)) {
    snprintf(err_buf, err_cap, "not a regular file '%s'", relpath);
    return NULL;
  }

  fp = sj_fopen_utf8(canon_target, "rb");
  if (!fp) {
    snprintf(err_buf, err_cap, "cannot open '%s': %s", relpath, strerror(errno));
    return NULL;
  }

  buf = (char *)malloc(cap + 1);
  if (!buf) {
    fclose(fp);
    snprintf(err_buf, err_cap, "out of memory");
    return NULL;
  }

  for (;;) {
    size_t want = cap - len;
    size_t got = fread(buf + len, 1, want, fp);
    len += got;
    if (len > max_bytes) {
      free(buf);
      fclose(fp);
      snprintf(err_buf, err_cap, "file '%s' exceeds size limit (%lu bytes)",
               relpath, (unsigned long)max_bytes);
      return NULL;
    }
    if (got < want) {
      if (ferror(fp)) {
        free(buf);
        fclose(fp);
        snprintf(err_buf, err_cap, "read error on '%s'", relpath);
        return NULL;
      }
      break;
    }
    if (cap >= max_bytes) {
      int extra = fgetc(fp);
      if (extra != EOF) {
        free(buf);
        fclose(fp);
        snprintf(err_buf, err_cap, "file '%s' exceeds size limit (%lu bytes)",
                 relpath, (unsigned long)max_bytes);
        return NULL;
      }
      break;
    }
    {
      size_t next_cap = cap * 2;
      char *nb;
      if (next_cap > max_bytes) next_cap = max_bytes;
      nb = (char *)realloc(buf, next_cap + 1);
      if (!nb) {
        free(buf);
        fclose(fp);
        snprintf(err_buf, err_cap, "out of memory");
        return NULL;
      }
      buf = nb;
      cap = next_cap;
    }
  }
  fclose(fp);
  buf[len] = '\0';
  if (canon_target_out && canon_target_cap > 0)
    snprintf(canon_target_out, canon_target_cap, "%s", canon_target);
  if (out_len) *out_len = len;
  return buf;
}

