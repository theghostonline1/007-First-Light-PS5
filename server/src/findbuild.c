// Finds the addresses the patcher needs in an eboot it has no table for, on the console. Same patterns as
// tools/build_table.py, which were checked by hand on 01.000.000 and 01.018.000:
//   strings      "https://{0}", "https://auth.hitman.io", "kconf.ioi-cloud.com": between NULs, exactly once
//   domain_var   static init: lea rdi,[var] and mov esi,0x100 right before lea ...,["kconf.ioi-cloud.com"]
//   state_names  the relocated table of UI_CONNECTION_STATUS_* strings: EOFFLINE twice, ... ECONNECTED last
//   hsm_state    SetHSMState: mov ebx,[X]; ...; mov [X],eax; ...; lea ...,[state_names]
//   stub_area    from the end of text to the next 16 KiB page
//   got          the import relocations, by NID
#include "builds.h"

#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PT_LOAD_    1
#define PT_DYNAMIC_ 2
#define PAGE_       0x4000
#define CHUNK       0x40000
#define LEAD        0x100  // bytes kept before a chunk, for patterns that look back
#define TAIL        0x40   // and after it

static bool fail(char *why, size_t n, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static bool fail(char *why, size_t n, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(why, n, fmt, ap);
  va_end(ap);
  return false;
}

static uint16_t u16(const void *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static uint32_t u32(const void *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static int32_t  i32(const void *p) { int32_t v; memcpy(&v, p, 4); return v; }
static uint64_t u64(const void *p) { uint64_t v; memcpy(&v, p, 8); return v; }

// ---------------------------------------------------------------- the file

static bool pread_all(int fd, void *buf, size_t n, uint64_t off) {
  for (size_t got = 0; got < n;) {
    ssize_t r = pread(fd, (char *)buf + got, n - got, (off_t)(off + got));
    if (r <= 0) return false;
    got += (size_t)r;
  }
  return true;
}

// The segment whose file part holds [va, va + n).
static int seg_of(const image_t *im, uint64_t va, size_t n) {
  for (int i = 0; i < im->nsegs; i++)
    if (im->seg[i].type == PT_LOAD_ && va >= im->seg[i].va && n <= im->seg[i].filesz &&
        va - im->seg[i].va <= im->seg[i].filesz - n)
      return i;
  return -1;
}

int image_read(const image_t *im, uint64_t va, void *buf, size_t n) {
  int s = seg_of(im, va, n);
  return s >= 0 && pread_all(im->fd, buf, n, im->seg[s].off + (va - im->seg[s].va)) ? 0 : -1;
}

bool image_open(image_t *im, const char *path, char *why, size_t why_n) {
  memset(im, 0, sizeof(*im));
  uint8_t *h = calloc(1, PAGE_);
  struct stat st;
  im->fd = open(path, O_RDONLY);
  const char *bad = NULL;
  if (!h || im->fd < 0 || fstat(im->fd, &st) || st.st_size < PAGE_ || !pread_all(im->fd, h, PAGE_, 0)) {
    bad = "eboot.bin can't be read";
    goto out;
  }
  // Its size and 256 blocks spread over the whole file: two dumps of one layout have the same header.
  im->id = 1469598103934665603ULL ^ (uint64_t)st.st_size;
  const uint64_t step = (uint64_t)st.st_size / 256 > 0x1000 ? (uint64_t)st.st_size / 256 : 0x1000;
  for (uint64_t at = 0; at + 0x1000 <= (uint64_t)st.st_size; at += step) {
    uint8_t b[0x1000];
    if (!pread_all(im->fd, b, sizeof(b), at)) { bad = "eboot.bin can't be read"; goto out; }
    for (size_t i = 0; i < sizeof(b); i++) im->id = (im->id ^ b[i]) * 1099511628211ULL;
  }

  // 4F 15 3D 1D heads a PS4-style SELF, 54 14 F5 EE a PS5 one; the layout is the same.
  bool   self = u32(h) == 0x1D3D154F || u32(h) == 0xEEF51454;
  size_t nent = self ? u16(h + 0x18) : 0, elf = self ? 0x20 + 32 * nent : 0;
  if (elf + 0x40 > PAGE_ || memcmp(h + elf, "\x7f" "ELF", 4)) { bad = "eboot.bin is neither a SELF nor an ELF"; goto out; }
  uint64_t phoff = u64(h + elf + 0x20);
  size_t   phnum = u16(h + elf + 0x38);
  if (phnum > IMAGE_SEGS || phoff > PAGE_ || elf + phoff + 56 * phnum > PAGE_) { bad = "eboot.bin has an odd segment table"; goto out; }
  im->nsegs = (int)phnum;
  for (size_t i = 0; i < phnum; i++) {
    const uint8_t *p = h + elf + phoff + 56 * i;
    im->seg[i].type = u32(p);
    im->seg[i].flags = u32(p + 4);
    im->seg[i].off = u64(p + 8);
    im->seg[i].va = u64(p + 16);
    im->seg[i].filesz = u64(p + 32);
    im->seg[i].memsz = u64(p + 40);
    if (!self || im->seg[i].type != PT_LOAD_) continue;
    bool there = false;
    for (size_t e = 0; e < nent && !there; e++) {
      uint64_t props = u64(h + 0x20 + 32 * e);
      if (!(props & 0x800) || ((props >> 20) & 0xFFF) != i) continue;  // 0x800: segment data, not its digests
      there = !(props & 0x2) && !(props & 0x8) && u64(h + 0x30 + 32 * e) == im->seg[i].filesz;  // encrypted, compressed
      im->seg[i].off = u64(h + 0x28 + 32 * e);
    }
    if (!there) { bad = "eboot.bin is encrypted (an official package, not a dump or a repackaged one)"; goto out; }
  }
out:
  free(h);
  if (bad) {
    snprintf(why, why_n, "%s", bad);
    image_close(im);
  }
  return !bad;
}

void image_close(image_t *im) {
  if (im->fd >= 0) close(im->fd);
  im->fd = -1;
}

// ---------------------------------------------------------------- walking a segment

typedef struct finder finder_t;
// b[0..n) starts at va; b may be read from -lead to n + TAIL (zeros past the segment's ends).
typedef void (*visit_t)(finder_t *f, const uint8_t *b, uint64_t va, size_t n);

enum { S_SCHEME, S_AUTH, S_KCONF, S_OFFLINE, S_CONNECTED, NSTR };
static const char *const STR[NSTR] = {"https://{0}", "https://auth.hitman.io", "kconf.ioi-cloud.com",
                                      "UI_CONNECTION_STATUS_EOFFLINE", "UI_CONNECTION_STATUS_ECONNECTED"};

// Distinct addresses a pattern led to.
typedef struct { uint64_t v[8]; int n; } set_t;
static void set_add(set_t *s, uint64_t v) {
  for (int i = 0; i < s->n && i < 8; i++) if (s->v[i] == v) return;
  if (s->n < 8) s->v[s->n] = v;
  s->n++;
}

struct finder {
  uint64_t str[NSTR];
  int      hits[NSTR];
  uint64_t off[64], con[64];  // relocations to EOFFLINE and to ECONNECTED
  int      noff, ncon;
  uint64_t names;
  set_t    domain, hsm, np_cb, np_obj;
  int      np_user, np_signed;
  const image_t *im;
};

static int walk(const image_t *im, uint64_t va, uint64_t size, visit_t visit, finder_t *f) {
  uint8_t *m = malloc(LEAD + CHUNK + TAIL);
  if (!m) return -1;
  int rc = 0;
  for (uint64_t at = 0; at < size && !rc; at += CHUNK) {
    size_t n = size - at < CHUNK ? (size_t)(size - at) : CHUNK;
    size_t lead = at < LEAD ? (size_t)at : LEAD;
    size_t tail = size - at - n < TAIL ? (size_t)(size - at - n) : TAIL;
    memset(m, 0, LEAD);
    memset(m + LEAD + n, 0, TAIL);
    rc = image_read(im, va + at - lead, m + LEAD - lead, lead + n + tail);
    if (!rc) visit(f, m + LEAD, va + at, n);
  }
  free(m);
  return rc;
}

static void see_strings(finder_t *f, const uint8_t *b, uint64_t va, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (b[(ptrdiff_t)i - 1] || (b[i] != 'h' && b[i] != 'k' && b[i] != 'U')) continue;
    for (int s = 0; s < NSTR; s++)
      if (!memcmp(b + i, STR[s], strlen(STR[s]) + 1)) {
        f->str[s] = va + i;
        f->hits[s]++;
      }
  }
}

static bool rip_lea(const uint8_t *p) { return (p[0] == 0x48 || p[0] == 0x4c) && p[1] == 0x8d && (p[2] & 0xC7) == 0x05; }

// The NP state callback (user, state, object): cmp [rdx+user],edi; jne far; ... cmp esi,2; ... sete [rdx+signed].
static bool np_callback(const uint8_t *b, size_t n, int *user, int *is_signed) {
  if (b[0] != 0x39 || b[1] != 0xba || b[6] != 0x0f || b[7] != 0x85) return false;
  bool two = false;
  for (size_t i = 12; i + 7 <= n; i++) {
    two |= !memcmp(b + i, "\x83\xfe\x02", 3);
    if (!two || memcmp(b + i, "\x0f\x94\x82", 3)) continue;
    *user = i32(b + 2);
    *is_signed = i32(b + i + 3);
    return *user > 0 && *is_signed > 0 && *user < 0x10000 && *is_signed < 0x10000;
  }
  return false;
}

static void see_code(finder_t *f, const uint8_t *b, uint64_t va, size_t n) {
  for (size_t i = 0; i < n; i++) {
    const uint8_t *p = b + i;
    if (!rip_lea(p)) continue;
    uint64_t at = va + i, to = at + 7 + (int64_t)i32(p + 3);
    // lea rdi,callback; lea rsi,object: the arguments of sceNpRegisterStateCallbackA.
    if (!memcmp(p, "\x48\x8d\x3d", 3) && !memcmp(p + 7, "\x48\x8d\x35", 3)) {
      uint8_t cb[64];
      int user, is_signed;
      if (!image_read(f->im, to, cb, sizeof(cb)) && np_callback(cb, sizeof(cb), &user, &is_signed)) {
        set_add(&f->np_cb, to);
        set_add(&f->np_obj, at + 14 + (int64_t)i32(p + 10));
        f->np_user = user;
        f->np_signed = is_signed;
      }
    }
    if (to == f->str[S_KCONF]) {
      bool size256 = false;  // mov esi,0x100
      for (const uint8_t *q = p - 16; q <= p + 7; q++) size256 |= !memcmp(q, "\xbe\x00\x01\x00\x00", 5);
      for (const uint8_t *q = p - 16; size256 && q < p; q++)
        if (!memcmp(q, "\x48\x8d\x3d", 3)) set_add(&f->domain, at - (uint64_t)(p - q) + 7 + (int64_t)i32(q + 3));
    }
    if (f->names && to == f->names) {
      for (const uint8_t *q = p - 0x50; q < p; q++) {
        if (q[0] != 0x89 || q[1] != 0x05) continue;
        uint64_t x = at - (uint64_t)(p - q) + 6 + (int64_t)i32(q + 2);
        for (const uint8_t *r = q - 0x14; r < q; r++)
          if (r[0] == 0x8b && (r[1] & 0xC7) == 0x05 && at - (uint64_t)(p - r) + 6 + (int64_t)i32(r + 2) == x) set_add(&f->hsm, x);
      }
    }
  }
}

static void see_relocs(finder_t *f, const uint8_t *b, uint64_t n) {
  for (uint64_t i = 0; i + 24 <= n; i += 24) {
    if (u64(b + i + 8) != 8) continue;  // R_X86_64_RELATIVE
    uint64_t to = u64(b + i + 16);
    if (to == f->str[S_OFFLINE] && f->noff < 64) f->off[f->noff++] = u64(b + i);
    if (to == f->str[S_CONNECTED] && f->ncon < 64) f->con[f->ncon++] = u64(b + i);
  }
}

// ---------------------------------------------------------------- the addresses

// base64 of the first 8 bytes of SHA-1(name + the NID salt), as the import table has them.
static const struct { const char *nid, *name; } HOOK_NIDS[NHOOKS] = {
    [H_ONLINE_ID] = {"XDncXQIJUSk", "sceNpGetOnlineId"},
    [H_ACCOUNT_ID] = {"rbknaUjpqWo", "sceNpGetAccountIdA"},
    [H_COUNTRY] = {"JT+t00a3TxA", "sceNpGetAccountCountryA"},
    [H_STATE] = {"eQH7nWPcAgc", "sceNpGetState"},
    [H_SIGNED_UP] = {"Oad3rvY-NJQ", "sceNpHasSignedUp"},
    [H_STATE_CB] = {"qQJfO8HAiaY", "sceNpRegisterStateCallbackA"},
    [H_AUTH_CREATE] = {"N+mr7GjTvr8", "sceNpAuthCreateAsyncRequest"},
    [H_AUTH_CODE] = {"KI4dHLlTNl0", "sceNpAuthGetAuthorizationCodeV3"},
    [H_AUTH_POLL] = {"gjSyfzSsDcE", "sceNpAuthPollAsync"},
    [H_AUTH_DELETE] = {"H8wG9Bk-nPc", "sceNpAuthDeleteRequest"},
};

// Reads a table of the dynamic section whole.
static void *table(const image_t *im, uint64_t va, uint64_t size) {
  if (!size || size > 32 << 20) return NULL;
  void *p = malloc(size);
  if (p && image_read(im, va, p, size)) { free(p); p = NULL; }
  return p;
}

bool find_build(const image_t *im, build_t *out, char *why, size_t why_n) {
  finder_t *f = calloc(1, sizeof(*f));
  uint8_t  *dyn = NULL, *rel = NULL, *plt = NULL, *sym = NULL;
  char     *str = NULL;
  bool      ok = false;
  int       text = -1, d = -1;
  memset(out, 0, sizeof(*out));
  if (!f) return fail(why, why_n, "out of memory");
  f->im = im;

  for (int i = im->nsegs - 1; i >= 0; i--) {
    if (im->seg[i].type == PT_LOAD_ && (im->seg[i].flags & 1)) text = i;
    if (im->seg[i].type == PT_DYNAMIC_) d = i;
  }
  if (text < 0 || d < 0 || !im->seg[d].filesz || im->seg[d].filesz > 0x10000) {
    fail(why, why_n, "no code or dynamic segment");
    goto out;
  }

  // The strings are in the read-only and data segments.
  for (int i = 0; i < im->nsegs; i++)
    if (im->seg[i].type == PT_LOAD_ && im->seg[i].flags && !(im->seg[i].flags & 1) &&
        walk(im, im->seg[i].va, im->seg[i].filesz, see_strings, f)) { fail(why, why_n, "the game's data can't be read"); goto out; }
  for (int s = 0; s <= S_KCONF; s++)
    if (f->hits[s] != 1) { fail(why, why_n, "\"%s\" is there %d times", STR[s], f->hits[s]); goto out; }

  // The dynamic section: relocations, symbols, names.
  uint64_t dt[0x18] = {0};
  if (!(dyn = table(im, im->seg[d].va, im->seg[d].filesz))) { fail(why, why_n, "the import tables can't be read"); goto out; }
  for (uint64_t i = 0; i + 16 <= im->seg[d].filesz && u64(dyn + i); i += 16)
    if (u64(dyn + i) < 0x18) dt[u64(dyn + i)] = u64(dyn + i + 8);
  const uint64_t pltsz = dt[2], strsz = dt[0xa], relsz = dt[8];
  uint32_t nsym = 0;
  rel = table(im, dt[7], relsz);
  plt = table(im, dt[0x17], pltsz);
  str = table(im, dt[5], strsz);
  for (uint64_t i = 0; plt && i + 24 <= pltsz; i += 24)
    if (u32(plt + i + 12) >= nsym) nsym = u32(plt + i + 12) + 1;
  sym = table(im, dt[6], (uint64_t)nsym * 24);
  if (!rel || !plt || !str || !sym) { fail(why, why_n, "the import tables can't be read"); goto out; }

  for (uint64_t i = 0; i + 24 <= pltsz; i += 24) {
    uint32_t name = u32(sym + 24ULL * u32(plt + i + 12));
    if ((uint64_t)name + 12 >= strsz) continue;
    for (int h = 0; h < NHOOKS; h++)
      if (!memcmp(str + name, HOOK_NIDS[h].nid, 11) && (str[name + 11] == '#' || !str[name + 11]))
        out->got[h] = (intptr_t)u64(plt + i);
    if (!memcmp(str + name, "3Zl8BePTh9Y", 11) && (str[name + 11] == '#' || !str[name + 11])) out->check_got = (intptr_t)u64(plt + i);
  }
  for (int h = 0; h < NHOOKS; h++)
    if (!out->got[h]) { fail(why, why_n, "the import %s isn't there", HOOK_NIDS[h].name); goto out; }

  // The table of online state names, for the status line only: two EOFFLINE in a row start it, ECONNECTED ends it.
  if (f->hits[S_OFFLINE] == 1 && f->hits[S_CONNECTED] == 1) {
    see_relocs(f, rel, relsz);
    int starts = 0;
    for (int i = 0; i < f->noff; i++) {
      bool next = false, prev = false;
      for (int k = 0; k < f->noff; k++) {
        next |= f->off[k] == f->off[i] + 8;
        prev |= f->off[k] == f->off[i] - 8;
      }
      uint64_t end = 0;
      for (int k = 0; k < f->ncon; k++)
        if (f->con[k] > f->off[i] && f->con[k] - f->off[i] < 8 * 96 && (!end || f->con[k] < end)) end = f->con[k];
      if (!next || prev || !end) continue;
      starts++;
      f->names = f->off[i];
      out->nstates = (int)((end - f->off[i]) / 8) + 1;
    }
    if (starts != 1) f->names = 0;
  }

  if (walk(im, im->seg[text].va, im->seg[text].filesz, see_code, f)) {
    fail(why, why_n, "the game's code can't be read");
    goto out;
  }
  if (f->domain.n != 1) { fail(why, why_n, "online_VersionConfigDomain: %d candidates", f->domain.n); goto out; }

  out->version = "?";
  out->scheme = (intptr_t)f->str[S_SCHEME];
  out->auth_host = (intptr_t)f->str[S_AUTH];
  out->domain_def = (intptr_t)f->str[S_KCONF];
  out->domain_var = (intptr_t)f->domain.v[0];
  if (f->names && f->hsm.n == 1) {
    out->state_names = (intptr_t)f->names;
    out->hsm_state = (intptr_t)f->hsm.v[0];
  } else {
    out->nstates = 0;
  }
  if (out->check_got && f->np_cb.n == 1 && f->np_obj.n == 1) {
    out->np_cb = (intptr_t)f->np_cb.v[0];
    out->np_obj = (intptr_t)f->np_obj.v[0];
    out->np_user = f->np_user;
    out->np_signed = f->np_signed;
  } else {
    out->check_got = 0;
  }
  uint64_t end = im->seg[text].va + im->seg[text].filesz;
  uint64_t stub = (end + 15) & ~15ULL, page_end = (end + PAGE_ - 1) & ~(uint64_t)(PAGE_ - 1);
  out->stub_area = (intptr_t)stub;
  out->stub_len = page_end > stub ? (int)(page_end - stub) : 0;
  // Every address has to lie in the image's own memory.
  const intptr_t data[] = {out->domain_var, out->hsm_state, out->np_obj ? out->np_obj + out->np_user : 0,
                           out->np_obj ? out->np_obj + out->np_signed : 0};
  for (size_t i = 0; i < sizeof(data) / sizeof(data[0]); i++) {
    bool in = !data[i];
    for (int s = 0; s < im->nsegs; s++)
      in |= im->seg[s].type == PT_LOAD_ && (im->seg[s].flags & 2) && (uint64_t)data[i] >= im->seg[s].va &&
            (uint64_t)data[i] + 256 <= im->seg[s].va + im->seg[s].memsz;
    if (!in) { fail(why, why_n, "an address lies outside the game's data"); goto out; }
  }
  ok = true;
out:
  free(f); free(dyn); free(rel); free(plt); free(sym); free(str);
  return ok;
}
