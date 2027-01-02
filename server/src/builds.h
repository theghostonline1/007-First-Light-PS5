// One game build's patch addresses, and the finder that works them out on the console (findbuild.c).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The NP imports the online flow goes through (ZOnlineManagerPS5). 007 has no
// sceNpCheckNpReachability import, unlike HITMAN 3.
enum {
  H_ONLINE_ID, H_ACCOUNT_ID, H_COUNTRY, H_STATE, H_SIGNED_UP, H_STATE_CB,
  H_AUTH_CREATE, H_AUTH_CODE, H_AUTH_POLL, H_AUTH_DELETE, NHOOKS
};

// Eboot virtual addresses of one game build (text at VA 0, file offset - 0x4000).
typedef struct {
  const char *version;
  intptr_t    scheme;      // "https://{0}"
  intptr_t    auth_host;   // "https://auth.hitman.io"
  intptr_t    domain_def;  // "kconf.ioi-cloud.com"
  intptr_t    domain_var;  // online_VersionConfigDomain char[256]
  intptr_t    stub_area;   // padding after the end of text, up to the next 16 KiB page
  intptr_t    hsm_state;   // ZOnlineManager HSM state (int), written by ZOnlineManager::SetHSMState; 0 = not known
  intptr_t    state_names; // const char *[] UI_CONNECTION_STATUS_* names, indexed by state - 1; 0 = not known
  intptr_t    got[NHOOKS];
  int         nstates;     // names in that table; its last one is ECONNECTED
  int         stub_len;    // bytes free at stub_area
  // How the game is told of a PSN sign-in, for a user whose state it read before the hooks were in; all 0 = not known.
  intptr_t    check_got;   // the sceNpCheckCallback slot, called on every frame
  intptr_t    np_cb;       // the callback the game gives sceNpRegisterStateCallbackA
  intptr_t    np_obj;      // and its userdata, the user object
  int         np_user;     // offsets in it: the user id,
  int         np_signed;   // and whether sceNpGetState said signed in
} build_t;

#define IMAGE_SEGS 32

// A game's eboot.bin, read by virtual address.
typedef struct {
  struct { uint32_t type, flags; uint64_t va, filesz, memsz, off; } seg[IMAGE_SEGS];
  int       nsegs;
  int       fd;
  uint64_t  id;  // tells this exact eboot.bin from any other
} image_t;

// Opens an eboot.bin (a PS4 or PS5 SELF, or a plain ELF) and reads its segment table. Refuses one whose segments are
// encrypted, as in an official package. A dump's can be read, and so can a repackaged game's that is installed.
bool image_open(image_t *im, const char *path, char *why, size_t why_n);
void image_close(image_t *im);
int  image_read(const image_t *im, uint64_t va, void *buf, size_t n);  // 0 when all n bytes were read

// Works out every address of a build there is no table for. Each pattern has to match exactly once, and anything the
// online patch needs that isn't found makes it fail with the reason, so a changed game is never patched in the wrong
// place. False: why says what is missing.
bool find_build(const image_t *im, build_t *out, char *why, size_t why_n);

// ---------------------------------------------------------------- builds.c
#define DOMAIN_DEFAULT "kconf.ioi-cloud.com"

extern const build_t build_known[];  // checked by hand
extern const size_t  build_nknown;
bool build_is_known(const build_t *b);

void builds_load(void);  // the ones learned before, from <data_dir>/builds.json
// The build of the game's eboot.bin: a known one, one learned before, or its addresses worked out now and kept.
// NULL when the file can't be read or doesn't fit the patterns; why says so.
const build_t *learn_build(char *why, size_t why_n);
