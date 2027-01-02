// The game builds the patcher knows, and the ones it learned from a dump's eboot.bin.
#include "hs.h"
#include "builds.h"
#include "diag.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The builds checked by hand, from tools/build_table.py on the decrypted eboot. Any other build's addresses are worked
// out on the console from the dump's own eboot.bin (learn_build).
const build_t build_known[] = {
    // 01.000.000 (disc), eboot sha256 3b8eca7a...6a00f7; text ends at 0x3b950bc, 12100 bytes of padding.
    {"01.000.000", 0x40891a6, 0x4047761, 0x4060cfd, 0x7b90028, 0x3b950c0, 0x7b9c0f8, 0x4246de0,
     {0x44faad0, 0x44faad8, 0x44fab08, 0x44faf48, 0x44faf78, 0x44faf30, 0x44faae8, 0x44faaf0, 0x44fab00, 0x44faaf8}, 40, 12096,
     0x44fa3f8, 0x165e120, 0x7b9c500, 0x2f0, 0x300},
    // 01.018.000 (FSELF dump, tools/fself_to_elf.py), eboot sha256 c0c3ffb5...89fb69eb; text ends at 0x3e6ec1c,
    // 5092 bytes of padding. SetHSMState has no name string here (build_table.py matches its code instead).
    {"01.018.000", 0x4343298, 0x4300349, 0x4319f87, 0x832da68, 0x3e6ec20, 0x833b738, 0x44fff98,
     {0x47e9860, 0x47e9868, 0x47e9898, 0x47e9cc8, 0x47e9cf8, 0x47e9cb0, 0x47e9878, 0x47e9880, 0x47e9890, 0x47e9888}, 40, 5088,
     0x47e91d0, 0x1362540, 0x833bb40, 0x2f0, 0x300},
    // 01.026.000 (from an installed package, PS5 SELF), eboot sha256 f71ee35e...66b3c38a; text ends at 0x3ff2d5c, 4772 bytes of
    // padding. Found by find_build on the console and on a computer, the state variable checked in SetHSMState (0xa793f0).
    {"01.026.000", 0x45066c9, 0x44c13e3, 0x44dbfb4, 0x860caa8, 0x3ff2d60, 0x861bb38, 0x46d92e8,
     {0x49d0d10, 0x49d0d18, 0x49d0d48, 0x49d1180, 0x49d11b0, 0x49d1168, 0x49d0d28, 0x49d0d30, 0x49d0d40, 0x49d0d38}, 40, 4768,
     0x49d0680, 0x15c8b70, 0x861bf40, 0x2f0, 0x300},
};
const size_t  build_nknown = sizeof(build_known) / sizeof(build_known[0]);

bool build_is_known(const build_t *b) { return b >= build_known && b < build_known + build_nknown; }

// A build found on the console: its addresses, and the eboot.bin they belong to.
#define MAX_FOUND 16
static struct { build_t b; uint64_t id; char version[16]; } g_found[MAX_FOUND];
static int g_nfound;

static const char *found_path(char *out, size_t n) {
  snprintf(out, n, "%s/builds.json", g_cfg.data_dir);
  return out;
}

void builds_load(void) {
  char p[400];
  json_t *l = json_load_file(found_path(p, sizeof(p)), 0, NULL), *o;
  size_t i;
  json_array_foreach(l, i, o) {
    json_int_t v[7], np[5], got[NHOOKS];
    const char *id, *ver;
    json_t *g;
    int nstates, stub_len;
    if (g_nfound == MAX_FOUND ||
        json_unpack(o, "{s:s, s:s, s:[IIIIIII], s:o, s:i, s:i, s:[IIIII]}", "eboot", &id, "version", &ver, "at", &v[0], &v[1], &v[2], &v[3],
                    &v[4], &v[5], &v[6], "got", &g, "states", &nstates, "stub", &stub_len, "np", &np[0], &np[1], &np[2], &np[3], &np[4]) ||  // 0.5.0 had no "np": found again
        json_array_size(g) != NHOOKS)
      continue;
    bool ok = stub_len >= 0 && nstates >= 0 && nstates <= 128;
    for (int k = 0; k < NHOOKS; k++) ok = ok && (got[k] = json_integer_value(json_array_get(g, (size_t)k))) > 0;
    for (int k = 0; k < 5; k++) ok = ok && v[k] > 0;
    if (!ok) continue;
    build_t b = {.scheme = v[0], .auth_host = v[1], .domain_def = v[2], .domain_var = v[3], .stub_area = v[4], .hsm_state = v[5],
                 .state_names = v[6], .nstates = nstates, .stub_len = stub_len, .check_got = np[0], .np_cb = np[1], .np_obj = np[2],
                 .np_user = (int)np[3], .np_signed = (int)np[4]};
    for (int k = 0; k < NHOOKS; k++) b.got[k] = (intptr_t)got[k];
    snprintf(g_found[g_nfound].version, sizeof(g_found[0].version), "%s", ver);
    b.version = g_found[g_nfound].version;
    g_found[g_nfound].id = strtoull(id, NULL, 16);
    g_found[g_nfound++].b = b;
  }
  json_decref(l);
}

static void found_save(void) {
  json_t *l = json_array();
  for (int i = 0; i < g_nfound; i++) {
    const build_t *b = &g_found[i].b;
    char id[20];
    snprintf(id, sizeof(id), "%016llx", (unsigned long long)g_found[i].id);
    json_t *got = json_array();
    for (int k = 0; k < NHOOKS; k++) json_array_append_new(got, json_integer(b->got[k]));
    json_array_append_new(l, json_pack("{s:s, s:s, s:[IIIIIII], s:o, s:i, s:i, s:[IIIII]}", "eboot", id, "version", b->version, "at",
                                       (json_int_t)b->scheme, (json_int_t)b->auth_host, (json_int_t)b->domain_def,
                                       (json_int_t)b->domain_var, (json_int_t)b->stub_area, (json_int_t)b->hsm_state,
                                       (json_int_t)b->state_names, "got", got, "states", b->nstates, "stub", b->stub_len, "np",
                                       (json_int_t)b->check_got, (json_int_t)b->np_cb, (json_int_t)b->np_obj, (json_int_t)b->np_user,
                                       (json_int_t)b->np_signed));
  }
  char p[400], tmp[410];
  snprintf(tmp, sizeof(tmp), "%s.tmp", found_path(p, sizeof(p)));
  if (json_dump_file(l, tmp, JSON_INDENT(1)) || rename(tmp, p)) LOGW("patcher: cannot write %s", p);
  json_decref(l);
}

// Whether the eboot.bin has a build's three strings where its table says.
static bool build_fits(const image_t *im, const build_t *b) {
  const struct { intptr_t va; const char *s; } at[3] = {
      {b->scheme, "https://{0}"}, {b->auth_host, "https://auth.hitman.io"}, {b->domain_def, DOMAIN_DEFAULT}};
  for (int k = 0; k < 3; k++) {
    char cur[32];
    size_t n = strlen(at[k].s) + 1;
    if (image_read(im, (uint64_t)at[k].va, cur, n) || memcmp(cur, at[k].s, n)) return false;
  }
  return true;
}

const build_t *learn_build(char *why, size_t why_n) {
  char path[700];
  image_t im;
  if (!diag_eboot(g_cfg.title_id, path, sizeof(path))) {
    snprintf(why, why_n, "the game's eboot.bin isn't there");
    return NULL;
  }
  if (!image_open(&im, path, why, why_n)) return NULL;
  const build_t *b = NULL;
  for (int i = 0; i < g_nfound && !b; i++)
    if (g_found[i].id == im.id && build_fits(&im, &g_found[i].b)) b = &g_found[i].b;
  for (size_t i = 0; i < build_nknown && !b; i++)
    if (build_fits(&im, &build_known[i])) b = &build_known[i];
  build_t f;
  if (!b && find_build(&im, &f, why, why_n)) {
    if (g_nfound == MAX_FOUND) memmove(&g_found[0], &g_found[1], (size_t)--g_nfound * sizeof(g_found[0]));
    g_found[g_nfound].b = f;
    g_found[g_nfound].id = im.id;
    diag_game_version(g_cfg.title_id, g_found[g_nfound].version, sizeof(g_found[0].version));
    g_nfound++;
    for (int i = 0; i < g_nfound; i++) g_found[i].b.version = g_found[i].version;
    b = &g_found[g_nfound - 1].b;
    LOGI("patcher: game version %s is new to this server, its addresses were found in its eboot.bin", b->version);
    found_save();
  }
  image_close(&im);
  return b;
}
