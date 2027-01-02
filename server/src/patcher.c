// Points the running game at this server, in memory, with no file changes:
//   "https://{0}"            -> "http://{0}"          config URL scheme (sub_37bafc0 on 1.000)
//   "https://auth.hitman.io" -> "http://<domain>"     fallback global auth host (sub_bf4cc0 on 1.000)
//   "kconf.ioi-cloud.com"    -> "<domain>"            default of online_VersionConfigDomain
//   online_VersionConfigDomain (char[256], bss)       set to "<domain>" once static init filled it
// plus the PSN stubs below. Addresses differ per game build: builds.c has the ones checked by hand, and a dump of any
// other build has them worked out from its eboot.bin (findbuild.c). Nothing is written unless every string site holds
// exactly the expected bytes.
#include "hs.h"
#include "diag.h"

#ifndef __PROSPERO__
void patcher_start(void) {
  LOGI("patcher: host build, not patching anything");
}
void patcher_status(char *out, size_t n) {
  snprintf(out, n, "not available in host builds");
}
#else

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <unistd.h>

#include <ps5/kernel.h>
#include <ps5/mdbg.h>

#include "builds.h"
#include "x86stub.h"

// The title id starts at byte 16 (seen on FW 13.60: the SDK ps sample's struct, with a 64-bit
// field at offset 8, reads it 4 bytes late). Oversized so the kernel never writes past it.
typedef struct {
  uint32_t app_id;
  uint32_t unknown1[2];
  uint32_t app_type;
  char     title_id[10];
  char     rest[0x200];
} app_info_t;

int sceKernelGetAppInfo(pid_t pid, app_info_t *info);

static const char *const HOOK_NAMES[NHOOKS] = {
    "sceNpGetOnlineId", "sceNpGetAccountIdA", "sceNpGetAccountCountryA", "sceNpGetState", "sceNpHasSignedUp",
    "sceNpRegisterStateCallbackA", "sceNpAuthCreateAsyncRequest", "sceNpAuthGetAuthorizationCodeV3",
    "sceNpAuthPollAsync", "sceNpAuthDeleteRequest",
};

#define PAGE           0x4000
#define POLL_US        20000
#define GIVE_UP_US     (90 * 1000000)

static pthread_mutex_t g_status_lock = PTHREAD_MUTEX_INITIALIZER;
static char            g_status[256] = "not started";

static void set_status(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void set_status(const char *fmt, ...) {
  char buf[sizeof(g_status)];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  pthread_mutex_lock(&g_status_lock);
  bool changed = strcmp(buf, g_status) != 0;
  memcpy(g_status, buf, sizeof(g_status));
  pthread_mutex_unlock(&g_status_lock);
  if (changed) {
    LOGD("patcher: %s", buf);
    diag_phase("%s", buf);
  }
}

void patcher_status(char *out, size_t n) {
  pthread_mutex_lock(&g_status_lock);
  snprintf(out, n, "%s", g_status);
  pthread_mutex_unlock(&g_status_lock);
}

typedef struct {
  const char *what;
  intptr_t    va;
  const char *orig;      // expected bytes, compared including the NUL
  char        repl[32];  // written over the same length, NUL padded
} patch_t;

// The game is stopped while a Media app (the console app) is in front: its memory reads back
// zeros or stale pages and writes don't land, so the patcher waits (console 11-16).
static bool g_game_stopped;

static pid_t find_game(void) {
  int    mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
  size_t size = 0;
  if (sysctl(mib, 4, NULL, &size, NULL, 0)) return -1;
  size += 32 * sizeof(struct kinfo_proc);
  char *buf = malloc(size);
  if (!buf) return -1;
  pid_t found = -1;
  int   seen = 0;
  if (sysctl(mib, 4, buf, &size, NULL, 0) != 0) {
    set_status("process scan failed: %s", strerror(errno));
  } else {
    for (char *p = buf; p < buf + size;) {
      struct kinfo_proc *ki = (struct kinfo_proc *)p;
      if (ki->ki_structsize <= 0) break;
      p += ki->ki_structsize;
      if (strcmp(ki->ki_comm, "eboot.bin")) continue;
      app_info_t info;
      memset(&info, 0, sizeof(info));
      int rc = sceKernelGetAppInfo(ki->ki_pid, &info);
      seen++;
      if (rc == 0 && !strncmp(info.title_id, g_cfg.title_id, sizeof(info.title_id))) {
        found = ki->ki_pid;
        g_game_stopped = ki->ki_stat == SSTOP;
        break;
      }
      set_status("waiting for %s; eboot.bin pid %d has title \"%.9s\" (app info rc 0x%x)", g_cfg.title_id,
                 ki->ki_pid, info.title_id, (unsigned)rc);
    }
    if (!seen && found < 0) set_status("waiting for %s; no game running", g_cfg.title_id);
  }
  free(buf);
  return found;
}

static int mem_read(pid_t pid, intptr_t addr, void *buf, size_t n) {
  if (mdbg_copyout(pid, addr, buf, n) == 0) return 0;
  return kernel_proc_copyout(pid, addr, buf, n) == 0 ? 0 : -1;
}

static bool mem_equals(pid_t pid, intptr_t addr, const void *want, size_t n) {
  char got[64];
  return n <= sizeof(got) && mem_read(pid, addr, got, n) == 0 && !memcmp(got, want, n);
}

// Debugger write first (copy-on-write into read-only pages); if it did not take, open the page
// up for a kernel copy and put its protection back. The page's protection must be known before
// it is changed, and a failed restore is reported: a page left writable is not silently accepted.
static int mem_write(pid_t pid, intptr_t addr, const void *buf, size_t n) {
  if (mdbg_copyin(pid, buf, addr, n) == 0 && mem_equals(pid, addr, buf, n)) return 0;
  intptr_t page = addr & ~(intptr_t)(PAGE - 1);
  size_t   span = (size_t)(((addr + (intptr_t)n + PAGE - 1) & ~(intptr_t)(PAGE - 1)) - page);
  int      prot = kernel_get_vmem_protection(pid, page, span);
  if (prot <= 0) {
    LOGW("patcher: protection of 0x%lx unknown (%d), not changing it", (long)page, prot);
    return -1;
  }
  if (kernel_mprotect(pid, page, span, prot | PROT_READ | PROT_WRITE)) return -1;
  int rc = kernel_proc_copyin(pid, buf, addr, n);
  if (kernel_mprotect(pid, page, span, prot)) {
    LOGW("patcher: could not restore protection %d on 0x%lx after writing (the page stays writable)", prot, (long)page);
    rc = -1;
  }
  return rc == 0 && mem_equals(pid, addr, buf, n) ? 0 : -1;
}

// 1 already patched, 0 original bytes, -1 unreadable (not mapped yet), -2 unexpected bytes.
static int check(pid_t pid, intptr_t base, const patch_t *p) {
  size_t n = strlen(p->orig) + 1;
  char cur[32], repl[32];
  if (mem_read(pid, base + p->va, cur, n)) return -1;
  // A suspended game (a Media app in front) reads back zeros: not readable yet, not another build.
  {
    size_t z = 0;
    while (z < n && !cur[z]) z++;
    if (z == n) return -1;
  }
  memset(repl, 0, sizeof(repl));
  memcpy(repl, p->repl, strlen(p->repl));
  if (!memcmp(cur, repl, n)) return 1;
  if (!memcmp(cur, p->orig, n)) return 0;
  return -2;
}

static int write_patch(pid_t pid, intptr_t base, const patch_t *p) {
  size_t n = strlen(p->orig) + 1;
  char repl[32];
  memset(repl, 0, sizeof(repl));
  memcpy(repl, p->repl, strlen(p->repl));
  return mem_write(pid, base + p->va, repl, n);
}

static bool still_running(pid_t pid) {
  return find_game() == pid;
}

// ---------------------------------------------------------------- PSN bypass
// Before the online flow fetches the config it needs PSN: the cached sign-in state (sceNpGetState,
// the NP state callback), the online id, the account id and country, and a PSN auth code for
// /oauth/token (grant_type=external_psn). With the console off PSN these fail. The game's GOT
// slots for those imports are pointed at small stubs written into the unused tail of its last
// code page. Only the game's own calls go through these slots, the system libraries are untouched.

// mov eax, value; ret
static size_t stub_return(code_t *c, uint32_t value) {
  size_t at = align16(c);
  if (value) {
    E(0xB8);
    e32(c, value);
  } else {
    E(0x31, 0xC0);
  }
  E(0xC3);
  return at;
}

// mov dword [rsi], value; xor eax, eax; ret
static size_t stub_out32(code_t *c, uint32_t value) {
  size_t at = align16(c);
  E(0xC7, 0x06);
  e32(c, value);
  E(0x31, 0xC0, 0xC3);
  return at;
}

// mov byte [rsi], value; xor eax, eax; ret
static size_t stub_out8(code_t *c, uint8_t value) {
  size_t at = align16(c);
  E(0xC6, 0x06, value, 0x31, 0xC0, 0xC3);
  return at;
}

// sceNpAuthGetAuthorizationCodeV3(req, param, code*, issuer*): write the code (into the buffer the
// caller zeroed) and the issuer id, report success.
static size_t stub_auth_code(code_t *c, const char code[16], uint32_t issuer) {
  size_t at = align16(c);
  E(0x48, 0xB8);
  emit(c, code, 8);
  E(0x48, 0x89, 0x02);  // mov [rdx], rax
  E(0x48, 0xB8);
  emit(c, code + 8, 8);
  E(0x48, 0x89, 0x42, 0x08);  // mov [rdx+8], rax
  E(0xC7, 0x01);
  e32(c, issuer);  // mov dword [rcx], issuer
  E(0x31, 0xC0, 0xC3);
  return at;
}

// Runs the game's own NP state callback with "signed in", as sceNpCheckCallback does on the game's thread.
static size_t stub_sign_in(code_t *c, intptr_t cb, intptr_t obj, int user) {
  size_t at = align16(c);
  E(0x55);  // push rbp (keeps the stack 16-byte aligned for the call)
  E(0x48, 0xBA);
  e64(c, (uint64_t)obj);  // mov rdx, obj
  E(0x8B, 0xBA);
  e32(c, (uint32_t)user);              // mov edi, [rdx+user]
  E(0xBE, 0x02, 0x00, 0x00, 0x00);     // mov esi, SCE_NP_STATE_SIGNED_IN
  E(0x48, 0xB8);
  e64(c, (uint64_t)cb);                // mov rax, cb
  E(0xFF, 0xD0, 0x31, 0xC0, 0x5D, 0xC3);  // call rax; xor eax, eax; pop rbp; ret
  return at;
}

typedef enum { FILL_ONLINE_ID, FILL_ACCOUNT_ID, FILL_COUNTRY } fill_t;

// Calls the real function first (when its address is known); if that fails, writes the fallback
// value to *rsi and reports success.
static size_t stub_with_fallback(code_t *c, intptr_t real, fill_t fill, const void *value) {
  size_t at = align16(c);
  size_t jz = 0;
  if (real > 0) {
    E(0x56);  // push rsi (keeps the stack 16-byte aligned for the call)
    E(0x48, 0xB8);
    e64(c, (uint64_t)real);  // mov rax, real
    E(0xFF, 0xD0);           // call rax
    E(0x5E);                 // pop rsi
    E(0x85, 0xC0, 0x74, 0x00);
    jz = c->n - 1;  // jz done, patched below
  }
  const uint8_t *v = value;
  switch (fill) {
    case FILL_ONLINE_ID:  // SceNpOnlineId { char data[16]; char term; char dummy[3]; }
      E(0x48, 0xB8);
      emit(c, v, 8);
      E(0x48, 0x89, 0x06);
      E(0x48, 0xB8);
      emit(c, v + 8, 8);
      E(0x48, 0x89, 0x46, 0x08);
      E(0xC7, 0x46, 0x10);
      e32(c, 0);
      break;
    case FILL_ACCOUNT_ID:  // SceNpAccountId, uint64
      E(0x48, 0xB8);
      emit(c, v, 8);
      E(0x48, 0x89, 0x06);
      break;
    case FILL_COUNTRY:  // SceNpCountryCode { char data[2]; char term; char padding; }
      E(0xC7, 0x06);
      emit(c, v, 4);
      break;
  }
  E(0x31, 0xC0);
  if (jz) c->b[jz] = (uint8_t)(c->n - (jz + 1));
  E(0xC3);
  return at;
}

int sceUserServiceInitialize(void *params);
int sceUserServiceGetForegroundUser(int *user_id);
int sceUserServiceGetUserName(int user_id, char *name, size_t size);

// The identity used when the real NP calls fail: config values, else the PS5 user name.
static void psn_identity(char online_id[17], uint64_t *account_id, char country[4]) {
  memset(online_id, 0, 17);
  if (g_cfg.psn_online_id[0]) {
    snprintf(online_id, 17, "%s", g_cfg.psn_online_id);
  } else {
    int  user = -1;
    char name[64] = "";
    sceUserServiceInitialize(NULL);
    if (sceUserServiceGetForegroundUser(&user) == 0) sceUserServiceGetUserName(user, name, sizeof(name));
    size_t o = 0;
    for (const char *p = name; *p && o < 16; p++) {
      char ch = *p;
      if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_')
        online_id[o++] = ch;
    }
    if (o < 3) snprintf(online_id, 17, "Bond007");
  }
  *account_id = strtoull(g_cfg.psn_account_id, NULL, 10);
  if (!*account_id) {  // stable per online id: FNV-1a, kept positive as a signed 64-bit value
    uint64_t h = 1469598103934665603ULL;
    for (const char *p = online_id; *p; p++) h = (h ^ (uint8_t)*p) * 1099511628211ULL;
    *account_id = (h & 0x0fffffffffffffffULL) | 0x1000000000000000ULL;
  }
  memset(country, 0, 4);
  memcpy(country, g_cfg.psn_country, strlen(g_cfg.psn_country) < 2 ? strlen(g_cfg.psn_country) : 2);
}

static pid_t    g_hooked_pid = -1;
static intptr_t g_stub_addr[NHOOKS];
static intptr_t g_sign_in, g_check_real;  // the sign-in stub and the game's real sceNpCheckCallback, 0 = not known

// Code writes go through the debugger path, which keeps the page executable. The PLT shares this
// page, so its protection must keep execute. XOM pages may not read back; a successful debug write
// is accepted then.
static int code_write(pid_t pid, intptr_t addr, const void *buf, size_t n) {
  if (mdbg_copyin(pid, buf, addr, n) != 0) {
    intptr_t page = addr & ~(intptr_t)(PAGE - 1);
    size_t   span = (size_t)(((addr + (intptr_t)n + PAGE - 1) & ~(intptr_t)(PAGE - 1)) - page);
    int      prot = kernel_get_vmem_protection(pid, page, span);
    if (prot <= 0 || !(prot & PROT_EXEC)) {
      LOGE("patcher: code page 0x%lx protection %d is not the expected executable mapping", (long)page, prot);
      return -1;
    }
    if (kernel_mprotect(pid, page, span, prot | PROT_READ | PROT_WRITE | PROT_EXEC)) return -1;
    int rc = kernel_proc_copyin(pid, buf, addr, n);
    // While the game starts, its linker holds the map now and then: the same call works a moment later.
    int kept = -1;
    for (int t = 0; t < 20 && (kept = kernel_mprotect(pid, page, span, prot)); t++) usleep(1000);
    if (kept) {
      LOGE("patcher: could not restore protection %d on code page 0x%lx", prot, (long)page);
      rc = -1;
    }
    if (rc) return -1;
  }
  uint8_t back[STUB_AREA_LEN];
  if (n <= sizeof(back) && mem_read(pid, addr, back, n) == 0 && memcmp(back, buf, n)) return -1;
  return 0;
}

// The stubs go into the padding after the last function of the text segment. Only write there
// when it still is padding (zero or int3 bytes) or already holds these exact stubs; anything
// else means this is not the memory layout the addresses were taken from.
static bool stub_area_free(pid_t pid, intptr_t addr, size_t room, const uint8_t *code, size_t n) {
  uint8_t cur[STUB_AREA_LEN];
  if (mem_read(pid, addr, cur, room)) return true;  // execute-only: cannot check, the debug write decides
  if (!memcmp(cur, code, n)) return true;
  // Written by an earlier bond-server (a handoff reload, maybe with another identity): it
  // starts with the first stub's "push rsi; mov rax, imm64".
  if (n >= 3 && !memcmp(cur, code, 3) && code[0] == 0x56 && code[1] == 0x48 && code[2] == 0xB8) return true;
  for (size_t i = 0; i < room; i++)
    if (cur[i] != 0x00 && cur[i] != 0xCC) return false;
  return true;
}

// Writes the stubs once per game process and (re)points the GOT slots at them. Safe to call on
// every tick: a slot the dynamic linker rebinds is pointed back. Returns the number of slots set.
static int g_hook_fails[NHOOKS];  // failed writes in a row, per slot

static int psn_hooks(pid_t pid, intptr_t base, const build_t *b) {
  if (!g_cfg.psn_bypass) return 0;
  if (g_hooked_pid != pid) {
    char     online_id[17], country[4];
    uint64_t account_id;
    psn_identity(online_id, &account_id, country);

    uint32_t np = 0;
    bool     have_np = kernel_dynlib_handle(pid, "libSceNpManager.sprx", &np) == 0;
    intptr_t real_online = have_np ? kernel_dynlib_dlsym(pid, np, "sceNpGetOnlineId") : 0;
    intptr_t real_account = have_np ? kernel_dynlib_dlsym(pid, np, "sceNpGetAccountIdA") : 0;
    intptr_t real_country = have_np ? kernel_dynlib_dlsym(pid, np, "sceNpGetAccountCountryA") : 0;
    LOGI("patcher: PSN bypass, fallback identity %s / %llu / %s; libSceNpManager %s, real getters %lx %lx %lx",
         online_id, (unsigned long long)account_id, country, have_np ? "found" : "not found", (long)real_online,
         (long)real_account, (long)real_country);

    static code_t code;
    memset(&code, 0, sizeof(code));
    code_t *c = &code;
    static const char auth[16] = {'b', 'o', 'n', 'd', '-', 'p', 's', '5', '-', 'l', 'o', 'c', 'a', 'l', '-', '1'};
    size_t stub[NHOOKS];
    stub[H_ONLINE_ID] = stub_with_fallback(c, real_online, FILL_ONLINE_ID, online_id);
    stub[H_ACCOUNT_ID] = stub_with_fallback(c, real_account, FILL_ACCOUNT_ID, &account_id);
    stub[H_COUNTRY] = stub_with_fallback(c, real_country, FILL_COUNTRY, country);
    stub[H_STATE] = stub_out32(c, 2);        // SCE_NP_STATE_SIGNED_IN
    stub[H_SIGNED_UP] = stub_out8(c, 1);     // has signed up
    stub[H_STATE_CB] = stub_return(c, 0);    // no state callback, so nothing reports "signed out"
    stub[H_AUTH_CREATE] = stub_return(c, 0x1);  // auth request id
    stub[H_AUTH_CODE] = stub_auth_code(c, auth, 256);
    stub[H_AUTH_POLL] = stub_out32(c, 0);    // auth poll finished, result 0
    stub[H_AUTH_DELETE] = stub_return(c, 0);
    intptr_t check_real = have_np ? kernel_dynlib_dlsym(pid, np, "sceNpCheckCallback") : 0;
    size_t   sign_in = b->np_cb ? stub_sign_in(c, base + b->np_cb, base + b->np_obj, b->np_user) : 0;

    const size_t room = b->stub_len < STUB_AREA_LEN ? (size_t)b->stub_len : STUB_AREA_LEN;
    if (code.n > room) {
      LOGE("patcher: PSN stubs do not fit (%zu bytes, room for %zu)", code.n, room);
      return -1;
    }
    if (!stub_area_free(pid, base + b->stub_area, room, code.b, code.n)) {
      LOGE("patcher: the stub area at 0x%lx is not empty padding, PSN bypass not installed", (long)(base + b->stub_area));
      return -1;
    }
    if (code_write(pid, base + b->stub_area, code.b, code.n)) {
      LOGE("patcher: writing PSN stubs failed");
      return -1;
    }
    for (size_t i = 0; i < NHOOKS; i++) g_stub_addr[i] = base + b->stub_area + (intptr_t)stub[i];
    g_check_real = check_real > 0 ? check_real : 0;
    g_sign_in = b->np_cb && g_check_real ? base + b->stub_area + (intptr_t)sign_in : 0;
    g_hooked_pid = pid;
    memset(g_hook_fails, 0, sizeof(g_hook_fails));
    LOGI("patcher: %zu bytes of PSN stubs at 0x%lx", code.n, (long)(base + b->stub_area));
  }

  int set = 0;
  for (size_t i = 0; i < NHOOKS; i++) {
    intptr_t slot = base + b->got[i], now = 0;
    if (mem_read(pid, slot, &now, sizeof(now))) continue;
    if (now == g_stub_addr[i]) { g_hook_fails[i] = 0; continue; }
    if (mem_write(pid, slot, &g_stub_addr[i], sizeof(intptr_t)) == 0) {
      set++;
      // A slot still pointing into the eboot is unresolved (lazy binding): the game has not called
      // it yet. One pointing into a library means it was called before the hook.
      bool early = now >= base && now < base + b->stub_area;
      LOGI("patcher: %s -> stub (was 0x%lx, %s)", HOOK_NAMES[i], (long)now,
           early ? "not called yet" : "already called before the hook");
    } else if (++g_hook_fails[i] == 1) {
      // The game's linker is still busy with the page: it goes in on a later tick (HITMAN 0.4.5's).
      LOGI("patcher: %s not hooked yet (its GOT page is busy), retrying", HOOK_NAMES[i]);
    } else if (g_hook_fails[i] == 30) {
      LOGW("patcher: hooking %s still fails after 30 tries; it keeps the game's own function for now", HOOK_NAMES[i]);
    }
  }
  return set;
}

// The game asks for the sign-in state once, when it makes its user object, and after that only listens to the callback.
// When it asked before the hooks were in, a user who isn't signed in to PSN stays signed out for it, and its online flow
// waits behind the PS5's sign-in dialog. Then the next sceNpCheckCallback runs that callback with "signed in" instead.
static void tell_signed_in(pid_t pid, intptr_t base, const build_t *b) {
  if (!g_cfg.psn_bypass || g_hooked_pid != pid || !g_sign_in) return;
  int32_t  user = 0;
  uint8_t  is_signed = 1;
  intptr_t slot = base + b->check_got, now = 0;
  if (mem_read(pid, base + b->np_obj + b->np_user, &user, sizeof(user)) ||
      mem_read(pid, base + b->np_obj + b->np_signed, &is_signed, sizeof(is_signed)) || mem_read(pid, slot, &now, sizeof(now)))
    return;
  bool     late = user > 0 && !is_signed;
  intptr_t want = late ? g_sign_in : g_check_real;
  if (late ? now == g_sign_in : now != g_sign_in) return;
  if (mem_write(pid, slot, &want, sizeof(want))) return;  // the page is busy: on the next tick
  LOGI(late ? "patcher: the game asked for the sign-in state before the hooks were in, telling it again"
            : "patcher: the game has the sign-in now");
}

static void build_patches(const build_t *b, patch_t p[3]) {
  memset(p, 0, 3 * sizeof(*p));
  p[0] = (patch_t){"config scheme", b->scheme, "https://{0}", "http://{0}"};
  p[1] = (patch_t){"auth fallback host", b->auth_host, "https://auth.hitman.io", ""};
  p[2] = (patch_t){"default config domain", b->domain_def, DOMAIN_DEFAULT, ""};
  snprintf(p[1].repl, sizeof(p[1].repl), "http://%s", g_cfg.patch_domain);
  snprintf(p[2].repl, sizeof(p[2].repl), "%s", g_cfg.patch_domain);
}

// The name of an online state, read from the game's own UI_CONNECTION_STATUS_* table
// (sub_bd3f30 indexes it with state - 1, for states 1..nstates).
static void state_name(pid_t pid, intptr_t base, const build_t *b, int state, char *out, size_t n) {
  snprintf(out, n, "?");
  if (!b->state_names || state < 1 || state > b->nstates) return;
  intptr_t p = 0;
  if (mem_read(pid, base + b->state_names + 8 * (state - 1), &p, sizeof(p)) || !p) return;
  char buf[64] = {0};
  if (mem_read(pid, p, buf, sizeof(buf) - 1)) return;
  const char *pre = "UI_CONNECTION_STATUS_E";
  snprintf(out, n, "%s", strncmp(buf, pre, strlen(pre)) ? buf : buf + strlen(pre));
}

// The app shows this next to the game's version.
static void say_build(const build_t *b) {
  diag_set("gameBuild", "%s, %s", b->version, build_is_known(b) ? "known" : "found in its eboot.bin");
}

typedef enum { PATCH_OK, PATCH_RETRY, PATCH_WRONG_BUILD, PATCH_GONE } patch_rc_t;

// Which known build the process is: the first table whose three string sites all hold either the
// original or the patched bytes. -1 unreadable yet, -2 no known build.
static int detect_build(pid_t pid, intptr_t base) {
  bool unreadable = false;
  for (size_t i = 0; i < build_nknown; i++) {
    patch_t p[3];
    build_patches(&build_known[i], p);
    int ok = 0, states[3];
    for (int k = 0; k < 3; k++) {
      int st = check(pid, base, &p[k]);
      states[k] = st;
      if (st == -1) unreadable = true;
      if (st >= 0) ok++;
    }
    if (states[0] != -1 && states[1] != -1 && states[2] != -1) {
      static const char *const WORD[] = {"other bytes", "unreadable", "original", "patched"};
      diag_site(build_known[i].version, "%s %s, %s %s, %s %s", p[0].what, WORD[states[0] + 2], p[1].what,
                WORD[states[1] + 2], p[2].what, WORD[states[2] + 2]);
    }
    if (ok == 3) return (int)i;
  }
  return unreadable ? -1 : -2;
}

// Patches pid. PATCH_OK sets *base_out and *build_out; PATCH_WRONG_BUILD is final for this
// process; PATCH_RETRY means it did not complete in time and may be tried again.
static patch_rc_t patch_process(pid_t pid, intptr_t *base_out, const build_t **build_out) {
  LOGI("patcher: %s is running as pid %d", g_cfg.title_id, pid);
  set_status("patching pid %d", pid);
  intptr_t       base = 0;
  const build_t *b = NULL;
  patch_t        patches[3];
  bool           rodata_done = false, learned = false;
  for (long waited = 0; waited < GIVE_UP_US; waited += POLL_US, usleep(POLL_US)) {
    if (waited % 1000000 == 0 && waited && !still_running(pid)) {
      LOGW("patcher: pid %d exited before it was patched", pid);
      set_status("pid %d exited before it was patched", pid);
      return PATCH_GONE;
    }
    if (!base) {
      base = kernel_dynlib_mapbase_addr(pid, 0);
      if (base <= 0) { base = 0; continue; }
      LOGI("patcher: eboot base 0x%lx", (long)base);
    }
    if (!b) {
      // The eboot.bin itself says which build it is. Only an official package's can't be read: that one is
      // recognised by the strings in memory.
      char why[160] = "";
      int  idx = -2;
      b = learned ? NULL : learn_build(why, sizeof(why));
      learned = true;
      if (!b) idx = detect_build(pid, base);
      if (!b && idx == -1) continue;
      if (!b) b = idx >= 0 ? &build_known[idx] : learn_build(why, sizeof(why));
      if (!b) {
        char ver[16];
        diag_game_version(g_cfg.title_id, ver, sizeof(ver));
        LOGE("patcher: game version %s isn't one of the %zu known ones and its addresses weren't found (%s), nothing was patched",
             ver, build_nknown, why);
        notify("007 local server: game version %s not supported, not patched", ver);
        set_status("pid %d: not a supported build (game version %s: %s), not patched", pid, ver, why);
        return PATCH_WRONG_BUILD;
      }
      say_build(b);
      build_patches(b, patches);
      LOGI("patcher: game build %s", b->version);
    }

    if (!rodata_done) {
      bool ready = true, all_written = true;
      for (int i = 0; i < 3 && ready; i++) {
        int st = check(pid, base, &patches[i]);
        if (st == 1) continue;
        if (st != 0) { ready = false; break; }
        // A write can fail transiently when the page is not yet committed: retry on the next poll.
        if (write_patch(pid, base, &patches[i])) {
          set_status("pid %d: writing %s not ready, retrying", pid, patches[i].what);
          all_written = false;
          break;
        }
        LOGI("patcher: %s -> %s", patches[i].what, patches[i].repl);
      }
      if (!ready || !all_written) continue;
      psn_hooks(pid, base, b);  // tried again on every tick, patcher_main says when it keeps failing
      rodata_done = true;
    }

    // online_VersionConfigDomain is filled from the default during static init. If init ran
    // before the default was patched, it still holds the IOI host: overwrite it.
    char cur[sizeof(DOMAIN_DEFAULT)];
    if (mem_read(pid, base + b->domain_var, cur, sizeof(cur))) continue;
    size_t dn = strlen(g_cfg.patch_domain) + 1;
    if (!memcmp(cur, g_cfg.patch_domain, dn)) {
      LOGI("patcher: online_VersionConfigDomain = %s", g_cfg.patch_domain);
    } else if (!memcmp(cur, DOMAIN_DEFAULT, sizeof(DOMAIN_DEFAULT))) {
      if (mem_write(pid, base + b->domain_var, g_cfg.patch_domain, dn)) {
        set_status("pid %d: writing online_VersionConfigDomain not ready, retrying", pid);
        continue;
      }
      LOGI("patcher: online_VersionConfigDomain " DOMAIN_DEFAULT " -> %s", g_cfg.patch_domain);
    } else if (cur[0] == '\0') {
      continue;  // static init has not run yet
    } else {
      cur[sizeof(cur) - 1] = '\0';
      LOGW("patcher: online_VersionConfigDomain is already \"%s\" (set elsewhere), leaving it", cur);
    }
    notify("007 First Light online -> local server (%s)", g_cfg.patch_domain);
    set_status("pid %d (%s) patched, game uses http://%s", pid, b->version, g_cfg.patch_domain);
    *base_out = base;
    *build_out = b;
    return PATCH_OK;
  }
  LOGW("patcher: pid %d not patched within %d s (online_VersionConfigDomain never initialised or a write kept "
       "failing)", pid, GIVE_UP_US / 1000000);
  set_status("pid %d: not patched within %d s", pid, GIVE_UP_US / 1000000);
  return PATCH_RETRY;
}

// Re-checks the three string sites of a patched process. A site back at its original bytes is
// written again; anything else is only reported.
static void verify_patch(pid_t pid, intptr_t base, const build_t *b) {
  patch_t patches[3];
  build_patches(b, patches);
  for (int i = 0; i < 3; i++) {
    int st = check(pid, base, &patches[i]);
    if (st == 0) {
      LOGW("patcher: %s was back to its original bytes, writing it again", patches[i].what);
      if (write_patch(pid, base, &patches[i])) LOGE("patcher: rewriting %s failed", patches[i].what);
    } else if (st == -2) {
      LOGE("patcher: %s holds unexpected bytes after patching", patches[i].what);
    }
  }
}

#define MAX_ATTEMPTS 3

static void *patcher_main(void *arg) {
  (void)arg;
  bool was_stopped = false;
  pid_t          handled = -1;
  intptr_t       base = 0;
  const build_t *build = NULL;
  int            attempts = 0, ticks = 0, last_state = -1000, psn_fails = 0;
  bool           final = false, ahead = false;
  builds_load();
  for (;;) {
    pid_t pid = find_game();
    if (pid <= 0) {
      if (handled > 0) diag_game(0, NULL);
      // Before the game starts: a dump of a version this server doesn't know is worked out now, not while it boots.
      if (!ahead || handled > 0) {
        char why[160];
        ahead = true;
        const build_t *b = learn_build(why, sizeof(why));
        if (b) say_build(b);
        else LOGD("patcher: looking ahead: %s", why);
      }
      handled = -1;
      base = 0;
      usleep(100 * 1000);  // the game asks for the PSN state within its first second
      continue;
    }
    if (pid != handled) {  // a new game process
      if (handled > 0) diag_game(0, NULL);
      diag_sites_clear();
      diag_game(pid, g_cfg.title_id);
      handled = pid;
      base = 0;
      build = NULL;
      attempts = 0;
      psn_fails = 0;
      final = false;
      last_state = -1000;
    }
    // A patch that did not complete is tried again (a few times, a few seconds apart) instead
    // of leaving this process unpatched until the game restarts. A wrong build is never retried.
    if (g_game_stopped) {
      set_status("pid %d is suspended behind an app, waiting", pid);
      was_stopped = true;
      usleep(500 * 1000);
      continue;
    }
    if (was_stopped) {  // back in front: say the state again
      was_stopped = false;
      set_status("pid %d is back in front", pid);
      last_state = -1000;
    }
    if (!base && !final && attempts < MAX_ATTEMPTS) {
      attempts++;
      patch_rc_t rc = patch_process(pid, &base, &build);
      if (rc == PATCH_WRONG_BUILD || rc == PATCH_GONE) {
        final = true;
      } else if (rc == PATCH_RETRY) {
        if (attempts < MAX_ATTEMPTS) {
          LOGW("patcher: attempt %d of %d on pid %d did not complete, retrying in 5 s", attempts, MAX_ATTEMPTS, pid);
          usleep(5 * 1000 * 1000);
        } else {
          LOGE("patcher: pid %d not patched after %d attempts; restart the game to try again", pid, MAX_ATTEMPTS);
          notify("007 local server: game not patched, see server.log");
          set_status("pid %d: not patched after %d attempts", pid, MAX_ATTEMPTS);
        }
      }
    }
    if (base && build) {
      psn_fails = psn_hooks(pid, base, build) < 0 ? psn_fails + 1 : 0;
      if (psn_fails == 20) notify("007 local server: PSN bypass failed, see server.log");
      tell_signed_in(pid, base, build);
      if (++ticks % 50 == 0) verify_patch(pid, base, build);  // every ~5 s
      // Follow the game's connection state so the log shows how far the online flow gets.
      int32_t state;
      if (build->hsm_state && mem_read(pid, base + build->hsm_state, &state, sizeof(state)) == 0 && state != last_state) {
        char name[64];
        state_name(pid, base, build, state, name, sizeof(name));
        LOGI("patcher: game online state %d (%s)", state, name);
        diag_set("onlineState", "%d %s", state, name);
        set_status("pid %d (%s) patched for http://%s; online state %d (%s)", pid, build->version, g_cfg.patch_domain,
                   state, name);
        last_state = state;
      }
    }
    usleep(100 * 1000);
  }
  return NULL;
}

void patcher_start(void) {
  pthread_t th;
  if (pthread_create(&th, NULL, patcher_main, NULL) == 0) {
    pthread_detach(th);
    LOGI("patcher: watching for %s (domain %s)", g_cfg.title_id, g_cfg.patch_domain);
  } else {
    LOGE("patcher: cannot start thread");
  }
}

#endif
