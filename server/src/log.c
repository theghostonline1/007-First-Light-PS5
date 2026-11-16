#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "hs.h"
#include "diag.h"

#define LOG_ROTATE_BYTES (4 * 1024 * 1024)

static FILE           *g_log;
static char            g_path[600];
static int             g_level = LOG_INFO;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static const char *const LEVEL_NAMES[] = {"DEBUG", "INFO ", "WARN ", "ERROR"};

// server.log -> .1 -> .2: the two before it are kept, so a report has the run before a crash too.
static void rotate(void) {
  char one[640], two[640];
  snprintf(one, sizeof(one), "%s.1", g_path);
  snprintf(two, sizeof(two), "%s.2", g_path);
  rename(one, two);
  rename(g_path, one);
}

void log_open(const char *path, int level) {
  g_level = level;
  snprintf(g_path, sizeof(g_path), "%s", path);
  struct stat st;
  if (stat(path, &st) == 0 && st.st_size > LOG_ROTATE_BYTES) rotate();
  g_log = fopen(path, "a");
  if (!g_log) fprintf(stderr, "log: cannot open %s, logging to stdout only\n", path);
}

void log_msg(int level, const char *fmt, ...) {
  if (level < g_level) return;
  char stamp[32];
  iso8601_now(stamp, sizeof(stamp));
  char msg[2048];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);

  pthread_mutex_lock(&g_lock);
  printf("[%s] %s %s\n", HS_NAME, LEVEL_NAMES[level], msg);
  fflush(stdout);
  if (g_log) {
    fprintf(g_log, "%s %s %s\n", stamp, LEVEL_NAMES[level], msg);
    fflush(g_log);
    // The size is checked on every line, not only at start (B6: 88 MB of debug lines in 3 days).
    if (ftell(g_log) > LOG_ROTATE_BYTES) {
      fclose(g_log);
      rotate();
      g_log = fopen(g_path, "a");
    }
  }
  diag_log_line(stamp, LEVEL_NAMES[level], msg);
  pthread_mutex_unlock(&g_lock);
}

#ifdef __PROSPERO__
typedef struct {
  char unused[45];
  char message[3075];
} notify_request_t;

int sceKernelSendNotificationRequest(int device, notify_request_t *req, size_t size, int blocking);

void notify(const char *fmt, ...) {
  notify_request_t req;
  memset(&req, 0, sizeof(req));
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(req.message, sizeof(req.message), fmt, ap);
  va_end(ap);
  LOGI("notify: %s", req.message);
  sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}
#else
void notify(const char *fmt, ...) {
  char msg[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);
  LOGI("notify: %s", msg);
}
#endif
