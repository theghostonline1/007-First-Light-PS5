// 007 First Light (PS5) online bridge: in-memory game patch + the backend (local.c) or a proxy to one. Shared declarations.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include <jansson.h>

#define HS_NAME    "bond-server"
#define HS_VERSION "0.4.1"

#ifdef __PROSPERO__
#define HS_DEFAULT_CONFIG "/data/bond-server/config.ini"
#define HS_DEFAULT_DATA   "/data/bond-server"
#else
#define HS_DEFAULT_CONFIG "config.ini"
#define HS_DEFAULT_DATA   "data"
#endif

#define HS_ID_LEN    36  // uuid
#define HS_TOKEN_LEN 64  // 32 random bytes, hex

// ---------------------------------------------------------------- config.c
typedef struct {
  char   bind[64];
  int    port;
  char   data_dir[256];
  char   log_path[512];
  int    log_level;
  bool   patch_enabled;     // in-memory URL patch of the running game (PS5 only)
  char   title_id[16];
  char   patch_domain[64];  // empty: 127.0.0.1:<port>
  bool   psn_bypass;        // make the game's PSN checks succeed (PS5 only)
  char   psn_online_id[17]; // fallback online id; empty: the PS5 user name
  char   psn_account_id[24];// fallback account id (decimal); empty: derived from the online id
  char   psn_country[4];    // fallback account country
  // Every game request is forwarded to the Octopussy server there (it owns all game state).
  char   content_dir[256];  // game content for the local backend (runtime/data); default <data_dir>/content
  char   upstream[256];     // empty: local backend (local.c), no PC needed     // "http://<ipv4>:<port>"
  char   upstream_host[64]; // parsed from upstream
  int    upstream_port;
  int    upstream_timeout;  // seconds for one upstream exchange
  bool   lan_full;          // lan_access = full: LAN peers may use every route, not just /healthz
} hs_config_t;

extern hs_config_t g_cfg;

int config_load(const char *path);

// ---------------------------------------------------------------- log.c
enum { LOG_DEBUG, LOG_INFO, LOG_WARN, LOG_ERROR };

void log_open(const char *path, int level);
void log_msg(int level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void notify(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#define LOGD(...) log_msg(LOG_DEBUG, __VA_ARGS__)
#define LOGI(...) log_msg(LOG_INFO, __VA_ARGS__)
#define LOGW(...) log_msg(LOG_WARN, __VA_ARGS__)
#define LOGE(...) log_msg(LOG_ERROR, __VA_ARGS__)

// ---------------------------------------------------------------- util.c
void    random_hex(char *out, size_t nbytes);  // writes 2*nbytes hex chars + NUL
void    uuid_v4(char out[HS_ID_LEN + 1]);
int64_t now_seconds(void);
int64_t now_micros(void);
void    iso8601_now(char *out, size_t n);       // 2026-10-15T03:00:00.000Z
bool    str_ieq(const char *a, const char *b);
bool    str_iprefix(const char *s, const char *prefix);
int     mkdirs(const char *path);

// ---------------------------------------------------------------- http.c
#define HTTP_MAX_HEADERS 64

typedef struct {
  const char *name;
  const char *value;
} http_header_t;

typedef struct {
  char          method[16];
  char          path[1024];     // percent-decoded, duplicate slashes collapsed, no trailing slash
  const char   *query;          // raw query string without '?', never NULL
  http_header_t headers[HTTP_MAX_HEADERS];
  int           nheaders;
  char         *body;           // NUL-terminated, may contain NULs before body_len
  size_t        body_len;
  char          peer[64];
  bool          peer_loopback;
  bool          is_head;        // the client sent HEAD (method is rewritten to GET for routing)
  char          target[2048];   // raw request target as sent (origin-form), for forwarding
} http_req_t;

typedef struct {
  int         status;
  const char *content_type;
  char       *body;             // malloc'd, owned
  size_t      body_len;
  char        file_path[1024];  // when set, the file is streamed instead of body
  off_t       file_size;
  char        extra_headers[512];  // extra response header lines, each ending in CRLF
  char       *more_headers;     // malloc'd extra header lines (forwarded upstream headers), owned
  long long   head_length;      // Content-Length to report for HEAD when >= 0 (proxied HEAD)
  bool        close;            // close the connection after this response
} http_res_t;

typedef void (*http_handler_t)(http_req_t *req, http_res_t *res);

const char *http_header(const http_req_t *req, const char *name);
// Looks up key in an application/x-www-form-urlencoded string. Returns false when absent.
bool http_form_get(const char *form, const char *key, char *out, size_t outlen);
void http_res_json(http_res_t *res, int status, json_t *body);  // steals body
void http_res_empty(http_res_t *res, int status);
void http_res_error(http_res_t *res, int status, const char *error, const char *description);
int  http_listen(const char *bind_addr, int port);  // 0, or an errno value
void http_run(http_handler_t handler);                // accept loop, returns after http_stop()
void http_stop(void);
// The query string with the values of secret-looking keys replaced, for logging.
void http_redact_query(const char *query, char *out, size_t n);
// Form body (key=value&...) with every value outside a small allowlist replaced, for logging.
void http_redact_form(const char *form, char *out, size_t n);

// ---------------------------------------------------------------- proxy.c
// Forwards req to g_cfg.upstream and fills res with the upstream response (status, headers and
// body byte for byte). Upstream failures become a 502/504 JSON error.
void proxy_forward(http_req_t *req, http_res_t *res);
// One line for /healthz: whether the upstream answers and how fast.
void proxy_status(char *out, size_t n);
// The access token the game received from its last successful /oauth/token, attached to game
// requests that come without one (the client only sends Authorization over https/wss, sub_bc13e0 on 1.000).
bool proxy_session_token(char *out, size_t n);
void proxy_remember_token(const char *access_token);

// ---------------------------------------------------------------- local.c
// The whole backend on the console (upstream unset): same routes and rules as the Mac backend.
int  local_init(void);
void local_handle(http_req_t *req, http_res_t *res);
void local_status(char *out, size_t n);

// ---------------------------------------------------------------- app.c
void app_handle(http_req_t *req, http_res_t *res);
void app_status_fill(json_t *status);  // 007's fields in /__status

// ---------------------------------------------------------------- patcher.c
void patcher_start(void);
void patcher_status(char *out, size_t n);  // one line for /healthz
uint64_t patcher_fallback_account(void);  // account id the PSN stubs fall back to, 0 before they are in
// The PSN identity the game last logged in with through the console's own NP functions, kept in
// <data_dir>/psn_identity by the local backend so the patcher's fallback stays on that account.
bool local_last_psn_identity(char account_id[24], char online_id[17]);
