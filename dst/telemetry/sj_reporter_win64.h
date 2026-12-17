/*
** StarveJIT Win64/Proton Out-of-Process Crash Reporter Launcher & Telemetry
**
** - Default ON; opt-out via STARVEJIT_REPORTS=0 or %LOCALAPPDATA%\StarveJIT\reporting.disabled.
** - Launches StarveJITReporter.exe once at first lua_newstate (outside DllMain).
** - Maintains a 4 KB memory-mapped SJSharedTelemetry page with zero hot-path overhead
**   (cold-path JIT mcode slab ranges, periodic GC/trace stats, panic text, active patches).
** - Never replaces Klei's SEH crash handler.
*/
#ifndef SJ_REPORTER_WIN64_H
#define SJ_REPORTER_WIN64_H

#include <shellapi.h>
#include <shlobj.h>
#include <wchar.h>
#include "luajit.h"
#include "sj_telemetry.h"

#ifndef SJ_ENGINE_VERSION
#define SJ_ENGINE_VERSION "1.2.6"
#endif

#include "sj_win_crash.h"
static HANDLE g_sj_telem_map = NULL;
static HANDLE g_sj_telem_file = NULL;
static wchar_t g_sj_telem_path[MAX_PATH + 64] = {0};
#define SJ_MAX_ACTIVE_LUA_STATES 8
typedef struct SJActiveLuaSlot {
  SRWLOCK lock;
  lua_State *L;
  DWORD owner_tid;
} SJActiveLuaSlot;

static SJActiveLuaSlot g_sj_active_states[SJ_MAX_ACTIVE_LUA_STATES] = {
  { SRWLOCK_INIT, NULL, 0 }, { SRWLOCK_INIT, NULL, 0 },
  { SRWLOCK_INIT, NULL, 0 }, { SRWLOCK_INIT, NULL, 0 },
  { SRWLOCK_INIT, NULL, 0 }, { SRWLOCK_INIT, NULL, 0 },
  { SRWLOCK_INIT, NULL, 0 }, { SRWLOCK_INIT, NULL, 0 }
};
static volatile LONG g_sj_active_cursor = 0;

static void sj_telemetry_set_lua_state_win64(lua_State *L)
{
  int i;
  DWORD tid;
  if (!L) return;
  tid = GetCurrentThreadId();
  for (i = 0; i < SJ_MAX_ACTIVE_LUA_STATES; i++) {
    int found;
    AcquireSRWLockShared(&g_sj_active_states[i].lock);
    found = (g_sj_active_states[i].L == L && g_sj_active_states[i].owner_tid == tid);
    ReleaseSRWLockShared(&g_sj_active_states[i].lock);
    if (found) return;
  }
  for (i = 0; i < SJ_MAX_ACTIVE_LUA_STATES; i++) {
    int placed = 0;
    AcquireSRWLockExclusive(&g_sj_active_states[i].lock);
    if (g_sj_active_states[i].L == NULL || g_sj_active_states[i].L == L) {
      g_sj_active_states[i].L = L;
      g_sj_active_states[i].owner_tid = tid;
      placed = 1;
    }
    ReleaseSRWLockExclusive(&g_sj_active_states[i].lock);
    if (placed) return;
  }
  {
    LONG idx = (InterlockedIncrement(&g_sj_active_cursor) - 1) & (SJ_MAX_ACTIVE_LUA_STATES - 1);
    AcquireSRWLockExclusive(&g_sj_active_states[idx].lock);
    g_sj_active_states[idx].L = L;
    g_sj_active_states[idx].owner_tid = tid;
    ReleaseSRWLockExclusive(&g_sj_active_states[idx].lock);
  }
}

static void sj_telemetry_clear_lua_state_win64(lua_State *L)
{
  int i;
  if (!L) return;
  for (i = 0; i < SJ_MAX_ACTIVE_LUA_STATES; i++) {
    AcquireSRWLockExclusive(&g_sj_active_states[i].lock);
    if (g_sj_active_states[i].L == L) {
      g_sj_active_states[i].L = NULL;
      g_sj_active_states[i].owner_tid = 0;
    }
    ReleaseSRWLockExclusive(&g_sj_active_states[i].lock);
  }
}

#ifdef STARVEJIT_HAS_FIND_TRACE_BY_PC
static uint32_t sj_win64_trace_lookup(uint64_t pc, char *loc, size_t loc_sz)
{
  int i;
  DWORD cur_tid = GetCurrentThreadId();
  for (i = 0; i < SJ_MAX_ACTIVE_LUA_STATES; i++) {
    SJActiveLuaSlot *slot = &g_sj_active_states[i];
    lua_State *L;
    uint32_t traceno = 0;
    int found = 0;
    if (!TryAcquireSRWLockShared(&slot->lock))
      continue;
    L = (slot->owner_tid == cur_tid) ? slot->L : NULL;
    if (L)
      found = luaSJ_find_trace_by_pc(L, (uintptr_t)pc, &traceno, loc, loc_sz);
    ReleaseSRWLockShared(&slot->lock);
    if (found)
      return traceno;
  }
  return 0;
}
#endif

static int sj_report_env_disabled(const char *v)
{
  if (!v || !*v) return 0;
  return strcmp(v, "0") == 0 || _stricmp(v, "false") == 0 ||
         _stricmp(v, "off") == 0 || _stricmp(v, "no") == 0;
}

static int sj_report_env_enabled(const char *v)
{
  if (!v || !*v) return 0;
  return strcmp(v, "1") == 0 || _stricmp(v, "true") == 0 ||
         _stricmp(v, "on") == 0 || _stricmp(v, "yes") == 0;
}

static int sj_report_is_enabled_win64(void)
{
  const char *opt = getenv("STARVEJIT_REPORTS");
  if (opt && *opt) {
    if (sj_report_env_disabled(opt)) return 0;
    if (sj_report_env_enabled(opt)) return 1;
  }
  {
    const wchar_t *local = _wgetenv(L"LOCALAPPDATA");
    wchar_t marker[1024];
    int n;
    if (local && *local) {
      n = swprintf(marker, 1024, L"%ls\\StarveJIT\\reporting.disabled", local);
      if (n > 0 && n < 1024 && GetFileAttributesW(marker) != INVALID_FILE_ATTRIBUTES)
        return 0;
    }
  }
  return 1; /* Default ON */
}

#include "sj_telemetry_vm.h"

static int sj_injector_log_path(wchar_t *path, DWORD count)
{
  const wchar_t *override = _wgetenv(L"STARVEJIT_DST_LOG");
  DWORD n;
  if (override && *override) {
    n = GetFullPathNameW(override, count, path, NULL);
    return n > 0 && n < count;
  }
  n = GetTempPathW(count, path);
  if (!n || n + 32 >= count) return 0;
  wcscat(path, L"starvejit_dst.log");
  return 1;
}

static void sj_telemetry_init_win64(int client, int jit, int own_alloc, int auto_gc,
                                    uintptr_t exe_base, uintptr_t self_base,
                                    uintptr_t tramp_base, size_t tramp_size,
                                    const char *patches)
{
  wchar_t tmp[MAX_PATH];
  DWORD n;
  DWORD pid = GetCurrentProcessId();
  HANDLE hf, hm;
  void *view;
  if (g_sj_telem) return;
  n = GetTempPathW(MAX_PATH, tmp);
  if (n == 0 || n >= MAX_PATH) return;
  swprintf(g_sj_telem_path, MAX_PATH + 64, L"%lsstarvejit_rt_%lu.bin",
           tmp, (unsigned long)pid);
  hf = CreateFileW(g_sj_telem_path, GENERIC_READ | GENERIC_WRITE,
                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                   NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  if (hf == INVALID_HANDLE_VALUE) {
    g_sj_telem_path[0] = 0;
    return;
  }
  {
    LARGE_INTEGER sz;
    sz.QuadPart = 4096;
    if (!SetFilePointerEx(hf, sz, NULL, FILE_BEGIN) || !SetEndOfFile(hf)) {
      CloseHandle(hf);
      DeleteFileW(g_sj_telem_path);
      g_sj_telem_path[0] = 0;
      return;
    }
  }
  hm = CreateFileMappingW(hf, NULL, PAGE_READWRITE, 0, 4096, NULL);
  if (!hm) {
    CloseHandle(hf);
    DeleteFileW(g_sj_telem_path);
    g_sj_telem_path[0] = 0;
    return;
  }
  view = MapViewOfFile(hm, FILE_MAP_WRITE | FILE_MAP_READ, 0, 0, 4096);
  if (!view) {
    CloseHandle(hm);
    CloseHandle(hf);
    DeleteFileW(g_sj_telem_path);
    g_sj_telem_path[0] = 0;
    return;
  }
  memset(view, 0, 4096);
  g_sj_telem_file = hf;
  g_sj_telem_map = hm;
  g_sj_telem = (SJSharedTelemetry *)view;
  g_sj_telem->magic = SJ_TELEMETRY_MAGIC;
  g_sj_telem->version = SJ_TELEMETRY_VERSION;
  g_sj_telem->pid = (uint32_t)pid;
  g_sj_telem->is_client = client ? 1u : 0u;
  g_sj_telem->jit_requested = jit ? 1u : 0u;
  g_sj_telem->own_alloc = own_alloc ? 1u : 0u;
  g_sj_telem->auto_gc = auto_gc ? 1u : 0u;
  g_sj_telem->exe_base = (uint64_t)exe_base;
  g_sj_telem->self_base = (uint64_t)self_base;
  sj_telemetry_copy_str(g_sj_telem->engine_version,
                        sizeof(g_sj_telem->engine_version), SJ_ENGINE_VERSION);
  sj_telemetry_copy_str(g_sj_telem->dst_build,
                        sizeof(g_sj_telem->dst_build), "765779");
  sj_telemetry_copy_str(g_sj_telem->active_patches,
                        sizeof(g_sj_telem->active_patches), patches);
  {
    wchar_t path[1024];
    if (sj_injector_log_path(path, 1024))
      WideCharToMultiByte(CP_UTF8, 0, path, -1, g_sj_telem->starvejit_log_path,
                          sizeof(g_sj_telem->starvejit_log_path), NULL, NULL);
  }
  if (tramp_base && tramp_size)
    sj_telemetry_add_range(g_sj_telem, (uint64_t)tramp_base,
                           (uint64_t)tramp_size, SJ_RANGE_TRAMPOLINE);
  starvejit_set_code_range_hook(sj_telemetry_on_code_range);
}

static const wchar_t *sj_report_arg(int argc, wchar_t **argv,
                                    const wchar_t *key, const wchar_t *fallback)
{
  for (int i = 1; i + 1 < argc; i++)
    if (_wcsicmp(argv[i], key) == 0) return argv[i + 1];
  return fallback;
}

static int sj_clean_subdir_w(const wchar_t *raw, wchar_t *out, size_t out_cap)
{
  size_t len = 0;
  if (!raw || !out || out_cap < 2 || raw[0] == L'-') {
    if (out && out_cap) out[0] = 0;
    return 0;
  }
  while (*raw == L'\\' || *raw == L'/') raw++;
  while (raw[len]) len++;
  while (len > 0 && (raw[len - 1] == L'\\' || raw[len - 1] == L'/')) len--;
  if (!len || len >= out_cap) {
    out[0] = 0;
    return 0;
  }
  for (size_t i = 0; i < len; i++) {
    if (raw[i] == L'"' || (raw[i] == L'.' && i + 1 < len && raw[i + 1] == L'.')) {
      out[0] = 0;
      return 0;
    }
    out[i] = (raw[i] == L'/') ? L'\\' : raw[i];
  }
  out[len] = 0;
  return 1;
}

static int sj_resolve_storage_root_w(const wchar_t *storage, wchar_t *out, size_t out_cap)
{
  wchar_t docs[MAX_PATH];
  size_t dlen = 0, i = 0;

  if (!out || out_cap < 4) return 0;
  out[0] = 0;

  if (!storage || !storage[0] || storage[0] == L'-') {
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, 0, docs)))
      return 0;
    while (docs[dlen]) {
      if (docs[dlen] == L'/') docs[dlen] = L'\\';
      dlen++;
    }
    while (dlen > 0 && docs[dlen - 1] == L'\\') dlen--;
    docs[dlen] = 0;
    if (!dlen) return 0;
    int n = swprintf(out, out_cap, L"%ls\\Klei", docs);
    return n > 0 && (size_t)n < out_cap;
  }

  /* Klei's client unconditionally launches local dedicated servers with
   * "-persistent_storage_root APP:Klei/". Expand the virtual "APP:" scheme
   * via CSIDL_PERSONAL (Documents) to match Klei's ResolvePath(). */
  if (_wcsnicmp(storage, L"APP:", 4) == 0) {
    const wchar_t *rest = storage + 4;
    wchar_t sub[512];
    size_t slen = 0;
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, 0, docs)))
      return 0;
    while (docs[dlen]) {
      if (docs[dlen] == L'/') docs[dlen] = L'\\';
      dlen++;
    }
    while (dlen > 0 && docs[dlen - 1] == L'\\') dlen--;
    docs[dlen] = 0;
    if (!dlen) return 0;

    while (*rest == L'\\' || *rest == L'/') rest++;
    while (*rest) {
      wchar_t ch = (*rest == L'/') ? L'\\' : *rest;
      rest++;
      if (ch == L'"') return 0;
      if (ch == L'\\' && slen > 0 && sub[slen - 1] == L'\\') continue;
      if (slen + 1 >= sizeof(sub) / sizeof(sub[0])) return 0;
      sub[slen++] = ch;
    }
    while (slen > 0 && sub[slen - 1] == L'\\') slen--;
    sub[slen] = 0;
    for (size_t k = 0; k + 1 < slen; k++) {
      if (sub[k] == L'.' && sub[k + 1] == L'.' &&
          (k == 0 || sub[k - 1] == L'\\') &&
          (k + 2 == slen || sub[k + 2] == L'\\'))
        return 0;
    }
    int n = slen ? swprintf(out, out_cap, L"%ls\\%ls", docs, sub)
                 : swprintf(out, out_cap, L"%ls", docs);
    return n > 0 && (size_t)n < out_cap;
  }

  {
    wchar_t norm[1024];
    size_t ncap = sizeof(norm) / sizeof(norm[0]);
    for (const wchar_t *p = storage; *p; p++) {
      wchar_t ch = (*p == L'/') ? L'\\' : *p;
      if (ch == L'"') return 0;
      if (ch == L'\\' && i > 0 && norm[i - 1] == L'\\' && !(i == 1 && norm[0] == L'\\'))
        continue;
      if (i + 1 >= ncap) return 0;
      norm[i++] = ch;
    }
    norm[i] = 0;
    if (!i) return 0;
    {
      /* Resolve relative -persistent_storage_root against DST's current working
       * directory before launching StarveJITReporter.exe with StarveJIT cwd. */
      DWORD full_n = GetFullPathNameW(norm, (DWORD)out_cap, out, NULL);
      if (full_n == 0 || full_n >= (DWORD)out_cap || wcschr(out, L'"')) return 0;
      i = (size_t)full_n;
      while (i > 0 && out[i - 1] == L'\\') i--;
      out[i] = 0;
      return i > 0;
    }
  }
}

static void sj_report_start(int client, int jit, int own_alloc, int auto_gc,
                            uintptr_t exe_base, uintptr_t self_base,
                            uintptr_t tramp_base, size_t tramp_size,
                            const char *patches)
{
  static volatile LONG started;
  wchar_t exe[1024], dir[1024], root[1024], conf_buf[256], log[2048], cmd[4096];
  wchar_t *sep, **argv;
  int argc, n;
  STARTUPINFOW startup = {0};
  PROCESS_INFORMATION child = {0};

  if (InterlockedExchange(&started, 1)) {
    if (g_sj_telem) g_sj_telem->lua_states_created++;
    return;
  }
  if (!sj_report_is_enabled_win64()) return;

  n = (int)GetModuleFileNameW(NULL, dir, 1024);
  if (n <= 0 || n >= 1024 || !(sep = wcsrchr(dir, L'\\'))) return;
  *sep = 0;
  n = swprintf(exe, 1024, L"%ls\\StarveJIT\\StarveJITReporter.exe", dir);
  if (n <= 0 || n >= 1024 || GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES)
    return;
  wcscpy(dir, exe);
  *wcsrchr(dir, L'\\') = 0;

  argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv) return;
  const wchar_t *raw_storage = sj_report_arg(argc, argv, L"-persistent_storage_root", NULL);
  const wchar_t *raw_conf = sj_report_arg(argc, argv, L"-conf_dir", NULL);
  if (!raw_conf) raw_conf = sj_report_arg(argc, argv, L"-config_dir", NULL);
  const wchar_t *conf = sj_clean_subdir_w(raw_conf, conf_buf, 256)
                      ? conf_buf : L"DoNotStarveTogether";
  if (!sj_resolve_storage_root_w(raw_storage, root, 1024)) {
    LocalFree(argv);
    return;
  }
  const wchar_t *storage = root;
  if (client)
    n = swprintf(log, 2048, L"%ls\\%ls\\client_log.txt", storage, conf);
  else {
    const wchar_t *cluster = sj_report_arg(argc, argv, L"-cluster", L"Cluster_1");
    const wchar_t *shard = sj_report_arg(argc, argv, L"-shard", L"Master");
    wchar_t ownerdir[256], clouddir[256], probe[2048];
    int has_owner = sj_clean_subdir_w(sj_report_arg(argc, argv, L"-ownerdir", NULL),
                                      ownerdir, 256);
    int has_cloud = sj_clean_subdir_w(sj_report_arg(argc, argv, L"-clouddir", NULL),
                                      clouddir, 256);
    if (has_owner)
      n = swprintf(log, 2048, L"%ls\\%ls\\%ls\\%ls\\%ls\\server_log.txt",
                   storage, conf, ownerdir, cluster, shard);
    else
      n = swprintf(log, 2048, L"%ls\\%ls\\%ls\\%ls\\server_log.txt",
                   storage, conf, cluster, shard);
    if (has_cloud && (n <= 0 || n >= 2048 ||
        GetFileAttributesW(log) == INVALID_FILE_ATTRIBUTES)) {
      int m = swprintf(probe, 2048, L"%ls\\%ls\\%ls\\CloudSaves\\%ls\\%ls\\server_log.txt",
                       storage, conf, clouddir, cluster, shard);
      if (m > 0 && m < 2048 && GetFileAttributesW(probe) != INVALID_FILE_ATTRIBUTES) {
        wcscpy(log, probe);
        n = m;
      } else if (!has_owner) {
        m = swprintf(probe, 2048, L"%ls\\%ls\\%ls\\%ls\\%ls\\server_log.txt",
                     storage, conf, clouddir, cluster, shard);
        if (m > 0 && m < 2048 && GetFileAttributesW(probe) != INVALID_FILE_ATTRIBUTES) {
          wcscpy(log, probe);
          n = m;
        }
      }
    }
  }
  LocalFree(argv);
  if (n <= 0 || n >= 2048 || wcschr(log, L'"')) return;
  sj_telemetry_init_win64(client, jit, own_alloc, auto_gc,
                          exe_base, self_base, tramp_base, tramp_size, patches);
  if (g_sj_telem) g_sj_telem->lua_states_created = 1;
  if (g_sj_telem_path[0] && !wcschr(g_sj_telem_path, L'"')) {
    n = swprintf(cmd, 4096, L"\"%ls\" --watch %lu \"%ls\" %ls %ls \"%ls\"",
                 exe, GetCurrentProcessId(), log, client ? L"client" : L"server",
                 jit ? L"on" : L"off", g_sj_telem_path);
  } else {
    n = swprintf(cmd, 4096, L"\"%ls\" --watch %lu \"%ls\" %ls %ls",
                 exe, GetCurrentProcessId(), log, client ? L"client" : L"server",
                 jit ? L"on" : L"off");
  }
  if (n <= 0 || n >= 4096) return;
  startup.cb = sizeof(startup);
  if (CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                     NULL, dir, &startup, &child)) {
#ifdef STARVEJIT_HAS_FIND_TRACE_BY_PC
    g_sj_trace_lookup = sj_win64_trace_lookup;
#endif
    if (g_sj_telem) g_sj_exception_observer = AddVectoredExceptionHandler(0, sj_observe_exception);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
  } else if (g_sj_telem_path[0]) {
    DeleteFileW(g_sj_telem_path);
  }
}

#endif /* SJ_REPORTER_WIN64_H */
