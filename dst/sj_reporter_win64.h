/* Start the optional out-of-process reporter once, outside DllMain.
 * Pass the log location, never the command line (which may contain passwords).
 * No exception filters, network calls, or per-frame callbacks in the VM. */
#ifndef SJ_REPORTER_WIN64_H
#define SJ_REPORTER_WIN64_H

#include <shellapi.h>
#include <shlobj.h>
#include <wchar.h>

static const wchar_t *sj_report_arg(int argc, wchar_t **argv,
                                    const wchar_t *key, const wchar_t *fallback)
{
  for (int i = 1; i + 1 < argc; i++)
    if (_wcsicmp(argv[i], key) == 0) return argv[i+1];
  return fallback;
}

static void sj_report_start(int client, int jit)
{
  static volatile LONG started;
  wchar_t exe[1024], dir[1024], root[1024], log[2048], cmd[4096];
  wchar_t *sep, **argv;
  int argc, n;
  const char *opt;
  STARTUPINFOW startup = {0};
  PROCESS_INFORMATION child = {0};
  if (InterlockedExchange(&started, 1)) return;
  opt = getenv("STARVEJIT_REPORTS");
  if (opt) {
    if (strcmp(opt, "1") != 0) return;
  } else {
    const wchar_t *local = _wgetenv(L"LOCALAPPDATA");
    if (!local) return;
    n = swprintf(dir, 1024, L"%ls\\StarveJIT\\reporting.enabled", local);
    if (n <= 0 || n >= 1024 || GetFileAttributesW(dir) == INVALID_FILE_ATTRIBUTES)
      return;
  }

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
  const wchar_t *storage = sj_report_arg(argc, argv, L"-persistent_storage_root", NULL);
  const wchar_t *conf = sj_report_arg(argc, argv, L"-conf_dir", L"DoNotStarveTogether");
  if (!storage) {
    wchar_t docs[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, 0, docs))) {
      LocalFree(argv);
      return;
    }
    swprintf(root, 1024, L"%ls\\Klei", docs);
    storage = root;
  }
  if (client)
    n = swprintf(log, 2048, L"%ls\\%ls\\client_log.txt", storage, conf);
  else
    n = swprintf(log, 2048, L"%ls\\%ls\\%ls\\%ls\\server_log.txt", storage, conf,
                 sj_report_arg(argc, argv, L"-cluster", L"Cluster_1"),
                 sj_report_arg(argc, argv, L"-shard", L"Master"));
  LocalFree(argv);
  if (n <= 0 || n >= 2048 || wcschr(log, L'"')) return;
  n = swprintf(cmd, 4096, L"\"%ls\" --watch %lu \"%ls\" %ls %ls",
               exe, GetCurrentProcessId(), log, client ? L"client" : L"server",
               jit ? L"on" : L"off");
  if (n <= 0 || n >= 4096) return;
  startup.cb = sizeof(startup);
  if (CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                     NULL, dir, &startup, &child)) {
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
  }
}
#endif
