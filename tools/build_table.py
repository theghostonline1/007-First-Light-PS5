#!/usr/bin/env python3
"""Derives bond-server's per-build patch table entry (server/src/patcher.c, g_builds) from a
decrypted 007 First Light eboot (plain ELF, e.g. ps5-app-dumper's decrypted/eboot.bin).

Every value is found by a pattern that was verified by hand on 01.000.000, and each pattern must
match exactly once, so a build where the code changed shape fails loudly instead of producing a
wrong address:
  strings      "https://{0}", "https://auth.hitman.io", "kconf.ioi-cloud.com" (NUL-bounded, unique)
  domain_var   static init: lea rdi,[var]; lea rdx,["kconf.ioi-cloud.com"]; mov esi,0x100 (strlcpy)
  hsm_state    ZOnlineManager::SetHSMState: mov [state],eax right before lea rcx,["...SetHSMState"]
  state_names  the const char*[40] table of UI_CONNECTION_STATUS_* (R_X86_64_RELATIVE relocs)
  stub_area    end of the text segment, 16-aligned, up to the next 16 KiB page (must be all zero)
  got[]        GOT slots of the NP imports (tools from PS5VR-repo: ps5_dynlib.py)

usage: build_table.py EBOOT VERSION   (prints the C initializer)"""
import json, os, re, struct, subprocess, sys, tempfile

DYNLIB = os.path.expanduser('~/Developer/PS5VR-repo/tools/ps5_dynlib.py')
HOOKS = ['sceNpGetOnlineId', 'sceNpGetAccountIdA', 'sceNpGetAccountCountryA', 'sceNpGetState', 'sceNpHasSignedUp',
         'sceNpRegisterStateCallbackA', 'sceNpAuthCreateAsyncRequest', 'sceNpAuthGetAuthorizationCodeV3',
         'sceNpAuthPollAsync', 'sceNpAuthDeleteRequest']


def die(msg):
    sys.exit('build_table: ' + msg)


def main():
    path, version = sys.argv[1], sys.argv[2]
    b = open(path, 'rb').read()
    phoff, = struct.unpack_from('<Q', b, 0x20)
    phnum, = struct.unpack_from('<H', b, 0x38)
    segs = [struct.unpack_from('<IIQQQQQQ', b, phoff + 56 * i) for i in range(phnum)]
    loads = [(va, off, fs, ms, fl) for (pt, fl, off, va, pa, fs, ms, al) in segs if pt == 1]
    text = next(s for s in loads if s[4] & 1)
    tva, toff, tfs = text[0], text[1], text[2]
    code = b[toff:toff + tfs]

    def off2va(o):
        for va, off, fs, ms, fl in loads:
            if off <= o < off + fs:
                return va + (o - off)
        return None

    def string_va(s):
        hits = [m.start() for m in re.finditer(re.escape(s.encode() + b'\0'), b) if b[m.start() - 1] == 0]
        if len(hits) != 1:
            die(f'string {s!r}: {len(hits)} NUL-bounded matches')
        return off2va(hits[0])

    def rip_leas(target):
        out = []
        for m in re.finditer(rb'[\x48\x4c]\x8d[\x05\x0d\x15\x1d\x25\x2d\x35\x3d]', code):
            i = m.start()
            if tva + i + 7 + struct.unpack_from('<i', code, i + 3)[0] == target:
                out.append(i)
        return out

    scheme, auth, kconf = string_va('https://{0}'), string_va('https://auth.hitman.io'), string_va('kconf.ioi-cloud.com')

    # domain_var: "lea rdi,[rip+X]" shortly before "lea rdx,[rip+kconf]", with "mov esi,0x100" around.
    cands = set()
    for i in rip_leas(kconf):
        win = code[i - 16:i + 12]
        if b'\xbe\x00\x01\x00\x00' not in win:
            continue
        for j in range(i - 16, i):
            if code[j:j + 3] == b'\x48\x8d\x3d':
                cands.add(tva + j + 7 + struct.unpack_from('<i', code, j + 3)[0])
    if len(cands) != 1:
        die(f'online_VersionConfigDomain: {len(cands)} candidates {list(map(hex, cands))}')
    domain_var = cands.pop()

    # state_names: RELATIVE relocs (info 8) whose addend is the EOFFLINE string, two in a row at
    # the start of a 40-slot table whose last slot is ECONNECTED.
    offline, connected = string_va('UI_CONNECTION_STATUS_EOFFLINE'), string_va('UI_CONNECTION_STATUS_ECONNECTED')
    rel = {}
    for m in re.finditer(re.escape(struct.pack('<Q', 8)), b):
        o = m.start()
        if o >= 8 and o + 16 <= len(b):
            rel[struct.unpack_from('<Q', b, o - 8)[0]] = struct.unpack_from('<Q', b, o + 8)[0]
    tables = [a for a, v in rel.items() if v == offline and rel.get(a + 8) == offline and rel.get(a + 8 * 39) == connected]
    if len(tables) != 1:
        die(f'state name table: {len(tables)} candidates')
    state_names = tables[0]

    # hsm_state: ZOnlineManager::SetHSMState does "mov ebx,[X]; cmp ebx,eax; je; mov [X],eax" and then
    # indexes state_names. 1.018 dropped the function's name string, so match that shape: an 89 05
    # store within 0x50 bytes before a lea of state_names whose target the 8b 1d load just before reads.
    cands = set()
    for i in rip_leas(state_names):
        for j in range(i - 0x50, i):
            if code[j:j + 2] != b'\x89\x05':
                continue
            x = tva + j + 6 + struct.unpack_from('<i', code, j + 2)[0]
            for k in range(j - 0x14, j):
                if code[k:k + 2] == b'\x8b\x1d' and tva + k + 6 + struct.unpack_from('<i', code, k + 2)[0] == x:
                    cands.add(x)
    if len(cands) != 1:
        die(f'HSM state: {len(cands)} candidates {list(map(hex, cands))}')
    hsm_state = cands.pop()

    # stub_area: zero padding from the end of text to the next 16 KiB boundary.
    end = tva + tfs
    stub = (end + 15) & ~15
    page_end = (end + 0x3fff) & ~0x3fff
    pad = b[toff + tfs: toff + tfs + (page_end - end)]
    if page_end - stub < 0x320 or any(pad):
        die(f'stub area 0x{stub:x}..0x{page_end:x} is too small or not zero padding')

    # GOT slots via ps5_dynlib.py
    with tempfile.TemporaryDirectory() as td:
        names = os.path.join(td, 'names.txt')
        open(names, 'w').write('\n'.join(HOOKS) + '\n')
        subprocess.run([sys.executable, '-I', DYNLIB, '--quiet', '--names', names, '--out', td, path],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        js = next(f for f in os.listdir(td) if f.endswith('.json'))
        d = json.load(open(os.path.join(td, js)))
        mod = d[0] if isinstance(d, list) else d
        got = {i['name']: int(i['got'], 16) for i in mod['imports'] if i.get('name') in HOOKS}
    missing = [h for h in HOOKS if h not in got]
    if missing:
        die('GOT slots not found for ' + ', '.join(missing))

    g = ', '.join(f'0x{got[h]:x}' for h in HOOKS)
    print(f'    // {version}: text ends at 0x{end:x}, {page_end - end} bytes of padding.')
    print(f'    {{"{version}", 0x{scheme:x}, 0x{auth:x}, 0x{kconf:x}, 0x{domain_var:x}, 0x{stub:x}, 0x{hsm_state:x}, '
          f'0x{state_names:x},\n     {{{g}}}}},')


main()
