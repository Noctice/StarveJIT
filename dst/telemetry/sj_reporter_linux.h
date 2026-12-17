/*
** StarveJIT Linux x86-64 Dedicated Server Out-of-Process Crash Reporter Launcher & Telemetry
**
** - Default ON; opt-out via STARVEJIT_REPORTS=0 or $XDG_CONFIG_HOME/StarveJIT/reporting.disabled.
** - Launches starvejit-reporter once via double-fork (LD_PRELOAD cleared) at first lua_newstate.
** - Maintains a 4 KB mmap'd SJSharedTelemetry page with zero hot-path overhead.
** - Installs an async-signal-safe crash recorder that captures signal/RIP/RSP/RBP/backtrace
**   into shared telemetry and chains cleanly to Klei's previous handler or SIG_DFL.
*/
#ifndef SJ_REPORTER_LINUX_H
#define SJ_REPORTER_LINUX_H

#include <dlfcn.h>
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>
#include "luajit.h"
#include "sj_telemetry.h"

#ifndef SJ_ENGINE_VERSION
#define SJ_ENGINE_VERSION "1.2.7"
#endif

#include "../opt/sj_dst_opt_linux.h"
#include "sj_linux_crash.h"
static char g_sj_telem_path[PATH_MAX] = {0};
static int g_sj_session_log_fd = -1;

static inline void sj_report_append_log_linux(const char *line)
{
  size_t len;
  if (!line || !line[0]) return;
  len = strlen(line);
  if (g_sj_session_log_fd >= 0) {
    ssize_t wr = write(g_sj_session_log_fd, line, len);
    (void)wr;
    return;
  }
  {
    const char *env_path = getenv("STARVEJIT_DST_LOG");
    const char *path = (env_path && env_path[0])
                         ? env_path
                         : ((g_sj_telem && g_sj_telem->starvejit_log_path[0])
                              ? g_sj_telem->starvejit_log_path
                              : NULL);
    if (path && path[0] && strncmp(path, "/proc/", 6) != 0) {
      int fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
      if (fd >= 0) {
        struct stat st;
        if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
          ssize_t wr = write(fd, line, len);
          (void)wr;
        }
        close(fd);
      }
    }
  }
}

static int sj_report_env_disabled_linux(const char *v)
{
  if (!v || !*v) return 0;
  return strcmp(v, "0") == 0 || strcasecmp(v, "false") == 0 ||
         strcasecmp(v, "off") == 0 || strcasecmp(v, "no") == 0;
}

static int sj_report_env_enabled_linux(const char *v)
{
  if (!v || !*v) return 0;
  return strcmp(v, "1") == 0 || strcasecmp(v, "true") == 0 ||
         strcasecmp(v, "on") == 0 || strcasecmp(v, "yes") == 0;
}

static int sj_report_is_enabled_linux(void)
{
  const char *opt = getenv("STARVEJIT_REPORTS");
  if (opt && *opt) {
    if (sj_report_env_disabled_linux(opt)) return 0;
    if (sj_report_env_enabled_linux(opt)) return 1;
  }
  {
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    char marker[PATH_MAX];
    int n = 0;
    if (xdg && xdg[0] == '/')
      n = snprintf(marker, sizeof(marker), "%s/StarveJIT/reporting.disabled", xdg);
    else if (home && home[0])
      n = snprintf(marker, sizeof(marker), "%s/.config/StarveJIT/reporting.disabled", home);
    if (n > 0 && (size_t)n < sizeof(marker) && access(marker, F_OK) == 0)
      return 0;
  }
  return 1; /* Default ON */
}

#include "sj_telemetry_vm.h"

static void sj_telemetry_init_linux(int jit, int own_alloc, int auto_gc,
                                    uintptr_t pie_base, uintptr_t self_base,
                                    uintptr_t tramp_base, size_t tramp_size,
                                    const char *patches)
{
  pid_t pid = getpid();
  const char *tmp = getenv("TMPDIR");
  int fd;
  void *view;
  if (g_sj_telem) return;
  if (!tmp || !tmp[0]) tmp = "/tmp";
  int length = snprintf(g_sj_telem_path, sizeof(g_sj_telem_path),
                        "%s/starvejit_rt_%ld_XXXXXX", tmp, (long)pid);
  if (length <= 0 || (size_t)length >= sizeof(g_sj_telem_path)) {
    g_sj_telem_path[0] = 0;
    return;
  }
  /* A stale page from a previous PID owner must never block this launch. */
  fd = mkostemp(g_sj_telem_path, O_CLOEXEC);
  if (fd < 0) {
    g_sj_telem_path[0] = '\0';
    return;
  }
  if (ftruncate(fd, 4096) != 0) {
    close(fd);
    unlink(g_sj_telem_path);
    g_sj_telem_path[0] = '\0';
    return;
  }
  view = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  close(fd);
  if (view == MAP_FAILED) {
    unlink(g_sj_telem_path);
    g_sj_telem_path[0] = '\0';
    return;
  }
  memset(view, 0, 4096);
  g_sj_telem = (SJSharedTelemetry *)view;
  g_sj_telem->magic = SJ_TELEMETRY_MAGIC;
  g_sj_telem->version = SJ_TELEMETRY_VERSION;
  g_sj_telem->pid = (uint32_t)pid;
  g_sj_telem->is_client = 0u;
  g_sj_telem->jit_requested = jit ? 1u : 0u;
  g_sj_telem->own_alloc = own_alloc ? 1u : 0u;
  g_sj_telem->auto_gc = auto_gc ? 1u : 0u;
  g_sj_telem->exe_base = (uint64_t)pie_base;
  g_sj_telem->self_base = (uint64_t)self_base;
  sj_telemetry_copy_str(g_sj_telem->engine_version,
                        sizeof(g_sj_telem->engine_version), SJ_ENGINE_VERSION);
  sj_telemetry_copy_str(g_sj_telem->dst_build,
                        sizeof(g_sj_telem->dst_build), "765779");
  sj_telemetry_copy_str(g_sj_telem->active_patches,
                        sizeof(g_sj_telem->active_patches), patches);
  if (tramp_base && tramp_size)
    sj_telemetry_add_range(g_sj_telem, (uint64_t)tramp_base,
                           (uint64_t)tramp_size, SJ_RANGE_TRAMPOLINE);
  starvejit_set_code_range_hook(sj_telemetry_on_code_range);
}

/* The injector normally logs to stderr. Preserve its actual startup
 * summary in an anonymous file inherited only by the reporter. An explicit
 * STARVEJIT_DST_LOG remains persistent and may contain other processes. */
static FILE *sj_report_log_linux(void)
{
  const char *path = getenv("STARVEJIT_DST_LOG");
  uintptr_t trampoline;
  size_t used;
  const char *summary = sj_dst_opt_linux_summary(&trampoline, &used);
  FILE *log;
  sj_telemetry_add_range(g_sj_telem, trampoline, used, SJ_RANGE_TRAMPOLINE);
  if (path && *path) {
    int fd = open(path, O_WRONLY|O_APPEND|O_CREAT|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK, 0600);
    struct stat st;
    if (fd < 0) return NULL;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || !(log = fdopen(fd, "a"))) {
      close(fd);
      return NULL;
    }
    sj_telemetry_copy_str(g_sj_telem->starvejit_log_path, sizeof(g_sj_telem->starvejit_log_path), path);
  } else {
    log = tmpfile();
    if (!log) return NULL;
    /* A daemon may start with stdin, stdout or stderr closed. Keep the
     * inherited log clear of the descriptors redirected before exec. */
    if (fileno(log) <= STDERR_FILENO) {
      int fd = fcntl(fileno(log), F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
      fclose(log);
      if (fd < 0) return NULL;
      log = fdopen(fd, "w+");
      if (!log) { close(fd); return NULL; }
    } else if (fcntl(fileno(log), F_SETFD, FD_CLOEXEC) < 0) {
      fclose(log);
      return NULL;
    }
    snprintf(g_sj_telem->starvejit_log_path, sizeof(g_sj_telem->starvejit_log_path),
             "/proc/self/fd/%d", fileno(log));
  }
  fprintf(log, "[StarveJIT pid=%ld] Engine opts (Linux Server 765779): %s\n", (long)getpid(), summary);
  if (path && *path) { fclose(log); return NULL; }
  fflush(log);
  return log;
}

static int sj_clean_subdir_c(const char *raw, char *out, size_t out_cap)
{
  size_t len = 0;
  if (!raw || !out || out_cap < 2 || raw[0] == '-') {
    if (out && out_cap) out[0] = '\0';
    return 0;
  }
  while (*raw == '/' || *raw == '\\') raw++;
  while (raw[len]) len++;
  while (len > 0 && (raw[len - 1] == '/' || raw[len - 1] == '\\')) len--;
  if (!len || len >= out_cap) {
    out[0] = '\0';
    return 0;
  }
  for (size_t i = 0; i < len; i++) {
    if (raw[i] == '"' || (raw[i] == '.' && i + 1 < len && raw[i + 1] == '.')) {
      out[0] = '\0';
      return 0;
    }
    out[i] = (raw[i] == '\\') ? '/' : raw[i];
  }
  out[len] = '\0';
  return 1;
}

static int sj_resolve_server_log_linux(char *out, size_t out_sz)
{
  char buf[8192];
  const char *storage = NULL;
  const char *conf = "DoNotStarveTogether";
  const char *ownerdir_raw = NULL;
  const char *clouddir_raw = NULL;
  const char *cluster = "Cluster_1";
  const char *shard = "Master";
  char default_storage[PATH_MAX];
  char ownerdir[256], clouddir[256], probe[PATH_MAX];
  int has_owner, has_cloud;
  int fd = open("/proc/self/cmdline", O_RDONLY);
  ssize_t n = 0;
  if (fd >= 0) {
    n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
  }
  if (n > 0) {
    buf[n] = '\0';
    size_t pos = 0;
    const char *prev = NULL;
    while (pos < (size_t)n) {
      const char *arg = buf + pos;
      size_t len = strlen(arg);
      if (prev) {
        if (strcmp(prev, "-persistent_storage_root") == 0) storage = arg;
        else if (strcmp(prev, "-conf_dir") == 0) conf = arg;
        else if (strcmp(prev, "-ownerdir") == 0) ownerdir_raw = arg;
        else if (strcmp(prev, "-clouddir") == 0) clouddir_raw = arg;
        else if (strcmp(prev, "-cluster") == 0) cluster = arg;
        else if (strcmp(prev, "-shard") == 0) shard = arg;
        prev = NULL;
      } else if (strcmp(arg, "-persistent_storage_root") == 0 ||
                 strcmp(arg, "-conf_dir") == 0 ||
                 strcmp(arg, "-ownerdir") == 0 ||
                 strcmp(arg, "-clouddir") == 0 ||
                 strcmp(arg, "-cluster") == 0 ||
                 strcmp(arg, "-shard") == 0) {
        prev = arg;
      }
      pos += len + 1;
    }
  }
  if (!storage || !storage[0]) {
    const char *home = getenv("HOME");
    if (!home || !home[0]) return 0;
    snprintf(default_storage, sizeof(default_storage), "%s/.klei", home);
    storage = default_storage;
  }
  has_owner = sj_clean_subdir_c(ownerdir_raw, ownerdir, sizeof(ownerdir));
  has_cloud = sj_clean_subdir_c(clouddir_raw, clouddir, sizeof(clouddir));
  {
    int wr = has_owner
      ? snprintf(out, out_sz, "%s/%s/%s/%s/%s/server_log.txt",
                 storage, conf, ownerdir, cluster, shard)
      : snprintf(out, out_sz, "%s/%s/%s/%s/server_log.txt",
                 storage, conf, cluster, shard);
    if (has_cloud && (wr <= 0 || (size_t)wr >= out_sz || access(out, F_OK) != 0)) {
      int m = snprintf(probe, sizeof(probe), "%s/%s/%s/CloudSaves/%s/%s/server_log.txt",
                       storage, conf, clouddir, cluster, shard);
      if (m > 0 && (size_t)m < sizeof(probe) && (size_t)m < out_sz && access(probe, F_OK) == 0) {
        memcpy(out, probe, (size_t)m + 1);
        return 1;
      }
      if (!has_owner) {
        m = snprintf(probe, sizeof(probe), "%s/%s/%s/%s/%s/server_log.txt",
                     storage, conf, clouddir, cluster, shard);
        if (m > 0 && (size_t)m < sizeof(probe) && (size_t)m < out_sz && access(probe, F_OK) == 0) {
          memcpy(out, probe, (size_t)m + 1);
          return 1;
        }
      }
    }
    return wr > 0 && (size_t)wr < out_sz;
  }
}

static int sj_find_reporter_bin_linux(char *out, size_t out_sz)
{
  Dl_info dli;
  char base_dir[PATH_MAX];
  char *slash;
  const char *cands[3];
  if (!dladdr((const void *)sj_find_reporter_bin_linux, &dli) || !dli.dli_fname)
    return 0;
  if (!realpath(dli.dli_fname, base_dir)) {
    strncpy(base_dir, dli.dli_fname, sizeof(base_dir) - 1);
    base_dir[sizeof(base_dir) - 1] = '\0';
  }
  slash = strrchr(base_dir, '/');
  if (!slash) return 0;
  *slash = '\0';

  cands[0] = "StarveJIT/starvejit-reporter";
  cands[1] = "starvejit-reporter";
  cands[2] = "../bin/starvejit-reporter";
  for (int i = 0; i < 3; i++) {
    int wr = snprintf(out, out_sz, "%s/%s", base_dir, cands[i]);
    if (wr > 0 && (size_t)wr < out_sz && access(out, X_OK) == 0)
      return 1;
  }
  return 0;
}

#ifndef CLOSE_RANGE_CLOEXEC
#define CLOSE_RANGE_CLOEXEC (1U << 2)
#endif

static void sj_cloexec_inherited_fds_linux(int keep_fd)
{
  /* Async-signal-safe: runs in forked grandchild of a multithreaded host. */
#if defined(SYS_close_range)
  if (syscall(SYS_close_range, 3u, ~0u, CLOSE_RANGE_CLOEXEC) == 0) {
    if (keep_fd > STDERR_FILENO) fcntl(keep_fd, F_SETFD, 0);
    return;
  }
#endif
#if defined(SYS_getdents64)
  {
    int dfd = open("/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) {
      char buf[4096];
      for (;;) {
        long nread = syscall(SYS_getdents64, dfd, buf, sizeof(buf));
        long pos = 0;
        if (nread <= 0) break;
        while (pos < nread) {
          unsigned short reclen;
          const char *name;
          int fd = 0;
          int valid = 1;
          /* struct linux_dirent64: d_ino(8), d_off(8), d_reclen(2), d_type(1), d_name[] */
          memcpy(&reclen, buf + pos + 16, sizeof(reclen));
          if (reclen < 20 || pos + reclen > nread) break;
          name = buf + pos + 19;
          if (name[0] < '0' || name[0] > '9') {
            valid = 0;
          } else {
            for (const char *p = name; *p; ++p) {
              if (*p < '0' || *p > '9' || fd > 100000000) { valid = 0; break; }
              fd = fd * 10 + (*p - '0');
            }
          }
          if (valid && fd > STDERR_FILENO && fd != dfd && fd != keep_fd)
            fcntl(fd, F_SETFD, FD_CLOEXEC);
          pos += reclen;
        }
      }
      close(dfd);
      if (keep_fd > STDERR_FILENO) fcntl(keep_fd, F_SETFD, 0);
      return;
    }
  }
#endif
  {
    long max_fd = sysconf(_SC_OPEN_MAX);
    if (max_fd < 0 || max_fd > 65536) max_fd = 65536;
    for (int fd = STDERR_FILENO + 1; fd < (int)max_fd; ++fd) {
      if (fd != keep_fd) fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
    if (keep_fd > STDERR_FILENO) fcntl(keep_fd, F_SETFD, 0);
  }
}

static void sj_report_start_linux(int jit, int own_alloc, int auto_gc,
                                  uintptr_t pie_base, uintptr_t tramp_base,
                                  size_t tramp_size, const char *patches)
{
  static volatile int started = 0;
  char reporter_bin[PATH_MAX];
  char log_path[PATH_MAX];
  char pid_str[32];
  Dl_info dli;
  uintptr_t self_base = 0;

  if (__sync_lock_test_and_set(&started, 1)) {
    if (g_sj_telem) g_sj_telem->lua_states_created++;
    return;
  }
  if (!sj_report_is_enabled_linux()) return;
  if (!sj_find_reporter_bin_linux(reporter_bin, sizeof(reporter_bin))) return;
  if (!sj_resolve_server_log_linux(log_path, sizeof(log_path))) return;

  if (dladdr((const void *)sj_report_start_linux, &dli) && dli.dli_fbase)
    self_base = (uintptr_t)dli.dli_fbase;

  sj_telemetry_init_linux(jit, own_alloc, auto_gc,
                          pie_base, self_base, tramp_base, tramp_size, patches);
  FILE *session_log = g_sj_telem ? sj_report_log_linux() : NULL;
  int log_fd = session_log ? fileno(session_log) : -1;
  if (g_sj_telem) g_sj_telem->lua_states_created = 1;
  snprintf(pid_str, sizeof(pid_str), "%ld", (long)getpid());

  /* Double-fork so the reporter is reparented to init and never creates zombies
     or interferes with DST's child process handling. */
  /* Prepare the environment before forking a multithreaded process. */
  size_t count = 0, keep = 0;
  while (environ[count]) ++count;
  char **env = (char **)calloc(count + 1, sizeof(*env));
  if (env) {
    for (size_t i = 0; i < count; ++i)
      if (strncmp(environ[i], "LD_PRELOAD=", 11)) env[keep++] = environ[i];
  }
  pid_t p1 = env ? fork() : -1;
  if (p1 == 0) {
    pid_t p2 = fork();
    if (p2 == 0) {
      int devnull;
      setsid();
      devnull = open("/dev/null", O_RDWR);
      if (devnull >= 0) {
        if (devnull != STDIN_FILENO)  dup2(devnull, STDIN_FILENO);
        if (devnull != STDOUT_FILENO) dup2(devnull, STDOUT_FILENO);
        if (devnull != STDERR_FILENO) dup2(devnull, STDERR_FILENO);
        if (devnull > STDERR_FILENO)  close(devnull);
      }
      sj_cloexec_inherited_fds_linux(log_fd);
      {
        char *argv[8];
        int argc = 0;
        argv[argc++] = reporter_bin;
        argv[argc++] = (char *)"--watch";
        argv[argc++] = pid_str;
        argv[argc++] = log_path;
        argv[argc++] = (char *)"server";
        argv[argc++] = (char *)(jit ? "on" : "off");
        if (g_sj_telem_path[0])
          argv[argc++] = g_sj_telem_path;
        argv[argc] = NULL;
        execve(reporter_bin, argv, env);
      }
      if (g_sj_telem_path[0]) unlink(g_sj_telem_path);
      _exit(127);
    }
    if (p2 < 0 && g_sj_telem_path[0]) unlink(g_sj_telem_path);
    _exit(0);
  } else if (p1 > 0) {
    int st = 0;
    while (waitpid(p1, &st, 0) < 0 && errno == EINTR) {}
    if (log_fd >= 0) {
      int dup_fd = fcntl(log_fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
      if (dup_fd >= 0) {
        int fl = fcntl(dup_fd, F_GETFL, 0);
        if (fl >= 0) fcntl(dup_fd, F_SETFL, fl | O_APPEND);
        g_sj_session_log_fd = dup_fd;
      }
    }
  } else if (g_sj_telem_path[0]) unlink(g_sj_telem_path);
  free(env);
  if (session_log) fclose(session_log);
}

#endif /* SJ_REPORTER_LINUX_H */
