/* Exercise the actual Linux double-fork/exec path. This test executable also
 * acts as the reporter in a private directory. It never contacts a server. */
#define _GNU_SOURCE
#include "sj_reporter_linux.h"
#include <assert.h>

const char *sj_dst_opt_linux_summary(uintptr_t *base, size_t *used)
{
  *base = *used = 0;
  return "fixture patches";
}

int main(int argc, char **argv)
{
  if (argc == 7 && !strcmp(argv[1], "--watch")) {
    SJSharedTelemetry page;
    struct stat st, dn, io_st;
    char line[512];
    const char *extra_str = getenv("SJ_TEST_EXTRA_FD");
    const char *marker = getenv("SJ_TEST_MARKER");
    FILE *f = fopen(argv[6], "rb");
    assert(f && !fstat(fileno(f), &st));
    assert((st.st_mode & 0777) == 0600 && st.st_size == 4096);
    assert(fread(&page, sizeof(page), 1, f) == 1);
    fclose(f);
    assert(page.pid == strtoul(argv[2], NULL, 10));
    assert(page.magic == SJ_TELEMETRY_MAGIC && !getenv("LD_PRELOAD"));
    assert(stat("/dev/null", &dn) == 0);
    assert(fstat(STDIN_FILENO, &io_st) == 0 && io_st.st_dev == dn.st_dev && io_st.st_ino == dn.st_ino);
    assert(fstat(STDOUT_FILENO, &io_st) == 0 && io_st.st_dev == dn.st_dev && io_st.st_ino == dn.st_ino);
    assert(fstat(STDERR_FILENO, &io_st) == 0 && io_st.st_dev == dn.st_dev && io_st.st_ino == dn.st_ino);
    if (extra_str && extra_str[0]) {
      int extra_fd = atoi(extra_str);
      assert(extra_fd > STDERR_FILENO);
      assert(fcntl(extra_fd, F_GETFD) == -1 && errno == EBADF);
    }
    f = fopen(page.starvejit_log_path, "r");
    assert(f && fgets(line, sizeof(line), f) && strstr(line, "fixture patches"));
    fclose(f);
    if (marker && marker[0]) {
      char tmp[PATH_MAX + 16];
      int wr = snprintf(tmp, sizeof(tmp), "%s.tmp", marker);
      assert(wr > 0 && (size_t)wr < sizeof(tmp));
      f = fopen(tmp, "w");
      assert(f != NULL);
      fputs("OK\n", f);
      fclose(f);
      assert(rename(tmp, marker) == 0);
    }
    return 0;
  }
  if (argc != 2) return 2;
  {
    int pfd[2];
    char marker[PATH_MAX], fd_str[32], buf[16];
    int waited;
    assert(pipe(pfd) == 0);
    snprintf(fd_str, sizeof(fd_str), "%d", pfd[1]);
    snprintf(marker, sizeof(marker), "%s/launcher_ok_%ld", getenv("TMPDIR"), (long)getpid());
    assert(setenv("SJ_TEST_EXTRA_FD", fd_str, 1) == 0);
    assert(setenv("SJ_TEST_MARKER", marker, 1) == 0);
    if (!strcmp(argv[1], "stale")) {
      char old[PATH_MAX];
      snprintf(old, sizeof(old), "%s/starvejit_rt_%ld.bin", getenv("TMPDIR"), (long)getpid());
      int fd = open(old, O_WRONLY | O_CREAT | O_EXCL, 0600);
      assert(fd >= 0 && write(fd, "stale", 5) == 5);
      close(fd);
    }
    close(STDIN_FILENO);
    sj_report_start_linux(1, 1, 0, 0, 0, 0, "test");
    close(pfd[1]);
    assert(read(pfd[0], buf, sizeof(buf)) == 0);
    close(pfd[0]);
    for (waited = 0; waited < 500 && access(marker, F_OK) != 0; ++waited)
      usleep(10000);
    assert(access(marker, F_OK) == 0);
    unlink(marker);
    puts("LAUNCHER_OK");
  }
  return g_sj_telem ? 0 : 3;
}
