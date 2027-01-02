// Local backend: every game route served on the console itself, no PC. Same rules and response
// shapes as the Mac backend (Octopussy ps5-port: internal/knt services + api/handlers), with the
// players' state in <data_dir>/profiles.json and the game content in <content_dir> (server/content).
// What comes from Octopussy, and the version it was last compared with: server/OCTOPUSSY.md.
#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "hs.h"
#include "diag.h"

#define TOKEN_TTL 7200
#define FIRST_CLEAR_MIN_XP 1500

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_store_path[600];
static json_t *c_menu, *c_gfp, *c_chal, *c_links, *c_mosaic, *c_unl, *c_inv, *c_lb, *c_flb, *c_profiles, *c_versions;
static json_t *c_chal_idx;  // State.Id -> index in c_chal
static char *c_privacy;
static size_t c_privacy_len;
static json_t *g_store;    // {"last": profile id, "users": {id: user}}
static json_t *g_results;  // profile id -> last StopSession result (memory only, like the Mac backend)
static json_t *g_ents;     // profile id -> client entitlements (memory only)

// ---------------------------------------------------------------- small helpers

static json_t *jci(json_t *o, const char *key) {  // Go's encoding/json matches field names case-insensitively
  if (!json_is_object(o)) return NULL;
  json_t *v = json_object_get(o, key);
  if (v) return v;
  const char *k;
  json_object_foreach(o, k, v) if (str_ieq(k, key)) return v;
  return NULL;
}
static const char *jstr(json_t *o, const char *key) {
  const char *s = json_string_value(jci(o, key));
  return s ? s : "";
}
static double jd(json_t *v) { return json_is_number(v) ? json_number_value(v) : 0; }
static long long jll(json_t *v) { return json_is_number(v) ? (long long)json_number_value(v) : 0; }
static json_t *jnum(double d) {  // Go prints whole float64 values without a fraction
  if (d == (double)(long long)d && d > -1e15 && d < 1e15) return json_integer((json_int_t)d);
  return json_real(d);
}
static json_t *jpath(json_t *o, const char *a, const char *b) { return json_object_get(json_object_get(o, a), b); }

// Whole reals become integers in place, as Go prints float64 values (0.0 -> 0).
static void gofix(json_t *v) {
  const char *k;
  json_t *c;
  void *tmp;
  size_t i;
  if (json_is_object(v)) {
    json_object_foreach_safe(v, tmp, k, c) {
      if (json_is_real(c) && json_real_value(c) == (double)(long long)json_real_value(c)) json_object_set_new(v, k, jnum(json_real_value(c)));
      else gofix(c);
    }
  } else if (json_is_array(v)) {
    json_array_foreach(v, i, c) {
      if (json_is_real(c) && json_real_value(c) == (double)(long long)json_real_value(c)) json_array_set_new(v, i, jnum(json_real_value(c)));
      else gofix(c);
    }
  }
}

// Content comes from <content_dir> when it has menucontent.json, else from the copy built into the
// payload (build/content_blob.c, tools/embed_content.py).
extern const unsigned char bond_content[];
extern const unsigned int bond_content_len;
static json_t *g_embedded;
static bool g_from_dir;

static json_t *load_content(const char *dir, const char *name) {
  json_t *j;
  json_error_t err = {0};
  if (g_from_dir) {
    char p[800];
    snprintf(p, sizeof(p), "%s/%s", dir, name);
    j = json_load_file(p, JSON_DECODE_ANY, &err);
  } else {
    j = json_incref(json_object_get(g_embedded, name));
    if (!j) snprintf(err.text, sizeof(err.text), "not in the built-in content");
  }
  if (!j) LOGW("content %s: %s (line %d)", name, err.text, err.line);
  gofix(j);
  return j;
}

static void now_dotnet(char *out, size_t n) {  // 2006-01-02T15:04:05.0000000 (UTC)
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  struct tm tm;
  gmtime_r(&ts.tv_sec, &tm);
  char d[32];
  strftime(d, sizeof(d), "%Y-%m-%dT%H:%M:%S", &tm);
  snprintf(out, n, "%s.%07ld", d, ts.tv_nsec / 100);
}

static const char B64U[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
static void b64url(const unsigned char *in, size_t n, char *out) {
  size_t o = 0;
  for (size_t i = 0; i < n; i += 3) {
    unsigned v = in[i] << 16 | (i + 1 < n ? in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
    out[o++] = B64U[v >> 18 & 63];
    out[o++] = B64U[v >> 12 & 63];
    if (i + 1 < n) out[o++] = B64U[v >> 6 & 63];
    if (i + 2 < n) out[o++] = B64U[v & 63];
  }
  out[o] = 0;
}
static size_t unb64url(const char *in, size_t n, unsigned char *out, size_t cap) {
  unsigned v = 0;
  int bits = 0;
  size_t o = 0;
  for (size_t i = 0; i < n; i++) {
    const char *p = strchr(B64U, in[i] == '+' ? '-' : in[i] == '/' ? '_' : in[i]);
    if (!p || !in[i]) break;
    v = v << 6 | (unsigned)(p - B64U);
    bits += 6;
    if (bits >= 8 && o < cap) out[o++] = (unsigned char)(v >> (bits -= 8));
  }
  return o;
}

// SHA-1, for the same name-based (v5) profile ids the Mac backend derives from the PSN account.
static void sha1(const unsigned char *msg, size_t len, unsigned char out[20]) {
  uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  size_t total = ((len + 8) / 64 + 1) * 64;
  unsigned char *m = calloc(1, total);
  memcpy(m, msg, len);
  m[len] = 0x80;
  uint64_t bl = (uint64_t)len * 8;
  for (int i = 0; i < 8; i++) m[total - 1 - i] = (unsigned char)(bl >> (8 * i));
#define ROL(x, c) (((x) << (c)) | ((x) >> (32 - (c))))
  for (size_t off = 0; off < total; off += 64) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
      w[i] = (uint32_t)m[off + 4 * i] << 24 | m[off + 4 * i + 1] << 16 | m[off + 4 * i + 2] << 8 | m[off + 4 * i + 3];
    for (int i = 16; i < 80; i++) w[i] = ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
      uint32_t f, k;
      if (i < 20) f = (b & c) | (~b & d), k = 0x5A827999;
      else if (i < 40) f = b ^ c ^ d, k = 0x6ED9EBA1;
      else if (i < 60) f = (b & c) | (b & d) | (c & d), k = 0x8F1BBCDC;
      else f = b ^ c ^ d, k = 0xCA62C1D6;
      uint32_t t = ROL(a, 5) + f + e + k + w[i];
      e = d, d = c, c = ROL(b, 30), b = a, a = t;
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
  }
#undef ROL
  free(m);
  for (int i = 0; i < 5; i++)
    for (int j = 0; j < 4; j++) out[4 * i + j] = (unsigned char)(h[i] >> (24 - 8 * j));
}
static void uuid_v5_oid(const char *name, char out[HS_ID_LEN + 1]) {
  static const unsigned char NS_OID[16] = {0x6b, 0xa7, 0xb8, 0x12, 0x9d, 0xad, 0x11, 0xd1,
                                           0x80, 0xb4, 0x00, 0xc0, 0x4f, 0xd4, 0x30, 0xc8};
  size_t n = strlen(name);
  unsigned char *buf = malloc(16 + n), h[20];
  memcpy(buf, NS_OID, 16);
  memcpy(buf + 16, name, n);
  sha1(buf, 16 + n, h);
  free(buf);
  h[6] = (h[6] & 0x0f) | 0x50;
  h[8] = (h[8] & 0x3f) | 0x80;
  snprintf(out, HS_ID_LEN + 1, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", h[0], h[1], h[2],
           h[3], h[4], h[5], h[6], h[7], h[8], h[9], h[10], h[11], h[12], h[13], h[14], h[15]);
}
static unsigned long long fnv64a(const char *s) {
  unsigned long long h = 14695981039346656037ULL;
  for (; *s; s++) h = (h ^ (unsigned char)*s) * 1099511628211ULL;
  return h;
}

// ---------------------------------------------------------------- content

static json_t *mission_by_id(const char *id) {
  if (!id || !*id) return NULL;
  size_t i;
  json_t *m;
  json_array_foreach(json_object_get(c_menu, "Missions"), i, m) if (!strcmp(jstr(m, "id"), id)) return m;
  return NULL;
}
static json_t *mission_children(json_t *m) {  // Group.Children, else Ugc.Children (escalation tiers)
  json_t *ch = jpath(m, "Group", "Children");
  if (json_array_size(ch)) return ch;
  ch = jpath(m, "Ugc", "Children");
  return json_array_size(ch) ? ch : NULL;
}
static bool escalation_context(const char *mid, const char **group, json_t **children, size_t *index) {
  size_t i, j;
  json_t *m, *c;
  json_array_foreach(json_object_get(c_menu, "Missions"), i, m) {
    json_t *ch = mission_children(m);
    json_array_foreach(ch, j, c) if (!strcmp(json_string_value(c) ?: "", mid)) {
      *group = jstr(m, "id"), *children = ch, *index = j;
      return true;
    }
  }
  return false;
}
// Content newer than the game build asking for it. The content is game 1.4.0's; PS5 01.018.000
// reports game 1.1.1 (productVersion "1, 1, 1, 0") and has neither the text nor the art of what
// 1.3.0 added, so those tiles showed ['ROSE_TIGERBEETLE_NIGHT_NAME'], no images (the game asks the
// blob store for them, which has none) and broken spawns. They are left out for clients older than
// the version that added them. A client that never sent its version gets everything.
#define GAMEVER(a, b, c) ((a) * 1000000 + (b) * 1000 + (c))
static const struct { const char *tag; int since; } LATER_CONTENT[] = {
    {"magnolia_jewelbeetle", GAMEVER(1, 3, 0)},  // operation Safe House (Vietnam) and its 9 challenges
    {"rose_tigerbeetle", GAMEVER(1, 3, 0)},      // the 4 Slovakia race activities and their 6 challenges
    {"arenas", GAMEVER(1, 4, 0)},                // Double or Die and its 22 challenges
};
static int parse_gamever(const char *s) {  // "1, 1, 1, 0" or "1.1.1" -> GAMEVER(1, 1, 1); -1 if not a version
  int a = 0, b = 0, c = 0;
  if (!s || !isdigit((unsigned char)*s) || sscanf(s, "%d%*[ ,.]%d%*[ ,.]%d", &a, &b, &c) < 2) return -1;
  if (a < 0 || a > 999 || b < 0 || b > 999 || c < 0 || c > 999) return -1;
  return GAMEVER(a, b, c);
}
static int client_gamever(json_t *u) {
  int v = parse_gamever(json_string_value(json_object_get(u, "gamever")));
  return v < 0 ? INT_MAX : v;
}
static bool tags_later(json_t *tags, int ver) {
  size_t i;
  json_t *t;
  json_array_foreach(tags, i, t) {
    for (size_t k = 0; k < sizeof(LATER_CONTENT) / sizeof(LATER_CONTENT[0]); k++)
      if (ver < LATER_CONTENT[k].since && !strcmp(json_string_value(t) ?: "", LATER_CONTENT[k].tag)) return true;
  }
  return false;
}
// versions.json: {"since": {"1.4.0": [unlockable ids]}, "changed": {"1.4.0": {mission, challenge or unlockable id: what is
// different from that version on}}}.
static bool unlockable_later(const char *id, int ver) {
  const char *v;
  json_t *ids, *x;
  size_t i;
  json_object_foreach(json_object_get(c_versions, "since"), v, ids) {
    if (ver >= parse_gamever(v)) continue;
    json_array_foreach(ids, i, x) if (!strcmp(json_string_value(x) ?: "", id)) return true;
  }
  return false;
}
static void as_of(json_t *o, const char *id, int ver) {  // o is a copy of the content's object
  const char *v;
  json_t *by_id;
  json_object_foreach(json_object_get(c_versions, "changed"), v, by_id) {
    json_t *d = ver >= parse_gamever(v) ? json_object_get(by_id, id) : NULL;
    if (!d) continue;
    d = json_deep_copy(d);  // or o would share its arrays with the content
    json_object_update_recursive(o, d);
    json_decref(d);
  }
}
static bool mission_later(json_t *m, int ver) { return tags_later(jpath(m, "Gameplay", "Tags"), ver); }
static bool challenge_later(json_t *c, int ver) { return tags_later(jpath(c, "KntDefinition", "Tags"), ver); }

// The ranks a client knows: 20 since game 1.4.0, 16 before. The first 15 cost the same in both.
static json_t *xp_thresholds(int ver) {
  json_t *t = json_deep_copy(jpath(c_menu, "PlayerLevels", "XpThresholds"));
  if (ver < GAMEVER(1, 4, 0))
    while (json_array_size(t) > 15) json_array_remove(t, json_array_size(t) - 2);
  return t;
}
static int level_for_xp(long long xp, int ver) {
  json_t *t = xp_thresholds(ver), *v;
  int level = 1;
  size_t i;
  json_array_foreach(t, i, v) if (xp >= jll(v)) level++;
  json_decref(t);
  return level;
}
static json_t *unlockable_by_id(const char *id) {
  size_t i;
  json_t *u;
  json_array_foreach(c_unl, i, u) if (!strcmp(jstr(json_object_get(u, "UnlockableState"), "Id"), id)) return u;
  return NULL;
}
static const char *unlockable_type(const char *id) {
  json_t *u = unlockable_by_id(id);
  return u ? jstr(u, "Type") : "Weapon";
}

// ---------------------------------------------------------------- backups
// A copy of profiles.json at each start, as <data_dir>/backups/profiles-<UTC time>.json; the newest
// BACKUP_KEEP are kept. store_save writes by rename, so a copy never catches half a file.
#define BACKUP_KEEP 10

static int copy_file(const char *from, const char *to) {
  FILE *in = fopen(from, "rb");
  if (!in) return -1;
  FILE *out = fopen(to, "wb");
  if (!out) {
    fclose(in);
    return -1;
  }
  char buf[16384];
  size_t n;
  int rc = 0;
  while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
    if (fwrite(buf, 1, n, out) != n) {
      rc = -1;
      break;
    }
  if (ferror(in)) rc = -1;
  fclose(in);
  if (fclose(out) != 0) rc = -1;
  return rc;
}

static int cmp_names(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void backup_store(void) {
  struct stat st;
  if (stat(g_store_path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size == 0) return;  // nothing yet
  char root[700], stamp[32], dst[800];
  snprintf(root, sizeof(root), "%s/backups", g_cfg.data_dir);
  mkdir(root, 0755);
  time_t t = time(NULL);
  struct tm tmv;
  gmtime_r(&t, &tmv);
  strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tmv);
  // A name of our own: a second start within the same second gets a suffix, never an existing copy.
  snprintf(dst, sizeof(dst), "%s/profiles-%s.json", root, stamp);
  for (int i = 1; access(dst, F_OK) == 0; i++) {
    if (i > 20) return;
    snprintf(dst, sizeof(dst), "%s/profiles-%s-%d.json", root, stamp, i);
  }
  if (copy_file(g_store_path, dst) != 0) {
    LOGW("backing up %s to %s failed; removing the partial copy", g_store_path, dst);
    remove(dst);
    return;
  }
  LOGI("%s backed up to %s (%lld bytes)", g_store_path, dst, (long long)st.st_size);
  // The oldest beyond BACKUP_KEEP go (the names sort by time).
  DIR *d = opendir(root);
  if (!d) return;
  char *names[256];
  int n = 0;
  for (struct dirent *e; (e = readdir(d)) && n < 256;)
    if (!strncmp(e->d_name, "profiles-", 9) && strstr(e->d_name, ".json")) names[n++] = strdup(e->d_name);
  closedir(d);
  qsort(names, (size_t)n, sizeof(names[0]), cmp_names);
  for (int i = 0; i < n; i++) {
    if (names[i] && i < n - BACKUP_KEEP) {
      char p[900];
      snprintf(p, sizeof(p), "%s/%s", root, names[i]);
      remove(p);
    }
    free(names[i]);
  }
}

int local_init(void) {
  const char *dir = g_cfg.content_dir;
  char probe[800];
  snprintf(probe, sizeof(probe), "%s/menucontent.json", dir);
  g_from_dir = access(probe, R_OK) == 0;
  if (!g_from_dir) {
    json_error_t err;
    g_embedded = json_loadb((const char *)bond_content, bond_content_len, 0, &err);
    if (!g_embedded) {
      LOGE("built-in content unreadable: %s", err.text);
      return -1;
    }
  }
  c_menu = load_content(dir, "menucontent.json");
  c_gfp = load_content(dir, "getforplay.json");
  c_chal = load_content(dir, "challenges.json");
  c_mosaic = load_content(dir, "challenge_mosaic.json");
  c_unl = load_content(dir, "unlockables.json");
  c_inv = load_content(dir, "inventory.json");
  c_lb = load_content(dir, "leaderboards.json");
  c_flb = load_content(dir, "friend_leaderboards.json");
  c_profiles = load_content(dir, "profiles.json");
  c_versions = load_content(dir, "versions.json");
  json_t *links = load_content(dir, "challenge_links.json");
  if (!c_menu || !c_gfp || !json_is_array(c_chal) || !json_is_array(c_unl)) {
    LOGE("game content missing or unreadable in %s", dir);
    return -1;
  }
  // challenge_links.json {"links": {parent: {"children": [{"uuid": id}]}}} -> {parent: [ids]}
  c_links = json_object();
  const char *k;
  json_t *v;
  json_object_foreach(json_object_get(links, "links"), k, v) {
    json_t *ids = json_array();
    size_t i;
    json_t *c;
    json_array_foreach(json_object_get(v, "children"), i, c) if (*jstr(c, "uuid")) json_array_append_new(ids, json_string(jstr(c, "uuid")));
    if (json_array_size(ids)) json_object_set_new(c_links, k, ids);
    else json_decref(ids);
  }
  json_decref(links);
  c_chal_idx = json_object();
  size_t i;
  json_array_foreach(c_chal, i, v) json_object_set_new(c_chal_idx, jstr(json_object_get(v, "State"), "Id"), json_integer((json_int_t)i));

  char p[800];
  snprintf(p, sizeof(p), "%s/privacypolicy_pc_en.json", dir);
  FILE *f = g_from_dir ? fopen(p, "rb") : NULL;
  const char *pp = json_string_value(json_object_get(g_embedded, "privacypolicy_pc_en.json"));
  if (pp) {
    c_privacy_len = strlen(pp);
    c_privacy = strdup(pp);
  } else if (f) {
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    c_privacy = malloc(n > 0 ? (size_t)n : 1);
    c_privacy_len = n > 0 ? fread(c_privacy, 1, (size_t)n, f) : 0;
    fclose(f);
  }

  snprintf(g_store_path, sizeof(g_store_path), "%s/profiles.json", g_cfg.data_dir);
  backup_store();
  json_error_t err;
  g_store = json_load_file(g_store_path, 0, &err);
  if (!json_is_object(g_store)) {
    if (access(g_store_path, F_OK) == 0) {
      char bad[700];
      snprintf(bad, sizeof(bad), "%s.bad-%lld", g_store_path, (long long)now_seconds());
      rename(g_store_path, bad);
      LOGE("%s unreadable (%s), kept as %s, starting fresh", g_store_path, err.text, bad);
    }
    json_decref(g_store);
    g_store = json_pack("{s:s, s:{}}", "last", "", "users");
  }
  // Every player owns the baseline inventory (EnsureBaselineInventory).
  json_t *base = json_object_get(c_inv, "UnlockableItems");
  json_t *u;
  json_object_foreach(json_object_get(g_store, "users"), k, u) {
    json_t *inv = json_object_get(u, "inventory");
    size_t a, b;
    json_t *it, *have;
    json_array_foreach(base, a, it) {
      bool found = false;
      json_array_foreach(inv, b, have) if (!strcmp(jstr(have, "Id"), jstr(it, "Id"))) { found = true; break; }
      if (!found) json_array_append_new(inv, json_deep_copy(it));
    }
  }
  g_results = json_object();
  g_ents = json_object();
  json_decref(g_embedded);
  g_embedded = NULL;
  LOGI("local backend (%s content): %zu missions, %zu challenges, %zu unlockables, %zu profiles in %s",
       g_from_dir ? dir : "built-in", json_array_size(json_object_get(c_menu, "Missions")), json_array_size(c_chal), json_array_size(c_unl),
       json_object_size(json_object_get(g_store, "users")), g_store_path);
  return 0;
}

// ---------------------------------------------------------------- player state

static void store_save(void) {
  char tmp[700];
  snprintf(tmp, sizeof(tmp), "%s.tmp", g_store_path);
  if (json_dump_file(g_store, tmp, JSON_COMPACT) || rename(tmp, g_store_path)) LOGE("cannot write %s", g_store_path);
}
static json_t *user_get(const char *id) { return id && *id ? jpath(g_store, "users", id) : NULL; }
static long long uget(json_t *u, const char *k) { return jll(json_object_get(u, k)); }
static void u_set(json_t *u, const char *k, long long v) { json_object_set_new(u, k, json_integer(v)); }

static void ensure_user(const char *external, const char *id, const char *gamertag) {
  json_t *u = user_get(id);
  if (u) {
    json_object_set_new(u, "gamertag", json_string(gamertag));
    return;
  }
  u = json_pack("{s:s, s:s, s:i, s:i, s:i, s:s, s:s, s:{}, s:O, s:{}, s:{}, s:{}, s:[], s:{}}", "external", external,
                "gamertag", gamertag, "xp", 0, "level", 1, "intel", 1000, "session", "", "mission", "", "custom",
                "inventory", json_object_get(c_inv, "UnlockableItems") ?: json_array(), "unlockables", "challenges",
                "rewarded", "missions", "scores");
  json_object_set_new(u, "inventory", json_deep_copy(json_object_get(u, "inventory")));
  json_object_set_new(json_object_get(g_store, "users"), id, u);
  LOGI("created progression for %s (%s)", id, external);
}

typedef struct { long long xp; int level; long long intel; } snap_t;
static snap_t snapshot(json_t *u) {
  snap_t s = {uget(u, "xp"), 0, uget(u, "intel")};
  s.level = level_for_xp(s.xp, client_gamever(u));
  return s;
}
static json_t *snap_json(snap_t s) { return json_pack("{s:I, s:i, s:I}", "Xp", (json_int_t)s.xp, "Level", s.level, "Intel", (json_int_t)s.intel); }

// Mission progressions: array of {m, id, c, t, n} in creation order (the Mac backend's rowid order).
static json_t *mp_row(json_t *u, const char *mid) {
  size_t i;
  json_t *r;
  json_array_foreach(json_object_get(u, "missions"), i, r) if (!strcmp(jstr(r, "m"), mid)) return r;
  return NULL;
}
static json_t *mp_ensure(json_t *u, const char *mid) {
  json_t *r = mp_row(u, mid);
  if (r) return r;
  char id[HS_ID_LEN + 1];
  uuid_v4(id);
  r = json_pack("{s:s, s:s, s:b, s:n, s:n}", "m", mid, "id", id, "c", 0, "t", "n");
  json_array_append_new(json_object_get(u, "missions"), r);
  return r;
}
static bool mission_completed(json_t *u, const char *mid) { return json_is_true(json_object_get(mp_row(u, mid), "c")); }
static json_t *mp_json(const char *uid, const char *mid, const char *progid, bool completed, const char *ctime, const char *next) {
  json_t *o = json_pack("{s:s, s:s, s:s}", "id", progid, "ProfileId", uid, "MissionId", mid);
  json_object_set_new(o, "Common", completed ? json_pack("{s:b, s:s}", "Completed", 1, "CompletionTime", ctime ?: "") : json_null());
  json_object_set_new(o, "Group", next && *next ? json_pack("{s:s}", "NextMissionId", next) : json_null());
  return o;
}
static json_t *mp_row_json(const char *uid, json_t *r) {
  return mp_json(uid, jstr(r, "m"), jstr(r, "id"), json_is_true(json_object_get(r, "c")), json_string_value(json_object_get(r, "t")),
                 json_string_value(json_object_get(r, "n")));
}
static json_t *mission_progressions(const char *uid, json_t *u) {
  json_t *list = json_array();
  size_t i;
  json_t *r;
  json_array_foreach(json_object_get(u, "missions"), i, r) {
    bool completed = json_is_true(json_object_get(r, "c"));
    const char *next = json_string_value(json_object_get(r, "n"));
    json_t *m = mission_by_id(jstr(r, "m")), *ch = m ? mission_children(m) : NULL;
    if (ch) {  // escalation group: completed once every tier is, next = first open tier
      bool all = true;
      next = NULL;
      size_t j;
      json_t *c;
      json_array_foreach(ch, j, c) if (!mission_completed(u, json_string_value(c) ?: "")) {
        if (!next) next = json_string_value(c);
        all = false;
      }
      if (all) next = json_string_value(json_array_get(ch, json_array_size(ch) - 1));
      completed = all;
    }
    json_array_append_new(list, mp_json(uid, jstr(r, "m"), jstr(r, "id"), completed, json_string_value(json_object_get(r, "t")), next));
  }
  return list;
}

static void append_unique(json_t *arr, const char *s) {
  size_t i;
  json_t *v;
  json_array_foreach(arr, i, v) if (!strcmp(json_string_value(v), s)) return;
  json_array_append_new(arr, json_string(s));
}
// completeMission: marks the mission, earlier escalation tiers and sequential unlocks.
static void complete_mission(const char *uid, json_t *u, const char *mid, json_t *changed_out, json_t *auto_out) {
  char now[48];
  now_dotnet(now, sizeof(now));
  json_t *ids = json_array();
#define MARK(row, nextv)                                         \
  do {                                                            \
    json_object_set_new(row, "c", json_true());                   \
    json_object_set_new(row, "t", json_string(now));              \
    if (nextv) json_object_set_new(row, "n", json_string(nextv)); \
  } while (0)
  MARK(mp_ensure(u, mid), (const char *)NULL);
  append_unique(ids, mid);
  const char *group;
  json_t *children;
  size_t index;
  if (escalation_context(mid, &group, &children, &index)) {
    for (size_t i = 0; i < index; i++) {
      const char *c = json_string_value(json_array_get(children, i));
      if (!mission_completed(u, c)) {
        MARK(mp_ensure(u, c), (const char *)NULL);
        append_unique(ids, c);
        json_array_append_new(auto_out, json_string(c));
      }
    }
    const char *next = NULL;
    bool all = true;
    size_t j;
    json_t *c;
    json_array_foreach(children, j, c) if (!mission_completed(u, json_string_value(c))) {
      if (!next) next = json_string_value(c);
      all = false;
    }
    if (all) next = json_string_value(json_array_get(children, json_array_size(children) - 1));
    json_t *g = mp_ensure(u, group);
    if (all) MARK(g, next);
    else {
      json_object_set_new(g, "c", json_false());
      json_object_set_new(g, "t", json_null());
      json_object_set_new(g, "n", next ? json_string(next) : json_null());
    }
    append_unique(ids, group);
  }
  size_t i, j;
  json_t *list, *x;
  json_array_foreach(json_object_get(c_menu, "MissionLists"), i, list) {
    json_t *ms = json_object_get(list, "Missions");
    if (json_array_size(ms) < 2) continue;
    json_array_foreach(ms, j, x) if (!strcmp(json_string_value(x) ?: "", mid) && j + 1 < json_array_size(ms)) {
      MARK(mp_ensure(u, mid), json_string_value(json_array_get(ms, j + 1)));
      append_unique(ids, mid);
      break;
    }
  }
#undef MARK
  json_array_foreach(ids, i, x) json_array_append_new(changed_out, mp_row_json(uid, mp_row(u, json_string_value(x))));
  json_decref(ids);
}
static void apply_rewards(const char *uid, json_t *u, long long xp, long long intel, const char *mid, snap_t *old, snap_t *upd,
                          json_t *mps, json_t *autot) {
  *old = snapshot(u);
  *upd = *old;
  upd->xp = old->xp + xp;
  upd->intel = old->intel + intel;
  if (upd->intel < 0) upd->intel = 0;
  upd->level = level_for_xp(upd->xp, client_gamever(u));
  u_set(u, "xp", upd->xp);
  u_set(u, "level", upd->level);
  u_set(u, "intel", upd->intel);
  if (mid && *mid) complete_mission(uid, u, mid, mps, autot);
}

static json_t *best_score(json_t *u, const char *mid) { return json_array_get(jpath(u, "scores", mid), 0); }
static void add_score(json_t *u, const char *mid, long long score, json_t *details) {
  json_t *scores = json_object_get(u, "scores"), *list = json_object_get(scores, mid);
  if (!list) json_object_set_new(scores, mid, list = json_array());
  size_t pos = 0;
  while (pos < json_array_size(list) && jll(json_object_get(json_array_get(list, pos), "Score")) >= score) pos++;
  json_array_insert_new(list, pos, json_pack("{s:I, s:I, s:I, s:I}", "Score", (json_int_t)score, "Time", (json_int_t)jll(jci(details, "Time")),
                                             "Precision", (json_int_t)jll(jci(details, "Precision")), "Flair", (json_int_t)jll(jci(details, "Flair"))));
  while (json_array_size(list) > 10) json_array_remove(list, 10);
}
static json_t *score_details(json_t *s) {
  return json_pack("{s:I, s:I, s:I}", "Time", (json_int_t)jll(json_object_get(s, "Time")), "Precision",
                   (json_int_t)jll(json_object_get(s, "Precision")), "Flair", (json_int_t)jll(json_object_get(s, "Flair")));
}

// ---------------------------------------------------------------- challenges

typedef struct {
  json_t *o;
  const char *id, *tag0;
  bool tier, grants;
  int cs;
  double pc, pm;
  bool newly, changed;
} chal_t;

// The catalog with this player's states applied (PlayerChallenges). Free with chal_free.
static chal_t *player_challenges(json_t *u, json_t **arr_out, size_t *n_out) {
  json_t *arr = json_deep_copy(c_chal);
  size_t n = json_array_size(arr);
  chal_t *c = calloc(n ? n : 1, sizeof(*c));
  json_t *states = json_object_get(u, "challenges");
  for (size_t i = 0; i < n; i++) {
    json_t *o = json_array_get(arr, i), *st = json_object_get(o, "State"), *kd = json_object_get(o, "KntDefinition");
    c[i].o = o;
    c[i].id = jstr(st, "Id");
    c[i].tag0 = json_string_value(json_array_get(json_object_get(kd, "Tags"), 0));
    const char *name = jstr(json_object_get(o, "Definition"), "Name");
    c[i].tier = strcasestr(name, "COMPLETETIER") != NULL;
    c[i].grants = json_array_size(jpath(kd, "Rewards", "Unlockables")) > 0;
    c[i].cs = (int)jll(json_object_get(st, "CompletionState"));
    c[i].pc = jd(json_object_get(st, "ProgressCurrent"));
    c[i].pm = jd(json_object_get(st, "ProgressMax"));
    c[i].newly = json_is_true(jpath(o, "KntState", "NewlyCompleted"));
    json_t *s = json_object_get(states, c[i].id);
    if (s) {
      c[i].cs = (int)jll(json_array_get(s, 0));
      c[i].pc = jd(json_array_get(s, 1));
      c[i].pm = jd(json_array_get(s, 2));
      c[i].newly = json_is_true(json_array_get(s, 3));
    }
  }
  *arr_out = arr;
  *n_out = n;
  return c;
}
static json_t *chal_state(chal_t *c) {
  return json_pack("{s:s, s:i, s:o, s:o}", "Id", c->id, "CompletionState", c->cs, "ProgressCurrent", jnum(c->pc), "ProgressMax", jnum(c->pm));
}
static void chal_sync(chal_t *c, size_t n) {  // write the C-side state back into the JSON objects
  for (size_t i = 0; i < n; i++) {
    json_t *st = json_object_get(c[i].o, "State");  // in place: c[i].id points into it
    json_object_set_new(st, "CompletionState", json_integer(c[i].cs));
    json_object_set_new(st, "ProgressCurrent", jnum(c[i].pc));
    json_object_set_new(st, "ProgressMax", jnum(c[i].pm));
    json_object_set_new(c[i].o, "KntState", json_pack("{s:b}", "NewlyCompleted", c[i].newly));
  }
}
static long chal_find(chal_t *c, size_t n, const char *id) {
  json_t *ix = json_object_get(c_chal_idx, id);
  if (ix && (size_t)json_integer_value(ix) < n && !strcmp(c[json_integer_value(ix)].id, id)) return (long)json_integer_value(ix);
  for (size_t i = 0; i < n; i++) if (!strcmp(c[i].id, id)) return (long)i;
  return -1;
}

// recalcParentProgress: parents follow their linked children, or the completed siblings that share
// their first tag (only COMPLETETIER siblings inside an escalation). Repeats until nothing moves.
static void recalc_parents(chal_t *c, size_t n, json_t *auto_ids, json_t *states) {
  bool *snap = calloc(n ? n : 1, 1);
  for (;;) {
    bool progressed = false;
    for (size_t j = 0; j < n; j++) snap[j] = c[j].cs == 2;
    for (size_t i = 0; i < n; i++) {
      chal_t *pc = &c[i];
      if (pc->pm <= 1 || pc->cs == 2) continue;
      json_t *children = json_object_get(c_links, pc->id);
      if (children) {
        double done = 0;
        size_t k;
        json_t *cid;
        json_array_foreach(children, k, cid) {
          long x = chal_find(c, n, json_string_value(cid));
          if (x >= 0 && snap[x]) done++;
        }
        double target = (double)json_array_size(children);
        if (target > pc->pm) target = pc->pm;
        if (done > pc->pm) done = pc->pm;
        if (done != pc->pc) {
          pc->pc = done;
          pc->changed = progressed = true;
          if (done >= target) pc->cs = 2, pc->pc = pc->pm, pc->newly = true;
        }
        continue;
      }
      if (!pc->tag0) continue;
      bool escalation = false;
      for (size_t j = 0; j < n && !escalation; j++) escalation = c[j].tag0 && !strcmp(c[j].tag0, pc->tag0) && c[j].tier;
      if (!escalation && !pc->grants) continue;
      double done = 0;
      for (size_t j = 0; j < n; j++) {
        if (!strcmp(c[j].id, pc->id) || c[j].cs != 2 || !c[j].tag0 || strcmp(c[j].tag0, pc->tag0)) continue;
        if (escalation && !c[j].tier) continue;
        done++;
      }
      if (done > pc->pm) done = pc->pm;
      if (done == pc->pc) continue;
      pc->pc = done;
      pc->changed = progressed = true;
      if (done >= pc->pm) pc->cs = 2, pc->pc = pc->pm, pc->newly = true;
    }
    if (!progressed) break;
  }
  free(snap);
  for (size_t i = 0; i < n; i++) {
    if (!c[i].changed) continue;
    if (states) json_array_append_new(states, chal_state(&c[i]));
    if (auto_ids && c[i].cs == 2) json_array_append_new(auto_ids, json_string(c[i].id));
  }
}

static void save_challenge_states(json_t *u, chal_t *c, size_t n) {
  json_t *states = json_object_get(u, "challenges");
  for (size_t i = 0; i < n; i++) {
    json_t *def = json_object_get(json_array_get(c_chal, i), "State");
    bool is_default = c[i].cs == jll(json_object_get(def, "CompletionState")) && c[i].pc == jd(json_object_get(def, "ProgressCurrent")) &&
                      c[i].pm == jd(json_object_get(def, "ProgressMax")) && !c[i].newly;
    if (is_default) json_object_del(states, c[i].id);
    else json_object_set_new(states, c[i].id, json_pack("[i, o, o, b]", c[i].cs, jnum(c[i].pc), jnum(c[i].pm), c[i].newly));
  }
}

static void set_unlockable_state(json_t *u, const char *id, int state) {
  json_t *def = unlockable_by_id(id), *map = json_object_get(u, "unlockables");
  if (def && jll(jpath(def, "UnlockableState", "State")) == state) json_object_del(map, id);
  else json_object_set_new(map, id, json_integer(state));
}
static bool grant_unlockable(json_t *u, const char *id, const char *type, long long cost) {
  if (cost > 0) {
    long long intel = uget(u, "intel");
    if (intel < cost) {
      LOGI("blocked purchase of %s: %lld Intel, needs %lld", id, intel, cost);
      return false;
    }
    u_set(u, "intel", intel - cost);
  }
  json_array_append_new(json_object_get(u, "inventory"), json_pack("{s:s, s:i, s:s, s:b}", "Id", id, "Amount", 1, "Type", type, "IsNew", 1));
  return true;
}
static void grant_rewards_unlockables(json_t *u, json_t *chal_obj) {
  size_t i;
  json_t *x;
  json_array_foreach(jpath(json_object_get(chal_obj, "KntDefinition"), "Rewards", "Unlockables"), i, x) {
    const char *id = json_string_value(x);
    if (!id) continue;
    grant_unlockable(u, id, unlockable_type(id), 0);
    set_unlockable_state(u, id, 1);
  }
}
static json_t *challenge_def(const char *id, chal_t *c, size_t n) {  // challengeByID
  for (size_t i = 0; i < n; i++)
    if (!strcmp(c[i].id, id) || !strcmp(jstr(json_object_get(c[i].o, "Definition"), "Id"), id)) return json_deep_copy(c[i].o);
  json_t *lists[2] = {c_chal, json_is_array(c_mosaic) ? c_mosaic : json_object_get(c_mosaic, "Challenges")};
  for (int l = 0; l < 2; l++) {
    size_t i;
    json_t *o;
    json_array_foreach(lists[l], i, o) if (!strcmp(jstr(json_object_get(o, "State"), "Id"), id) ||
                                           !strcmp(jstr(json_object_get(o, "Definition"), "Id"), id)) return json_deep_copy(o);
  }
  return NULL;
}

static void complete_challenges(const char *uid, json_t *u, json_t *ids, json_t *completed, json_t *updated) {
  if (!json_array_size(ids)) return;
  json_t *rewarded = json_object_get(u, "rewarded"), *arr;
  size_t n;
  chal_t *c = player_challenges(u, &arr, &n);
  chal_sync(c, n);
  long long xp = 0, intel = 0;
  bool modified = false;
  size_t i;
  json_t *v;
  json_array_foreach(ids, i, v) {
    const char *id = json_string_value(v);
    if (!id || !*id || json_object_get(rewarded, id)) continue;
    json_t *def = challenge_def(id, c, n);
    if (!def) continue;
    for (size_t j = 0; j < n; j++)
      if (!strcmp(c[j].id, id)) {
        c[j].cs = 2, c[j].pc = c[j].pm, c[j].newly = true;
        json_array_append_new(updated, chal_state(&c[j]));
        modified = true;
        break;
      }
    json_t *rewards = json_object_get(json_object_get(def, "KntDefinition"), "Rewards");
    xp += jll(json_object_get(rewards, "Xp"));
    intel += jll(json_object_get(rewards, "Intel"));
    json_array_append_new(completed, json_string(id));
    grant_rewards_unlockables(u, def);
    json_decref(def);
  }
  if (json_array_size(completed)) {
    json_t *parents = json_array();
    recalc_parents(c, n, parents, updated);
    modified = modified || json_array_size(parents);
    json_array_foreach(parents, i, v) {
      const char *pid = json_string_value(v);
      if (json_object_get(rewarded, pid)) continue;
      long x = chal_find(c, n, pid);
      if (x < 0 || c[x].cs != 2) continue;
      json_t *rewards = json_object_get(json_object_get(c[x].o, "KntDefinition"), "Rewards");
      xp += jll(json_object_get(rewards, "Xp"));
      intel += jll(json_object_get(rewards, "Intel"));
      json_array_append_new(completed, json_string(pid));
      grant_rewards_unlockables(u, c[x].o);
      LOGI("auto-completed parent challenge %s", pid);
    }
    json_decref(parents);
  }
  if (modified) save_challenge_states(u, c, n);
  if (json_array_size(completed)) {
    json_array_foreach(completed, i, v) json_object_set_new(rewarded, json_string_value(v), json_true());
    if (xp > 0 || intel > 0) {
      snap_t o, w;
      apply_rewards(uid, u, xp, intel, NULL, &o, &w, NULL, NULL);
      LOGI("challenge rewards: +%lld XP, +%lld Intel", xp, intel);
    }
  }
  free(c);
  json_decref(arr);
}

// ---------------------------------------------------------------- request plumbing

typedef struct {
  http_req_t *req;
  http_res_t *res;
  json_t *body;     // parsed JSON body or NULL
  bool body_ok;     // the body parsed as JSON
  const char *uid;  // the player, or NULL
  json_t *u;
} ctx_t;

static void res_text(http_res_t *res, int status, const char *text) {
  free(res->body);
  res->status = status;
  res->content_type = "text/plain; charset=utf-8";
  res->body = strdup(text);
  res->body_len = strlen(text);
}
// Nothing may follow the JSON, not even a newline: the game's own buffer for it overflows.
static void res_raw_json(http_res_t *res, const char *s) {
  free(res->body);
  res->status = 200;
  res->content_type = "application/json";
  res->body = strdup(s);
  res->body_len = strlen(s);
}
static void base_url(http_req_t *req, char *out, size_t n) {
  const char *proto = http_header(req, "X-Forwarded-Proto"), *host = http_header(req, "X-Forwarded-Host");
  if (!host || !*host) host = http_header(req, "Host");
  snprintf(out, n, "%s://%s", proto && *proto ? proto : "http", host && *host ? host : g_cfg.patch_domain);
}

// The player: the bearer token's subject when the game sends one (it only does over https), else
// the last profile that logged in on this console.
static const char *request_user(http_req_t *req) {
  const char *auth = http_header(req, "Authorization");
  if (auth && str_iprefix(auth, "bearer ")) {
    const char *t = auth + 7, *d1 = strchr(t, '.'), *d2 = d1 ? strchr(d1 + 1, '.') : NULL;
    if (d2) {
      unsigned char buf[1024];
      size_t len = unb64url(d1 + 1, (size_t)(d2 - d1 - 1), buf, sizeof(buf) - 1);
      buf[len] = 0;
      json_t *p = json_loads((char *)buf, 0, NULL);
      const char *sub = jstr(p, "sub");
      json_t *u = user_get(sub);
      json_decref(p);
      if (u) {
        const char *k;
        json_t *v;
        json_object_foreach(json_object_get(g_store, "users"), k, v) if (v == u) return k;
      }
    }
  }
  const char *last = jstr(g_store, "last");
  if (user_get(last)) return json_string_value(json_object_get(g_store, "last"));
  return NULL;
}

static void issue_token(ctx_t *x, const char *uid, json_t *u) {
  long long now = now_seconds();
  u_set(u, "iat", now);
  u_set(u, "exp", now + TOKEN_TTL);
  json_object_set_new(g_store, "last", json_string(uid));
  store_save();
  const char *ext = jstr(u, "external"), *colon = strchr(ext, ':');
  json_t *claims = json_pack("{s:s, s:s, s:s, s:I, s:I}", "sub", uid, "platform", colon ? "" : "unknown", "userid", colon ? colon + 1 : ext,
                             "iat", (json_int_t)now, "exp", (json_int_t)(now + TOKEN_TTL));
  if (colon) json_object_set_new(claims, "platform", json_stringn(ext, (size_t)(colon - ext)));
  char *cj = json_dumps(claims, JSON_COMPACT);
  json_decref(claims);
  static const char HDR[] = "{\"alg\":\"HS256\",\"typ\":\"JWT\"}";
  size_t cl = strlen(cj);
  char *tok = malloc(64 + (sizeof(HDR) + cl) * 2), sig[65];
  b64url((const unsigned char *)HDR, sizeof(HDR) - 1, tok);
  strcat(tok, ".");
  b64url((const unsigned char *)cj, cl, tok + strlen(tok));
  random_hex(sig, 24);
  strcat(tok, ".");
  strcat(tok, sig);
  free(cj);
  LOGI("issued access token for %s", uid);
  http_res_json(x->res, 200, json_pack("{s:s, s:i, s:s, s:s, s:s}", "access_token", tok, "expires_in", TOKEN_TTL, "token_type", "bearer",
                                       "refresh_token", uid, "scope", "ioi:games offline_access"));
  free(tok);
}

static void form_merge(json_t *form, const char *s) {  // key=value&... into form (first value wins, like url.Values.Get)
  if (!s) return;
  while (*s) {
    const char *amp = strchr(s, '&'), *end = amp ? amp : s + strlen(s), *eq = memchr(s, '=', (size_t)(end - s));
    char key[128];
    snprintf(key, sizeof(key), "%.*s", (int)((eq ? eq : end) - s), s);
    if (*key && !json_object_get(form, key)) {
      char val[512];
      size_t o = 0;
      for (const char *p = eq ? eq + 1 : end; p < end && o + 1 < sizeof(val); p++) {
        if (*p == '+') val[o++] = ' ';
        else if (*p == '%' && p + 2 < end && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
          char h[3] = {p[1], p[2], 0};
          val[o++] = (char)strtol(h, NULL, 16);
          p += 2;
        } else val[o++] = *p;
      }
      val[o] = 0;
      json_object_set_new(form, key, json_string(val));
    }
    s = amp ? amp + 1 : end;
  }
}

static void h_oauth(ctx_t *x) {
  json_t *form = json_object();
  form_merge(form, x->req->query);
  form_merge(form, x->req->body);
  const char *grant = jstr(form, "grant_type");
  if (!strcmp(grant, "refresh_token")) {
    const char *uid = jstr(form, "refresh_token");
    json_t *u = user_get(uid);
    if (!*uid) http_res_json(x->res, 400, json_pack("{s:s}", "error", "missing refresh_token"));
    else if (!u) http_res_json(x->res, 401, json_pack("{s:s}", "error", "invalid_grant"));
    else issue_token(x, uid, u);
    json_decref(form);
    return;
  }
  const char *platform = "unknown", *field = "userid";
  if (!strcmp(grant, "external_steam")) platform = "steam", field = "steam_userid";
  else if (!strcmp(grant, "external_epic")) platform = "epic", field = "epic_userid";
  else if (!strcmp(grant, "external_apple")) platform = "apple", field = "apple_userid";
  else if (!strcmp(grant, "external_psn")) platform = "psn", field = "psn_userid";
  const char *pid = jstr(form, field);
  if (!*grant || !*pid) {
    http_res_json(x->res, 400, json_pack("{s:s}", "error", "missing grant_type or external user id"));
    json_decref(form);
    return;
  }
  const char *gamertag = pid;
  if (!strcmp(platform, "psn") && *jstr(form, "psn_onlineid")) gamertag = jstr(form, "psn_onlineid");
  char external[256], uid[HS_ID_LEN + 1];
  snprintf(external, sizeof(external), "%s:%s", platform, pid);
  if (*jstr(form, "pId")) snprintf(uid, sizeof(uid), "%s", jstr(form, "pId"));
  else uuid_v5_oid(external, uid);
  ensure_user(external, uid, gamertag);
  issue_token(x, uid, user_get(uid));
  json_decref(form);
}

static void h_config(ctx_t *x, const char *name, const char *version) {
  char base[300], gv[64], q[128] = "";
  base_url(x->req, base, sizeof(base));
  // GAME_VER echoes the client's version (dots or underscores) when it is three numbers.
  snprintf(gv, sizeof(gv), "%s", version);
  for (char *p = gv; *p; p++) if (*p == '_') *p = '.';
  int a, b, c;
  char extra;
  if (sscanf(gv, "%d.%d.%d%c", &a, &b, &c, &extra) != 3 || strspn(gv, "0123456789.") != strlen(gv)) snprintf(gv, sizeof(gv), "1.1.6");
  http_form_get(x->req->query, "issuer", q, sizeof(q));
  char ingest[340], files[340], agree[400], res[340], aud[96];
  snprintf(ingest, sizeof(ingest), "%s/ingest", base);
  snprintf(files, sizeof(files), "%s/files/onlineconfig.json", base);
  snprintf(agree, sizeof(agree), "%s/files/privacypolicy/knt/privacypolicy.json", base);
  snprintf(res, sizeof(res), "%s/resources-1-0", base);
  snprintf(aud, sizeof(aud), "%s_1", strcmp(name, "pc-prod") ? name : "steam-prod");
  json_t *v = json_pack("{s:s, s:s, s:s, s:{s:{s:s, s:s, s:s, s:s}, s:{s:s, s:s, s:s, s:s}, s:{s:s, s:s}, s:{s:s}, s:{s:s, s:s, s:s}}}",
                        "Name", name, "GAME_VER", gv, "ISSUER_ID", q, "SERVER_VER", "Metrics", "MetricsServerHost", ingest,
                        "MetricsServerServicePath", "", "MetricsRouterBaseUrl", ingest, "MetricsRouterNamespace", "knt",
                        "Authentication", "AuthenticationHost", base, "AuthenticationServicePathConfiguration",
                        "authentication/api/configuration", "UserChannelServicePath", "services", "PingPath", "/ping",
                        "Configuration", "Url", files, "AgreementUrl", agree, "Resources", "ResourcesServicePath", res,
                        "GlobalAuthentication", "AuthenticationHost", base, "OAuthPath", "oauth/token", "RequestedAudience", aud);
  http_res_json(x->res, 200, json_pack("{s:[o]}", "Versions", v));
}

static void h_init(ctx_t *x) {
  if (!x->u) {
    res_text(x->res, 401, "unauthorized");
    return;
  }
  char base[300], blobsig[256], exp_s[32], now[48], bloburl[340], token[256];
  base_url(x->req, base, sizeof(base));
  const char *ext = jstr(x->u, "external"), *colon = strchr(ext, ':');
  snprintf(token, sizeof(token), "%lld-%lld-%.*s-%s", uget(x->u, "exp"), uget(x->u, "iat"), colon ? (int)(colon - ext) : 7,
           colon ? ext : "unknown", colon ? colon + 1 : ext);
  time_t e = (time_t)(now_seconds() + TOKEN_TTL);
  struct tm tm;
  gmtime_r(&e, &tm);
  strftime(exp_s, sizeof(exp_s), "%Y-%m-%dT%H%%3A%M%%3A%SZ", &tm);
  snprintf(blobsig, sizeof(blobsig), "?sv=2025-01-05&se=%s&sr=c&sp=r&sig=local-stub-signature", exp_s);
  snprintf(bloburl, sizeof(bloburl), "%s/resources-1-1/", base);
  now_dotnet(now, sizeof(now));
  strcat(now, "Z");
  http_res_json(x->res, 200, json_pack("{s:s, s:{s:s, s:s, s:i}, s:s, s:s, s:s, s:{s:i, s:s, s:s}}", "token", token, "blobconfig", "bloburl",
                                       bloburl, "blobsig", blobsig, "blobsigduration", TOKEN_TTL * 1000, "profileid", x->uid,
                                       "serverversion", "1.1.0.26", "servertimeutc", now, "profileinit", "ias", 2, "email",
                                       "player@localhost", "baseurl", "https://localhost"));
}

static void h_onlineconfig(ctx_t *x) {
  res_raw_json(x->res, "{\"Online\":{\"BlobSignatureRenewalMinutes\":5,\"BlobSignatureRenewalCooldownSeconds\":30,"
                       "\"GPSTokenRenewalMinutes\":5,\"GPSTokenRenewalCooldownSeconds\":30,\"DefaultHttpTimeout\":30,"
                       "\"WebSocketsRoute\":\"authentication/ws\",\"DefaultWebSocketTimeout\":30,\"WebSocketsEnabled\":false}}");
}

static void h_privacy(ctx_t *x) {
  free(x->res->body);
  x->res->status = 200;
  x->res->content_type = "application/json";
  x->res->body = malloc(c_privacy_len + 1);
  memcpy(x->res->body, c_privacy ? c_privacy : "", c_privacy_len);
  x->res->body_len = c_privacy_len;
  snprintf(x->res->extra_headers, sizeof(x->res->extra_headers), "x-ms-meta-version: 20260529\r\n");
}

static void h_resources(ctx_t *x, const char *path) {
  char buf[1400];
  snprintf(buf, sizeof(buf),
           "<?xml version=\"1.0\" encoding=\"utf-8\"?><Error><Code>BlobNotFound</Code><Message>The specified blob does not exist: %s</Message></Error>",
           path);
  res_text(x->res, 404, buf);
  x->res->content_type = "application/xml";
}

// ---------------------------------------------------------------- services

static json_t *menu_for(ctx_t *x) {
  json_t *m = json_deep_copy(c_menu), *missions = json_object_get(m, "Missions"), *later = json_object();
  int ver = client_gamever(x->u);
  json_object_set_new(m, "PlayerLevels", json_pack("{s:o}", "XpThresholds", xp_thresholds(ver)));
  for (size_t i = json_array_size(missions); i-- > 0;) {
    json_t *ms = json_array_get(missions, i);
    if (!mission_later(ms, ver)) {
      as_of(ms, jstr(ms, "id"), ver);
      continue;
    }
    json_object_set_new(later, jstr(ms, "id"), json_true());
    json_array_remove(missions, i);
  }
  json_t *progs = mission_progressions(x->uid, x->u);
  if (json_object_size(later)) {
    size_t i;
    json_t *list;
    if (ver < GAMEVER(1, 4, 0))
      for (size_t j = json_array_size(json_object_get(m, "MissionLists")); j-- > 0;)
        if (!strcmp(jstr(json_array_get(json_object_get(m, "MissionLists"), j), "Name"), "KNT_Arenas"))
          json_array_remove(json_object_get(m, "MissionLists"), j);
    json_array_foreach(json_object_get(m, "MissionLists"), i, list) {
      json_t *ids = json_object_get(list, "Missions");
      for (size_t j = json_array_size(ids); j-- > 0;)
        if (json_object_get(later, json_string_value(json_array_get(ids, j)) ?: "")) json_array_remove(ids, j);
    }
    for (size_t j = json_array_size(progs); j-- > 0;)
      if (json_object_get(later, jstr(json_array_get(progs, j), "MissionId"))) json_array_remove(progs, j);
  }
  json_decref(later);
  json_object_set_new(m, "MissionProgressions", progs);
  return m;
}
static void s_menu(ctx_t *x) { http_res_json(x->res, 200, menu_for(x)); }
// Game 1.4 reads each mission one level down, next to what it takes to play it.
static void s_menu_v2(ctx_t *x) {
  json_t *m = menu_for(x), *out = json_array(), *ms;
  size_t i;
  json_array_foreach(json_object_get(m, "Missions"), i, ms) {
    json_t *ents = json_deep_copy(jpath(ms, "Gameplay", "Entitlements"));
    json_array_append_new(out, json_pack("{s:O, s:[], s:[], s:o}", "Mission", ms, "EnginePackageNames", "IoiAccountEntitlements",
                                         "PlatformEntitlements", json_is_array(ents) ? ents : json_array()));
  }
  json_object_set_new(m, "Missions", out);
  http_res_json(x->res, 200, m);
}
static void s_progression(ctx_t *x) {
  snap_t s = snapshot(x->u);
  http_res_json(x->res, 200, json_pack("{s:{s:I, s:i}}", "PlayerProgression", "Xp", (json_int_t)s.xp, "Level", s.level));
}
static bool owns(json_t *u, const char *id) {
  size_t i;
  json_t *it;
  json_array_foreach(json_object_get(u, "inventory"), i, it) if (!strcmp(jstr(it, "Id"), id)) return true;
  return false;
}
// How many of a gadget a player carries: one for each of its slots they own.
static long long owned_slots(json_t *u, const char *gadget) {
  long long n = 0;
  size_t i, k;
  json_t *o, *g;
  json_array_foreach(c_unl, i, o) {
    if (strcmp(jstr(o, "Type"), "gadget_slot")) continue;
    json_array_foreach(json_object_get(o, "Unlocks"), k, g)
      if (!strcmp(json_string_value(g) ?: "", gadget) && owns(u, jstr(json_object_get(o, "UnlockableState"), "Id"))) n++;
  }
  return n;
}
// The second and third slot of each gadget aren't sold: they come with the rank, once the story is far enough.
// Not for clients older than 1.3.0, which nobody has seen with them.
static void grant_slots(json_t *u) {
  if (client_gamever(u) < GAMEVER(1, 3, 0)) return;
  bool granted = false;
  const char *reached = jstr(json_object_get(u, "custom"), "CustomProfileCheckpoints");
  int level = snapshot(u).level;
  size_t i;
  json_t *o;
  json_array_foreach(c_unl, i, o) {
    const char *id = jstr(json_object_get(o, "UnlockableState"), "Id"), *at = jstr(o, "RequiredCheckpoint");
    if (strcmp(jstr(o, "Type"), "gadget_slot") || json_is_true(json_object_get(o, "IntelShop")) || strstr(jstr(o, "Title"), "_DEFAULT_") ||
        level < jll(json_object_get(o, "RequiredLevel")) || (*at && !strstr(reached, at)) || owns(u, id))
      continue;
    grant_unlockable(u, id, "gadget_slot", 0);
    set_unlockable_state(u, id, 1);
    LOGI("rank %d: %s", level, jstr(o, "Title"));
    granted = true;
  }
  if (granted) store_save();
}
static void s_inventory(ctx_t *x) {
  grant_slots(x->u);
  json_t *items = json_array();
  size_t i;
  json_t *it;
  int ver = client_gamever(x->u);
  json_array_foreach(json_object_get(x->u, "inventory"), i, it) {
    if (unlockable_later(jstr(it, "Id"), ver)) continue;
    long long amount = jll(json_object_get(it, "Amount")), slots = owned_slots(x->u, jstr(it, "Id"));
    json_array_append_new(items, json_pack("{s:s, s:I, s:s, s:b}", "Id", jstr(it, "Id"), "Amount", (json_int_t)(slots > amount ? slots : amount),
                                           "Type", jstr(it, "Type"), "IsNew", json_is_true(json_object_get(it, "IsNew"))));
  }
  http_res_json(x->res, 200, json_pack("{s:o, s:{s:{s:I}}}", "UnlockableItems", items, "Wallet", "Currency", "Intel", (json_int_t)uget(x->u, "intel")));
}
static void s_unlockables(ctx_t *x) {
  grant_slots(x->u);
  json_t *list = json_deep_copy(c_unl), *states = json_object_get(x->u, "unlockables");
  snap_t s = snapshot(x->u);
  int ver = client_gamever(x->u);
  size_t i;
  json_t *o;
  for (i = json_array_size(list); i-- > 0;) {
    const char *id = jstr(json_object_get(json_array_get(list, i), "UnlockableState"), "Id");
    if (unlockable_later(id, ver)) json_array_remove(list, i);
    else as_of(json_array_get(list, i), id, ver);
  }
  json_array_foreach(list, i, o) {
    json_t *st = json_object_get(o, "UnlockableState"), *mine = json_object_get(states, jstr(st, "Id"));
    if (mine) json_object_set(st, "State", mine);
    bool lvl = s.level >= jll(json_object_get(o, "RequiredLevel")), price = uget(x->u, "intel") >= jll(json_object_get(o, "PriceValue"));
    json_object_set_new(o, "LevelOk", json_boolean(lvl));
    json_object_set_new(o, "PriceOk", json_boolean(price));
    json_object_set_new(o, "CanBuy", json_boolean(jll(json_object_get(st, "State")) == 0 && lvl && price));
  }
  http_res_json(x->res, 200, list);
}
static void s_acquire(ctx_t *x) {
  const char *id = jstr(x->body, "unlockableId");
  if (!*id) id = jstr(x->body, "Id");
  if (x->body_ok && *id) {
    if (!grant_unlockable(x->u, id, unlockable_type(id), (long long)jd(jci(x->body, "priceAmount")))) {
      res_text(x->res, 400, "{\"error\": \"Insufficient Intel\"}");
      return;
    }
    set_unlockable_state(x->u, id, 1);
    store_save();
  }
  res_raw_json(x->res, "{}");
}

static void s_challenges(ctx_t *x) {
  json_t *arr;
  size_t n;
  chal_t *c = player_challenges(x->u, &arr, &n);
  if (!n) {
    free(c);
    json_decref(arr);
    res_raw_json(x->res, "[]");
    return;
  }
  recalc_parents(c, n, NULL, NULL);
  chal_sync(c, n);
  const char *q = jstr(x->body, "query");
  int ver = client_gamever(x->u);
  for (size_t i = 0; i < n; i++) as_of(c[i].o, c[i].id, ver);
  json_t *out = arr;
  if (*q && !str_ieq(q, "all")) {
    out = json_null();  // Go's nil slice when nothing matches
    for (size_t i = 0; i < n; i++) {
      if (challenge_later(c[i].o, ver)) continue;
      bool match = false;
      size_t k;
      json_t *tag;
      json_array_foreach(jpath(c[i].o, "KntDefinition", "Tags"), k, tag) {
        for (const char *p = q; *p && !match;) {
          const char *bar = strchr(p, '|'), *end = bar ? bar : p + strlen(p);
          const char *t = json_string_value(tag) ?: "";
          match = strlen(t) == (size_t)(end - p) && !strncasecmp(t, p, (size_t)(end - p));
          p = bar ? bar + 1 : end;
        }
        if (match) break;
      }
      if (match) {
        if (json_is_null(out)) out = json_array();
        json_array_append(out, c[i].o);
      }
    }
    json_decref(arr);
  } else {
    for (size_t i = n; i-- > 0;)
      if (challenge_later(c[i].o, ver)) json_array_remove(arr, i);  // c[i].o is not used after this
  }
  free(c);
  http_res_json(x->res, 200, out);
}
static void s_mosaic(ctx_t *x) {
  const char *mid = jstr(x->body, "missionId"), *pid = jstr(x->body, "profileId");
  if (!*pid) pid = x->uid ? x->uid : "";
  json_t *list = json_array();
  char mission[128];
  snprintf(mission, sizeof(mission), "%s", mid);
  if (*pid) {
    json_t *u = user_get(pid), *arr;
    size_t n;
    chal_t *c = player_challenges(u, &arr, &n);
    if (n) {
      recalc_parents(c, n, NULL, NULL);
      chal_sync(c, n);
      if (!*mission && u) snprintf(mission, sizeof(mission), "%s", jstr(u, "mission"));
      json_t *mtags = jpath(mission_by_id(mission), "Gameplay", "Tags");
      int ver = client_gamever(u);
      for (size_t i = 0; i < n; i++) {
        if (challenge_later(c[i].o, ver)) continue;
        bool hit = false;
        size_t k, l;
        json_t *ct, *mt;
        json_array_foreach(jpath(c[i].o, "KntDefinition", "Tags"), k, ct) {
          const char *t = json_string_value(ct) ?: "";
          if (!strcmp(t, "online_global")) hit = true;
          json_array_foreach(mtags, l, mt) if (!strcmp(t, json_string_value(mt) ?: "")) hit = true;
          if (hit) break;
        }
        if (!hit) continue;
        as_of(c[i].o, c[i].id, ver);
        json_array_append(list, c[i].o);
      }
    }
    free(c);
    json_decref(arr);
  }
  json_t *out = json_pack("{s:o}", "Challenges", list);
  if (*mission) json_object_set_new(out, "MissionId", json_string(mission));
  http_res_json(x->res, 200, out);
}
static void collect_ids(json_t *v, json_t *ids) {  // extractAllIDs
  if (json_is_object(v)) {
    const char *k;
    json_t *c;
    json_object_foreach(v, k, c) {
      if ((str_ieq(k, "id") || str_ieq(k, "challengeid")) && strcmp(k, "profileId") && strcmp(k, "ProfileId")) {
        if (json_is_string(c)) json_array_append(ids, c);
      } else collect_ids(c, ids);
    }
  } else if (json_is_array(v)) {
    size_t i;
    json_t *c;
    json_array_foreach(v, i, c) collect_ids(c, ids);
  }
}
static void s_complete_active(ctx_t *x) {
  json_t *ids = json_array(), *done = json_array(), *states = json_array();
  const char *id = jstr(x->body, "challengeId");
  if (!*id) id = jstr(x->body, "Id");
  if (!*id && json_is_object(x->body)) {
    const char *k;
    json_t *v;
    json_object_foreach(x->body, k, v) if (strcasestr(k, "id") && strcmp(k, "profileId") && strcmp(k, "ProfileId") && json_is_string(v)) {
      id = json_string_value(v);
      break;
    }
  }
  if (*id) json_array_append_new(ids, json_string(id));
  complete_challenges(x->uid, x->u, ids, done, states);
  store_save();
  json_decref(ids);
  http_res_json(x->res, 200, json_pack("{s:o, s:o}", "CompletedChallengeIds", done, "UpdatedChallengeStates", states));
}
static void s_complete_cached(ctx_t *x) {
  if (x->body_ok) {
    json_t *ids = json_array(), *done = json_array(), *states = json_array();
    collect_ids(x->body, ids);
    complete_challenges(x->uid, x->u, ids, done, states);
    store_save();
    json_decref(ids);
    json_decref(done);
    json_decref(states);
  }
  res_raw_json(x->res, "{}");
}

static void mission_info(const char *mid, long long *xp, long long *intel, json_t **type) {
  *xp = *intel = 0;
  *type = json_null();
  json_t *m = mission_by_id(mid);
  if (!m) return;
  json_t *g = json_object_get(m, "Gameplay");
  if (jll(json_object_get(g, "Type")) != 3) *type = json_integer(jll(json_object_get(g, "Type")));
  *xp = jll(jpath(g, "Rewards", "Xp"));
  *intel = jll(jpath(g, "Rewards", "Intel"));
}
static void session_rewards(long long *xp, long long *intel, bool completed, bool already) {
  if (!completed) { *xp = *intel = 0; return; }
  if (already) { *xp = 0; return; }
  if (*xp < FIRST_CLEAR_MIN_XP) *xp = FIRST_CLEAR_MIN_XP;
}
// Only the fields of the Mission struct, zero values for missing ones (Go's encoding of it).
static json_t *pick(json_t *src, const char *spec) {  // spec: "s:Key i:Key a:Key ..." (string, int, array-or-null)
  json_t *o = json_object();
  char buf[512];
  snprintf(buf, sizeof(buf), "%s", spec);
  for (char *save, *t = strtok_r(buf, " ", &save); t; t = strtok_r(NULL, " ", &save)) {
    const char *k = t + 2;
    json_t *v = json_object_get(src, k);
    if (t[0] == 's') json_object_set_new(o, k, json_string(json_string_value(v) ?: ""));
    else if (t[0] == 'i') json_object_set_new(o, k, json_integer(jll(v)));
    else json_object_set_new(o, k, json_is_array(v) ? json_deep_copy(v) : json_null());
  }
  return o;
}
static json_t *mission_static(json_t *m) {
  json_t *g = json_object_get(m, "Gameplay"), *o = json_pack("{s:s}", "id", jstr(m, "id"));
  json_t *gp = pick(g, "s:Checkpoint a:Tags i:Type s:RequirementTags s:RequiredCheckpoint a:Entitlements");
  json_object_set_new(gp, "Rewards", pick(json_object_get(g, "Rewards"), "i:Xp i:Intel a:Unlockables"));
  json_object_set_new(o, "Gameplay", gp);
  json_object_set_new(o, "Ui", pick(json_object_get(m, "Ui"), "s:Title s:Image s:HighResImage s:Description s:Location s:Goal a:Objectives a:Requirements s:ShortDescription"));
  json_object_set_new(o, "Ugc", pick(json_object_get(m, "Ugc"), "a:Objectives"));
  json_t *grp = json_object_get(m, "Group");
  json_object_set_new(o, "Group", grp ? json_deep_copy(grp) : json_null());
  return o;
}
static json_t *hub_snap(long long intel, int level) { return json_pack("{s:I, s:i, s:i}", "Intel", (json_int_t)intel, "Rank", level, "Level", level); }

static void s_getforplay(ctx_t *x) {
  const char *mid = jstr(x->body, "missionId");
  json_t *resp = json_deep_copy(c_gfp), *dyn = json_object_get(resp, "Dynamic"), *prog = json_object_get(dyn, "Progression");
  char sid[HS_ID_LEN + 1];
  uuid_v4(sid);
  json_object_set_new(dyn, "NewSessionId", json_string(sid));
  json_t *m = mission_by_id(mid);
  if (m) {
    json_t *now = json_deep_copy(m);
    as_of(now, mid, client_gamever(x->u));
    json_object_set_new(json_object_get(resp, "Static"), "Mission", mission_static(now));
    json_decref(now);
  }
  // ClearNewlyCompletedChallenges + SetActiveSession
  const char *k;
  json_t *v;
  json_object_foreach(json_object_get(x->u, "challenges"), k, v) json_array_set_new(v, 3, json_false());
  json_object_set_new(x->u, "session", json_string(sid));
  json_object_set_new(x->u, "mission", json_string(mid));
  store_save();
  json_t *last = json_object_get(g_results, x->uid);
  json_incref(last);
  json_object_del(g_results, x->uid);
  snap_t s = snapshot(x->u);
  bool hub = !*mid || jll(jpath(jpath(resp, "Static", "Mission"), "Gameplay", "Type")) == 3;
  if (hub) {
    json_t *h;
    if (last) {
      json_t *sp = json_object_get(last, "SessionProgression"), *o = json_object_get(sp, "Old"), *n = json_object_get(sp, "New");
      h = json_pack("{s:o, s:o}", "Previous", hub_snap(jll(json_object_get(o, "Intel")), (int)jll(json_object_get(o, "Level"))), "Current",
                    hub_snap(jll(json_object_get(n, "Intel")), (int)jll(json_object_get(n, "Level"))));
      json_object_set(dyn, "SessionResult", last);
    } else {
      h = json_pack("{s:o, s:o}", "Previous", hub_snap(s.intel, s.level), "Current", hub_snap(s.intel, s.level));
      json_object_set_new(dyn, "SessionResult", json_null());
    }
    json_object_set_new(prog, "Hub", h);
  } else {
    json_object_set_new(prog, "Hub", json_pack("{s:o, s:o}", "Previous", hub_snap(0, 0), "Current", hub_snap(0, 0)));
    json_t *grp = m ? json_object_get(m, "Group") : NULL;
    if (json_is_object(grp)) {
      json_t *children = json_object_get(grp, "Children");
      if (!json_array_size(children) && *jstr(grp, "Parent")) children = jpath(mission_by_id(jstr(grp, "Parent")), "Group", "Children");
      size_t n = json_array_size(children);
      if (n) {
        int tier = 1;
        json_t *progs = mission_progressions(x->uid, x->u);
        size_t i, j;
        json_t *c, *p;
        json_array_foreach(children, i, c) {
          bool done = false;
          json_array_foreach(progs, j, p) if (!strcmp(jstr(p, "MissionId"), json_string_value(c) ?: "") &&
                                              json_is_true(jpath(p, "Common", "Completed"))) done = true;
          if (done && i + 1 < n) tier = (int)i + 2;
        }
        json_decref(progs);
        json_object_set_new(prog, "Group", json_pack("{s:i, s:i}", "CurrentTier", tier, "MaxTier", (int)n));
      }
    }
    json_t *sr = json_object_get(dyn, "SessionResult");
    if (json_is_object(sr)) {
      char rid[HS_ID_LEN + 1];
      uuid_v4(rid);
      json_object_set_new(sr, "SessionId", json_string(rid));
      json_object_set_new(json_object_get(sr, "SessionProgression"), "Old", snap_json(s));
      json_object_set_new(json_object_get(sr, "SessionProgression"), "New", snap_json(s));
    }
  }
  json_decref(last);
  http_res_json(x->res, 200, resp);
}

static void s_stopsession(ctx_t *x) {
  json_t *u = x->u;
  char sid[64], mid[64];
  snprintf(sid, sizeof(sid), "%s", jstr(u, "session"));
  snprintf(mid, sizeof(mid), "%s", jstr(u, "mission"));
  if (!*sid) snprintf(sid, sizeof(sid), "%s", jstr(x->body, "sessionId"));
  long long score = (long long)jd(jci(x->body, "score"));
  double game_time = jd(jci(x->body, "gameTime"));
  json_t *cur = jci(x->body, "scoreDetails");
  long long xp, intel;
  json_t *mtype;
  mission_info(mid, &xp, &intel, &mtype);
  bool completed = score > 0 || (json_is_integer(mtype) && json_integer_value(mtype) == 2);
  bool already = *mid && mission_completed(u, mid);
  session_rewards(&xp, &intel, completed, already);
  // The game reads the tier from here (m_missionTier) for the escalation trophies: tier N of a group = its Nth child.
  int mission_tier = 1;
  {
    const char *grp;
    json_t *ch;
    size_t idx;
    if (*mid && escalation_context(mid, &grp, &ch, &idx)) mission_tier = (int)idx + 1;
  }
  snap_t old = snapshot(u), upd = old;
  json_t *mps = json_array();
  if (*mid) {
    json_t *autot = json_array();
    apply_rewards(x->uid, u, xp, intel, completed ? mid : NULL, &old, &upd, mps, autot);
    long long exp = 0, ein = 0;
    size_t i;
    json_t *t;
    json_array_foreach(autot, i, t) {
      long long txp, tin;
      json_t *tt;
      mission_info(json_string_value(t), &txp, &tin, &tt);
      json_decref(tt);
      session_rewards(&txp, &tin, true, false);
      exp += txp, ein += tin;
    }
    if (exp > 0 || ein > 0) {
      snap_t o2;
      apply_rewards(x->uid, u, exp, ein, NULL, &o2, &upd, NULL, NULL);
      xp += exp, intel += ein;
      LOGI("auto-completed %zu earlier tier(s): +%lld XP, +%lld Intel", json_array_size(autot), exp, ein);
    }
    json_decref(autot);
  }
  json_t *prev = best_score(u, mid);
  long long prev_score = jll(json_object_get(prev, "Score"));
  json_t *curd = json_pack("{s:I, s:I, s:I}", "Time", (json_int_t)jll(jci(cur, "Time")), "Precision", (json_int_t)jll(jci(cur, "Precision")),
                           "Flair", (json_int_t)jll(jci(cur, "Flair")));
  json_t *diff = json_pack("{s:I, s:I, s:I}", "Time", (json_int_t)(jll(jci(cur, "Time")) - jll(json_object_get(prev, "Time"))), "Precision",
                           (json_int_t)(jll(jci(cur, "Precision")) - jll(json_object_get(prev, "Precision"))), "Flair",
                           (json_int_t)(jll(jci(cur, "Flair")) - jll(json_object_get(prev, "Flair"))));
  if (*mid && score > prev_score) add_score(u, mid, score, cur);
  store_save();
  json_t *rewards = json_pack("{s:I, s:I, s:[]}", "Xp", (json_int_t)xp, "Intel", (json_int_t)intel, "Unlockables");
  json_t *result = json_pack("{s:s, s:s, s:o, s:i, s:o, s:O, s:o, s:{s:o, s:o}, s:b, s:o, s:o, s:i, s:I, s:I, s:o, s:o}", "SessionId", sid,
                             "MissionId", mid, "MissionType", mtype, "MissionTier", mission_tier, "MissionProgressions", mps, "Rewards", rewards,
                             "TotalRewards", json_deep_copy(rewards), "SessionProgression", "Old", snap_json(old), "New", snap_json(upd),
                             "AnyChallengesCompleted", 0, "CompletionTime", jnum(game_time), "GameTime", jnum(game_time), "StopReason", completed ? 0 : 1, "Score",
                             (json_int_t)score, "PreviousScore", (json_int_t)prev_score, "ScoreDetails", curd, "ScoreDetailsDiff", diff);
  json_decref(rewards);
  LOGI("StopSession mission=%s score=%lld (+%lld XP, +%lld Intel) level %d->%d", mid, score, xp, intel, old.level, upd.level);
  json_object_set(g_results, x->uid, result);
  http_res_json(x->res, 200, result);
}

static json_t *lb_entry(int rank, long long score, const char *pid, long long pct, json_t *details) {
  return json_pack("{s:i, s:I, s:s, s:I, s:o}", "Rank", rank, "Score", (json_int_t)score, "ProfileId", pid, "PercentileIndex", (json_int_t)pct,
                   "ScoreDetails", score_details(details));
}
static json_t *lb_out(json_t *entries, json_t *current, bool more, json_t *spread) {
  return json_pack("{s:o, s:o, s:b, s:O}", "Entries", entries, "CurrentPlayer", current ?: json_null(), "HasMore", more, "PercentileSpread",
                   spread ?: json_null());
}
static void s_leaderboards(ctx_t *x) {
  const char *mid = jstr(x->body, "missionId"), *uid = x->uid ? x->uid : jstr(x->body, "profileId");
  long long page = jll(jci(x->body, "page")), size = jll(jci(x->body, "pageSize"));
  json_t *all = json_array();
  size_t i;
  json_t *e;
  json_array_foreach(json_object_get(c_lb, "Entries"), i, e)
      json_array_append_new(all, lb_entry(0, jll(json_object_get(e, "Score")), jstr(e, "ProfileId"), jll(json_object_get(e, "PercentileIndex")),
                                          json_object_get(e, "ScoreDetails")));
  json_t *best = *uid && *mid ? best_score(user_get(uid), mid) : NULL;
  if (best && jll(json_object_get(best, "Score")) > 0) {
    long long sc = jll(json_object_get(best, "Score"));
    size_t pos = 0;  // stable: after every entry that scores at least as high
    while (pos < json_array_size(all) && jll(json_object_get(json_array_get(all, pos), "Score")) >= sc) pos++;
    json_array_insert_new(all, pos, lb_entry(0, sc, uid, 0, best));
  }
  json_t *current = NULL;
  json_array_foreach(all, i, e) {
    json_object_set_new(e, "Rank", json_integer((json_int_t)i + 1));
    if (*uid && !strcmp(jstr(e, "ProfileId"), uid)) {
      json_decref(current);
      current = json_deep_copy(e);
    }
  }
  json_t *entries;
  bool more = false;
  long long n = (long long)json_array_size(all), start = page * size;
  if (size <= 0) entries = json_null();
  else if (page < 0 || start >= n) entries = json_array();
  else {
    long long end = start + size < n ? start + size : n;
    entries = json_array();
    for (long long j = start; j < end; j++) json_array_append(entries, json_array_get(all, (size_t)j));
    more = end < n;
  }
  json_decref(all);
  http_res_json(x->res, 200, lb_out(entries, current, more, json_object_get(c_lb, "PercentileSpread")));
}
static void s_friend_leaderboards(ctx_t *x) {
  const char *mid = jstr(x->body, "missionId"), *uid = x->uid ? x->uid : jstr(x->body, "profileId");
  json_t *entries = json_is_array(json_object_get(c_flb, "Entries")) ? json_array() : json_null(), *current = NULL;
  size_t i;
  json_t *e;
  json_array_foreach(json_object_get(c_flb, "Entries"), i, e)
      json_array_append_new(entries, lb_entry((int)jll(json_object_get(e, "Rank")), jll(json_object_get(e, "Score")), jstr(e, "ProfileId"),
                                              jll(json_object_get(e, "PercentileIndex")), json_object_get(e, "ScoreDetails")));
  json_t *u = *uid && *mid ? user_get(uid) : NULL;
  json_array_foreach(jpath(u, "scores", mid), i, e) {
    if (jll(json_object_get(e, "Score")) <= 0) continue;
    if (json_is_null(entries)) entries = json_array();
    json_t *en = lb_entry((int)i + 1, jll(json_object_get(e, "Score")), uid, 0, e);
    if (i == 0) current = json_deep_copy(en);
    json_array_append_new(entries, en);
  }
  http_res_json(x->res, 200, lb_out(entries, current, json_is_true(json_object_get(c_flb, "HasMore")), json_object_get(c_flb, "PercentileSpread")));
}

static json_t *resolve_profiles(json_t *ids, const char *self) {
  json_t *out = json_array();
  size_t i, j;
  json_t *v, *p;
  json_array_foreach(ids, i, v) {
    const char *id = json_string_value(v);
    if (!id || !*id) continue;
    json_t *hit = NULL;
    json_array_foreach(c_profiles, j, p) if (!strcmp(jstr(p, "Id"), id)) { hit = p; break; }
    if (hit) {
      json_t *la = json_object_get(hit, "LinkedAccounts");
      la = json_is_object(la) ? json_deep_copy(la) : json_object();
      if (!json_object_size(la) && *jstr(hit, "Gamertag")) {
        char acct[32];
        snprintf(acct, sizeof(acct), "%llu", fnv64a(id) >> 1);
        json_object_set_new(la, "ps4", json_string(acct));
        json_object_set_new(la, "ps4onlineid", json_string(jstr(hit, "Gamertag")));
      }
      json_array_append_new(out, json_pack("{s:s, s:o, s:s}", "Id", id, "LinkedAccounts", la, "Gamertag", jstr(hit, "Gamertag")));
      continue;
    }
    char gt[128];
    if (self && !strcmp(id, self)) snprintf(gt, sizeof(gt), "Agent");
    else {
      char s[8] = "";
      size_t o = 0;
      for (const char *q = id; *q && o < 4; q++) if (*q != '-') s[o++] = (char)toupper((unsigned char)*q);
      s[o] = 0;
      snprintf(gt, sizeof(gt), "Agent-%s", s);
    }
    json_t *la = json_object(), *u = user_get(id);
    const char *ext = jstr(u, "external"), *name = jstr(u, "gamertag");
    if (*ext) {
      const char *colon = strchr(ext, ':');
      char plat[32];
      snprintf(plat, sizeof(plat), "%.*s", colon ? (int)(colon - ext) : 5, colon ? ext : "steam");
      const char *pid = colon ? colon + 1 : ext;
      if (!strcmp(plat, "psn")) {
        json_object_set_new(la, "ps4", json_string(pid));
        if (*name) json_object_set_new(la, "ps4onlineid", json_string(name));
      } else json_object_set_new(la, plat, json_string(pid));
      if (*name) snprintf(gt, sizeof(gt), "%s", name);
    }
    json_array_append_new(out, json_pack("{s:s, s:o, s:s}", "Id", id, "LinkedAccounts", la, "Gamertag", gt));
  }
  return out;
}
static void s_resolve_profiles(ctx_t *x) { http_res_json(x->res, 200, resolve_profiles(jci(x->body, "profileIDs"), x->uid)); }
static void s_resolve_gamertags(ctx_t *x) {
  json_t *list = resolve_profiles(jci(x->body, "profileIDs"), x->uid), *out = json_pack("{s:{}, s:{}, s:{}, s:{}}", "steam", "epic", "dev", "ps4");
  size_t i;
  json_t *p;
  json_array_foreach(list, i, p) {
    json_t *la = json_object_get(p, "LinkedAccounts");
    const char *id = jstr(p, "Id"), *gt = jstr(p, "Gamertag");
    if (json_object_get(la, "ps4")) json_object_set_new(json_object_get(out, "ps4"), id, json_string(gt));
    else if (json_object_get(la, "epic")) json_object_set_new(json_object_get(out, "epic"), id, json_string(gt));
    else if (json_object_get(la, "dev")) json_object_set_new(json_object_get(out, "dev"), id, json_string(""));
    else json_object_set_new(json_object_get(out, "steam"), id, json_string(gt));
  }
  json_decref(list);
  http_res_json(x->res, 200, out);
}

static void s_custom_read(ctx_t *x) { http_res_json(x->res, 200, json_pack("{s:O}", "Data", json_object_get(x->u, "custom"))); }
static void s_custom_write(ctx_t *x) {
  if (!x->body_ok) { http_res_empty(x->res, 400); return; }
  const char *key = jstr(x->body, "key");
  if (!*key) { http_res_json(x->res, 400, json_pack("{s:s}", "error", "missing key")); return; }
  json_object_set_new(json_object_get(x->u, "custom"), key, json_string(jstr(x->body, "data")));
  store_save();
  http_res_empty(x->res, 200);
}
static void s_set_entitlements(ctx_t *x) {
  json_t *list = json_array();
  const char *k;
  json_t *v;
  json_object_foreach(x->body, k, v) {
    size_t i;
    json_t *e;
    json_array_foreach(v, i, e) if (json_is_string(e)) json_array_append(list, e);
  }
  json_object_set_new(g_ents, x->uid, list);
  LOGI("client entitlements: %zu", json_array_size(list));
  http_res_empty(x->res, 200);
}
static void s_get_entitlements(ctx_t *x) {
  json_t *ents = json_object_get(g_ents, x->uid);
  if (strncmp(jstr(x->u, "external"), "psn:", 4)) ents = NULL;
  http_res_json(x->res, 200, json_pack("{s:O, s:[]}", "PlatformEntitlements", ents ?: json_array(), "IoiEntitlements"));
}
static void s_signup(ctx_t *x) {
  if (!x->body_ok) { http_res_empty(x->res, 400); return; }
  http_res_json(x->res, 200, json_pack("{s:b, s:i, s:b, s:s, s:s, s:s}", "Success", 1, "ErrorCode", 0, "IsConfirmed", 1, "LinkedEmail",
                                       jstr(x->body, "email"), "IoiAccountId", x->uid, "BaseUrl", "https://localhost"));
}
static void s_blobdiff(ctx_t *x) {
  if (!x->body_ok) { http_res_empty(x->res, 400); return; }
  // The client's game version, sent here before it asks for the menu: decides LATER_CONTENT.
  int v = parse_gamever(jstr(x->body, "productVersion"));
  if (v >= 0) {
    char gv[32];
    snprintf(gv, sizeof(gv), "%d.%d.%d", v / 1000000, v / 1000 % 1000, v % 1000);
    if (strcmp(jstr(x->u, "gamever"), gv)) {
      json_object_set_new(x->u, "gamever", json_string(gv));
      store_save();
    }
    size_t i, later = 0;
    json_t *m;
    json_array_foreach(json_object_get(c_menu, "Missions"), i, m) later += mission_later(m, v);
    if (later) LOGI("client is game %s: %zu missions from later versions left out", gv, later);
    else LOGI("client is game %s", gv);
    // B2: the app names the game version and what it hides, so missing art is never a mystery.
    diag_set("clientGameVersion", "%s", gv);
    diag_set("laterMissionsHidden", "%zu", later);
  }
  char s[256];
  snprintf(s, sizeof(s), "Unknown product version %s", jstr(x->body, "productVersion"));
  http_res_json(x->res, 200, json_string(s));
}
static void s_no_content(ctx_t *x) { http_res_empty(x->res, 204); }

typedef struct { const char *name; void (*fn)(ctx_t *); } route_t;
static const route_t SERVICES[] = {
    {"AuthenticationService/GetBlobOfflineCacheDatabaseDiff", s_blobdiff},
    {"CustomProfileDataService/ReadAll", s_custom_read},
    {"CustomProfileDataService/Write", s_custom_write},
    {"SharedProfileService/GetFriendsCount", NULL},
    {"KntProfileService/SetClientEntitlements", s_set_entitlements},
    {"KntProfileService/GetEntitlements", s_get_entitlements},
    {"KntProfileService/SignupIoiAccount", s_signup},
    {"KntAggregateService/GetMenuContent", s_menu},
    {"KntAggregateService/GetMenuContentV2", s_menu_v2},
    {"KntProfileService/GetPlayerProgression", s_progression},
    {"KntProgressionService/GetChallenges", s_challenges},
    {"KntProgressionService/GetChallengeMosaic", s_mosaic},
    {"KntSessionService/GetForPlay", s_getforplay},
    {"KntSessionService/StopSession", s_stopsession},
    {"KntSessionService/CompleteActiveChallenge", s_complete_active},
    {"KntSessionService/CompleteCachedChallenges", s_complete_cached},
    {"KntInventoryService/GetInventory", s_inventory},
    {"KntInventoryService/GetUnlockables", s_unlockables},
    {"KntInventoryService/AcquireUnlockable", s_acquire},
    {"KntLeaderboardService/GetLeaderboards", s_leaderboards},
    {"KntLeaderboardService/GetFriendLeaderboards", s_friend_leaderboards},
    {"SharedProfileService/ResolveProfiles", s_resolve_profiles},
    {"SharedProfileService/ResolveGamerTags", s_resolve_gamertags},
    {"DefaultLoadoutService/Set", s_no_content},
    {"FeedbackService/AddFeedback", s_no_content},
};

void local_handle(http_req_t *req, http_res_t *res) {
  const char *p = req->path;
  bool get = !strcmp(req->method, "GET"), post = !strcmp(req->method, "POST");
  pthread_mutex_lock(&g_mu);
  ctx_t x = {req, res, NULL, false, NULL, NULL};
  if (req->body_len) {
    x.body = json_loadb(req->body, req->body_len, JSON_DECODE_ANY, NULL);
    x.body_ok = x.body != NULL;
  }
  x.uid = request_user(req);
  x.u = user_get(x.uid);

  if (post && str_ieq(p, "/oauth/token")) h_oauth(&x);
  else if (get && (!*p || !strcmp(p, "/"))) h_config(&x, "ps4-prod", "");
  else if (get && str_iprefix(p, "/config/")) {
    char name[96] = "", ver[64] = "";
    sscanf(p + 8, "%95[^/]/%63s", name, ver);
    if (*name && *ver && !strchr(ver, '/')) h_config(&x, name, ver);
    else res_text(res, 404, "404 page not found");
  } else if (get && !strcmp(p, "/files/onlineconfig.json")) h_onlineconfig(&x);
  else if (get && str_iprefix(p, "/files/privacypolicy/knt/") && p[25]) h_privacy(&x);
  else if (get && (str_iprefix(p, "/resources-1-0/") || str_iprefix(p, "/resources-1-1/"))) h_resources(&x, p + 15);
  else if (post && !strcmp(p, "/ingest")) http_res_empty(res, 204);
  else if (!strcmp(p, "/ping")) http_res_empty(res, 200);
  else if (get && !strcmp(p, "/health")) res_raw_json(res, "{\"status\":\"ok\"}");
  else if ((get || post) && !strcmp(p, "/authentication/api/configuration/Init")) h_init(&x);
  else if (str_iprefix(p, "/services/")) {
    const route_t *r = NULL;
    for (size_t i = 0; i < sizeof(SERVICES) / sizeof(SERVICES[0]); i++)
      if (!strcmp(p + 10, SERVICES[i].name)) r = &SERVICES[i];
    if (!r) res_text(res, 404, "404 page not found");
    else if (!post) res_text(res, 405, "Method Not Allowed");
    else if (!x.u) res_text(res, 401, "unauthorized");
    else if (!r->fn) res_raw_json(res, "0");
    else r->fn(&x);
  } else res_text(res, 404, "404 page not found");

  json_decref(x.body);
  pthread_mutex_unlock(&g_mu);
}

void local_status(char *out, size_t n) {
  pthread_mutex_lock(&g_mu);
  snprintf(out, n, "local (on the console), %zu profile(s)", json_object_size(json_object_get(g_store, "users")));
  pthread_mutex_unlock(&g_mu);
}
