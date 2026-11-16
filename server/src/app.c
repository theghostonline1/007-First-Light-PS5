// Request router. The console only answers /healthz and the loopback handoff itself; every game
// request is forwarded to Octopussy (proxy.c), which owns all game state.
#include <pthread.h>
#include <string.h>
#include <unistd.h>

#include "hs.h"
#include "diag.h"

static void *shutdown_later(void *arg) {
  (void)arg;
  usleep(300 * 1000);
  LOGI("shutting down on request");
  http_stop();
  _exit(0);
  return NULL;
}

// Loopback only: a new build asks the running one to exit before it takes the port (main.c).
static void h_shutdown(http_req_t *req, http_res_t *res) {
  if (strcmp(req->method, "POST")) {
    http_res_error(res, 405, "method_not_allowed", "POST only");
    return;
  }
  if (!req->peer_loopback) {
    http_res_error(res, 403, "forbidden", "only accepted from the console itself");
    return;
  }
  pthread_t th;
  if (pthread_create(&th, NULL, shutdown_later, NULL) == 0) pthread_detach(th);
  res->close = true;
  http_res_json(res, 200, json_pack("{s:b}", "ok", 1));
}

static void h_healthz(http_req_t *req, http_res_t *res) {
  (void)req;
  char patcher[256], upstream[512];
  patcher_status(patcher, sizeof(patcher));
  if (g_cfg.upstream[0]) proxy_status(upstream, sizeof(upstream));
  else local_status(upstream, sizeof(upstream));
  http_res_json(res, 200, json_pack("{s:b, s:s, s:s, s:s, s:s}", "ok", 1, "name", HS_NAME, "version", HS_VERSION,
                                    "upstream", upstream,
                                    "patcher", g_cfg.patch_enabled ? patcher : "disabled in config.ini"));
}

// 007's own lines in /__status: the backend (built in or Octopussy) and the patcher.
void app_status_fill(json_t *o) {
  char patcher[256], upstream[512];
  patcher_status(patcher, sizeof(patcher));
  if (g_cfg.upstream[0]) proxy_status(upstream, sizeof(upstream));
  else local_status(upstream, sizeof(upstream));
  json_object_set_new(o, "mode", json_string(g_cfg.upstream[0] ? "proxy" : "console"));
  json_object_set_new(o, "backend", json_string(upstream));
  json_object_set_new(o, "patcher", json_string(g_cfg.patch_enabled ? patcher : "disabled in config.ini"));
  json_object_set_new(o, "lanAccess", json_string(g_cfg.lan_full ? "full" : "health"));
  json_object_set_new(o, "logLevel", json_integer(g_cfg.log_level));
}

void app_handle(http_req_t *req, http_res_t *res) {
  const char *p = req->path;
  // The console app's diagnostics (/__status, /__log, ...), loopback only.
  if (diag_handle(req, res)) return;
  if (str_ieq(p, "/healthz")) { h_healthz(req, res); return; }
  if (str_ieq(p, "/admin/shutdown")) { h_shutdown(req, res); return; }

  // Unless lan_access = full, the LAN only gets /healthz: game routes are for the console.
  if (!req->peer_loopback && !g_cfg.lan_full) {
    LOGW("refused %s %s from %s (lan_access = health)", req->is_head ? "HEAD" : req->method, p, req->peer);
    http_res_error(res, 403, "forbidden", "only /healthz is served to the LAN (lan_access = health)");
    return;
  }
  if (g_cfg.upstream[0]) proxy_forward(req, res);
  else local_handle(req, res);
}
