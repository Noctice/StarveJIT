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

/* --- Minimal Strict JSON Parser for plugin.json -------------------------- */

typedef struct SJPluginManifest {
  char modname[256];
  char canon_root[SJ_PATH_MAX];
  char id[SJ_PLUGIN_ID_MAX + 1];
  int has_lua;
  int has_native;
  char lua_entry[1024];
  char requires_ids[SJ_PLUGIN_MAX_DEPS][SJ_PLUGIN_ID_MAX + 1];
  int n_requires;
  char provides_ids[SJ_PLUGIN_MAX_DEPS][SJ_PLUGIN_ID_MAX + 1];
  int n_provides;
  int mod_lua_idx; /* 1-based index into owners array on Lua stack */
} SJPluginManifest;

typedef struct SJJsonParser {
  const char *p;
  const char *end;
  int depth;
  char err[256];
} SJJsonParser;

static void sj_json_skip_ws(SJJsonParser *jp)
{
  while (jp->p < jp->end) {
    char c = *jp->p;
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
      jp->p++;
    else
      break;
  }
}

static int sj_hex_val(char c)
{
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
  if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
  return -1;
}

static int sj_json_parse_hex4(SJJsonParser *jp, uint32_t *out)
{
  uint32_t v = 0;
  int i;
  if (jp->end - jp->p < 4) return 0;
  for (i = 0; i < 4; i++) {
    int d = sj_hex_val(jp->p[i]);
    if (d < 0) return 0;
    v = (v << 4) | (uint32_t)d;
  }
  jp->p += 4;
  *out = v;
  return 1;
}

static int sj_append_utf8(char *out, size_t cap, size_t *pos, uint32_t cp)
{
  if (!out) return 1;
  if (cp < 0x80) {
    if (*pos + 1 >= cap) return 0;
    out[(*pos)++] = (char)cp;
  } else if (cp < 0x800) {
    if (*pos + 2 >= cap) return 0;
    out[(*pos)++] = (char)(0xC0 | (cp >> 6));
    out[(*pos)++] = (char)(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    if (*pos + 3 >= cap) return 0;
    out[(*pos)++] = (char)(0xE0 | (cp >> 12));
    out[(*pos)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[(*pos)++] = (char)(0x80 | (cp & 0x3F));
  } else if (cp <= 0x10FFFF) {
    if (*pos + 4 >= cap) return 0;
    out[(*pos)++] = (char)(0xF0 | (cp >> 18));
    out[(*pos)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[(*pos)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[(*pos)++] = (char)(0x80 | (cp & 0x3F));
  } else {
    return 0;
  }
  return 1;
}

static int sj_json_parse_string(SJJsonParser *jp, char *out, size_t out_cap)
{
  size_t pos = 0;
  sj_json_skip_ws(jp);
  if (jp->p >= jp->end || *jp->p != '"') {
    snprintf(jp->err, sizeof(jp->err), "expected JSON string");
    return 0;
  }
  jp->p++;
  while (jp->p < jp->end) {
    unsigned char c = (unsigned char)*jp->p++;
    if (c == '"') {
      if (out && out_cap > 0) out[pos] = '\0';
      return 1;
    }
    if (c < 0x20) {
      snprintf(jp->err, sizeof(jp->err), "unescaped control character in string");
      return 0;
    }
    if (c == '\\') {
      if (jp->p >= jp->end) {
        snprintf(jp->err, sizeof(jp->err), "unterminated escape sequence");
        return 0;
      }
      c = (unsigned char)*jp->p++;
      switch (c) {
        case '"':  case '\\': case '/':
          if (!sj_append_utf8(out, out_cap, &pos, c)) goto toolong;
          break;
        case 'b': if (!sj_append_utf8(out, out_cap, &pos, '\b')) goto toolong; break;
        case 'f': if (!sj_append_utf8(out, out_cap, &pos, '\f')) goto toolong; break;
        case 'n': if (!sj_append_utf8(out, out_cap, &pos, '\n')) goto toolong; break;
        case 'r': if (!sj_append_utf8(out, out_cap, &pos, '\r')) goto toolong; break;
        case 't': if (!sj_append_utf8(out, out_cap, &pos, '\t')) goto toolong; break;
        case 'u': {
          uint32_t u1 = 0, cp = 0;
          if (!sj_json_parse_hex4(jp, &u1)) {
            snprintf(jp->err, sizeof(jp->err), "invalid \\uXXXX escape");
            return 0;
          }
          if (u1 >= 0xD800 && u1 <= 0xDBFF) {
            uint32_t u2 = 0;
            if (jp->end - jp->p >= 2 && jp->p[0] == '\\' && jp->p[1] == 'u') {
              jp->p += 2;
              if (!sj_json_parse_hex4(jp, &u2) || u2 < 0xDC00 || u2 > 0xDFFF) {
                snprintf(jp->err, sizeof(jp->err), "invalid UTF-16 surrogate pair");
                return 0;
              }
              cp = 0x10000u + (((u1 - 0xD800u) << 10) | (u2 - 0xDC00u));
            } else {
              snprintf(jp->err, sizeof(jp->err), "unpaired UTF-16 surrogate");
              return 0;
            }
          } else if (u1 >= 0xDC00 && u1 <= 0xDFFF) {
            snprintf(jp->err, sizeof(jp->err), "unpaired UTF-16 low surrogate");
            return 0;
          } else {
            cp = u1;
          }
          if (cp == 0) {
            snprintf(jp->err, sizeof(jp->err), "NUL byte in JSON string");
            return 0;
          }
          if (!sj_append_utf8(out, out_cap, &pos, cp)) goto toolong;
          break;
        }
        default:
          snprintf(jp->err, sizeof(jp->err), "unknown escape '\\%c'", (char)c);
          return 0;
      }
    } else {
      if (out) {
        if (pos + 1 >= out_cap) goto toolong;
        out[pos++] = (char)c;
      }
    }
  }
  snprintf(jp->err, sizeof(jp->err), "unterminated JSON string");
  return 0;

toolong:
  snprintf(jp->err, sizeof(jp->err), "JSON string exceeds max length");
  return 0;
}

static int sj_json_skip_value(SJJsonParser *jp);

static int sj_json_skip_object(SJJsonParser *jp)
{
  if (++jp->depth > SJ_JSON_MAX_DEPTH) {
    snprintf(jp->err, sizeof(jp->err), "JSON nesting too deep");
    return 0;
  }
  jp->p++; /* '{' */
  sj_json_skip_ws(jp);
  if (jp->p < jp->end && *jp->p == '}') {
    jp->p++;
    jp->depth--;
    return 1;
  }
  for (;;) {
    if (!sj_json_parse_string(jp, NULL, 0)) return 0;
    sj_json_skip_ws(jp);
    if (jp->p >= jp->end || *jp->p != ':') {
      snprintf(jp->err, sizeof(jp->err), "expected ':' in object");
      return 0;
    }
    jp->p++;
    if (!sj_json_skip_value(jp)) return 0;
    sj_json_skip_ws(jp);
    if (jp->p >= jp->end) {
      snprintf(jp->err, sizeof(jp->err), "unterminated object");
      return 0;
    }
    if (*jp->p == '}') {
      jp->p++;
      jp->depth--;
      return 1;
    }
    if (*jp->p != ',') {
      snprintf(jp->err, sizeof(jp->err), "expected ',' or '}' in object");
      return 0;
    }
    jp->p++;
  }
}

static int sj_json_skip_array(SJJsonParser *jp)
{
  if (++jp->depth > SJ_JSON_MAX_DEPTH) {
    snprintf(jp->err, sizeof(jp->err), "JSON nesting too deep");
    return 0;
  }
  jp->p++; /* '[' */
  sj_json_skip_ws(jp);
  if (jp->p < jp->end && *jp->p == ']') {
    jp->p++;
    jp->depth--;
    return 1;
  }
  for (;;) {
    if (!sj_json_skip_value(jp)) return 0;
    sj_json_skip_ws(jp);
    if (jp->p >= jp->end) {
      snprintf(jp->err, sizeof(jp->err), "unterminated array");
      return 0;
    }
    if (*jp->p == ']') {
      jp->p++;
      jp->depth--;
      return 1;
    }
    if (*jp->p != ',') {
      snprintf(jp->err, sizeof(jp->err), "expected ',' or ']' in array");
      return 0;
    }
    jp->p++;
  }
}

static int sj_json_skip_number(SJJsonParser *jp)
{
  if (jp->p < jp->end && *jp->p == '-') jp->p++;
  if (jp->p >= jp->end || !isdigit((unsigned char)*jp->p)) {
    snprintf(jp->err, sizeof(jp->err), "invalid JSON number");
    return 0;
  }
  if (*jp->p == '0') {
    jp->p++;
  } else {
    while (jp->p < jp->end && isdigit((unsigned char)*jp->p)) jp->p++;
  }
  if (jp->p < jp->end && *jp->p == '.') {
    jp->p++;
    if (jp->p >= jp->end || !isdigit((unsigned char)*jp->p)) {
      snprintf(jp->err, sizeof(jp->err), "invalid JSON fraction");
      return 0;
    }
    while (jp->p < jp->end && isdigit((unsigned char)*jp->p)) jp->p++;
  }
  if (jp->p < jp->end && (*jp->p == 'e' || *jp->p == 'E')) {
    jp->p++;
    if (jp->p < jp->end && (*jp->p == '+' || *jp->p == '-')) jp->p++;
    if (jp->p >= jp->end || !isdigit((unsigned char)*jp->p)) {
      snprintf(jp->err, sizeof(jp->err), "invalid JSON exponent");
      return 0;
    }
    while (jp->p < jp->end && isdigit((unsigned char)*jp->p)) jp->p++;
  }
  return 1;
}

static int sj_json_skip_value(SJJsonParser *jp)
{
  sj_json_skip_ws(jp);
  if (jp->p >= jp->end) {
    snprintf(jp->err, sizeof(jp->err), "unexpected EOF in JSON");
    return 0;
  }
  switch (*jp->p) {
    case '"': return sj_json_parse_string(jp, NULL, 0);
    case '{': return sj_json_skip_object(jp);
    case '[': return sj_json_skip_array(jp);
    case 't':
      if (jp->end - jp->p >= 4 && memcmp(jp->p, "true", 4) == 0) { jp->p += 4; return 1; }
      break;
    case 'f':
      if (jp->end - jp->p >= 5 && memcmp(jp->p, "false", 5) == 0) { jp->p += 5; return 1; }
      break;
    case 'n':
      if (jp->end - jp->p >= 4 && memcmp(jp->p, "null", 4) == 0) { jp->p += 4; return 1; }
      break;
    default:
      if (*jp->p == '-' || isdigit((unsigned char)*jp->p))
        return sj_json_skip_number(jp);
      break;
  }
  snprintf(jp->err, sizeof(jp->err), "unexpected token in JSON");
  return 0;
}

static int sj_json_parse_id_array(SJJsonParser *jp,
                                  char out[][SJ_PLUGIN_ID_MAX + 1],
                                  int *n_out,
                                  int reject_reserved)
{
  *n_out = 0;
  sj_json_skip_ws(jp);
  if (jp->p >= jp->end || *jp->p != '[') {
    snprintf(jp->err, sizeof(jp->err), "expected array of strings");
    return 0;
  }
  jp->p++;
  sj_json_skip_ws(jp);
  if (jp->p < jp->end && *jp->p == ']') {
    jp->p++;
    return 1;
  }
  for (;;) {
    char item[SJ_PLUGIN_ID_MAX + 1];
    if (!sj_json_parse_string(jp, item, sizeof(item))) return 0;
    if (!sj_is_safe_id(item, SJ_PLUGIN_ID_MAX)) {
      snprintf(jp->err, sizeof(jp->err), "invalid service/plugin ID '%s'", item);
      return 0;
    }
    if (reject_reserved &&
        (strcmp(item, "vm.luajit") == 0 || strcmp(item, "io2") == 0 ||
         strcmp(item, "core.vm") == 0)) {
      snprintf(jp->err, sizeof(jp->err), "cannot provide reserved service '%s'", item);
      return 0;
    }
    if (*n_out >= SJ_PLUGIN_MAX_DEPS) {
      snprintf(jp->err, sizeof(jp->err), "too many dependency entries");
      return 0;
    }
    strcpy(out[(*n_out)++], item);
    sj_json_skip_ws(jp);
    if (jp->p >= jp->end) {
      snprintf(jp->err, sizeof(jp->err), "unterminated array");
      return 0;
    }
    if (*jp->p == ']') {
      jp->p++;
      return 1;
    }
    if (*jp->p != ',') {
      snprintf(jp->err, sizeof(jp->err), "expected ',' or ']' in string array");
      return 0;
    }
    jp->p++;
  }
}

static int sj_json_parse_lua_section(SJJsonParser *jp, SJPluginManifest *m)
{
  sj_json_skip_ws(jp);
  if (jp->p < jp->end && jp->end - jp->p >= 4 && memcmp(jp->p, "null", 4) == 0) {
    jp->p += 4;
    return 1;
  }
  if (jp->p >= jp->end || *jp->p != '{') {
    snprintf(jp->err, sizeof(jp->err), "'lua' must be a JSON object");
    return 0;
  }
  m->has_lua = 1;
  jp->p++;
  sj_json_skip_ws(jp);
  if (jp->p < jp->end && *jp->p == '}') {
    jp->p++;
    return 1;
  }
  for (;;) {
    char key[128];
    if (!sj_json_parse_string(jp, key, sizeof(key))) return 0;
    sj_json_skip_ws(jp);
    if (jp->p >= jp->end || *jp->p != ':') {
      snprintf(jp->err, sizeof(jp->err), "expected ':' in 'lua' object");
      return 0;
    }
    jp->p++;
    if (strcmp(key, "entry") == 0) {
      if (!sj_json_parse_string(jp, m->lua_entry, sizeof(m->lua_entry))) return 0;
    } else if (strcmp(key, "requires") == 0) {
      if (!sj_json_parse_id_array(jp, m->requires_ids, &m->n_requires, 0)) return 0;
    } else if (strcmp(key, "provides") == 0) {
      if (!sj_json_parse_id_array(jp, m->provides_ids, &m->n_provides, 1)) return 0;
    } else {
      if (!sj_json_skip_value(jp)) return 0;
    }
    sj_json_skip_ws(jp);
    if (jp->p >= jp->end) {
      snprintf(jp->err, sizeof(jp->err), "unterminated 'lua' object");
      return 0;
    }
    if (*jp->p == '}') {
      jp->p++;
      return 1;
    }
    if (*jp->p != ',') {
      snprintf(jp->err, sizeof(jp->err), "expected ',' or '}' in 'lua' object");
      return 0;
    }
    jp->p++;
  }
}

static int sj_parse_plugin_json(const char *data, size_t len,
                                SJPluginManifest *m,
                                char *err_out, size_t err_cap)
{
  SJJsonParser jp;
  memset(&jp, 0, sizeof(jp));
  /* Strip optional UTF-8 BOM. */
  if (len >= 3 &&
      (unsigned char)data[0] == 0xEF &&
      (unsigned char)data[1] == 0xBB &&
      (unsigned char)data[2] == 0xBF) {
    data += 3;
    len -= 3;
  }
  jp.p = data;
  jp.end = data + len;

  sj_json_skip_ws(&jp);
  if (jp.p >= jp.end || *jp.p != '{') {
    snprintf(err_out, err_cap, "plugin.json root must be a JSON object");
    return 0;
  }
  jp.p++;
  sj_json_skip_ws(&jp);
  if (jp.p < jp.end && *jp.p == '}') {
    jp.p++;
  } else {
    for (;;) {
      char key[128];
      if (!sj_json_parse_string(&jp, key, sizeof(key))) goto fail;
      sj_json_skip_ws(&jp);
      if (jp.p >= jp.end || *jp.p != ':') {
        snprintf(jp.err, sizeof(jp.err), "expected ':' in root object");
        goto fail;
      }
      jp.p++;
      if (strcmp(key, "id") == 0) {
        if (!sj_json_parse_string(&jp, m->id, sizeof(m->id))) goto fail;
      } else if (strcmp(key, "lua") == 0) {
        if (!sj_json_parse_lua_section(&jp, m)) goto fail;
      } else if (strcmp(key, "native") == 0) {
        sj_json_skip_ws(&jp);
        if (jp.end - jp.p >= 4 && memcmp(jp.p, "null", 4) == 0 &&
            (jp.end - jp.p == 4 || jp.p[4] == ',' || jp.p[4] == '}' ||
             jp.p[4] == ' ' || jp.p[4] == '\t' || jp.p[4] == '\r' || jp.p[4] == '\n')) {
          jp.p += 4;
        } else {
          m->has_native = 1;
          if (!sj_json_skip_value(&jp)) goto fail;
        }
      } else {
        if (!sj_json_skip_value(&jp)) goto fail;
      }
      sj_json_skip_ws(&jp);
      if (jp.p >= jp.end) {
        snprintf(jp.err, sizeof(jp.err), "unterminated root object");
        goto fail;
      }
      if (*jp.p == '}') {
        jp.p++;
        break;
      }
      if (*jp.p != ',') {
        snprintf(jp.err, sizeof(jp.err), "expected ',' or '}' in root object");
        goto fail;
      }
      jp.p++;
    }
  }
  sj_json_skip_ws(&jp);
  if (jp.p != jp.end) {
    snprintf(jp.err, sizeof(jp.err), "trailing characters after JSON object");
    goto fail;
  }

  /* Semantic validation */
  if (!sj_is_safe_id(m->id, SJ_PLUGIN_ID_MAX) || strcmp(m->id, "core.vm") == 0) {
    snprintf(err_out, err_cap, "missing or invalid plugin id '%s'", m->id);
    return 0;
  }
  if (m->has_lua && !sj_validate_relpath(m->lua_entry)) {
    snprintf(err_out, err_cap, "missing or invalid lua.entry '%.160s'", m->lua_entry);
    return 0;
  }
  return 1;

fail:
  snprintf(err_out, err_cap, "%s", jp.err[0] ? jp.err : "JSON parse error");
  return 0;
}

/* --- Self-Contained UTF-8-Aware io2 Library (Private Metatable) ---------- */

typedef struct SJIo2File {
  FILE *fp;
  int is_pipe;
} SJIo2File;

static int sj_io2_push_result(lua_State *L, int ok, const char *fname)
{
  int en = errno;
  if (ok) {
    lua_pushboolean(L, 1);
    return 1;
  }
  lua_pushnil(L);
  if (fname)
    lua_pushfstring(L, "%s: %s", fname, strerror(en));
  else
    lua_pushstring(L, strerror(en));
  lua_pushinteger(L, en);
  return 3;
}

static SJIo2File *sj_io2_newfile(lua_State *L)
{
  SJIo2File *f = (SJIo2File *)lua_newuserdata(L, sizeof(SJIo2File));
  f->fp = NULL;
  f->is_pipe = 0;
  luaL_getmetatable(L, SJ_IO2_MT_KEY);
  lua_setmetatable(L, -2);
  return f;
}

static SJIo2File *sj_io2_tofilep(lua_State *L, int idx)
{
  return (SJIo2File *)luaL_checkudata(L, idx, SJ_IO2_MT_KEY);
}

static FILE *sj_io2_tofile(lua_State *L, int idx)
{
  SJIo2File *f = sj_io2_tofilep(L, idx);
  if (f->fp == NULL)
    luaL_error(L, "attempt to use a closed file");
  return f->fp;
}

static int sj_io2_close_raw(SJIo2File *f)
{
  int ok;
  if (!f->fp) return 1;
  if (f->is_pipe) {
    /* Matches Lua 5.1 / LuaJIT lib_io.c:110 (LJ_52 == 0). */
#if defined(_WIN32)
    ok = (_pclose(f->fp) != -1);
#else
    ok = (pclose(f->fp) != -1);
#endif
  } else {
    ok = (fclose(f->fp) == 0);
  }
  f->fp = NULL;
  f->is_pipe = 0;
  return ok;
}

static int sj_io2_f_close(lua_State *L)
{
  SJIo2File *f = sj_io2_tofilep(L, 1);
  if (!f->fp)
    return luaL_error(L, "attempt to use a closed file");
  return sj_io2_push_result(L, sj_io2_close_raw(f), NULL);
}

static int sj_io2_f_gc(lua_State *L)
{
  SJIo2File *f = sj_io2_tofilep(L, 1);
  if (f->fp)
    sj_io2_close_raw(f);
  return 0;
}

static int sj_io2_f_tostring(lua_State *L)
{
  SJIo2File *f = sj_io2_tofilep(L, 1);
  if (f->fp == NULL)
    lua_pushliteral(L, "file (closed)");
  else
    lua_pushfstring(L, "file (%p)", (void *)f->fp);
  return 1;
}

static int sj_io2_read_number(lua_State *L, FILE *fp)
{
  double d;
  if (fscanf(fp, "%lf", &d) == 1) {
    lua_pushnumber(L, (lua_Number)d);
    return 1;
  }
  lua_pushnil(L);
  return 0;
}

static int sj_io2_test_eof(lua_State *L, FILE *fp)
{
  int c = getc(fp);
  if (c != EOF) ungetc(c, fp);
  lua_pushlstring(L, NULL, 0);
  return (c != EOF);
}

static int sj_io2_read_line(lua_State *L, FILE *fp)
{
  luaL_Buffer b;
  luaL_buffinit(L, &b);
  for (;;) {
    size_t l;
    char *p = luaL_prepbuffer(&b);
    if (fgets(p, LUAL_BUFFERSIZE, fp) == NULL) {
      luaL_pushresult(&b);
      return (lua_objlen(L, -1) > 0);
    }
    l = strlen(p);
    if (l == 0 || p[l - 1] != '\n') {
      luaL_addsize(&b, l);
    } else {
      luaL_addsize(&b, l - 1);
      luaL_pushresult(&b);
      return 1;
    }
  }
}

static void sj_io2_read_all(lua_State *L, FILE *fp)
{
  luaL_Buffer b;
  luaL_buffinit(L, &b);
  for (;;) {
    char *p = luaL_prepbuffer(&b);
    size_t nr = fread(p, 1, LUAL_BUFFERSIZE, fp);
    luaL_addsize(&b, nr);
    if (nr < LUAL_BUFFERSIZE) break;
  }
  luaL_pushresult(&b);
}

static int sj_io2_read_chars(lua_State *L, FILE *fp, size_t n)
{
  luaL_Buffer b;
  size_t rlen = LUAL_BUFFERSIZE;
  size_t nr;
  luaL_buffinit(L, &b);
  do {
    char *p = luaL_prepbuffer(&b);
    if (rlen > n) rlen = n;
    nr = fread(p, 1, rlen, fp);
    luaL_addsize(&b, nr);
    n -= nr;
  } while (n > 0 && nr == rlen);
  luaL_pushresult(&b);
  return (n == 0 || lua_objlen(L, -1) > 0);
}

static int sj_io2_g_read(lua_State *L, FILE *fp, int first)
{
  int nargs = lua_gettop(L) - first + 1;
  int success;
  int n;
  clearerr(fp);
  if (nargs <= 0) {
    success = sj_io2_read_line(L, fp);
    n = first + 1;
  } else {
    luaL_checkstack(L, nargs + LUA_MINSTACK, "too many arguments");
    success = 1;
    for (n = first; nargs-- && success; n++) {
      if (lua_type(L, n) == LUA_TNUMBER) {
        lua_Number num = lua_tonumber(L, n);
        size_t l;
        if (!(num >= 0.0) || num > (lua_Number)(~(size_t)0 >> 1))
          return luaL_argerror(L, n, "invalid format");
        l = (size_t)num;
        success = (l == 0) ? sj_io2_test_eof(L, fp) : sj_io2_read_chars(L, fp, l);
      } else {
        const char *p = lua_tostring(L, n);
        luaL_argcheck(L, p && p[0], n, "invalid format");
        if (p[0] == '*') p++;
        switch (p[0]) {
          case 'n': success = sj_io2_read_number(L, fp); break;
          case 'l': success = sj_io2_read_line(L, fp); break;
          case 'a': sj_io2_read_all(L, fp); success = 1; break;
          default: return luaL_argerror(L, n, "invalid format");
        }
      }
    }
  }
  if (ferror(fp))
    return sj_io2_push_result(L, 0, NULL);
  if (!success) {
    lua_pop(L, 1);
    lua_pushnil(L);
  }
  return n - first;
}

static int sj_io2_f_read(lua_State *L)
{
  return sj_io2_g_read(L, sj_io2_tofile(L, 1), 2);
}

static int sj_io2_f_write(lua_State *L)
{
  FILE *fp = sj_io2_tofile(L, 1);
  int arg = 2;
  int nargs = lua_gettop(L) - 1;
  int status = 1;
  for (; nargs--; arg++) {
    size_t l;
    const char *s = luaL_checklstring(L, arg, &l);
    status = status && (fwrite(s, 1, l, fp) == l);
  }
  if (status) {
    lua_pushvalue(L, 1);
    return 1;
  }
  return sj_io2_push_result(L, 0, NULL);
}

static int sj_io2_f_seek(lua_State *L)
{
  static const int mode[] = { SEEK_SET, SEEK_CUR, SEEK_END };
  static const char *const modenames[] = { "set", "cur", "end", NULL };
  FILE *fp = sj_io2_tofile(L, 1);
  int op = luaL_checkoption(L, 2, "cur", modenames);
  int64_t offset = (int64_t)luaL_optnumber(L, 3, 0);
  int rc;
#if defined(_WIN32)
  rc = _fseeki64(fp, offset, mode[op]);
  if (rc != 0) return sj_io2_push_result(L, 0, NULL);
  lua_pushnumber(L, (lua_Number)_ftelli64(fp));
#else
  rc = fseeko(fp, (off_t)offset, mode[op]);
  if (rc != 0) return sj_io2_push_result(L, 0, NULL);
  lua_pushnumber(L, (lua_Number)ftello(fp));
#endif
  return 1;
}

static int sj_io2_f_flush(lua_State *L)
{
  return sj_io2_push_result(L, fflush(sj_io2_tofile(L, 1)) == 0, NULL);
}

static int sj_io2_f_setvbuf(lua_State *L)
{
  static const int mode[] = { _IONBF, _IOFBF, _IOLBF };
  static const char *const modenames[] = { "no", "full", "line", NULL };
  FILE *fp = sj_io2_tofile(L, 1);
  int op = luaL_checkoption(L, 2, NULL, modenames);
  size_t sz = (size_t)luaL_optinteger(L, 3, LUAL_BUFFERSIZE);
  return sj_io2_push_result(L, setvbuf(fp, NULL, mode[op], sz) == 0, NULL);
}

static int sj_io2_readline_iter(lua_State *L)
{
  SJIo2File *f = (SJIo2File *)lua_touserdata(L, lua_upvalueindex(1));
  int autoclose = lua_toboolean(L, lua_upvalueindex(2));
  int ok;
  if (!f || !f->fp)
    return luaL_error(L, "file is already closed");
  ok = sj_io2_read_line(L, f->fp);
  if (ferror(f->fp))
    return luaL_error(L, "%s", strerror(errno));
  if (ok) return 1;
  if (autoclose) sj_io2_close_raw(f);
  return 0;
}

static int sj_io2_f_lines(lua_State *L)
{
  sj_io2_tofile(L, 1);
  lua_pushvalue(L, 1);
  lua_pushboolean(L, 0);
  lua_pushcclosure(L, sj_io2_readline_iter, 2);
  return 1;
}

/* Validate mode string before calling MSVCRT _wfopen/_wpopen (which trigger
** _invalid_parameter / 0xc000000d termination on invalid mode chars). */
static int sj_io2_valid_open_mode(const char *mode)
{
  int seen_plus = 0, seen_bt = 0;
  size_t i;
  if (!mode || (mode[0] != 'r' && mode[0] != 'w' && mode[0] != 'a'))
    return 0;
  for (i = 1; mode[i] != '\0'; i++) {
    if (i >= 3) return 0;
    if (mode[i] == '+') {
      if (seen_plus) return 0;
      seen_plus = 1;
    } else if (mode[i] == 'b'
#if defined(_WIN32)
               || mode[i] == 't'
#endif
              ) {
      if (seen_bt) return 0;
      seen_bt = 1;
    } else {
      return 0;
    }
  }
  return 1;
}

static int sj_io2_valid_popen_mode(const char *mode)
{
  if (!mode || (mode[0] != 'r' && mode[0] != 'w')) return 0;
  if (mode[1] == '\0') return 1;
  if (mode[2] != '\0') return 0;
  if (mode[1] == 'b') return 1;
#if defined(_WIN32)
  if (mode[1] == 't') return 1;
#endif
  return 0;
}

static int sj_io2_open(lua_State *L)
{
  const char *fname = luaL_checkstring(L, 1);
  const char *mode = luaL_optstring(L, 2, "r");
  SJIo2File *f;
  luaL_argcheck(L, sj_io2_valid_open_mode(mode), 2, "invalid mode");
  f = sj_io2_newfile(L);
  f->fp = sj_fopen_utf8(fname, mode);
  if (f->fp == NULL)
    return sj_io2_push_result(L, 0, fname);
  return 1;
}

static int sj_io2_popen(lua_State *L)
{
  const char *prog = luaL_checkstring(L, 1);
  const char *mode = luaL_optstring(L, 2, "r");
  SJIo2File *f;
  luaL_argcheck(L, sj_io2_valid_popen_mode(mode), 2, "invalid mode");
  f = sj_io2_newfile(L);
  f->is_pipe = 1;
#if defined(_WIN32)
  {
    wchar_t wprog[SJ_PATH_MAX];
    wchar_t wmode[32];
    if (!sj_utf8_to_wide(prog, wprog, SJ_PATH_MAX) ||
        !sj_utf8_to_wide(mode, wmode, 32)) {
      errno = EINVAL;
      return sj_io2_push_result(L, 0, prog);
    }
    f->fp = _wpopen(wprog, wmode);
  }
#else
  {
    /* POSIX popen() rejects 'b' with EINVAL; strip it after validation. */
    char posix_mode[2];
    posix_mode[0] = mode[0];
    posix_mode[1] = '\0';
    f->fp = popen(prog, posix_mode);
  }
#endif
  if (f->fp == NULL)
    return sj_io2_push_result(L, 0, prog);
  return 1;
}

static int sj_io2_tmpfile(lua_State *L)
{
  SJIo2File *f = sj_io2_newfile(L);
  f->fp = tmpfile();
  if (f->fp == NULL)
    return sj_io2_push_result(L, 0, NULL);
  return 1;
}

static int sj_io2_close(lua_State *L)
{
  if (lua_isnoneornil(L, 1)) {
    lua_pushnil(L);
    lua_pushliteral(L, "cannot close standard file");
    return 2;
  }
  return sj_io2_f_close(L);
}

static int sj_io2_flush(lua_State *L)
{
  return sj_io2_push_result(L, fflush(stdout) == 0, NULL);
}

static int sj_io2_lines(lua_State *L)
{
  const char *fname = luaL_checkstring(L, 1);
  SJIo2File *f = sj_io2_newfile(L);
  f->fp = sj_fopen_utf8(fname, "r");
  if (f->fp == NULL)
    return luaL_error(L, "cannot open file '%s' (%s)", fname, strerror(errno));
  lua_pushboolean(L, 1);
  lua_pushcclosure(L, sj_io2_readline_iter, 2);
  return 1;
}

static int sj_io2_type(lua_State *L)
{
  void *ud;
  luaL_checkany(L, 1);
  ud = lua_touserdata(L, 1);
  if (ud != NULL && lua_getmetatable(L, 1)) {
    luaL_getmetatable(L, SJ_IO2_MT_KEY);
    if (lua_rawequal(L, -1, -2)) {
      SJIo2File *f = (SJIo2File *)ud;
      lua_pop(L, 2);
      if (f->fp == NULL)
        lua_pushliteral(L, "closed file");
      else
        lua_pushliteral(L, "file");
      return 1;
    }
    lua_pop(L, 2);
  }
  lua_pushnil(L);
  return 1;
}

static void sj_io2_create_table(lua_State *L)
{
  static const luaL_Reg file_methods[] = {
    { "close",      sj_io2_f_close },
    { "read",       sj_io2_f_read },
    { "write",      sj_io2_f_write },
    { "seek",       sj_io2_f_seek },
    { "flush",      sj_io2_f_flush },
    { "setvbuf",    sj_io2_f_setvbuf },
    { "lines",      sj_io2_f_lines },
    { "__gc",       sj_io2_f_gc },
    { "__tostring", sj_io2_f_tostring },
    { NULL, NULL }
  };
  static const luaL_Reg io2_funcs[] = {
    { "open",    sj_io2_open },
    { "popen",   sj_io2_popen },
    { "tmpfile", sj_io2_tmpfile },
    { "close",   sj_io2_close },
    { "flush",   sj_io2_flush },
    { "lines",   sj_io2_lines },
    { "type",    sj_io2_type },
    { NULL, NULL }
  };

  if (luaL_newmetatable(L, SJ_IO2_MT_KEY)) {
    lua_pushvalue(L, -1);
    lua_setfield(L, -2, "__index");
    luaL_register(L, NULL, file_methods);
  }
  lua_pop(L, 1);

  lua_createtable(L, 0, 8);
  luaL_register(L, NULL, io2_funcs);
}

/* --- Private Plugin Extension Surface (Isolated from _G / package) ------- */

static int sj_plugin_table_new(lua_State *L)
{
  int narr = (int)luaL_checkinteger(L, 1);
  int nrec = (int)luaL_checkinteger(L, 2);
  lua_createtable(L, narr > 0 ? narr : 0, nrec > 0 ? nrec : 0);
  return 1;
}

static int sj_plugin_table_clear(lua_State *L)
{
  luaL_checktype(L, 1, LUA_TTABLE);
  lua_pushnil(L);
  while (lua_next(L, 1) != 0) {
    lua_pop(L, 1);
    lua_pushvalue(L, -1);
    lua_pushnil(L);
    lua_rawset(L, 1);
  }
  return 0;
}

static int sj_injector_get_workshop_dir(lua_State *L)
{
  char dir[SJ_PATH_MAX];
  if (sj_resolve_workshop_dir(dir, sizeof(dir)) && dir[0]) {
    sj_normalize_slashes_forward(dir);
    lua_pushstring(L, dir);
    return 1;
  }
  lua_pushnil(L);
  return 1;
}

static int sj_injector_get_mod_dir(lua_State *L)
{
  char root[SJ_PATH_MAX];
  char mods[SJ_PATH_MAX];
  if (sj_resolve_game_root(root, sizeof(root)) &&
      sj_path_join(mods, sizeof(mods), root, "mods")) {
    sj_normalize_slashes_forward(mods);
    lua_pushstring(L, mods);
    return 1;
  }
  lua_pushnil(L);
  return 1;
}

static int sj_injector_get_vm_type_name(lua_State *L)
{
  lua_pushliteral(L, "luajit");
  return 1;
}

static int sj_injector_get_mod_version(lua_State *L)
{
  lua_pushliteral(L, SJ_ENGINE_VERSION);
  return 1;
}

static int sj_injector_can_switch_vm(lua_State *L)
{
  lua_pushboolean(L, 0);
  return 1;
}

/* Service provider for "io2": plugins call ctx.services:get("io2")(). */
static int sj_service_io2_factory(lua_State *L)
{
  lua_pushvalue(L, lua_upvalueindex(1));
  return 1;
}

static void sj_shallow_copy_global_table(lua_State *L, const char *gname)
{
  lua_createtable(L, 0, 16);
  lua_getfield(L, LUA_GLOBALSINDEX, gname);
  if (lua_istable(L, -1)) {
    lua_pushnil(L);
    while (lua_next(L, -2) != 0) {
      lua_pushvalue(L, -2);
      lua_insert(L, -2);
      lua_rawset(L, -5);
    }
  }
  lua_pop(L, 1);
}

/* Capture StarveJIT's full os library into a private table without touching
** Klei's sandboxed _G.os or package.loaded.os. */
static void sj_capture_private_os_full(lua_State *L)
{
  int top = lua_gettop(L);
  /* Save _G.os and _LOADED.os */
  lua_pushliteral(L, "os");
  lua_rawget(L, LUA_GLOBALSINDEX);             /* top+1: saved_g_os */
  luaL_findtable(L, LUA_REGISTRYINDEX, "_LOADED", 16); /* top+2: _LOADED */
  lua_getfield(L, top + 2, "os");              /* top+3: saved_loaded_os */

  /* Temporarily clear both so luaopen_os allocates a brand-new table */
  lua_pushliteral(L, "os");
  lua_pushnil(L);
  lua_rawset(L, LUA_GLOBALSINDEX);
  lua_pushnil(L);
  lua_setfield(L, top + 2, "os");

  lua_pushcfunction(L, luaopen_os);
  lua_pushliteral(L, LUA_OSLIBNAME);
  lua_call(L, 1, 1);                           /* top+4: private_os_full */

  /* Restore _G.os and _LOADED.os immediately */
  lua_pushliteral(L, "os");
  lua_pushvalue(L, top + 1);
  lua_rawset(L, LUA_GLOBALSINDEX);
  lua_pushvalue(L, top + 3);
  lua_setfield(L, top + 2, "os");

  /* Keep only private_os_full on top */
  lua_replace(L, top + 1);
  lua_settop(L, top + 1);
}

/* Push our private per-lua_State plugin state table, or nil if uninitialized. */
static int sj_push_plugin_state(lua_State *L)
{
  lua_pushlightuserdata(L, (void *)&SJ_PLUGINS_REG_KEY);
  lua_rawget(L, LUA_REGISTRYINDEX);
  if (lua_istable(L, -1)) return 1;
  lua_pop(L, 1);
  return 0;
}

/* Lazily open luaopen_ffi(L) into state.ffi (never leaks to _G / _LOADED / _PRELOAD). */
static void sj_ensure_ffi_table(lua_State *L, int state_idx)
{
  state_idx = sj_absindex(L, state_idx);
  lua_getfield(L, state_idx, "ffi");
  if (!lua_isnil(L, -1)) return;
  lua_pop(L, 1);

#ifdef STARVEJIT_HAS_FFI_LEX_ALLOW
  /* Save any pre-existing _LOADED.ffi just in case, open ffi, and scrub. */
  luaL_findtable(L, LUA_REGISTRYINDEX, "_LOADED", 16);
  lua_getfield(L, -1, "ffi"); /* prev _LOADED.ffi (should be nil) */
  lua_pushcfunction(L, luaopen_ffi);
  lua_call(L, 0, 1);          /* ffi_table */
  lua_pushvalue(L, -2);       /* prev _LOADED.ffi */
  lua_setfield(L, -4, "ffi"); /* restore _LOADED.ffi (nil) */
  lua_remove(L, -2);          /* remove prev */
  lua_remove(L, -2);          /* remove _LOADED */

  lua_pushvalue(L, -1);
  lua_setfield(L, state_idx, "ffi");
#else
  lua_pushnil(L);
#endif
}

/* Resolve a built-in LuaJIT extension module name from private plugin state.
** Returns 1 and pushes module if matched, else returns 0 (stack unchanged). */
static int sj_resolve_private_module(lua_State *L, int state_idx, const char *name)
{
  state_idx = sj_absindex(L, state_idx);
  if (!name) return 0;

  if (strcmp(name, "ffi") == 0) {
    sj_ensure_ffi_table(L, state_idx);
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);
    return 0;
  }
  if (strcmp(name, "jit") == 0) {
    lua_getfield(L, state_idx, "jit");
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);
    return 0;
  }
  if (strcmp(name, "jit.opt") == 0) {
    lua_getfield(L, state_idx, "jit");
    if (lua_istable(L, -1)) {
      lua_getfield(L, -1, "opt");
      lua_remove(L, -2);
      if (!lua_isnil(L, -1)) return 1;
    }
    lua_pop(L, 1);
    return 0;
  }
  if (strcmp(name, "jit.util") == 0 || strcmp(name, "jit.profile") == 0) {
    const char *cache_key = (name[4] == 'u') ? "jit_util" : "jit_profile";
    const char *preload_key = (name[4] == 'u') ? "starvejit.util" : "starvejit.profile";
    lua_getfield(L, state_idx, cache_key);
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);

    luaL_findtable(L, LUA_REGISTRYINDEX, "_PRELOAD", 4);
    lua_getfield(L, -1, preload_key);
    lua_remove(L, -2);
    if (lua_isfunction(L, -1)) {
      lua_pushstring(L, preload_key);
      lua_call(L, 1, 1);
      if (!lua_isnil(L, -1)) {
        lua_pushvalue(L, -1);
        lua_setfield(L, state_idx, cache_key);
        return 1;
      }
    }
    lua_pop(L, 1);
    return 0;
  }
  if (strcmp(name, "bit") == 0) {
    lua_getfield(L, LUA_GLOBALSINDEX, "bit");
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);
    return 0;
  }
  if (strcmp(name, "table.new") == 0) {
    lua_pushcfunction(L, sj_plugin_table_new);
    return 1;
  }
  if (strcmp(name, "table.clear") == 0) {
    lua_pushcfunction(L, sj_plugin_table_clear);
    return 1;
  }
  if (strcmp(name, "string.buffer") == 0) {
    lua_getfield(L, state_idx, "string_buffer");
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);
    return 0;
  }
  return 0;
}

/* Ensure lazy private surface tables (ffi, jit, table_ext, string_ext, debug_ext,
** io2) exist in `state` before dispatching the first actual plugin. */
static void sj_ensure_plugin_surface(lua_State *L, int state_idx)
{
  luaL_checkstack(L, 16, "plugin surface init");
  state_idx = sj_absindex(L, state_idx);

  /* 1. FFI (lazy) */
  sj_ensure_ffi_table(L, state_idx);
  lua_pop(L, 1);

  /* 2. Check if remaining surface already initialized */
  lua_getfield(L, state_idx, "surface_ready");
  if (lua_toboolean(L, -1)) {
    lua_pop(L, 1);
    return;
  }
  lua_pop(L, 1);

  /* 3. Private jit table cloned from _G.starvejit */
  sj_shallow_copy_global_table(L, LUA_STARVEJITLIBNAME);
  lua_setfield(L, state_idx, "jit");

  /* 4. Private string.buffer */
  lua_pushcfunction(L, luaopen_string_buffer);
  lua_call(L, 0, 1);
  lua_pushvalue(L, -1);
  lua_setfield(L, state_idx, "string_buffer");

  /* 5. Private string table copy with .buffer */
  sj_shallow_copy_global_table(L, "string");
  lua_insert(L, -2);
  lua_setfield(L, -2, "buffer");
  lua_setfield(L, state_idx, "string_ext");

  /* 6. Private table copy with .new and .clear */
  sj_shallow_copy_global_table(L, "table");
  lua_pushcfunction(L, sj_plugin_table_new);
  lua_setfield(L, -2, "new");
  lua_pushcfunction(L, sj_plugin_table_clear);
  lua_setfield(L, -2, "clear");
  lua_setfield(L, state_idx, "table_ext");

  /* 7. Private debug copy */
  sj_shallow_copy_global_table(L, "debug");
  lua_setfield(L, state_idx, "debug_ext");

  lua_pushboolean(L, 1);
  lua_setfield(L, state_idx, "surface_ready");
}

/* --- Plugin Chunk Compilation & Sandbox Execution ------------------------ */

/* Compile a Lua file inside canon_root with FFI lexer literals allowed ONLY
** for the duration of luaL_loadbuffer. Pushes compiled chunk on success (returns 1)
** or pushes error string on failure (returns 0). */
static int sj_plugin_load_file(lua_State *L,
                               const char *canon_root,
                               const char *relpath)
{
  char canon_target[SJ_PATH_MAX];
  char err_buf[512];
  char chunkname[SJ_PATH_MAX + 2];
  size_t len = 0;
  char *buf;
  const char *src;
  size_t src_len;
  int status;
#ifdef STARVEJIT_HAS_FFI_LEX_ALLOW
  int prev_allow;
#endif

  buf = sj_read_file_in_root(canon_root, relpath, SJ_LUA_MAX_BYTES,
                             canon_target, sizeof(canon_target),
                             &len, err_buf, sizeof(err_buf));
  if (!buf) {
    lua_pushstring(L, err_buf);
    return 0;
  }

  src = buf;
  src_len = len;
  /* Skip optional UTF-8 BOM (matches luaL_loadfile behavior) BEFORE checking
  ** for binary bytecode so \xEF\xBB\xBF\x1b... cannot bypass text-only gating. */
  if (src_len >= 3 &&
      (unsigned char)src[0] == 0xEF &&
      (unsigned char)src[1] == 0xBB &&
      (unsigned char)src[2] == 0xBF) {
    src += 3;
    src_len -= 3;
  }

  /* Reject binary Lua bytecode (must be text Lua source). */
  if (src_len >= 1 && (unsigned char)src[0] == 0x1b) {
    free(buf);
    lua_pushfstring(L, "binary bytecode rejected in plugin file '%s'", relpath);
    return 0;
  }

  snprintf(chunkname, sizeof(chunkname), "@%s", canon_target);

#ifdef STARVEJIT_HAS_FFI_LEX_ALLOW
  prev_allow = starvejit_set_ffi_lex_allow(L, 1);
#endif
  /* Enforce text-only mode ("t") to also block double-BOM + \x1b payloads. */
  status = luaL_loadbufferx(L, src, src_len, chunkname, "t");
#ifdef STARVEJIT_HAS_FFI_LEX_ALLOW
  starvejit_set_ffi_lex_allow(L, prev_allow);
#endif

  free(buf);
  return (status == 0);
}

static void sj_plugin_depth_delta(lua_State *L, int state_idx, int delta)
{
  int d;
  state_idx = sj_absindex(L, state_idx);
  lua_getfield(L, state_idx, "plugin_depth");
  d = (int)lua_tointeger(L, -1) + delta;
  if (d < 0) d = 0;
  lua_pop(L, 1);
  lua_pushinteger(L, d);
  lua_setfield(L, state_idx, "plugin_depth");
}

/* Plugin-scoped require(name): upvalues = (state_tbl, owner_tbl) */
static int sj_plugin_scoped_require(lua_State *L)
{
  size_t nlen = 0;
  const char *name = luaL_checklstring(L, 1, &nlen);
  int state_idx = lua_upvalueindex(1);
  int owner_idx = lua_upvalueindex(2);
  int status;

  luaL_checkstack(L, 16, "plugin require");
  lua_settop(L, 1);
  if (memchr(name, '\0', nlen) == NULL &&
      sj_resolve_private_module(L, state_idx, name))
    return 1;

  /* Delegate non-extension modules to owner.require (if function) or orig_require,
  ** bumping plugin_depth unwind-safely so helper modules loaded lazily inside
  ** post-init plugin callbacks can also resolve private extension modules. */
  lua_pushliteral(L, "require");
  lua_rawget(L, owner_idx);
  if (!lua_isfunction(L, -1)) {
    lua_pop(L, 1);
    lua_getfield(L, state_idx, "orig_require");
  }
  lua_pushvalue(L, 1);
  sj_plugin_depth_delta(L, state_idx, +1);
  status = lua_pcall(L, 1, LUA_MULTRET, 0);
  sj_plugin_depth_delta(L, state_idx, -1);
  if (status != 0)
    return lua_error(L);
  return lua_gettop(L) - 1;
}

/* Plugin env __index(t, key): upvalues = (bindings_tbl, owner_tbl) */
static int sj_plugin_env_index(lua_State *L)
{
  int bindings_idx = lua_upvalueindex(1);
  int owner_idx = lua_upvalueindex(2);

  /* 1. bindings[key] */
  lua_pushvalue(L, 2);
  lua_rawget(L, bindings_idx);
  if (!lua_isnil(L, -1)) return 1;
  lua_pop(L, 1);

  /* 2. owner[key] (raw first, then metatable if owner has one; special-case "env") */
  lua_pushvalue(L, 2);
  lua_rawget(L, owner_idx);
  if (!lua_isnil(L, -1)) return 1;
  lua_pop(L, 1);

  if (lua_type(L, 2) == LUA_TSTRING) {
    size_t klen = 0;
    const char *k = lua_tolstring(L, 2, &klen);
    if (k && klen == 3 && memcmp(k, "env", 3) == 0) {
      lua_pushvalue(L, owner_idx);
      return 1;
    }
  }

  if (lua_getmetatable(L, owner_idx)) {
    lua_pop(L, 1);
    lua_pushvalue(L, 2);
    lua_gettable(L, owner_idx);
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);
  }

  /* 3. rawget(_G, key) (avoids strict.lua false-positive on optional globals) */
  lua_pushvalue(L, 2);
  lua_rawget(L, LUA_GLOBALSINDEX);
  return 1;
}

/* Plugin env __newindex(t, key, val): upvalue 1 = captured _G.
** Forward ordinary global writes to the captured _G, while keeping writes to
** private stealth keys ("ffi", "jit", "io2") strictly plugin-local. */
static int sj_plugin_env_newindex(lua_State *L)
{
  if (lua_type(L, 2) == LUA_TSTRING) {
    size_t klen = 0;
    const char *k = lua_tolstring(L, 2, &klen);
    if (k && klen == 3 &&
        (memcmp(k, "ffi", 3) == 0 ||
         memcmp(k, "jit", 3) == 0 ||
         memcmp(k, "io2", 3) == 0)) {
      lua_pushvalue(L, 2);
      lua_pushvalue(L, 3);
      lua_rawset(L, 1);
      return 0;
    }
  }
  lua_pushvalue(L, 2);
  lua_pushvalue(L, 3);
  lua_settable(L, lua_upvalueindex(1));
  return 0;
}

/* ctx.get_config(key) or ctx:get_config(key):
** upvalues = (owner_tbl, config_tbl, ctx_tbl, state_tbl) */
static int sj_plugin_ctx_get_config(lua_State *L)
{
  int top = lua_gettop(L);
  int key_idx = 1;
  if (top >= 2 && lua_rawequal(L, 1, lua_upvalueindex(3)))
    key_idx = 2;

  luaL_checkstack(L, 8, "plugin get_config");
  lua_pushliteral(L, "GetModConfigData");
  lua_rawget(L, lua_upvalueindex(1));
  if (lua_isfunction(L, -1)) {
    int saved_depth, status;
    /* Isolate ordinary mod GetModConfigData from private plugin_depth so it
    ** cannot resolve private ffi/jit via _G.require; restore unwind-safely. */
    lua_getfield(L, lua_upvalueindex(4), "plugin_depth");
    saved_depth = (int)lua_tointeger(L, -1);
    lua_pop(L, 1);
    lua_pushinteger(L, 0);
    lua_setfield(L, lua_upvalueindex(4), "plugin_depth");

    if (key_idx <= top) lua_pushvalue(L, key_idx);
    else lua_pushnil(L);
    status = lua_pcall(L, 1, 1, 0);

    lua_pushinteger(L, saved_depth);
    lua_setfield(L, lua_upvalueindex(4), "plugin_depth");

    if (status != 0)
      return lua_error(L);
    if (!lua_isnil(L, -1))
      return 1;
    lua_pop(L, 1);
  } else {
    lua_pop(L, 1);
  }

  if (key_idx <= top) lua_pushvalue(L, key_idx);
  else lua_pushnil(L);
  lua_gettable(L, lua_upvalueindex(2));
  return 1;
}

/* ctx.import(relpath) or ctx:import(relpath):
** upvalues = (canon_root_str, plugin_env_tbl, ctx_tbl, state_tbl) */
static int sj_plugin_ctx_import(lua_State *L)
{
  int path_idx = 1;
  const char *canon_root;
  const char *relpath;
  int top_before;
  int status;

  luaL_checkstack(L, 16, "plugin import");
  if (lua_gettop(L) >= 2 && lua_rawequal(L, 1, lua_upvalueindex(3)))
    path_idx = 2;

  relpath = luaL_checkstring(L, path_idx);
  canon_root = lua_tostring(L, lua_upvalueindex(1));

  if (!sj_plugin_load_file(L, canon_root, relpath)) {
    return lua_error(L);
  }

  /* Bind chunk to plugin sandbox env and run chunk(ctx) unwind-safely. */
  lua_pushvalue(L, lua_upvalueindex(2));
  lua_setfenv(L, -2);
  lua_pushvalue(L, lua_upvalueindex(3));

  top_before = lua_gettop(L) - 2;
  sj_plugin_depth_delta(L, lua_upvalueindex(4), +1);
  status = lua_pcall(L, 1, LUA_MULTRET, 0);
  sj_plugin_depth_delta(L, lua_upvalueindex(4), -1);

  if (status != 0)
    return lua_error(L);
  return lua_gettop(L) - top_before;
}

/* ctx.services:get(id) or ctx.services.get(id):
** upvalues = (committed_services_tbl, staged_services_tbl, iface_tbl) */
static int sj_plugin_services_get(lua_State *L)
{
  int id_idx = 1;
  const char *id;
  if (lua_gettop(L) >= 2 && lua_rawequal(L, 1, lua_upvalueindex(3)))
    id_idx = 2;
  id = luaL_checkstring(L, id_idx);
  /* Check current plugin's staged services first, then committed services. */
  lua_pushstring(L, id);
  lua_rawget(L, lua_upvalueindex(2));
  if (!lua_isnil(L, -1)) return 1;
  lua_pop(L, 1);
  lua_pushstring(L, id);
  lua_rawget(L, lua_upvalueindex(1));
  return 1;
}

/* ctx.services:publish(id, val) or ctx.services.publish(id, val):
** Stages publication into staged_services_tbl; committed ONLY on pcall == 0.
** upvalues = (committed_services_tbl, staged_services_tbl, iface_tbl,
**             plugin_id_str, allowed_services_tbl) */
static int sj_plugin_services_publish(lua_State *L)
{
  int id_idx = 1;
  int val_idx = 2;
  const char *id;
  const char *plugin_id;
  if (lua_gettop(L) >= 2 && lua_rawequal(L, 1, lua_upvalueindex(3))) {
    id_idx = 2;
    val_idx = 3;
  }
  id = luaL_checkstring(L, id_idx);
  luaL_checkany(L, val_idx);
  plugin_id = lua_tostring(L, lua_upvalueindex(4));
  if (!plugin_id) plugin_id = "<unknown>";
  if (!sj_is_safe_id(id, SJ_PLUGIN_ID_MAX))
    return luaL_error(L, "invalid service id '%s'", id);
  if (strcmp(id, "vm.luajit") == 0 || strcmp(id, "io2") == 0 ||
      strcmp(id, "core.vm") == 0)
    return luaL_error(L, "cannot publish reserved service '%s'", id);

  /* Verify publisher owns this service ID (plugin id or manifest provides). */
  lua_pushstring(L, id);
  lua_rawget(L, lua_upvalueindex(5));
  if (!lua_toboolean(L, -1)) {
    lua_pop(L, 1);
    return luaL_error(L, "plugin '%s' is not authorized to publish service '%s'",
                      plugin_id, id);
  }
  lua_pop(L, 1);

  lua_pushstring(L, id);
  lua_rawget(L, lua_upvalueindex(1));
  if (!lua_isnil(L, -1)) {
    lua_pop(L, 1);
    return luaL_error(L, "plugin '%s': service '%s' is already published", plugin_id, id);
  }
  lua_pop(L, 1);

  lua_pushstring(L, id);
  lua_rawget(L, lua_upvalueindex(2));
  if (!lua_isnil(L, -1)) {
    lua_pop(L, 1);
    return luaL_error(L, "plugin '%s': service '%s' is already staged", plugin_id, id);
  }
  lua_pop(L, 1);

  lua_pushstring(L, id);
  lua_pushvalue(L, val_idx);
  lua_rawset(L, lua_upvalueindex(2));
  return 0;
}

/* Leaves 3 values on stack: (plugin_env, ctx, staged_services). */
static void sj_build_plugin_env_and_ctx(lua_State *L,
                                        int state_idx,
                                        int owner_idx,
                                        const SJPluginManifest *m)
{
  int bindings_idx, env_idx, ctx_idx, cfg_idx, svc_iface_idx, staged_idx, k;

  luaL_checkstack(L, 24, "build plugin env/ctx");
  state_idx = sj_absindex(L, state_idx);
  owner_idx = sj_absindex(L, owner_idx);

  /* 1. Build per-plugin bindings table */
  lua_createtable(L, 0, 10);
  bindings_idx = lua_gettop(L);

  lua_pushvalue(L, LUA_GLOBALSINDEX);
  lua_setfield(L, bindings_idx, "GLOBAL");

  lua_getfield(L, state_idx, "ffi");
  lua_setfield(L, bindings_idx, "ffi");

  lua_getfield(L, state_idx, "jit");
  lua_setfield(L, bindings_idx, "jit");

  lua_getfield(L, LUA_GLOBALSINDEX, "bit");
  lua_setfield(L, bindings_idx, "bit");

  lua_getfield(L, state_idx, "os_full");
  lua_setfield(L, bindings_idx, "os");

  lua_getfield(L, state_idx, "table_ext");
  lua_setfield(L, bindings_idx, "table");

  lua_getfield(L, state_idx, "string_ext");
  lua_setfield(L, bindings_idx, "string");

  lua_getfield(L, state_idx, "debug_ext");
  lua_setfield(L, bindings_idx, "debug");

  lua_pushvalue(L, state_idx);
  lua_pushvalue(L, owner_idx);
  lua_pushcclosure(L, sj_plugin_scoped_require, 2);
  lua_setfield(L, bindings_idx, "require");

  /* 2. Build plugin sandbox env = setmetatable({}, { __index = ..., __newindex = ... }) */
  lua_createtable(L, 0, 0);
  env_idx = lua_gettop(L);
  lua_createtable(L, 0, 2);
  lua_pushvalue(L, bindings_idx);
  lua_pushvalue(L, owner_idx);
  lua_pushcclosure(L, sj_plugin_env_index, 2);
  lua_setfield(L, -2, "__index");
  lua_pushvalue(L, LUA_GLOBALSINDEX);
  lua_pushcclosure(L, sj_plugin_env_newindex, 1);
  lua_setfield(L, -2, "__newindex");
  lua_setmetatable(L, env_idx);

  /* 3. Build ctx table */
  lua_createtable(L, 0, 10);
  ctx_idx = lua_gettop(L);

  lua_getfield(L, state_idx, "is_client");
  lua_setfield(L, ctx_idx, "is_client");

#if defined(_WIN32)
  lua_pushboolean(L, 1);
#else
  lua_pushboolean(L, 0);
#endif
  lua_setfield(L, ctx_idx, "is_windows");

  lua_pushboolean(L, 1);
  lua_setfield(L, ctx_idx, "has_luajit");

  lua_pushvalue(L, owner_idx);
  lua_setfield(L, ctx_idx, "mod_env");

  lua_createtable(L, 0, 0);
  cfg_idx = lua_gettop(L);
  lua_pushvalue(L, cfg_idx);
  lua_setfield(L, ctx_idx, "config");

  lua_pushvalue(L, owner_idx);
  lua_pushvalue(L, cfg_idx);
  lua_pushvalue(L, ctx_idx);
  lua_pushvalue(L, state_idx);
  lua_pushcclosure(L, sj_plugin_ctx_get_config, 4);
  lua_setfield(L, ctx_idx, "get_config");

  lua_pop(L, 1); /* pop cfg_idx */

  lua_pushstring(L, m->canon_root);
  lua_pushvalue(L, env_idx);
  lua_pushvalue(L, ctx_idx);
  lua_pushvalue(L, state_idx);
  lua_pushcclosure(L, sj_plugin_ctx_import, 4);
  lua_setfield(L, ctx_idx, "import");

  /* ctx.services (staged per plugin, committed only on pcall == 0) */
  lua_createtable(L, 0, 4);
  staged_idx = lua_gettop(L);

  lua_createtable(L, 0, 2);
  svc_iface_idx = lua_gettop(L);
  lua_getfield(L, state_idx, "services");
  lua_pushvalue(L, staged_idx);
  lua_pushvalue(L, svc_iface_idx);
  lua_pushcclosure(L, sj_plugin_services_get, 3);
  lua_setfield(L, svc_iface_idx, "get");

  lua_getfield(L, state_idx, "services");
  lua_pushvalue(L, staged_idx);
  lua_pushvalue(L, svc_iface_idx);
  lua_pushstring(L, m->id);
  lua_createtable(L, 0, m->n_provides + 1);
  lua_pushboolean(L, 1);
  lua_setfield(L, -2, m->id);
  for (k = 0; k < m->n_provides; k++) {
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, m->provides_ids[k]);
  }
  lua_pushcclosure(L, sj_plugin_services_publish, 5);
  lua_setfield(L, svc_iface_idx, "publish");
  lua_setfield(L, ctx_idx, "services");

  /* ctx.injector & ctx.game_lua_injector */
  lua_getfield(L, state_idx, "injector");
  lua_setfield(L, ctx_idx, "injector");

  lua_createtable(L, 0, 0);
  lua_setfield(L, ctx_idx, "game_lua_injector");

  /* Remove temporary bindings_idx -> leaves (env, ctx, staged_services) */
  lua_remove(L, bindings_idx);
}

/* --- Dependency Resolution & Stable Topological Sort --------------------- */

static int sj_is_builtin_service(const char *id)
{
  return (strcmp(id, "vm.luajit") == 0 || strcmp(id, "io2") == 0);
}

static int sj_find_provider_index(const SJPluginManifest *arr,
                                  const uint8_t *active,
                                  int n,
                                  const char *service_id)
{
  int i, j;
  for (i = 0; i < n; i++) {
    if (!active[i]) continue;
    if (strcmp(arr[i].id, service_id) == 0) return i;
    for (j = 0; j < arr[i].n_provides; j++) {
      if (strcmp(arr[i].provides_ids[j], service_id) == 0) return i;
    }
  }
  return -1;
}

static int sj_resolve_and_order_plugins(const SJPluginManifest *arr,
                                        int n,
                                        int *order_out,
                                        sj_dst_plugin_log_fn log_fn)
{
  uint8_t *active = NULL;
  uint8_t *emitted = NULL;
  int *indeg = NULL;
  int out_cnt = 0;
  int i, j, k, changed;

  if (n <= 0) return 0;
  active = (uint8_t *)calloc((size_t)n, 1);
  emitted = (uint8_t *)calloc((size_t)n, 1);
  indeg = (int *)calloc((size_t)n, sizeof(int));
  if (!active || !emitted || !indeg) {
    free(active);
    free(emitted);
    free(indeg);
    return 0;
  }

  /* 1. Deduplicate plugin IDs and provided service IDs (preserving first). */
  for (i = 0; i < n; i++) {
    int dup = 0;
    for (j = 0; j < i; j++) {
      if (!active[j]) continue;
      if (strcmp(arr[j].id, arr[i].id) == 0) {
        sj_plog(log_fn, "duplicate plugin id '%s' in mod '%s' (already declared by '%s'); skipping",
                arr[i].id, arr[i].modname, arr[j].modname);
        dup = 1;
        break;
      }
      for (k = 0; k < arr[j].n_provides && !dup; k++) {
        if (strcmp(arr[j].provides_ids[k], arr[i].id) == 0) {
          sj_plog(log_fn, "plugin id '%s' collides with service provided by '%s'; skipping",
                  arr[i].id, arr[j].id);
          dup = 1;
          break;
        }
      }
      if (dup) break;
      for (k = 0; k < arr[i].n_provides && !dup; k++) {
        int m;
        if (strcmp(arr[j].id, arr[i].provides_ids[k]) == 0) {
          sj_plog(log_fn, "plugin '%s' provides '%s' which collides with plugin '%s'; skipping",
                  arr[i].id, arr[i].provides_ids[k], arr[j].id);
          dup = 1;
          break;
        }
        for (m = 0; m < arr[j].n_provides; m++) {
          if (strcmp(arr[j].provides_ids[m], arr[i].provides_ids[k]) == 0) {
            sj_plog(log_fn, "plugin '%s' provides duplicate service '%s' (already provided by '%s'); skipping",
                    arr[i].id, arr[i].provides_ids[k], arr[j].id);
            dup = 1;
            break;
          }
        }
      }
      if (dup) break;
    }
    if (!dup) active[i] = 1;
  }

  /* 2. Fixed-point pruning of plugins with missing or self-cyclic requirements. */
  do {
    changed = 0;
    for (i = 0; i < n; i++) {
      if (!active[i]) continue;
      for (k = 0; k < arr[i].n_requires; k++) {
        const char *req = arr[i].requires_ids[k];
        int prov;
        if (sj_is_builtin_service(req)) continue;
        prov = sj_find_provider_index(arr, active, n, req);
        if (prov < 0) {
          sj_plog(log_fn, "plugin '%s' requires unavailable service '%s'; skipping",
                  arr[i].id, req);
          active[i] = 0;
          changed = 1;
          break;
        }
        if (prov == i) {
          sj_plog(log_fn, "plugin '%s' has self-dependency on '%s'; skipping",
                  arr[i].id, req);
          active[i] = 0;
          changed = 1;
          break;
        }
      }
    }
  } while (changed);

  /* 3. Compute in-degrees (deduplicating multiple requires targeting the same provider). */
  for (i = 0; i < n; i++) {
    if (!active[i]) continue;
    for (k = 0; k < arr[i].n_requires; k++) {
      const char *req = arr[i].requires_ids[k];
      int prov, prev_k, seen = 0;
      if (sj_is_builtin_service(req)) continue;
      prov = sj_find_provider_index(arr, active, n, req);
      if (prov < 0) continue;
      for (prev_k = 0; prev_k < k; prev_k++) {
        if (!sj_is_builtin_service(arr[i].requires_ids[prev_k]) &&
            sj_find_provider_index(arr, active, n, arr[i].requires_ids[prev_k]) == prov) {
          seen = 1;
          break;
        }
      }
      if (!seen) indeg[i]++;
    }
  }

  /* 4. Stable Kahn's topological sort (always pick lowest original index with indeg==0). */
  for (;;) {
    int pick = -1;
    for (i = 0; i < n; i++) {
      if (active[i] && !emitted[i] && indeg[i] == 0) {
        pick = i;
        break;
      }
    }
    if (pick < 0) break;
    emitted[pick] = 1;
    order_out[out_cnt++] = pick;

    for (i = 0; i < n; i++) {
      int depends_on_pick = 0;
      if (!active[i] || emitted[i]) continue;
      for (k = 0; k < arr[i].n_requires; k++) {
        const char *req = arr[i].requires_ids[k];
        if (!sj_is_builtin_service(req) &&
            sj_find_provider_index(arr, active, n, req) == pick) {
          depends_on_pick = 1;
          break;
        }
      }
      if (depends_on_pick) indeg[i]--;
    }
  }

  /* 5. Report any remaining active plugins stuck in a dependency cycle. */
  for (i = 0; i < n; i++) {
    if (active[i] && !emitted[i]) {
      sj_plog(log_fn, "plugin '%s' skipped due to dependency cycle", arr[i].id);
    }
  }

  free(active);
  free(emitted);
  free(indeg);
  return out_cnt;
}

/* --- Main Plugin Dispatcher (OOM-Safe GC-Anchored Allocations) ----------- */

typedef struct SJDispatchBuf {
  SJPluginManifest *manifests;
  SJPluginManifest *scan_tmp;
  int *order;
  uint8_t *failed;
} SJDispatchBuf;

static void sj_dispatch_buf_release(SJDispatchBuf *b)
{
  if (!b) return;
  free(b->manifests); b->manifests = NULL;
  free(b->scan_tmp);  b->scan_tmp = NULL;
  free(b->order);     b->order = NULL;
  free(b->failed);    b->failed = NULL;
}

static int sj_dispatch_buf_gc(lua_State *L)
{
  SJDispatchBuf *b = (SJDispatchBuf *)lua_touserdata(L, 1);
  sj_dispatch_buf_release(b);
  return 0;
}

static SJDispatchBuf *sj_new_dispatch_buf(lua_State *L)
{
  SJDispatchBuf *b = (SJDispatchBuf *)lua_newuserdata(L, sizeof(SJDispatchBuf));
  memset(b, 0, sizeof(*b));
  if (luaL_newmetatable(L, SJ_DISPATCH_BUF_MT)) {
    lua_pushcfunction(L, sj_dispatch_buf_gc);
    lua_setfield(L, -2, "__gc");
  }
  lua_setmetatable(L, -2);
  return b;
}

static int sj_manifest_declares_service(const SJPluginManifest *m, const char *svc)
{
  int k;
  for (k = 0; k < m->n_provides; k++) {
    if (strcmp(m->provides_ids[k], svc) == 0) return 1;
  }
  return 0;
}

static int sj_check_runtime_deps_ok(lua_State *L,
                                    int state_idx,
                                    const SJPluginManifest *manifests,
                                    const int *order,
                                    const uint8_t *failed,
                                    int cur_pos,
                                    sj_dst_plugin_log_fn log_fn)
{
  const SJPluginManifest *m = &manifests[order[cur_pos]];
  int k, j;
  for (k = 0; k < m->n_requires; k++) {
    const char *req = m->requires_ids[k];
    if (sj_is_builtin_service(req)) continue;
    for (j = 0; j < cur_pos; j++) {
      int p = order[j];
      int by_id = (strcmp(manifests[p].id, req) == 0);
      int by_prov = sj_manifest_declares_service(&manifests[p], req);
      int prov_ok;
      if (!by_id && !by_prov) continue;
      if (failed[p]) {
        sj_plog(log_fn, "plugin '%s' skipped because required provider '%s' failed",
                m->id, manifests[p].id);
        return 0;
      }
      lua_getfield(L, state_idx, "succeeded");
      lua_getfield(L, -1, manifests[p].id);
      prov_ok = lua_toboolean(L, -1);
      lua_pop(L, 2);
      if (!prov_ok) {
        sj_plog(log_fn, "plugin '%s' skipped because required provider '%s' did not succeed",
                m->id, manifests[p].id);
        return 0;
      }
      if (by_prov) {
        int published;
        lua_getfield(L, state_idx, "services");
        lua_pushstring(L, req);
        lua_rawget(L, -2);
        published = !lua_isnil(L, -1);
        lua_pop(L, 2);
        if (!published) {
          sj_plog(log_fn, "plugin '%s' skipped because required service '%s' was not published by '%s'",
                  m->id, req, manifests[p].id);
          return 0;
        }
      }
      break;
    }
  }
  return 1;
}

static void sj_commit_staged_services(lua_State *L, int state_idx, int staged_idx)
{
  state_idx = sj_absindex(L, state_idx);
  staged_idx = sj_absindex(L, staged_idx);
  lua_getfield(L, state_idx, "services");
  lua_pushnil(L);
  while (lua_next(L, staged_idx) != 0) {
    lua_pushvalue(L, -2);
    lua_insert(L, -2);
    lua_rawset(L, -4);
  }
  lua_pop(L, 1); /* pop committed services */
}

int sj_dst_plugins_dispatch_mods(lua_State *L, int mods_idx)
{
  int state_idx;
  sj_dst_plugin_log_fn log_fn;
  int n_mods, i;
  SJDispatchBuf *dbuf;
  int n_manifests = 0, cap_manifests = 0;
  int n_ordered = 0;
  int executed = 0;

  if (!L) return 0;
  if (!lua_checkstack(L, 32)) return 0;
  mods_idx = sj_absindex(L, mods_idx);
  if (!lua_istable(L, mods_idx)) return 0;
  if (!sj_push_plugin_state(L)) return 0;
  state_idx = lua_gettop(L);
  log_fn = sj_state_get_log_fn(L, state_idx);

  /* Cold-path guard against DontStarveLuaJIT2 loaded after sj_dst_plugins_init
  ** (e.g. via late dinput8.dll/winmm.dll attachment): skip plugin_main.lua
  ** dispatch so plugins are never double-executed on the same lua_State. */
  {
    const char *coload = sj_plugins_detect_coload();
    if (coload) {
      lua_getfield(L, state_idx, "coload_warned");
      if (!lua_toboolean(L, -1)) {
        lua_pop(L, 1);
        lua_pushboolean(L, 1);
        lua_setfield(L, state_idx, "coload_warned");
        sj_plog(log_fn, "co-loaded DontStarveLuaJIT2 detected (%s); skipping plugin_main.lua dispatch to avoid double-executing plugins", coload);
      } else {
        lua_pop(L, 1);
      }
      lua_pop(L, 1); /* state_idx */
      return 0;
    }
  }

  n_mods = (int)lua_objlen(L, mods_idx);
  if (n_mods <= 0) {
    lua_pop(L, 1);
    return 0;
  }

  /* Anchor all heap buffers in a GC userdata so OOM longjmp never leaks. */
  dbuf = sj_new_dispatch_buf(L);
  dbuf->scan_tmp = (SJPluginManifest *)malloc(sizeof(SJPluginManifest));
  if (!dbuf->scan_tmp) {
    lua_pop(L, 2); /* dbuf, state_idx */
    return 0;
  }

  /* Scan every loaded mod directory for plugin.json. */
  for (i = 1; i <= n_mods; i++) {
    const char *modname;
    char canon_root[SJ_PATH_MAX];
    char pjson_path[SJ_PATH_MAX];
    char err_buf[256];
    char *json_buf;
    size_t json_len = 0;
    SJPluginManifest *m = dbuf->scan_tmp;

    lua_rawgeti(L, mods_idx, i);
    if (!lua_istable(L, -1)) {
      lua_pop(L, 1);
      continue;
    }
    lua_pushliteral(L, "modname");
    lua_rawget(L, -2);
    modname = lua_isstring(L, -1) ? lua_tostring(L, -1) : NULL;
    if (!modname || !sj_resolve_mod_root(modname, canon_root, sizeof(canon_root))) {
      lua_pop(L, 2);
      continue;
    }

    /* Quick existence check before full read/parse (microseconds per normal mod). */
    if (!sj_path_join(pjson_path, sizeof(pjson_path), canon_root, "plugin.json") ||
        !sj_file_exists(pjson_path)) {
      lua_pop(L, 2);
      continue;
    }

    memset(m, 0, sizeof(*m));
    snprintf(m->modname, sizeof(m->modname), "%s", modname);
    snprintf(m->canon_root, sizeof(m->canon_root), "%s", canon_root);
    m->mod_lua_idx = i;

    lua_pop(L, 2); /* pop modname and mod table */

    json_buf = sj_read_file_in_root(canon_root, "plugin.json", SJ_JSON_MAX_BYTES,
                                    NULL, 0, &json_len, err_buf, sizeof(err_buf));
    if (!json_buf) {
      sj_plog(log_fn, "mod '%s': failed to read plugin.json (%s); skipping",
              m->modname, err_buf);
      continue;
    }
    if (!sj_parse_plugin_json(json_buf, json_len, m, err_buf, sizeof(err_buf))) {
      sj_plog(log_fn, "mod '%s': invalid plugin.json (%s); skipping",
              m->modname, err_buf);
      free(json_buf);
      continue;
    }
    free(json_buf);

    if (m->has_native) {
      sj_plog(log_fn, "plugin '%s' (mod '%s') declares native section (unsupported in Layer 1+2; native face skipped)",
              m->id, m->modname);
    }
    if (!m->has_lua) {
      sj_plog(log_fn, "plugin '%s' (mod '%s') has no lua face; skipping gracefully",
              m->id, m->modname);
      continue;
    }

    if (n_manifests >= cap_manifests) {
      int next_cap = cap_manifests ? cap_manifests * 2 : 8;
      SJPluginManifest *nm = (SJPluginManifest *)realloc(
          dbuf->manifests, (size_t)next_cap * sizeof(SJPluginManifest));
      if (!nm) break;
      dbuf->manifests = nm;
      cap_manifests = next_cap;
    }
    dbuf->manifests[n_manifests++] = *m;
  }

  free(dbuf->scan_tmp);
  dbuf->scan_tmp = NULL;

  if (n_manifests == 0) {
    sj_dispatch_buf_release(dbuf);
    lua_pop(L, 2); /* dbuf, state_idx */
    return 0;
  }

  /* Lazily initialize isolated FFI & LuaJIT extension surface only now! */
  sj_ensure_plugin_surface(L, state_idx);

  dbuf->order = (int *)malloc((size_t)n_manifests * sizeof(int));
  dbuf->failed = (uint8_t *)calloc((size_t)n_manifests, 1);
  if (dbuf->order && dbuf->failed) {
    n_ordered = sj_resolve_and_order_plugins(dbuf->manifests, n_manifests,
                                             dbuf->order, log_fn);
  }

  for (i = 0; i < n_ordered; i++) {
    int idx_m = dbuf->order[i];
    const SJPluginManifest *m = &dbuf->manifests[idx_m];
    int owner_idx, env_idx, ctx_idx, staged_idx, status;

    /* Per-lua_State attempted guard (prevents double-run in same VM, re-runs on Reset). */
    lua_getfield(L, state_idx, "attempted");
    lua_getfield(L, -1, m->id);
    if (lua_toboolean(L, -1)) {
      lua_pop(L, 2);
      continue;
    }
    lua_pop(L, 1);

    if (!sj_check_runtime_deps_ok(L, state_idx, dbuf->manifests,
                                  dbuf->order, dbuf->failed, i, log_fn)) {
      dbuf->failed[idx_m] = 1;
      lua_pop(L, 1); /* pop attempted */
      continue;
    }

    lua_pushboolean(L, 1);
    lua_setfield(L, -2, m->id);
    lua_pop(L, 1); /* pop attempted */

    lua_rawgeti(L, mods_idx, m->mod_lua_idx);
    owner_idx = lua_gettop(L);

    sj_build_plugin_env_and_ctx(L, state_idx, owner_idx, m);
    env_idx = lua_gettop(L) - 2;
    ctx_idx = lua_gettop(L) - 1;
    staged_idx = lua_gettop(L);

    if (!sj_plugin_load_file(L, m->canon_root, m->lua_entry)) {
      const char *err = lua_tostring(L, -1);
      sj_plog(log_fn, "plugin '%s' (%s) load failed: %s",
              m->id, m->lua_entry, err ? err : "(unknown error)");
      dbuf->failed[idx_m] = 1;
      lua_pop(L, 5); /* err, staged, ctx, env, owner */
      continue;
    }

    lua_pushvalue(L, env_idx);
    lua_setfenv(L, -2);
    lua_pushvalue(L, ctx_idx);

    sj_plog(log_fn, "loading plugin '%s' (mod '%s', entry '%s')",
            m->id, m->modname, m->lua_entry);

    sj_plugin_depth_delta(L, state_idx, +1);
    status = lua_pcall(L, 1, 0, 0);
    sj_plugin_depth_delta(L, state_idx, -1);

    if (status != 0) {
      const char *err = lua_tostring(L, -1);
      sj_plog(log_fn, "plugin '%s' runtime error: %s",
              m->id, err ? err : "(non-string error)");
      dbuf->failed[idx_m] = 1;
      lua_pop(L, 1);
    } else {
      sj_commit_staged_services(L, state_idx, staged_idx);
      lua_getfield(L, state_idx, "succeeded");
      lua_pushboolean(L, 1);
      lua_setfield(L, -2, m->id);
      lua_pop(L, 1);
      executed++;
    }

    lua_pop(L, 4); /* staged, ctx, env, owner */
  }

  sj_dispatch_buf_release(dbuf);
  lua_pop(L, 2); /* dbuf, state_idx */
  return executed;
}

/* --- ModManager.LoadMods Post-Hook & Stealth _G.require Wrapper ---------- */

/* Collect successfully loaded, mode-compatible mods from ModManager into a fresh
** array table and dispatch their Lua plugins. Returns 1 once an eligible
** non-worldgen self.mods table was inspected (including empty {}), or 0 on
** early bail (worldgen / WORLDGEN_MAIN / non-table self.mods). */
static int sj_dispatch_from_modmanager(lua_State *L, int modmgr_idx)
{
  int failed_idx, out_idx, n_mods, i, out_n = 0;
  int has_compat_fn = 0, kmi_idx = 0, compat_fn_idx = 0;

  if (!lua_checkstack(L, 32)) return 0;
  modmgr_idx = sj_absindex(L, modmgr_idx);
  if (!lua_istable(L, modmgr_idx)) return 0;

  /* Never execute Client/Server FFI plugins inside DST's background WorldGen
  ** thread (which runs scripts/worldgen_main.lua -> ModManager:LoadMods(true)
  ** concurrently with the live main/render thread). */
  lua_getfield(L, modmgr_idx, "worldgen");
  if (lua_toboolean(L, -1)) {
    lua_pop(L, 1);
    return 0;
  }
  lua_pop(L, 1);

  lua_pushliteral(L, "WORLDGEN_MAIN");
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (!lua_isnil(L, -1)) {
    lua_pop(L, 1);
    return 0;
  }
  lua_pop(L, 1);

  lua_getfield(L, modmgr_idx, "mods");
  if (!lua_istable(L, -1)) {
    lua_pop(L, 1);
    return 0;
  }

  /* Build failedmods set */
  lua_createtable(L, 0, 4);
  failed_idx = lua_gettop(L);
  lua_getfield(L, modmgr_idx, "failedmods");
  if (lua_istable(L, -1)) {
    int nf = (int)lua_objlen(L, -1);
    for (i = 1; i <= nf; i++) {
      lua_rawgeti(L, -1, i);
      if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "name");
        if (lua_isstring(L, -1)) {
          lua_pushboolean(L, 1);
          lua_rawset(L, failed_idx);
        } else {
          lua_pop(L, 1);
        }
      }
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 1); /* pop failedmods */

  /* Optional KnownModIndex:IsModCompatibleWithMode(modname) filter */
  lua_pushliteral(L, "KnownModIndex");
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (lua_istable(L, -1)) {
    kmi_idx = lua_gettop(L);
    lua_getfield(L, kmi_idx, "IsModCompatibleWithMode");
    if (lua_isfunction(L, -1)) {
      compat_fn_idx = lua_gettop(L);
      has_compat_fn = 1;
    } else {
      lua_pop(L, 2);
      kmi_idx = 0;
    }
  } else {
    lua_pop(L, 1);
  }

  lua_createtable(L, 8, 0);
  out_idx = lua_gettop(L);

  n_mods = (int)lua_objlen(L, failed_idx - 1);
  for (i = 1; i <= n_mods; i++) {
    int skip = 0;
    lua_rawgeti(L, failed_idx - 1, i);
    if (!lua_istable(L, -1)) {
      lua_pop(L, 1);
      continue;
    }
    lua_pushliteral(L, "modname");
    lua_rawget(L, -2);
    if (!lua_isstring(L, -1)) {
      lua_pop(L, 2);
      continue;
    }

    /* Skip failed mods */
    lua_pushvalue(L, -1);
    lua_rawget(L, failed_idx);
    if (lua_toboolean(L, -1)) skip = 1;
    lua_pop(L, 1);

    /* Respect KnownModIndex:IsModCompatibleWithMode(modname) if present */
    if (!skip && has_compat_fn) {
      lua_pushvalue(L, compat_fn_idx);
      lua_pushvalue(L, kmi_idx);
      lua_pushvalue(L, -3); /* modname */
      if (lua_pcall(L, 2, 1, 0) == 0) {
        if (!lua_toboolean(L, -1)) skip = 1;
      }
      lua_pop(L, 1);
    }

    lua_pop(L, 1); /* pop modname */
    if (!skip) {
      lua_rawseti(L, out_idx, ++out_n);
    } else {
      lua_pop(L, 1);
    }
  }

  if (out_n > 0) {
    sj_dst_plugins_dispatch_mods(L, out_idx);
  }

  /* Clean stack back to entry height */
  lua_pop(L, 1); /* out_idx */
  if (has_compat_fn) lua_pop(L, 2); /* compat_fn_idx, kmi_idx */
  lua_pop(L, 2); /* failed_idx, self.mods */
  return 1;
}

static int sj_plugin_loadmods_wrap(lua_State *L);

static void sj_restore_loadmods_if_wrapper(lua_State *L, int tbl_idx,
                                           int wrap_idx, int orig_idx,
                                           int was_raw)
{
  tbl_idx = sj_absindex(L, tbl_idx);
  wrap_idx = sj_absindex(L, wrap_idx);
  orig_idx = sj_absindex(L, orig_idx);
  if (!lua_istable(L, tbl_idx)) return;
  lua_pushliteral(L, "LoadMods");
  lua_rawget(L, tbl_idx);
  if (lua_rawequal(L, -1, wrap_idx)) {
    lua_pop(L, 1);
    lua_pushliteral(L, "LoadMods");
    if (was_raw)
      lua_pushvalue(L, orig_idx);
    else
      lua_pushnil(L);
    lua_rawset(L, tbl_idx);
  } else {
    lua_pop(L, 1);
  }
}

/* Post-hook wrapper for ModManager:LoadMods(...):
**   upvalue 1 = orig_LoadMods
**   upvalue 2 = was_raw (boolean: ModManager originally had a raw "LoadMods" key) */
static int sj_plugin_loadmods_wrap(lua_State *L)
{
  int nargs = lua_gettop(L);
  int had_self = (nargs >= 1 && lua_istable(L, 1));
  /* Capture LoadMods(true) worldgen argument before lua_call pops args. */
  int is_worldgen_arg = (had_self && nargs >= 2 && lua_toboolean(L, 2));
  int self_ref_idx = 0;
  int nret;

  luaL_checkstack(L, 32, "ModManager.LoadMods wrapper");
  if (had_self) {
    lua_pushvalue(L, 1);
    lua_insert(L, 1); /* stack[1] = saved self, stack[2..nargs+1] = original args */
    self_ref_idx = 1;
  }

  lua_pushvalue(L, lua_upvalueindex(1));
  lua_insert(L, self_ref_idx + 1);
  lua_call(L, nargs, LUA_MULTRET);

  nret = lua_gettop(L) - self_ref_idx;
  if (had_self) {
    if (!is_worldgen_arg && sj_dispatch_from_modmanager(L, self_ref_idx)) {
      int was_raw = lua_toboolean(L, lua_upvalueindex(2));
      lua_Debug ar;
      if (lua_getstack(L, 0, &ar) && lua_getinfo(L, "f", &ar)) {
        int wrap_idx = lua_gettop(L);
        /* Restore original ModManager.LoadMods (or remove raw shadow if inherited)
        ** only if no mod has wrapped/replaced it. */
        sj_restore_loadmods_if_wrapper(L, self_ref_idx, wrap_idx,
                                       lua_upvalueindex(1), was_raw);
        lua_pushliteral(L, "ModManager");
        lua_rawget(L, LUA_GLOBALSINDEX);
        sj_restore_loadmods_if_wrapper(L, -1, wrap_idx,
                                       lua_upvalueindex(1), was_raw);
        lua_pop(L, 2); /* ModManager, wrap_idx */
      }
    }
    lua_remove(L, self_ref_idx);
  }
  return nret;
}

static void sj_try_hook_modmanager(lua_State *L, int state_idx)
{
  state_idx = sj_absindex(L, state_idx);
  lua_getfield(L, state_idx, "hooked_mods");
  if (lua_toboolean(L, -1)) {
    lua_pop(L, 1);
    return;
  }
  lua_pop(L, 1);

  lua_pushliteral(L, "ModManager");
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (lua_istable(L, -1)) {
    int modmgr_idx = lua_gettop(L);
    int was_raw;
    lua_pushliteral(L, "LoadMods");
    lua_rawget(L, modmgr_idx);
    was_raw = !lua_isnil(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, modmgr_idx, "LoadMods");
    if (lua_isfunction(L, -1)) {
      lua_pushboolean(L, was_raw);
      lua_pushcclosure(L, sj_plugin_loadmods_wrap, 2);
      lua_pushliteral(L, "LoadMods");
      lua_insert(L, -2);
      lua_rawset(L, modmgr_idx);
      lua_pushboolean(L, 1);
      lua_setfield(L, state_idx, "hooked_mods");
    } else {
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 1);
}

/* Stealth C-function wrapper for _G.require (nups == 0, what == "C",
** fenv == package, exact arg-error attribution "bad argument #1 to 'require'"). */
static int sj_plugin_global_require(lua_State *L)
{
  size_t mod_len = 0;
  const char *mod_arg = luaL_checklstring(L, 1, &mod_len);
  int nargs = lua_gettop(L);
  int has_nul = (memchr(mod_arg, '\0', mod_len) != NULL);
  int is_mods = (!has_nul && mod_len == 4 && memcmp(mod_arg, "mods", 4) == 0);

  luaL_checkstack(L, 16, "require wrapper");

  if (!sj_push_plugin_state(L)) {
    return luaL_error(L, "internal require state missing");
  }
  {
    int st_idx = lua_gettop(L);
    if (!is_mods && !has_nul) {
      int depth;
      lua_getfield(L, st_idx, "plugin_depth");
      depth = (int)lua_tointeger(L, -1);
      lua_pop(L, 1);
      if (depth > 0 && sj_resolve_private_module(L, st_idx, mod_arg)) {
        lua_remove(L, st_idx);
        return 1;
      }
    }
    lua_getfield(L, st_idx, "orig_require");
    lua_remove(L, st_idx); /* keep only orig_require on top */
  }

  lua_insert(L, 1);
  lua_call(L, nargs, LUA_MULTRET);

  if (is_mods && sj_push_plugin_state(L)) {
    sj_try_hook_modmanager(L, -1);
    lua_pop(L, 1);
  }
  return lua_gettop(L);
}

/* --- Public Entrypoint: sj_dst_plugins_init ------------------------------ */

void sj_dst_plugins_init(lua_State *L, int is_client, sj_dst_plugin_log_fn log_fn)
{
  int state_idx;

  if (!L) return;
  if (!sj_dst_plugins_is_enabled(is_client)) {
    return;
  }
  /* Cold-path co-load check: if DontStarveLuaJIT2 is already loaded in this
  ** process, skip StarveJIT's plugin host so plugins are not double-executed. */
  {
    const char *coload = sj_plugins_detect_coload();
    if (coload) {
      sj_plog(log_fn, "co-loaded DontStarveLuaJIT2 detected (%s); skipping StarveJIT plugin host to avoid double-executing plugins", coload);
      return;
    }
  }
  luaL_checkstack(L, 16, "plugin init");

  /* Avoid double-initialization on the same lua_State. */
  if (sj_push_plugin_state(L)) {
    lua_pop(L, 1);
    return;
  }

  /* Create private registry state table. */
  lua_createtable(L, 0, 16);
  state_idx = lua_gettop(L);

  lua_pushboolean(L, is_client ? 1 : 0);
  lua_setfield(L, state_idx, "is_client");

  if (log_fn) {
    lua_pushlightuserdata(L, (void *)(uintptr_t)log_fn);
    lua_setfield(L, state_idx, "log_ud");
  }

  lua_pushinteger(L, 0);
  lua_setfield(L, state_idx, "plugin_depth");

  lua_pushboolean(L, 0);
  lua_setfield(L, state_idx, "hooked_mods");

  lua_createtable(L, 0, 8);
  lua_setfield(L, state_idx, "attempted");

  lua_createtable(L, 0, 8);
  lua_setfield(L, state_idx, "succeeded");

  /* Capture private full os table (with os.getenv) before any user Lua runs,
  ** preserving Klei's sandboxed _G.os and package.loaded.os untouched. */
  sj_capture_private_os_full(L);
  lua_setfield(L, state_idx, "os_full");

  /* Create private UTF-8-aware io2 library (never touches _G.io or FILE*). */
  sj_io2_create_table(L);
  lua_pushvalue(L, -1);
  lua_setfield(L, state_idx, "io2");

  /* Initialize built-in services table: "vm.luajit" = true, "io2" = factory(). */
  lua_createtable(L, 0, 8);
  lua_pushboolean(L, 1);
  lua_setfield(L, -2, "vm.luajit");
  lua_pushvalue(L, -2); /* io2 table as upvalue 1 */
  lua_pushcclosure(L, sj_service_io2_factory, 1);
  lua_setfield(L, -2, "io2");
  lua_setfield(L, state_idx, "services");
  lua_pop(L, 1); /* pop io2 table */

  /* Build ctx.injector table. */
  {
    static const luaL_Reg injector_funcs[] = {
      { "DS_LUAJIT_get_workshop_dir", sj_injector_get_workshop_dir },
      { "DS_LUAJIT_get_mod_dir",      sj_injector_get_mod_dir },
      { "DS_LUAJIT_get_vm_type_name", sj_injector_get_vm_type_name },
      { "DS_LUAJIT_get_mod_version",  sj_injector_get_mod_version },
      { "DS_LUAJIT_can_switch_vm",    sj_injector_can_switch_vm },
      { NULL, NULL }
    };
    lua_createtable(L, 0, 6);
    luaL_register(L, NULL, injector_funcs);
    lua_setfield(L, state_idx, "injector");
  }

  /* Store state table in Lua registry under private lightuserdata key. */
  lua_pushlightuserdata(L, (void *)&SJ_PLUGINS_REG_KEY);
  lua_pushvalue(L, state_idx);
  lua_rawset(L, LUA_REGISTRYINDEX);

  /* Wrap _G.require as a zero-upvalue C function preserving fenv=package
  ** (matching vanilla lib_package.c:624 with nups == 0). */
  lua_pushliteral(L, "require");
  lua_rawget(L, LUA_GLOBALSINDEX);
  if (lua_isfunction(L, -1)) {
    lua_pushvalue(L, -1);
    lua_setfield(L, state_idx, "orig_require");

    lua_pushcfunction(L, sj_plugin_global_require);
    lua_getfenv(L, -2);   /* preserve package fenv on wrapper */
    lua_setfenv(L, -2);
    lua_pushliteral(L, "require");
    lua_insert(L, -2);
    lua_rawset(L, LUA_GLOBALSINDEX);
  }
  lua_pop(L, 2); /* pop orig_require and state_idx */
}
