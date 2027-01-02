// Minimal macOS destructor dylib recording exact process-wide hardware
// instruction and cycle counts via proc_pid_rusage (RUSAGE_INFO_V6 when
// available, falling back to RUSAGE_INFO_V4).
// Build: clang -dynamiclib -O2 tools/bbtool/native/ri_mac.c -o build/libbb_ri.dylib
// Usage: BB_RI_OUT=/path/to/out DYLD_INSERT_LIBRARIES=build/libbb_ri.dylib ./prog
#ifdef __APPLE__
#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

__attribute__((destructor)) static void bb_dump_rusage_info(void) {
  const char *path = getenv("BB_RI_OUT");
  if (!path || !path[0]) return;
  char buf[160];
  int n = 0;
#ifdef RUSAGE_INFO_V6
  struct rusage_info_v6 ri6 = {0};
  if (proc_pid_rusage(getpid(), RUSAGE_INFO_V6, (rusage_info_t *)&ri6) == 0) {
    n = snprintf(buf, sizeof(buf), "%llu %llu %llu %llu %llu\n",
                 (unsigned long long)ri6.ri_instructions,
                 (unsigned long long)ri6.ri_cycles,
                 (unsigned long long)ri6.ri_user_ptime,
                 (unsigned long long)ri6.ri_pinstructions,
                 (unsigned long long)ri6.ri_pcycles);
  } else {
    struct rusage_info_v4 ri4 = {0};
    if (proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t *)&ri4) != 0) return;
    n = snprintf(buf, sizeof(buf), "%llu %llu\n",
                 (unsigned long long)ri4.ri_instructions,
                 (unsigned long long)ri4.ri_cycles);
  }
#else
  struct rusage_info_v4 ri = {0};
  if (proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t *)&ri) != 0) return;
  n = snprintf(buf, sizeof(buf), "%llu %llu\n",
               (unsigned long long)ri.ri_instructions,
               (unsigned long long)ri.ri_cycles);
#endif
  if (n <= 0 || n >= (int)sizeof(buf)) return;
  int fd = -1;
  do {
    fd = open(path, O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
  } while (fd < 0 && errno == EINTR);
  if (fd < 0) return;
  struct stat st;
  if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid() || st.st_nlink != 1) {
    close(fd);
    return;
  }
  int tr = -1;
  do {
    tr = ftruncate(fd, 0);
  } while (tr < 0 && errno == EINTR);
  if (tr == 0) {
    size_t off = 0;
    size_t len = (size_t)n;
    while (off < len) {
      ssize_t w = write(fd, buf + off, len - off);
      if (w > 0) {
        off += (size_t)w;
      } else if (w < 0 && errno == EINTR) {
        continue;
      } else {
        break;
      }
    }
  }
  close(fd);
}
#endif
