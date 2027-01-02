// learn_build on an eboot, as the patcher calls it: prints where the build came from (known, learned) and its table.
//   builds_test DATA_DIR VERSION EBOOT     (tests/builds_test.py)
//   builds_test --find EBOOT -             the finder alone, without the known tables
#include "../src/hs.h"
#include "../src/builds.h"
#include "../src/diag.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

hs_config_t g_cfg;
static const char *g_version, *g_eboot;

bool diag_eboot(const char *title, char *out, size_t n) { snprintf(out, n, "%s", g_eboot); return *g_eboot; }
void diag_game_version(const char *title, char *out, size_t n) { snprintf(out, n, "%s", g_version); }
void log_msg(int level, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  fputc('\n', stderr);
  va_end(ap);
}

static void print_table(const build_t *b) {
  printf("%#lx %#lx %#lx %#lx %#lx %#lx %#lx", (long)b->scheme, (long)b->auth_host, (long)b->domain_def, (long)b->domain_var,
         (long)b->stub_area, (long)b->hsm_state, (long)b->state_names);
  for (int i = 0; i < NHOOKS; i++) printf(" %#lx", (long)b->got[i]);
  printf(" %d %d %#lx %#lx %#lx %#x %#x\n", b->nstates, b->stub_len, (long)b->check_got, (long)b->np_cb, (long)b->np_obj,
         b->np_user, b->np_signed);
}

int main(int argc, char **argv) {
  if (argc != 4) return 2;
  if (!strcmp(argv[1], "--find")) {
    image_t im;
    build_t f;
    char    w[160] = "";
    if (!image_open(&im, argv[2], w, sizeof(w)) || !find_build(&im, &f, w, sizeof(w))) { printf("no: %s\n", w); return 1; }
    print_table(&f);
    return 0;
  }
  snprintf(g_cfg.data_dir, sizeof(g_cfg.data_dir), "%s", argv[1]);
  g_version = argv[2];
  g_eboot = argv[3];
  builds_load();
  char why[160] = "";
  const build_t *b = learn_build(why, sizeof(why));
  if (!b) { printf("no: %s\n", why); return 1; }
  printf("%s %s ", build_is_known(b) ? "known" : "learned", b->version);
  print_table(b);
  return 0;
}
