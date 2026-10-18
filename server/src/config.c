// config.ini loader: "key = value" lines, '#' comments. Unknown keys are reported, not fatal.
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hs.h"

hs_config_t g_cfg;

static void defaults(void) {
  memset(&g_cfg, 0, sizeof(g_cfg));
  snprintf(g_cfg.bind, sizeof(g_cfg.bind), "0.0.0.0");
  g_cfg.port = 8007;  // hitman-server (HITMAN 3) keeps 8000, both can run side by side
  snprintf(g_cfg.data_dir, sizeof(g_cfg.data_dir), "%s", HS_DEFAULT_DATA);
  g_cfg.log_level = LOG_INFO;
  g_cfg.patch_enabled = true;
  snprintf(g_cfg.title_id, sizeof(g_cfg.title_id), "PPSA11386");
  g_cfg.psn_bypass = true;
  snprintf(g_cfg.psn_country, sizeof(g_cfg.psn_country), "gb");
  g_cfg.upstream_timeout = 30;
}

static char *trim(char *s) {
  while (isspace((unsigned char)*s)) s++;
  char *e = s + strlen(s);
  while (e > s && isspace((unsigned char)e[-1])) *--e = '\0';
  return s;
}

static int parse_int(const char *key, const char *v, int *out, int min, int max) {
  char *end;
  errno = 0;
  long n = strtol(v, &end, 10);
  if (errno || *end || end == v || n < min || n > max) {
    fprintf(stderr, "config: %s must be an integer in [%d, %d], got \"%s\"\n", key, min, max, v);
    return -1;
  }
  *out = (int)n;
  return 0;
}

static int parse_bool(const char *key, const char *v, bool *out) {
  if (!strcmp(v, "1") || str_ieq(v, "true") || str_ieq(v, "yes") || str_ieq(v, "on")) { *out = true; return 0; }
  if (!strcmp(v, "0") || str_ieq(v, "false") || str_ieq(v, "no") || str_ieq(v, "off")) { *out = false; return 0; }
  fprintf(stderr, "config: %s must be true or false, got \"%s\"\n", key, v);
  return -1;
}

#define COPY(field) snprintf(g_cfg.field, sizeof(g_cfg.field), "%s", v)

static int apply(const char *k, const char *v) {
  if (!strcmp(k, "bind")) COPY(bind);
  else if (!strcmp(k, "port")) return parse_int(k, v, &g_cfg.port, 0, 65535);
  else if (!strcmp(k, "data_dir")) COPY(data_dir);
  else if (!strcmp(k, "log_path")) COPY(log_path);
  else if (!strcmp(k, "log_level")) {
    if (str_ieq(v, "debug")) g_cfg.log_level = LOG_DEBUG;
    else if (str_ieq(v, "info")) g_cfg.log_level = LOG_INFO;
    else if (str_ieq(v, "warn")) g_cfg.log_level = LOG_WARN;
    else if (str_ieq(v, "error")) g_cfg.log_level = LOG_ERROR;
    else { fprintf(stderr, "config: log_level must be debug|info|warn|error\n"); return -1; }
  } else if (!strcmp(k, "patch")) return parse_bool(k, v, &g_cfg.patch_enabled);
  else if (!strcmp(k, "title_id")) COPY(title_id);
  else if (!strcmp(k, "patch_domain")) COPY(patch_domain);
  else if (!strcmp(k, "psn_bypass")) return parse_bool(k, v, &g_cfg.psn_bypass);
  else if (!strcmp(k, "psn_online_id")) COPY(psn_online_id);
  else if (!strcmp(k, "psn_account_id")) COPY(psn_account_id);
  else if (!strcmp(k, "psn_country")) COPY(psn_country);
  else if (!strcmp(k, "upstream")) COPY(upstream);
  else if (!strcmp(k, "content_dir")) COPY(content_dir);
  else if (!strcmp(k, "upstream_timeout")) return parse_int(k, v, &g_cfg.upstream_timeout, 2, 600);
  else if (!strcmp(k, "lan_access")) {
    if (str_ieq(v, "health")) g_cfg.lan_full = false;
    else if (str_ieq(v, "full")) g_cfg.lan_full = true;
    else { fprintf(stderr, "config: lan_access must be health or full\n"); return -1; }
  }
  else fprintf(stderr, "config: ignoring unknown key \"%s\"\n", k);
  return 0;
}

// upstream = http://<host>:<port>[/]. The console has no TLS client here and payload DNS is not
// dependable, so the host must be an IPv4 literal on the PS5; host builds also accept names.
static int parse_upstream(void) {
  size_t n = strlen(g_cfg.upstream);
  while (n > 0 && g_cfg.upstream[n - 1] == '/') g_cfg.upstream[--n] = '\0';
  if (!n) return 0;
  if (strncmp(g_cfg.upstream, "http://", 7)) {
    fprintf(stderr, "config: upstream must be http://<host>:<port> (no https on the console)\n");
    return -1;
  }
  const char *h = g_cfg.upstream + 7;
  const char *colon = strrchr(h, ':');
  if (strchr(h, '/') || !colon || colon == h || (size_t)(colon - h) >= sizeof(g_cfg.upstream_host)) {
    fprintf(stderr, "config: upstream must be http://<host>:<port> with no path, got \"%s\"\n", g_cfg.upstream);
    return -1;
  }
  snprintf(g_cfg.upstream_host, sizeof(g_cfg.upstream_host), "%.*s", (int)(colon - h), h);
  if (parse_int("upstream port", colon + 1, &g_cfg.upstream_port, 1, 65535)) return -1;
#ifdef __PROSPERO__
  unsigned a, b, c, d;
  char extra;
  if (sscanf(g_cfg.upstream_host, "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4 || a > 255 || b > 255 || c > 255 ||
      d > 255) {
    fprintf(stderr, "config: upstream host must be an IPv4 address on the console, got \"%s\"\n", g_cfg.upstream_host);
    return -1;
  }
#endif
  // Forwarding to ourselves would loop until the connection limit is hit.
  bool self = !strcmp(g_cfg.upstream_host, "localhost") || !strncmp(g_cfg.upstream_host, "127.", 4) ||
              !strcmp(g_cfg.upstream_host, "0.0.0.0") || !strcmp(g_cfg.upstream_host, g_cfg.bind);
  if (self && g_cfg.upstream_port == g_cfg.port) {
    fprintf(stderr, "config: upstream %s is this server's own address\n", g_cfg.upstream);
    return -1;
  }
  return 0;
}

// Returns 0 on success. A missing file is fine (defaults are used).
int config_load(const char *path) {
  defaults();
  FILE *f = fopen(path, "r");
  int rc = 0;
  if (f) {
    char line[1024];
    int lineno = 0;
    while (fgets(line, sizeof(line), f)) {
      lineno++;
      char *s = trim(line);
      if (!*s || *s == '#' || *s == ';') continue;
      char *eq = strchr(s, '=');
      if (!eq) {
        fprintf(stderr, "config: %s:%d: expected key = value\n", path, lineno);
        rc = -1;
        continue;
      }
      *eq = '\0';
      if (apply(trim(s), trim(eq + 1))) rc = -1;
    }
    fclose(f);
  }

  if (!g_cfg.log_path[0]) snprintf(g_cfg.log_path, sizeof(g_cfg.log_path), "%s/server.log", g_cfg.data_dir);
  if (!g_cfg.patch_domain[0]) snprintf(g_cfg.patch_domain, sizeof(g_cfg.patch_domain), "127.0.0.1:%d", g_cfg.port);

  if (parse_upstream()) rc = -1;
  if (!g_cfg.content_dir[0]) snprintf(g_cfg.content_dir, sizeof(g_cfg.content_dir), "%s/content", g_cfg.data_dir);
  // "http://" + domain replaces the 22-byte "https://auth.hitman.io"; the domain itself replaces
  // the 19-byte default "kconf.ioi-cloud.com" (patcher.c).
  if (strlen(g_cfg.patch_domain) > 15) {
    fprintf(stderr, "config: patch_domain must be at most 15 characters\n");
    rc = -1;
  }
  return rc;
}
