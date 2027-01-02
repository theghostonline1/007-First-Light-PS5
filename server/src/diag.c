// Diagnostics for the server's console app and its problem reports. The same file is in the HITMAN,
// 007 and GT7 servers.
//
// A player's report alone has to show why something failed, so a fix never needs a second round trip
// (research: theghostonline research/server-apps/ERRORS-AND-LOGS.md). This keeps what that takes and
// serves it to the console only:
//   GET  /__status    JSON: this payload (version, uptime, firmware, its ELF in Payload Manager with
//                     size and sha256), the data folder with sizes (empty files named), the game the
//                     patcher found (title, version, region, where its files are mounted from, the
//                     eboot's sha256, dump or package), the patcher's timeline and per-site results,
//                     warnings, game-specific state, the last requests (non-2xx bodies kept) and log
//                     lines, the loader's kernel lines and what the kernel said when the game ended.
//   GET  /__log       server.log's tail (?which=previous for server.log.1, ?tail=bytes)
//   GET  /__file      a file under the data folder (?name=relative path, ?tail=bytes)
//   GET  /__eboot     a part of the game's eboot.bin as base64 (?title=, ?offset=, ?bytes= up to 768 KiB): the
//                     app sends it on to the log site, which asks for an eboot it doesn't have yet, so a
//                     new game version can be ported from it. X-File-Size: the whole file's bytes.
//   GET  /__klog      the kernel's message buffer
//   POST /__launch    starts a game (?title=, ?wait=ms first): the app's Start game.
// On the Mac, console paths are read under $DIAG_ROOT, so the tests can stand in for the console.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#if defined(__PROSPERO__)
#include <sys/sysctl.h>
#include <ps5/kernel.h>
#endif

#include "diag.h"

#define LINES 160      // log lines kept for /__status
#define LINE_LEN 360
#define REQS 50        // requests kept
#define PHASES 80      // timeline entries kept
#define SITES 64
#define WARNS 24
#define KEYS 32
#define END_LINES 120  // kernel lines kept about the game's end
#define KEEP_CRASHES 6
#define TAIL_MAX (1024 * 1024)

static pthread_mutex_t g_dl = PTHREAD_MUTEX_INITIALIZER;

static char g_name[64], g_version[32], g_data[512], g_log[600], g_slots[256], g_titles[256];
static int64_t g_started;

static char     g_lines[LINES][LINE_LEN];
static unsigned g_nlines;

typedef struct {
  char   at[32], peer[48], method[12], path[240];
  int    status;
  long   ms;
  size_t bytes;
  char   body[204];
} req_t;
static req_t    g_reqs[REQS];
static unsigned g_nreqs;

typedef struct { char at[32], text[240]; } phase_t;
static phase_t  g_phases[PHASES];
static unsigned g_nphases;

typedef struct { char name[72], result[200]; } site_t;
static site_t g_sites[SITES];
static int    g_nsites;

static char g_warns[WARNS][240];
static int  g_nwarns;

typedef struct { char key[48]; json_t *value; } kv_t;
static kv_t g_keys[KEYS];
static int  g_nkeys;

typedef struct {
  pid_t   pid;
  char    title[16], seen_at[32], gone_at[32];
  json_t *info;    // filled by the info thread
  json_t *end;     // the kernel's lines about the game's end
  char    crash_file[96];
  bool    crashed;
} game_t;
static game_t g_game;
static json_t *g_payloads;  // this payload's ELFs in Payload Manager, hashed once at start

// ---------------------------------------------------------------- small helpers

static void stamp_now(char *out, size_t n) { iso8601_now(out, n); }

static void copy_clean(char *dst, size_t n, const char *src, size_t len) {
  size_t o = 0;
  for (size_t i = 0; src && i < len && o + 1 < n; i++) {
    unsigned char c = (unsigned char)src[i];
    dst[o++] = (c >= 32 && c < 127) ? (char)c : (c == '\n' || c == '\r' || c == '\t') ? ' ' : '.';
  }
  dst[o] = 0;
}

const char *diag_path(const char *p, char *out, size_t n) {
#if defined(__PROSPERO__)
  snprintf(out, n, "%s", p);
#else
  const char *root = getenv("DIAG_ROOT");
  snprintf(out, n, "%s%s", root && root[0] ? root : "/nonexistent-console", p);
#endif
  return out;
}

static bool valid_title(const char *t) {
  if (!t || strlen(t) != 9) return false;
  for (int i = 0; i < 4; i++) if (t[i] < 'A' || t[i] > 'Z') return false;
  for (int i = 4; i < 9; i++) if (t[i] < '0' || t[i] > '9') return false;
  return true;
}

static char *read_file(const char *path, size_t max_tail, size_t *len_out, long long *size_out) {
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END);
  long long size = ftell(f);
  if (size < 0) size = 0;
  long long from = max_tail && (unsigned long long)size > max_tail ? size - (long long)max_tail : 0;
  fseek(f, (long)from, SEEK_SET);
  size_t want = (size_t)(size - from);
  char *buf = malloc(want + 1);
  size_t got = buf ? fread(buf, 1, want, f) : 0;
  fclose(f);
  if (!buf) return NULL;
  buf[got] = 0;
  if (len_out) *len_out = got;
  if (size_out) *size_out = size;
  return buf;
}

// ---------------------------------------------------------------- SHA-256 (FIPS 180-4)

typedef struct { uint32_t h[8]; uint64_t len; uint8_t buf[64]; size_t n; } sha_t;

static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(uint32_t h[8], const uint8_t *p) {
  uint32_t w[64];
  for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
  for (int i = 16; i < 64; i++) {
    uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
    uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
  for (int i = 0; i < 64; i++) {
    uint32_t t1 = k + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
    uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
    k = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
  }
  h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += k;
}

static void sha_init(sha_t *s) {
  static const uint32_t H0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  memcpy(s->h, H0, sizeof(H0));
  s->len = 0;
  s->n = 0;
}

static void sha_update(sha_t *s, const uint8_t *p, size_t n) {
  s->len += n;
  while (n) {
    size_t take = 64 - s->n < n ? 64 - s->n : n;
    memcpy(s->buf + s->n, p, take);
    s->n += take; p += take; n -= take;
    if (s->n == 64) { sha_block(s->h, s->buf); s->n = 0; }
  }
}

static void sha_hex(sha_t *s, char out[65]) {
  uint64_t bits = s->len * 8;
  uint8_t pad = 0x80, zero = 0, len[8];
  sha_update(s, &pad, 1);
  while (s->n != 56) sha_update(s, &zero, 1);
  for (int i = 0; i < 8; i++) len[i] = (uint8_t)(bits >> (56 - 8 * i));
  sha_update(s, len, 8);
  for (int i = 0; i < 8; i++) snprintf(out + 8 * i, 9, "%08x", s->h[i]);
}

// sha256 of a file; false when it can't be read.
static bool sha256_file(const char *path, char out[65], long long *size) {
  int fd = open(path, O_RDONLY);
  if (fd < 0) return false;
  sha_t s;
  sha_init(&s);
  enum { CHUNK = 256 * 1024 };
  uint8_t *buf = malloc(CHUNK);
  if (!buf) { close(fd); return false; }
  long long total = 0;
  for (;;) {
    ssize_t got = read(fd, buf, CHUNK);
    if (got < 0) { if (errno == EINTR) continue; free(buf); close(fd); return false; }
    if (got == 0) break;
    sha_update(&s, buf, (size_t)got);
    total += got;
  }
  free(buf);
  close(fd);
  sha_hex(&s, out);
  if (size) *size = total;
  return true;
}

// ---------------------------------------------------------------- the rings

static void diag_warn_locked(const char *text);

void diag_log_line(const char *stamp, const char *level, const char *msg) {
  pthread_mutex_lock(&g_dl);
  snprintf(g_lines[g_nlines % LINES], LINE_LEN, "%s %s %s", stamp, level, msg);
  g_nlines++;
  // Every ERROR line is a warning in the app too (H10: a hook that keeps failing).
  if (!strncmp(level, "ERROR", 5)) diag_warn_locked(msg);
  pthread_mutex_unlock(&g_dl);
}

void diag_request(const char *peer, const char *method, const char *path, const char *query, int status,
                  long ms, size_t bytes, const char *body, size_t body_len) {
  // The app's own polling would push the game's requests out of the ring.
  if (path && !strncmp(path, "/__", 3)) return;
  if (path && !strcmp(path, "/healthz")) return;
  pthread_mutex_lock(&g_dl);
  req_t *r = &g_reqs[g_nreqs % REQS];
  memset(r, 0, sizeof(*r));
  stamp_now(r->at, sizeof(r->at));
  snprintf(r->peer, sizeof(r->peer), "%s", peer ? peer : "");
  snprintf(r->method, sizeof(r->method), "%s", method ? method : "");
  snprintf(r->path, sizeof(r->path), "%s%s%s", path ? path : "", query && query[0] ? "?" : "", query ? query : "");
  r->status = status;
  r->ms = ms;
  r->bytes = bytes;
  if ((status < 200 || status >= 400) && body && body_len) copy_clean(r->body, sizeof(r->body), body, body_len < 200 ? body_len : 200);
  g_nreqs++;
  pthread_mutex_unlock(&g_dl);
}

void diag_phase(const char *fmt, ...) {
  char text[240];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof(text), fmt, ap);
  va_end(ap);
  pthread_mutex_lock(&g_dl);
  if (!g_nphases || strcmp(g_phases[(g_nphases - 1) % PHASES].text, text)) {
    phase_t *p = &g_phases[g_nphases % PHASES];
    stamp_now(p->at, sizeof(p->at));
    snprintf(p->text, sizeof(p->text), "%s", text);
    g_nphases++;
  }
  pthread_mutex_unlock(&g_dl);
}

void diag_site(const char *name, const char *fmt, ...) {
  char text[200];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof(text), fmt, ap);
  va_end(ap);
  pthread_mutex_lock(&g_dl);
  int i = 0;
  while (i < g_nsites && strcmp(g_sites[i].name, name)) i++;
  if (i == g_nsites && g_nsites < SITES) g_nsites++;
  if (i < SITES) {
    snprintf(g_sites[i].name, sizeof(g_sites[i].name), "%s", name);
    snprintf(g_sites[i].result, sizeof(g_sites[i].result), "%s", text);
  }
  pthread_mutex_unlock(&g_dl);
}

void diag_sites_clear(void) {
  pthread_mutex_lock(&g_dl);
  g_nsites = 0;
  pthread_mutex_unlock(&g_dl);
}

static void diag_warn_locked(const char *text) {
  for (int i = 0; i < g_nwarns; i++) if (!strncmp(g_warns[i], text, sizeof(g_warns[0]) - 1)) return;
  if (g_nwarns == WARNS) { memmove(g_warns[0], g_warns[1], sizeof(g_warns[0]) * (WARNS - 1)); g_nwarns--; }
  snprintf(g_warns[g_nwarns++], sizeof(g_warns[0]), "%s", text);
}

void diag_warn(const char *fmt, ...) {
  char text[240];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof(text), fmt, ap);
  va_end(ap);
  pthread_mutex_lock(&g_dl);
  diag_warn_locked(text);
  pthread_mutex_unlock(&g_dl);
}

void diag_set_json(const char *key, json_t *value) {
  pthread_mutex_lock(&g_dl);
  int i = 0;
  while (i < g_nkeys && strcmp(g_keys[i].key, key)) i++;
  if (i == g_nkeys && g_nkeys < KEYS) { snprintf(g_keys[i].key, sizeof(g_keys[i].key), "%s", key); g_keys[i].value = NULL; g_nkeys++; }
  if (i < KEYS) {
    json_decref(g_keys[i].value);
    g_keys[i].value = value;
  } else {
    json_decref(value);
  }
  pthread_mutex_unlock(&g_dl);
}

void diag_set(const char *key, const char *fmt, ...) {
  char text[400];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof(text), fmt, ap);
  va_end(ap);
  diag_set_json(key, json_string(text));
}

// ---------------------------------------------------------------- the kernel's message buffer

static char *kernel_log(size_t *size) {
#if defined(__PROSPERO__)
  size_t length = 0;
  if (sysctlbyname("kern.msgbuf", NULL, &length, NULL, 0) != 0 || !length) return NULL;
  char *text = malloc(length + 1);
  if (!text) return NULL;
  if (sysctlbyname("kern.msgbuf", text, &length, NULL, 0) != 0) { free(text); return NULL; }
  text[length] = 0;
  *size = length;
  return text;
#else
  char p[700];
  return read_file(diag_path("/msgbuf.txt", p, sizeof(p)), 0, size, NULL);
#endif
}

// Splits text into lines in place; returns the count (lines[] malloc'd).
static size_t split_lines(char *text, size_t size, char ***out) {
  size_t count = 1;
  for (size_t i = 0; i < size; i++) if (text[i] == '\n') count++;
  char **lines = malloc(count * sizeof(*lines));
  size_t n = 0;
  if (!lines) { *out = NULL; return 0; }
  lines[n++] = text;
  for (size_t i = 0; i < size; i++) {
    if (text[i] == '\r') text[i] = ' ';
    if (text[i] == '\n') { text[i] = 0; if (i + 1 < size) lines[n++] = text + i + 1; }
  }
  *out = lines;
  return n;
}

static const char *trimmed(const char *l) {
  while (*l == ' ' || *l == '\t') l++;
  return l;
}

// What the kernel said about process pid's end, from Ghost VR's kernel_end.c (same formats): its
// exit() line, a raw-syscall line, its fatal-signal block ("#" lines, library fingerprints left out),
// the signal sent to it, SysCore's App Crash / AppCrash lines, the core dump's prepare line and Kill
// App lines naming the title. *crashed is set by the lines that only a crash prints.
static json_t *kernel_end(char *text, size_t size, long pid, const char *title, bool *crashed) {
  char **lines;
  size_t n = split_lines(text, size, &lines);
  json_t *out = json_array();
  if (!lines) return out;
  char exit_key[48], sys_key[32], signal_key[48], crash_key[40], lnc_key[48], dump_key[40];
  snprintf(exit_key, sizeof exit_key, "# process pid=%ld,", pid);
  snprintf(sys_key, sizeof sys_key, "pid=%ld ", pid);
  snprintf(signal_key, sizeof signal_key, "Sending signal(pid: %ld,", pid);
  snprintf(crash_key, sizeof crash_key, "App Crash : PID=0x%lx,", pid);
  snprintf(lnc_key, sizeof lnc_key, "AppCrash: pid={0x%08lx}", pid);
  snprintf(dump_key, sizeof dump_key, "prepare() pid=0x%08lx,", pid);
  size_t block_end = 0;
  for (size_t i = 0; i < n && json_array_size(out) < END_LINES; i++) {
    const char *l = lines[i];
    if (strstr(l, "# A user thread receives a fatal signal")) {
      long bp = -1;
      for (size_t j = i + 1; j < n && j <= i + 16 && bp < 0; j++) {
        const char *at = strstr(lines[j], "# proc ID: ");
        if (at) bp = strtol(at + 11, NULL, 10);
      }
      if (bp == pid) {
        block_end = i + 800;
        json_array_append_new(out, json_string(trimmed(l)));
        *crashed = true;
        continue;
      }
      block_end = 0;
    }
    bool ours = strstr(l, exit_key) || (strstr(l, "directly issued a syscall") && strstr(l, sys_key)) ||
                strstr(l, signal_key) || strstr(l, crash_key) || strstr(l, lnc_key) || strstr(l, dump_key) ||
                (title && title[0] && strstr(l, "Kill App") && strstr(l, title));
    if (strstr(l, crash_key) || strstr(l, lnc_key) || strstr(l, dump_key)) *crashed = true;
    if (!ours && i < block_end) {
      const char *t = trimmed(l);
      ours = t[0] == '#' && strncmp(t, "#  fingerprint:", 15) != 0 && strcmp(t, "#") != 0 && strncmp(t, "# process pid=", 14) != 0;
    }
    if (ours) {
      char clean[480];
      copy_clean(clean, sizeof(clean), trimmed(l), strlen(trimmed(l)));
      json_array_append_new(out, json_string(clean));
    }
  }
  free(lines);
  return out;
}

// The loader's lines (elfldr, Payload Manager, kstuff) and anything naming this payload: H6, a
// truncated ELF shows as "elfldr_read: No such file or directory".
static json_t *loader_lines(void) {
  size_t size = 0;
  char *text = kernel_log(&size);
  json_t *out = json_array();
  if (!text) return out;
  char **lines;
  size_t n = split_lines(text, size, &lines);
  for (size_t i = 0; lines && i < n; i++) {
    const char *l = lines[i];
    if (strstr(l, "elfldr") || strstr(l, "loader recovery") || strstr(l, "pldmgr") || strstr(l, "kstuff") ||
        (g_name[0] && strstr(l, g_name))) {
      char clean[400];
      copy_clean(clean, sizeof(clean), trimmed(l), strlen(trimmed(l)));
      json_array_append_new(out, json_string(clean));
      if (json_array_size(out) > 40) json_array_remove(out, 0);
    }
  }
  free(lines);
  free(text);
  return out;
}

// ---------------------------------------------------------------- the game

static const char *region_of(const char *content_id) {
  if (!content_id || strlen(content_id) < 2) return "";
  if (!strncmp(content_id, "UP", 2)) return "US";
  if (!strncmp(content_id, "EP", 2)) return "EU";
  if (!strncmp(content_id, "JP", 2)) return "JP";
  if (!strncmp(content_id, "HP", 2)) return "Asia";
  if (!strncmp(content_id, "KP", 2)) return "Korea";
  if (!strncmp(content_id, "IP", 2)) return "internal";
  return "";
}

// A folder's mount: what it is mounted from and how (a dump mounted by ShadowMount shows its image
// or folder, a package its PFS device).
static json_t *where(const char *console_path) {
  char p[700];
  diag_path(console_path, p, sizeof(p));
  struct stat st;
  if (stat(p, &st) != 0) return json_null();
  json_t *o = json_pack("{s:s, s:b}", "path", console_path, "dir", S_ISDIR(st.st_mode));
  if (!S_ISDIR(st.st_mode)) json_object_set_new(o, "size", json_integer((json_int_t)st.st_size));
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__PROSPERO__)
  struct statfs fs;
  if (S_ISDIR(st.st_mode) && statfs(p, &fs) == 0) {
    json_object_set_new(o, "fs", json_string(fs.f_fstypename));
    json_object_set_new(o, "from", json_string(fs.f_mntfromname));
    json_object_set_new(o, "on", json_string(fs.f_mntonname));
  }
#endif
  return o;
}

// A running game's files as it sees them: /mnt/sandbox/<title>_000/app0, or _001 and up when the number before is
// still taken (a report of 11-16 had _001, and no version, param.json or eboot). The lowest number whose app0 has an
// eboot.bin, else the lowest with an app0, else _000.
static const char *sandbox_app0(const char *title, char *out, size_t n) {
  char cp[300], p[700];
  int with_eboot = -1, with_app0 = -1;
  size_t len = strlen(title);
  DIR *d = opendir(diag_path("/mnt/sandbox", p, sizeof(p)));
  for (struct dirent *e; d && (e = readdir(d));) {
    const char *num = e->d_name + len;
    if (strlen(e->d_name) != len + 4 || strncmp(e->d_name, title, len) || num[0] != '_' || strspn(num + 1, "0123456789") != 3) continue;
    int i = atoi(num + 1);
    struct stat st;
    snprintf(cp, sizeof(cp), "/mnt/sandbox/%s_%03d/app0", title, i);
    if (stat(diag_path(cp, p, sizeof(p)), &st) || !S_ISDIR(st.st_mode)) continue;
    if (with_app0 < 0 || i < with_app0) with_app0 = i;
    snprintf(cp, sizeof(cp), "/mnt/sandbox/%s_%03d/app0/eboot.bin", title, i);
    if (!stat(diag_path(cp, p, sizeof(p)), &st) && (with_eboot < 0 || i < with_eboot)) with_eboot = i;
  }
  if (d) closedir(d);
  snprintf(out, n, "/mnt/sandbox/%s_%03d/app0", title, with_eboot >= 0 ? with_eboot : with_app0 >= 0 ? with_app0 : 0);
  return out;
}

static json_t *param_json(const char *title, const char *app0, char *found, size_t found_n) {
  const char *const SRC[] = {NULL, "/system_ex/app/%s/sce_sys/param.json",
                             "/mnt/sandbox/pfsmnt/%s-app0/sce_sys/param.json", "/user/app/%s/sce_sys/param.json",
                             "/mnt/ext1/user/app/%s/sce_sys/param.json",
                             // an installed package keeps it out of its app0
                             "/user/appmeta/%s/param.json", "/system_data/priv/appmeta/%s/param.json"};
  for (size_t i = 0; i < sizeof(SRC) / sizeof(SRC[0]); i++) {
    char cp[300], p[700];
    if (SRC[i]) snprintf(cp, sizeof(cp), SRC[i], title);
    else snprintf(cp, sizeof(cp), "%s/sce_sys/param.json", app0);
    json_error_t err;
    json_t *j = json_load_file(diag_path(cp, p, sizeof(p)), 0, &err);
    if (j) { snprintf(found, found_n, "%s", cp); return j; }
  }
  return NULL;
}

static const char *title_name(json_t *param) {
  json_t *loc = json_object_get(param, "localizedParameters");
  const char *def = json_string_value(json_object_get(loc, "defaultLanguage"));
  json_t *lang = json_object_get(loc, def ? def : "en-US");
  if (!lang) lang = json_object_get(loc, "en-US");
  return json_string_value(json_object_get(lang, "titleName"));
}

static void eboot_magic(const char *path, char out[9]);

static json_t *game_info(const char *title) {
  json_t *o = json_object();
  char from[300] = "", app0[200], cp[300], p[700];
  sandbox_app0(title, app0, sizeof(app0));
  json_t *param = param_json(title, app0, from, sizeof(from));
  if (param) {
    const char *cid = json_string_value(json_object_get(param, "contentId"));
    json_object_set_new(o, "param", json_string(from));
    json_object_set_new(o, "contentVersion", json_string(json_string_value(json_object_get(param, "contentVersion")) ?: ""));
    json_object_set_new(o, "masterVersion", json_string(json_string_value(json_object_get(param, "masterVersion")) ?: ""));
    json_object_set_new(o, "contentId", json_string(cid ? cid : ""));
    json_object_set_new(o, "region", json_string(region_of(cid)));
    json_object_set_new(o, "name", json_string(title_name(param) ?: ""));
    json_decref(param);
  } else {
    json_object_set_new(o, "param", json_string("not found"));
  }
  json_t *paths = json_object();
  json_object_set_new(paths, "app0", where(app0));
  const char *const MOUNTS[][2] = {{"app", "/mnt/sandbox/pfsmnt/%s-app0"},
                                   {"patch", "/mnt/sandbox/pfsmnt/%s-patch0"}, {"union", "/mnt/sandbox/pfsmnt/%s-app0-patch0-union"},
                                   {"system_ex", "/system_ex/app/%s"}, {"app_pkg", "/user/app/%s/app.pkg"},
                                   {"patch_pkg", "/user/patch/%s/patch.pkg"}, {"m2_app_pkg", "/mnt/ext1/user/app/%s/app.pkg"},
                                   {"m2_patch_pkg", "/mnt/ext1/user/patch/%s/patch.pkg"}};
  for (size_t i = 0; i < sizeof(MOUNTS) / sizeof(MOUNTS[0]); i++) {
    snprintf(cp, sizeof(cp), MOUNTS[i][1], title);
    json_object_set_new(paths, MOUNTS[i][0], where(cp));
  }
  json_object_set_new(o, "paths", paths);
  // ShadowMount writes where a dump lives into mount.lnk.
  snprintf(cp, sizeof(cp), "/user/app/%s/mount.lnk", title);
  size_t len = 0;
  char *lnk = read_file(diag_path(cp, p, sizeof(p)), 4096, &len, NULL);
  if (!lnk) {
    snprintf(cp, sizeof(cp), "/mnt/ext1/user/app/%s/mount.lnk", title);
    lnk = read_file(diag_path(cp, p, sizeof(p)), 4096, &len, NULL);
  }
  if (lnk) {
    char clean[600];
    copy_clean(clean, sizeof(clean), lnk, len);
    for (size_t e = strlen(clean); e && clean[e - 1] == ' '; e--) clean[e - 1] = 0;
    json_object_set_new(o, "mountLnk", json_string(clean));
    free(lnk);
  }
  const char *kind = lnk ? "dump"
                     : json_is_object(json_object_get(paths, "app_pkg")) || json_is_object(json_object_get(paths, "m2_app_pkg"))
                         ? "package"
                         : "unknown";
  if (!strcmp(kind, "unknown")) {
    json_t *disc = where("/mnt/disc");
    const char *from_dev = json_string_value(json_object_get(disc, "from"));
    if (from_dev && strstr(from_dev, "disc")) kind = "disc";
    json_decref(disc);
  }
  json_object_set_new(o, "kind", json_string(kind));
  // What the game's folder holds at the top, and the eboot it runs.
  DIR *d = opendir(diag_path(app0, p, sizeof(p)));
  if (d) {
    json_t *names = json_array();
    for (struct dirent *e; (e = readdir(d)) && json_array_size(names) < 48;)
      if (e->d_name[0] != '.') json_array_append_new(names, json_string(e->d_name));
    closedir(d);
    json_object_set_new(o, "app0", names);
  }
  snprintf(cp, sizeof(cp), "%s/eboot.bin", app0);
  char sha[65];
  long long size = 0;
  if (sha256_file(diag_path(cp, p, sizeof(p)), sha, &size)) {
    json_t *eb = json_pack("{s:s, s:I, s:s}", "path", cp, "size", (json_int_t)size, "sha256", sha);
    char magic[9] = "";
    eboot_magic(diag_path(cp, p, sizeof(p)), magic);
    json_object_set_new(eb, "magic", json_string(magic));   // 7f454c46: a plain ELF; 4f153d1d: a SELF
    json_object_set_new(o, "eboot", eb);
  }
  else
    json_object_set_new(o, "eboot", json_pack("{s:s, s:s}", "path", cp, "error", strerror(errno)));
  return o;
}

typedef struct { pid_t pid; char title[16]; } info_job_t;

static void *info_thread(void *arg) {
  info_job_t *job = arg;
  json_t *info = game_info(job->title);
  json_t *eboot = json_object_get(info, "eboot");
  LOGI("diag: %s %s version %s (%s), %s, mounted from %s, eboot %s", job->title,
       json_string_value(json_object_get(info, "region")) ?: "?", json_string_value(json_object_get(info, "contentVersion")) ?: "?",
       json_string_value(json_object_get(info, "param")) ?: "?", json_string_value(json_object_get(info, "kind")) ?: "?",
       json_string_value(json_object_get(json_object_get(json_object_get(info, "paths"), "app0"), "from")) ?: "?",
       json_string_value(json_object_get(eboot, "sha256")) ?: json_string_value(json_object_get(eboot, "error")) ?: "?");
  pthread_mutex_lock(&g_dl);
  if (g_game.pid == job->pid) { json_decref(g_game.info); g_game.info = info; info = NULL; }
  pthread_mutex_unlock(&g_dl);
  json_decref(info);
  free(job);
  return NULL;
}

static void prune_crashes(const char *dir) {
  DIR *d = opendir(dir);
  if (!d) return;
  char names[64][96];
  int n = 0;
  for (struct dirent *e; (e = readdir(d)) && n < 64;)
    if (strstr(e->d_name, ".txt")) snprintf(names[n++], sizeof(names[0]), "%s", e->d_name);
  closedir(d);
  // Names sort by time (<title>-<YYYYmmdd-HHMMSS>.txt per title): keep the newest few overall.
  for (int i = 0; i < n; i++)
    for (int j = i + 1; j < n; j++)
      if (strcmp(names[i] + 10, names[j] + 10) > 0) { char t[96]; memcpy(t, names[i], 96); memcpy(names[i], names[j], 96); memcpy(names[j], t, 96); }
  for (int i = 0; i < n - KEEP_CRASHES; i++) {
    char p[700];
    snprintf(p, sizeof(p), "%s/%s", dir, names[i]);
    unlink(p);
  }
}

// The newest record in <data>/crashes/, from this run of the server or an earlier one: {file, title, at}, or null.
// A crash is often followed by a start that works, and the report made then still has to carry it: game.crashFile
// is about the last start only (a report of 12-02 had the crash in its log, and no record).
static json_t *last_crash(void) {
  char dir[600], best[96] = "";
  snprintf(dir, sizeof(dir), "%s/crashes", g_data);
  DIR *d = opendir(dir);
  if (!d) return json_null();
  for (struct dirent *e; (e = readdir(d));) {
    size_t n = strlen(e->d_name);   // <title>-<YYYYmmdd-HHMMSS>.txt
    if (n == 29 && e->d_name[9] == '-' && !strcmp(e->d_name + 25, ".txt") && strcmp(e->d_name + 10, best[0] ? best + 10 : "") > 0)
      snprintf(best, sizeof(best), "%s", e->d_name);
  }
  closedir(d);
  if (!best[0]) return json_null();
  const char *w = best + 10;
  char file[120], at[32];
  snprintf(file, sizeof(file), "crashes/%s", best);
  snprintf(at, sizeof(at), "%.4s-%.2s-%.2sT%.2s:%.2s:%.2sZ", w, w + 4, w + 6, w + 9, w + 11, w + 13);
  return json_pack("{s:s, s:s%, s:s}", "file", file, "title", best, (size_t)9, "at", at);
}

// The game is gone: what the kernel said about it, kept in <data>/crashes/ when it crashed.
static void game_gone(pid_t pid, const char *title) {
  size_t size = 0;
  char *text = kernel_log(&size);
  bool crashed = false;
  json_t *end = text ? kernel_end(text, size, pid, title, &crashed) : json_array();
  char file[96] = "";
  if (crashed) {
    char dir[600];
    snprintf(dir, sizeof(dir), "%s/crashes", g_data);
    mkdir(dir, 0777);
    time_t now = time(NULL);
    struct tm tm;
    gmtime_r(&now, &tm);
    char when[32];
    strftime(when, sizeof(when), "%Y%m%d-%H%M%S", &tm);
    snprintf(file, sizeof(file), "crashes/%s-%s.txt", title, when);
    char p[700];
    snprintf(p, sizeof(p), "%s/%s", g_data, file);
    FILE *f = fopen(p, "w");
    if (f) {
      fprintf(f, "%s %s: %s pid %d ended at %s\n\n", g_name, g_version, title, (int)pid, when);
      for (size_t i = 0; i < json_array_size(end); i++) fprintf(f, "%s\n", json_string_value(json_array_get(end, i)));
      fclose(f);
    }
    prune_crashes(dir);
  }
  free(text);
  size_t count = json_array_size(end);
  // The line that says most: the signal or exception, else SysCore's App Crash, else the first.
  const char *first = count ? json_string_value(json_array_get(end, 0)) : NULL;
  const char *const BEST[] = {"# exception:", "# signal:", "App Crash", "directly issued a syscall"};
  for (size_t b = 0, found = 0; b < 4 && !found; b++)
    for (size_t i = 0; i < count && !found; i++)
      if (strstr(json_string_value(json_array_get(end, i)), BEST[b])) { first = json_string_value(json_array_get(end, i)); found = 1; }
  char first_copy[240] = "";
  if (first) snprintf(first_copy, sizeof(first_copy), "%s", first);
  pthread_mutex_lock(&g_dl);
  if (g_game.pid == pid) {
    json_decref(g_game.end);
    g_game.end = end;
    end = NULL;
    g_game.crashed = crashed;
    snprintf(g_game.crash_file, sizeof(g_game.crash_file), "%s", file);
    stamp_now(g_game.gone_at, sizeof(g_game.gone_at));
    g_game.pid = -pid;  // gone, but still the last game
  }
  pthread_mutex_unlock(&g_dl);
  json_decref(end);
  if (crashed) {
    LOGW("diag: %s (pid %d) crashed; the kernel's lines are in %s", title, (int)pid, file);
    diag_warn("%s crashed: %s", title, first_copy[0] ? first_copy : "see the kernel lines");
  } else {
    LOGI("diag: %s (pid %d) ended; kernel lines about it: %zu", title, (int)pid, count);
  }
  diag_phase("game %s (pid %d) %s", title, (int)pid, crashed ? "crashed" : "ended");
}

void diag_game(pid_t pid, const char *title) {
  if (pid > 0) {
    pthread_mutex_lock(&g_dl);
    bool fresh = g_game.pid != pid;
    if (fresh) {
      json_decref(g_game.info);
      json_decref(g_game.end);
      memset(&g_game, 0, sizeof(g_game));
      // The game-specific values belong to a run (online state, client version): a new game starts clean.
      for (int i = 0; i < g_nkeys; i++) json_decref(g_keys[i].value);
      g_nkeys = 0;
      g_game.pid = pid;
      snprintf(g_game.title, sizeof(g_game.title), "%s", title ? title : "");
      stamp_now(g_game.seen_at, sizeof(g_game.seen_at));
    }
    pthread_mutex_unlock(&g_dl);
    if (!fresh) return;
    diag_phase("game %s running as pid %d", title ? title : "?", (int)pid);
    // H8: a server started after the game attaches late, and the game can stall without a request.
    if (now_seconds() - g_started < 4)
      diag_warn("%s was already running when the server started: start the server first, then the game", title ? title : "the game");
    info_job_t *job = calloc(1, sizeof(*job));
    if (!job) return;
    job->pid = pid;
    snprintf(job->title, sizeof(job->title), "%s", title ? title : "");
    pthread_t th;
    if (pthread_create(&th, NULL, info_thread, job) == 0) pthread_detach(th);
    else free(job);
    return;
  }
  pthread_mutex_lock(&g_dl);
  pid_t was = g_game.pid > 0 ? g_game.pid : 0;
  char t[16];
  snprintf(t, sizeof(t), "%s", g_game.title);
  pthread_mutex_unlock(&g_dl);
  if (was) game_gone(was, t);
}

// ---------------------------------------------------------------- the data folder and this payload

static void list_dir(const char *root, const char *rel, int depth, json_t *files, json_t *empty, long long *total) {
  char p[900];
  snprintf(p, sizeof(p), "%s%s%s", root, rel[0] ? "/" : "", rel);
  DIR *d = opendir(p);
  if (!d) return;
  for (struct dirent *e; (e = readdir(d));) {
    if (e->d_name[0] == '.') continue;
    // The dated copies in backups/ would crowd the 300 entries and repeat every file.
    if (depth == 0 && !strcmp(e->d_name, "backups")) continue;
    char r[600], full[1200];
    snprintf(r, sizeof(r), "%s%s%s", rel, rel[0] ? "/" : "", e->d_name);
    snprintf(full, sizeof(full), "%s/%s", root, r);
    struct stat st;
    if (stat(full, &st) != 0) continue;
    if (S_ISDIR(st.st_mode)) {
      if (depth < 4) list_dir(root, r, depth + 1, files, empty, total);
      continue;
    }
    *total += st.st_size;
    if (!st.st_size) json_array_append_new(empty, json_string(r));
    if (json_array_size(files) < 300)
      json_array_append_new(files, json_pack("{s:s, s:I, s:I}", "path", r, "size", (json_int_t)st.st_size, "mtime", (json_int_t)st.st_mtime));
  }
  closedir(d);
}

static json_t *data_listing(void) {
  json_t *files = json_array(), *empty = json_array();
  long long total = 0;
  list_dir(g_data, "", 0, files, empty, &total);
  return json_pack("{s:s, s:o, s:o, s:I}", "dir", g_data, "files", files, "empty", empty, "bytes", (json_int_t)total);
}

// This payload's ELFs as Payload Manager keeps them (local/<slot>/*.elf), with size and sha256, so
// the app can compare them with the release (H6: a short ELF never starts).
static void *hash_payloads(void *arg) {
  (void)arg;
  json_t *list = json_array();
  char slots[256];
  snprintf(slots, sizeof(slots), "%s", g_slots);
  for (char *save = NULL, *slot = strtok_r(slots, ",", &save); slot; slot = strtok_r(NULL, ",", &save)) {
    const char *const BASES[] = {"/data/pldmgr/payloads/local/%s", "/data/pldmgr/payloads/%s"};
    for (int b = 0; b < 2; b++) {
      char cp[300], p[700];
      snprintf(cp, sizeof(cp), BASES[b], slot);
      DIR *d = opendir(diag_path(cp, p, sizeof(p)));
      if (!d) continue;
      for (struct dirent *e; (e = readdir(d));) {
        const char *dot = strrchr(e->d_name, '.');
        if (!dot || strcmp(dot, ".elf")) continue;
        char full[1000], sha[65] = "";
        long long size = -1;
        snprintf(full, sizeof(full), "%s/%s", p, e->d_name);
        bool ok = sha256_file(full, sha, &size);
        json_array_append_new(list, json_pack("{s:s, s:s, s:s, s:I, s:s}", "slot", slot, "file", e->d_name,
                                              "path", cp, "size", (json_int_t)size, "sha256", ok ? sha : ""));
      }
      closedir(d);
    }
  }
  pthread_mutex_lock(&g_dl);
  json_decref(g_payloads);
  g_payloads = list;
  pthread_mutex_unlock(&g_dl);
  return NULL;
}

static void firmware(char *out, size_t n) {
#if defined(__PROSPERO__)
  uint32_t v = kernel_get_fw_version();
  snprintf(out, n, "%x.%02x", (v >> 24) & 0xff, (v >> 16) & 0xff);
#else
  const char *sim = getenv("DIAG_FIRMWARE");
  snprintf(out, n, "%s", sim && sim[0] ? sim : "host");
#endif
}

#if !defined(__PROSPERO__)
// On the Mac the patcher does nothing, so the tests stand in for the game: $DIAG_ROOT/sim/game.json
// {"title", "pid", "phases": [], "state": {}, "sites": {}, "warnings": []} is a running game, its
// absence none. Read twice a second; applied when it changes.
static void *sim_thread(void *arg) {
  (void)arg;
  char p[700];
  diag_path("/sim/game.json", p, sizeof(p));
  long long seen = -1;
  pid_t running = 0;
  for (;;) {
    struct stat st;
    long long stamp = stat(p, &st) == 0 ? (long long)st.st_mtime * 1000000000LL + st.st_mtimespec.tv_nsec + st.st_size : 0;
    if (stamp != seen) {
      seen = stamp;
      json_t *g = stamp ? json_load_file(p, 0, NULL) : NULL;
      pid_t pid = (pid_t)json_integer_value(json_object_get(g, "pid"));
      const char *title = json_string_value(json_object_get(g, "title"));
      if (running && pid != running) { diag_game(0, NULL); running = 0; }
      if (!g || pid <= 0 || !title) {
        diag_phase("waiting for %s; no game running", g_titles);
      } else {
        if (pid != running) { diag_sites_clear(); diag_game(pid, title); running = pid; }
        size_t i;
        json_t *v;
        json_array_foreach(json_object_get(g, "phases"), i, v) diag_phase("%s", json_string_value(v) ?: "");
        const char *k;
        json_object_foreach(json_object_get(g, "state"), k, v) diag_set_json(k, json_deep_copy(v));
        json_object_foreach(json_object_get(g, "sites"), k, v) diag_site(k, "%s", json_string_value(v) ?: "");
        json_array_foreach(json_object_get(g, "warnings"), i, v) diag_warn("%s", json_string_value(v) ?: "");
      }
      json_decref(g);
    }
    usleep(500 * 1000);
  }
  return NULL;
}
#endif

void diag_init(const char *name, const char *version, const char *data_dir, const char *log_path,
               const char *pm_slots, const char *titles) {
  snprintf(g_name, sizeof(g_name), "%s", name);
  snprintf(g_version, sizeof(g_version), "%s", version);
  snprintf(g_data, sizeof(g_data), "%s", data_dir);
  snprintf(g_log, sizeof(g_log), "%s", log_path);
  snprintf(g_slots, sizeof(g_slots), "%s", pm_slots ? pm_slots : "");
  snprintf(g_titles, sizeof(g_titles), "%s", titles ? titles : "");
  g_started = now_seconds();
  char fw[16];
  firmware(fw, sizeof(fw));
  // H5: the boot line names the data folder's files with their sizes, and every empty one.
  json_t *data = data_listing();
  json_t *files = json_object_get(data, "files"), *empty = json_object_get(data, "empty");
  LOGI("diag: firmware %s, data %s holds %zu files (%lld bytes)", fw, g_data, json_array_size(files),
       (long long)json_integer_value(json_object_get(data, "bytes")));
  char line[1500] = "";
  size_t o = 0;
  for (size_t i = 0; i < json_array_size(files); i++) {
    json_t *f = json_array_get(files, i);
    o += (size_t)snprintf(line + o, sizeof(line) - o, "%s%s %lld", o ? ", " : "", json_string_value(json_object_get(f, "path")),
                          (long long)json_integer_value(json_object_get(f, "size")));
    if (o > sizeof(line) - 200 || i + 1 == json_array_size(files)) { LOGI("diag: files: %s", line); o = 0; line[0] = 0; }
  }
  for (size_t i = 0; i < json_array_size(empty); i++) {
    LOGW("diag: %s is empty (0 bytes)", json_string_value(json_array_get(empty, i)));
    diag_warn("%s is empty (0 bytes)", json_string_value(json_array_get(empty, i)));
  }
  json_decref(data);
  pthread_t th;
  if (pthread_create(&th, NULL, hash_payloads, NULL) == 0) pthread_detach(th);
  diag_phase("%s %s started", g_name, g_version);
#if !defined(__PROSPERO__)
  const char *root = getenv("DIAG_ROOT");
  if (root && root[0] && pthread_create(&th, NULL, sim_thread, NULL) == 0) pthread_detach(th);
#endif
}

// ---------------------------------------------------------------- routes

static void query_get(const char *q, const char *key, char *out, size_t n) {
  if (!http_form_get(q, key, out, n)) out[0] = 0;
}

static void text_res(http_res_t *res, int status, char *body, size_t len) {
  res->status = status;
  res->content_type = "text/plain; charset=utf-8";
  res->body = body;
  res->body_len = len;
}

static void file_tail(http_res_t *res, const char *path, size_t tail) {
  size_t len = 0;
  long long size = 0;
  char *text = read_file(path, tail ? tail : 256 * 1024, &len, &size);
  if (!text) { http_res_error(res, 404, "not_found", strerror(errno)); return; }
  snprintf(res->extra_headers, sizeof(res->extra_headers), "X-File-Size: %lld\r\n", size);
  text_res(res, 200, text, len);
}

// ---------------------------------------------------------------- the game's eboot.bin, for a report

// The first 4 bytes as hex.
static void eboot_magic(const char *path, char out[9]) {
  uint8_t m[4];
  int fd = open(path, O_RDONLY);
  out[0] = 0;
  if (fd < 0) return;
  if (read(fd, m, 4) == 4) snprintf(out, 9, "%02x%02x%02x%02x", m[0], m[1], m[2], m[3]);
  close(fd);
}

// Where the game's eboot.bin can be read: in its sandbox while it runs, else in the dump folder ShadowMount
// names in mount.lnk. Returns the (console) path or NULL.
static const char *eboot_file(const char *title, char *out, size_t n) {
  char app0[200], cp[600], p[700];
  struct stat st;
  snprintf(cp, sizeof(cp), "%s/eboot.bin", sandbox_app0(title, app0, sizeof(app0)));
  if (!stat(diag_path(cp, p, sizeof(p)), &st) && S_ISREG(st.st_mode)) { snprintf(out, n, "%s", cp); return out; }
  snprintf(cp, sizeof(cp), "/user/app/%s/mount.lnk", title);
  size_t len = 0;
  char *lnk = read_file(diag_path(cp, p, sizeof(p)), 4096, &len, NULL);
  if (!lnk) {
    snprintf(cp, sizeof(cp), "/mnt/ext1/user/app/%s/mount.lnk", title);
    lnk = read_file(diag_path(cp, p, sizeof(p)), 4096, &len, NULL);
  }
  if (!lnk) return NULL;
  while (len && (lnk[len - 1] == '\n' || lnk[len - 1] == '\r' || lnk[len - 1] == ' ' || lnk[len - 1] == '/')) lnk[--len] = 0;
  bool ok = len && lnk[0] == '/' && !strstr(lnk, "..") && strlen(lnk) == len;
  if (ok) snprintf(out, n, "%s/eboot.bin", lnk);
  free(lnk);
  return ok && !stat(diag_path(out, p, sizeof(p)), &st) && S_ISREG(st.st_mode) ? out : NULL;
}

bool diag_eboot(const char *title, char *out, size_t n) {
  char cp[700];
  if (!eboot_file(title, cp, sizeof(cp))) return false;
  diag_path(cp, out, n);
  return true;
}

void diag_game_version(const char *title, char *out, size_t n) {
  char app0[200], from[300];
  json_t *param = param_json(title, sandbox_app0(title, app0, sizeof(app0)), from, sizeof(from));
  const char *v = json_string_value(json_object_get(param, "contentVersion"));
  snprintf(out, n, "%s", v && *v ? v : "unknown");
  json_decref(param);
}

static size_t b64(const uint8_t *in, size_t n, char *out) {
  static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  size_t o = 0, i = 0;
  for (; i + 2 < n; i += 3) {
    uint32_t v = (uint32_t)in[i] << 16 | (uint32_t)in[i + 1] << 8 | in[i + 2];
    out[o++] = A[v >> 18]; out[o++] = A[v >> 12 & 63]; out[o++] = A[v >> 6 & 63]; out[o++] = A[v & 63];
  }
  if (i < n) {
    uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0);
    out[o++] = A[v >> 18]; out[o++] = A[v >> 12 & 63];
    out[o++] = i + 1 < n ? A[v >> 6 & 63] : '=';
    out[o++] = '=';
  }
  out[o] = 0;
  return o;
}

#define EBOOT_PART_MAX (768 * 1024)   // 1 MiB of base64: what the app may send in one request

static void eboot_part(http_res_t *res, const char *title, long long offset, long long bytes) {
  char cp[640], p[740];
  if (!eboot_file(title, cp, sizeof(cp))) { http_res_error(res, 404, "no_eboot", "the game's eboot.bin isn't readable now"); return; }
  int fd = open(diag_path(cp, p, sizeof(p)), O_RDONLY);
  struct stat st;
  if (fd < 0 || fstat(fd, &st)) { if (fd >= 0) close(fd); http_res_error(res, 404, "no_eboot", strerror(errno)); return; }
  if (offset < 0 || offset > st.st_size) { close(fd); http_res_error(res, 416, "bad_offset", "past the end of the file"); return; }
  if (bytes <= 0 || bytes > EBOOT_PART_MAX) bytes = EBOOT_PART_MAX;
  if (bytes > st.st_size - offset) bytes = st.st_size - offset;
  uint8_t *raw = malloc((size_t)bytes + 1);
  char *text = malloc(((size_t)bytes + 2) / 3 * 4 + 1);
  size_t got = 0;
  while (raw && text && got < (size_t)bytes) {
    ssize_t r = pread(fd, raw + got, (size_t)bytes - got, offset + (off_t)got);
    if (r < 0 && errno == EINTR) continue;
    if (r <= 0) break;
    got += (size_t)r;
  }
  close(fd);
  if (!raw || !text || got != (size_t)bytes) {
    free(raw); free(text);
    http_res_error(res, 500, "read", "the eboot couldn't be read");
    return;
  }
  size_t len = b64(raw, got, text);
  free(raw);
  snprintf(res->extra_headers, sizeof(res->extra_headers), "X-File-Size: %lld\r\n", (long long)st.st_size);
  text_res(res, 200, text, len);
}

#if defined(__PROSPERO__)
typedef struct { uint32_t size, user_id, app_opt; uint64_t crash_report; uint32_t check_flag; } lnc_param_t;
int sceUserServiceInitialize(void *params);
int sceUserServiceGetForegroundUser(int *user_id);
int sceLncUtilGetAppId(const char *title_id);
int sceLncUtilLaunchApp(const char *title_id, const char **argv, lnc_param_t *param);
#endif

typedef struct { char title[16]; int wait_ms; } launch_t;

static void *launch_thread(void *arg) {
  launch_t *l = arg;
  if (l->wait_ms > 0) usleep((useconds_t)l->wait_ms * 1000);
#if defined(__PROSPERO__)
  if (sceLncUtilGetAppId(l->title) >= 0) {
    diag_phase("start game %s: already running", l->title);
  } else {
    sceUserServiceInitialize(NULL);
    lnc_param_t param = {sizeof(param), 0, 0, 0, 0};
    sceUserServiceGetForegroundUser((int *)&param.user_id);
    // The launch can answer an error code and still start the game (0x80940011 with the app itself in
    // front, console 11-16): whether it started is what the patcher sees next, not this code.
    int rc = sceLncUtilLaunchApp(l->title, NULL, &param);
    LOGI("diag: start game %s -> 0x%x", l->title, (unsigned)rc);
    diag_phase("start game %s: asked the console (0x%x)", l->title, (unsigned)rc);
  }
#else
  LOGI("diag: start game %s (simulated on this host)", l->title);
  diag_phase("start game %s: launched (simulated)", l->title);
#endif
  free(l);
  return NULL;
}

// Which of our titles this console has (installed or mounted by ShadowMount).
// Where installed games live: console storage, then the M.2 SSD expansion slot (mounted at
// /mnt/ext1, e.g. /mnt/ext1/user/app/PPSA16387 for a game moved or installed there).
static const char *const APP_ROOTS[] = {"/user/app", "/system_ex/app", "/mnt/ext1/user/app"};

static json_t *installed_titles(void) {
  json_t *out = json_array();
  char titles[256];
  snprintf(titles, sizeof(titles), "%s", g_titles);
  for (char *save = NULL, *t = strtok_r(titles, ",", &save); t; t = strtok_r(NULL, ",", &save)) {
    for (size_t r = 0; r < sizeof(APP_ROOTS) / sizeof(APP_ROOTS[0]); r++) {
      char cp[200], p[700];
      struct stat st;
      snprintf(cp, sizeof(cp), "%s/%s", APP_ROOTS[r], t);
      if (stat(diag_path(cp, p, sizeof(p)), &st) != 0) continue;
      json_array_append_new(out, json_pack("{s:s, s:s}", "title", t, "where", APP_ROOTS[r]));
      break;
    }
  }
  return out;
}

static void (*g_fill)(json_t *status);

void diag_on_status(void (*fill)(json_t *status)) { g_fill = fill; }

static json_t *status_json(void) {
  char fw[16], now[32];
  firmware(fw, sizeof(fw));
  stamp_now(now, sizeof(now));
  struct stat st;
  long long log_bytes = stat(g_log, &st) == 0 ? (long long)st.st_size : -1;
  char prev[640];
  snprintf(prev, sizeof(prev), "%s.1", g_log);
  long long prev_bytes = stat(prev, &st) == 0 ? (long long)st.st_size : -1;
  json_t *o = json_pack("{s:s, s:s, s:i, s:I, s:s, s:s, s:s, s:I, s:I}", "name", g_name, "version", g_version,
                        "pid", (int)getpid(), "uptimeSec", (json_int_t)(now_seconds() - g_started), "now", now,
                        "firmware", fw, "logPath", g_log, "logBytes", (json_int_t)log_bytes, "logPrevBytes", (json_int_t)prev_bytes);
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__PROSPERO__)
  struct statfs fs;
  if (statfs(g_data, &fs) == 0) {
    unsigned long long free_mb = (unsigned long long)fs.f_bavail * fs.f_bsize / (1024 * 1024);
    json_object_set_new(o, "dataFreeMB", json_integer((json_int_t)free_mb));
    // A full /data fails every save quietly (007 on the console 11-16: "cannot write profiles.json").
    if (free_mb < 256) diag_warn("the console's storage is almost full (%llu MB left): progress can't be saved", free_mb);
  }
#endif
  json_object_set_new(o, "data", data_listing());
  json_object_set_new(o, "titles", json_string(g_titles));
  json_object_set_new(o, "installed", installed_titles());
  json_object_set_new(o, "loader", loader_lines());
  json_object_set_new(o, "lastCrash", last_crash());

  pthread_mutex_lock(&g_dl);
  json_object_set_new(o, "payloads", g_payloads ? json_deep_copy(g_payloads) : json_array());
  json_t *game = json_null();
  if (g_game.pid) {
    game = json_pack("{s:s, s:i, s:b, s:s, s:s, s:b, s:s}", "title", g_game.title, "pid", (int)(g_game.pid > 0 ? g_game.pid : -g_game.pid),
                     "running", g_game.pid > 0, "seenAt", g_game.seen_at, "goneAt", g_game.gone_at, "crashed", g_game.crashed,
                     "crashFile", g_game.crash_file);
    json_object_set_new(game, "info", g_game.info ? json_deep_copy(g_game.info) : json_null());
    json_object_set_new(game, "end", g_game.end ? json_deep_copy(g_game.end) : json_array());
  }
  json_object_set_new(o, "game", game);
  json_t *timeline = json_array();
  for (unsigned i = g_nphases > PHASES ? g_nphases - PHASES : 0; i < g_nphases; i++)
    json_array_append_new(timeline, json_pack("{s:s, s:s}", "at", g_phases[i % PHASES].at, "text", g_phases[i % PHASES].text));
  json_object_set_new(o, "timeline", timeline);
  json_t *sites = json_array();
  for (int i = 0; i < g_nsites; i++) json_array_append_new(sites, json_pack("{s:s, s:s}", "name", g_sites[i].name, "result", g_sites[i].result));
  json_object_set_new(o, "sites", sites);
  json_t *warns = json_array();
  for (int i = 0; i < g_nwarns; i++) json_array_append_new(warns, json_string(g_warns[i]));
  json_object_set_new(o, "warnings", warns);
  json_t *state = json_object();
  for (int i = 0; i < g_nkeys; i++) if (g_keys[i].value) json_object_set(state, g_keys[i].key, g_keys[i].value);
  json_object_set_new(o, "state", state);
  json_t *reqs = json_array();
  for (unsigned i = g_nreqs > REQS ? g_nreqs - REQS : 0; i < g_nreqs; i++) {
    req_t *r = &g_reqs[i % REQS];
    json_t *j = json_pack("{s:s, s:s, s:s, s:i, s:i, s:I}", "at", r->at, "method", r->method, "path", r->path,
                          "status", r->status, "ms", (int)r->ms, "bytes", (json_int_t)r->bytes);
    if (r->body[0]) json_object_set_new(j, "body", json_string(r->body));
    if (strcmp(r->peer, "127.0.0.1")) json_object_set_new(j, "peer", json_string(r->peer));
    json_array_append_new(reqs, j);
  }
  json_object_set_new(o, "requests", reqs);
  json_t *lines = json_array();
  for (unsigned i = g_nlines > LINES ? g_nlines - LINES : 0; i < g_nlines; i++) json_array_append_new(lines, json_string(g_lines[i % LINES]));
  json_object_set_new(o, "log", lines);
  pthread_mutex_unlock(&g_dl);
  if (g_fill) g_fill(o);
  return o;
}

bool diag_handle(http_req_t *req, http_res_t *res) {
  const char *p = req->path;
  if (strncmp(p, "/__", 3)) return false;
  if (!req->peer_loopback) {
    http_res_error(res, 403, "forbidden", "only answered on the console itself");
    return true;
  }
  char v[256];
  if (!strcmp(p, "/__status")) {
    http_res_json(res, 200, status_json());
  } else if (!strcmp(p, "/__log")) {
    query_get(req->query, "which", v, sizeof(v));
    char path[640];
    snprintf(path, sizeof(path), "%s%s", g_log, !strcmp(v, "previous") ? ".1" : !strcmp(v, "older") ? ".2" : "");
    query_get(req->query, "tail", v, sizeof(v));
    size_t tail = v[0] ? (size_t)strtoul(v, NULL, 10) : 0;
    file_tail(res, path, tail > TAIL_MAX ? TAIL_MAX : tail);
  } else if (!strcmp(p, "/__file")) {
    query_get(req->query, "name", v, sizeof(v));
    if (!v[0] || v[0] == '/' || strstr(v, "..")) { http_res_error(res, 400, "bad_name", "a path under the data folder"); return true; }
    char path[800];
    snprintf(path, sizeof(path), "%s/%s", g_data, v);
    query_get(req->query, "tail", v, sizeof(v));
    size_t tail = v[0] ? (size_t)strtoul(v, NULL, 10) : 0;
    file_tail(res, path, tail > TAIL_MAX ? TAIL_MAX : tail);
  } else if (!strcmp(p, "/__eboot")) {
    char title[16];
    query_get(req->query, "title", title, sizeof(title));
    if (!valid_title(title)) { http_res_error(res, 400, "bad_title", "title=XXXX00000"); return true; }
    query_get(req->query, "offset", v, sizeof(v));
    long long offset = v[0] ? strtoll(v, NULL, 10) : 0;
    query_get(req->query, "bytes", v, sizeof(v));
    eboot_part(res, title, offset, v[0] ? strtoll(v, NULL, 10) : EBOOT_PART_MAX);
  } else if (!strcmp(p, "/__klog")) {
    size_t size = 0;
    char *text = kernel_log(&size);
    if (!text) { http_res_error(res, 404, "no_klog", "the kernel log can't be read here"); return true; }
    text_res(res, 200, text, size);
  } else if (!strcmp(p, "/__launch")) {
    if (strcmp(req->method, "POST")) { http_res_error(res, 405, "method_not_allowed", "POST only"); return true; }
    launch_t *l = calloc(1, sizeof(*l));
    query_get(req->query, "title", v, sizeof(v));
    if (!l || !valid_title(v)) { free(l); http_res_error(res, 400, "bad_title", "title=XXXX00000"); return true; }
    snprintf(l->title, sizeof(l->title), "%s", v);
    query_get(req->query, "wait", v, sizeof(v));
    l->wait_ms = v[0] ? atoi(v) : 0;
    if (l->wait_ms < 0 || l->wait_ms > 60000) l->wait_ms = 0;
    diag_phase("start game %s asked by the app", l->title);
    pthread_t th;
    if (pthread_create(&th, NULL, launch_thread, l) == 0) pthread_detach(th);
    else { free(l); http_res_error(res, 500, "thread", "cannot start"); return true; }
    http_res_json(res, 202, json_pack("{s:b}", "ok", 1));
  } else {
    http_res_error(res, 404, "not_found", "no such diagnostics route");
  }
  return true;
}
