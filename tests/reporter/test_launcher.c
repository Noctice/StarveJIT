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
    struct stat st;
    char line[512];
    FILE *f = fopen(argv[6], "rb");
    assert(f && !fstat(fileno(f), &st));
    assert((st.st_mode & 0777) == 0600 && st.st_size == 4096);
    assert(fread(&page, sizeof(page), 1, f) == 1);
    fclose(f);
    assert(page.pid == strtoul(argv[2], NULL, 10));
    assert(page.magic == SJ_TELEMETRY_MAGIC && !getenv("LD_PRELOAD"));
    f = fopen(page.starvejit_log_path, "r");
    assert(f && fgets(line, sizeof(line), f) && strstr(line, "fixture patches"));
    fclose(f);
    puts("LAUNCHER_OK");
    return 0;
  }
  if (argc != 2) return 2;
  if (!strcmp(argv[1], "stale")) {
    char old[PATH_MAX];
    snprintf(old, sizeof(old), "%s/starvejit_rt_%ld.bin", getenv("TMPDIR"), (long)getpid());
    int fd = open(old, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && write(fd, "stale", 5) == 5);
    close(fd);
  }
  close(STDIN_FILENO);
  sj_report_start_linux(1, 1, 0, 0, 0, 0, "test");
  return g_sj_telem ? 0 : 3;
}
