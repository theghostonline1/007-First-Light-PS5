#!/usr/bin/env python3
"""The patcher's address finder (server/src/findbuild.c, builds.c) against a made-up eboot with the same code and tables
as the game's, and against the eboots of your own dumps when BOND_EBOOTS names them ("01.018.000=/path/eboot.bin ...").

usage: make -C server test   (or: python3 -I tests/builds_test.py)"""
import json, os, re, struct, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
BIN = os.path.join(HERE, '../server/build/builds_test')
NIDS = ['XDncXQIJUSk', 'rbknaUjpqWo', 'JT+t00a3TxA', 'eQH7nWPcAgc', 'Oad3rvY-NJQ', 'qQJfO8HAiaY', 'N+mr7GjTvr8', 'KI4dHLlTNl0',
        'gjSyfzSsDcE', 'H8wG9Bk-nPc']
fails = 0


def check(name, ok, detail=''):
    global fails
    fails += not ok
    print(('ok   ' if ok else 'FAIL ') + name + ('' if ok else f'  {detail}'))


def eboot(states=40, text_end=0x85100, selfed=False, encrypted=False, magic=0x1D3D154F, **change):
    """text 0x0.., rodata 0x90000, data 0xa0000 (bss behind it), the linker's tables 0xc0000. Returns (bytes, expected)."""
    text, ro, rw, dyn = bytearray(b'\xcc' * text_end), bytearray(0x4000), bytearray(0x4000), bytearray()
    RO, RW, BSS, DY = 0x90000, 0xA0000, 0xA4000, 0xC0000
    strings, at = {}, 0x101
    for s in ('https://{0}', 'https://{0}/x', 'https://auth.hitman.io', 'kconf.ioi-cloud.com', 'UI_CONNECTION_STATUS_EOFFLINE',
              'UI_CONNECTION_STATUS_EINIT', 'UI_CONNECTION_STATUS_ECONNECTED'):
        s2 = change.get('strings', {}).get(s, s)
        ro[at:at + len(s2)] = s2.encode()
        strings[s], at = RO + at, at + len(s2) + 1
    names, hsm, domain = RW + 0x800, BSS + 0x40, BSS + 0x1000

    def lea(pos, op, target):
        text[pos:pos + 7] = op + struct.pack('<i', target - pos - 7)

    # static init of online_VersionConfigDomain, across a chunk border of the scan
    pos = change.get('init_at', 0x40000 - 5)
    lea(pos, b'\x48\x8d\x3d', domain)
    lea(pos + 7, b'\x48\x8d\x15', strings['kconf.ioi-cloud.com'])
    text[pos + 14:pos + 19] = b'\xbe\x00\x01\x00\x00'
    lea(0x3000, b'\x48\x8d\x3d', BSS + 0x3000)  # another use of the string, without the length
    lea(0x3010, b'\x48\x8d\x35', strings['kconf.ioi-cloud.com'])
    # SetHSMState
    p = 0x5000
    if change.get('r14'):  # as 01.026.000 has it: mov r14d,[state]; cmp r14d,eax; je far; mov [state],eax
        text[p:p + 7] = b'\x44\x8b\x35' + struct.pack('<i', hsm - p - 7)
        text[p + 7:p + 16] = b'\x41\x39\xc6\x0f\x84\x47\x04\x00\x00'
        text[p + 16:p + 22] = b'\x89\x05' + struct.pack('<i', hsm - p - 22)
    else:
        text[p:p + 6] = b'\x8b\x1d' + struct.pack('<i', hsm - p - 6)
        text[p + 6:p + 10] = b'\x39\xc3\x74\x30'
        text[p + 10:p + 16] = b'\x89\x05' + struct.pack('<i', hsm - p - 16)
    lea(p + 0x30, b'\x48\x8d\x0d', names)

    # the NP state callback, and the two leas that register it with its object
    cb, obj = 0x6000, BSS + 0x200
    text[cb:cb + 35] = (b'\x39\xba\xf0\x02\x00\x00\x0f\x85\xec\x00\x00\x00\x55\x48\x89\xe5\x83\xfe\x02\x48\x8d\xb2\x38\x03\x00\x00'
                        b'\x0f\x94\x82\x00\x03\x00\x00\x90\x90')
    if not change.get('no_callback'):
        lea(0x7000, b'\x48\x8d\x3d', cb)
        lea(0x7007, b'\x48\x8d\x35', obj)
    lea(0x7100, b'\x48\x8d\x3d', 0x5000)  # another pair, whose function is something else
    lea(0x7107, b'\x48\x8d\x35', obj)

    got = [RW + 0x2000 + 8 * i for i in range(len(NIDS) + 2)]
    strtab, syms, plt = b'\0', b'\0' * 24, b''
    for i, nid in enumerate(['AAAAAAAAAAA', *NIDS, '3Zl8BePTh9Y']):
        if nid == change.get('without'):
            nid = 'CCCCCCCCCCC'
        syms += struct.pack('<IBBHQQ', len(strtab), 0x12, 0, 0, 0, 0)
        strtab += f'{nid}#A#B'.encode() + b'\0'
        plt += struct.pack('<QQq', got[i], (i + 1) << 32 | 7, 0)
    table = ['EOFFLINE', 'EOFFLINE'] + ['EINIT'] * (states - 3) + ['ECONNECTED']
    rela = b''.join(struct.pack('<QQQ', names + 8 * i, 8, strings['UI_CONNECTION_STATUS_' + n]) for i, n in enumerate(table))
    rela = struct.pack('<QQQ', RW + 0x10, 8, strings['UI_CONNECTION_STATUS_EOFFLINE']) + rela
    dt, body = [], b''
    for tag, size_tag, blob in ((5, 0xA, strtab), (6, None, syms), (0x17, 2, plt), (7, 8, rela)):
        body += b'\0' * (-len(body) % 8)
        dt.append((tag, DY + len(body)))
        if size_tag:
            dt.append((size_tag, len(blob)))
        body += blob
    body += b'\0' * (-len(body) % 8)
    dynva = DY + len(body)
    dynsec = b''.join(struct.pack('<QQ', *d) for d in dt) + bytes(16)
    dyn += body + dynsec

    segs, off, blobs = [], 0x4000, []
    for fl, va, blob, mem in ((1, 0, text, 0), (4, RO, ro, 0), (6, RW, rw, 0x1C000), (0, DY, dyn, 0)):
        segs.append((1, fl, off, va, va, len(blob), mem or len(blob), 0x4000))
        blobs.append((off, blob))
        off = (off + len(blob) + 0x3FFF) & ~0x3FFF
    segs.append((2, 6, segs[3][2] + len(body), dynva, dynva, len(dynsec), len(dynsec), 8))
    head = b'\x7fELF' + bytes(28) + struct.pack('<Q', 0x40) + bytes(16) + struct.pack('<H', len(segs)) + bytes(6)
    head += b''.join(struct.pack('<IIQQQQQQ', *s) for s in segs)
    if selfed:
        ents, data, at = [], b'', 0x1000
        for i, (_, blob) in enumerate(blobs):
            ents.append(struct.pack('<QQQQ', (i << 20) | 4, at, 0x20, 0x20))  # its digests
            ents.append(struct.pack('<QQQQ', (i << 20) | 0x2804 | (2 if encrypted and i == 0 else 0), at, len(blob), len(blob)))
            data += bytes(blob) + bytes(-len(blob) % 16)
            at += len(blob) + -len(blob) % 16
        out = struct.pack('<I', magic) + bytes(20) + struct.pack('<H', len(ents)) + bytes(6) + b''.join(ents) + head
        out = out.ljust(0x1000, b'\0') + data
    else:
        out = bytearray(off)
        out[:len(head)] = head
        for o, blob in blobs:
            out[o:o + len(blob)] = blob
    stub = (text_end + 15) & ~15
    known = change.get('no_states') is None
    want = [strings['https://{0}'], strings['https://auth.hitman.io'], strings['kconf.ioi-cloud.com'], domain, stub, hsm if known else 0,
            names if known else 0, *got[1:-1], states if known else 0, ((text_end + 0x3FFF) & ~0x3FFF) - stub,
            *((0, 0, 0, 0, 0) if change.get('no_callback') else (got[-1], cb, obj, 0x2f0, 0x300))]
    return bytes(out), want


def learn(tmp, version, data):
    path = data
    if isinstance(data, bytes):
        path = os.path.join(tmp, 'eboot.bin')
        open(path, 'wb').write(data)
    r = subprocess.run([BIN, tmp, version, path], capture_output=True, text=True, timeout=60)
    out = r.stdout.split()
    return (out[0], out[1], [int(x, 16) if x.startswith('0x') else int(x) for x in out[2:]]) if r.returncode == 0 else ('no', r.stdout.strip(), r.stderr)


with tempfile.TemporaryDirectory() as tmp:
    data, want = eboot()
    check('a plain ELF', learn(tmp, '01.026.000', data) == ('learned', '01.026.000', want), learn(tmp, '01.026.000', data))
    kept = json.load(open(f'{tmp}/builds.json'))
    check('kept in builds.json', len(kept) == 1 and kept[0]['version'] == '01.026.000', kept)
    check('the kept one is used next time', learn(tmp, 'ignored', data)[1] == '01.026.000')
    data, want = eboot(selfed=True, states=46, text_end=0x87D5D)
    check('a dump\'s SELF, a longer state table, little padding', learn(tmp, '01.027.000', data) == ('learned', '01.027.000', want),
          learn(tmp, '01.027.000', data))
    data, want = eboot(selfed=True, magic=0xEEF51454, r14=1)  # 54 14 F5 EE: an installed package's eboot.bin, and newer dumps
    with tempfile.TemporaryDirectory() as tmp5:
        check('a PS5 SELF', learn(tmp5, '01.026.000', data) == ('learned', '01.026.000', want), learn(tmp5, '01.026.000', data))
    check('both are kept', [b['version'] for b in json.load(open(f'{tmp}/builds.json'))] == ['01.026.000', '01.027.000'])
    data, want = eboot(strings={'UI_CONNECTION_STATUS_ECONNECTED': 'UI_OTHER'}, no_states=1)
    check('no state names: the rest still works', learn(tmp, '1', data)[2] == want, learn(tmp, '1', data))
    data, want = eboot(no_callback=1)
    check('no NP state callback: the rest still works', learn(tmp, '1', data)[2] == want, learn(tmp, '1', data))
    before = open(f'{tmp}/builds.json').read()
    for name, kw, reason in (
            ('an encrypted eboot', dict(selfed=True, encrypted=True), 'encrypted'),
            ('an encrypted PS5 SELF', dict(selfed=True, encrypted=True, magic=0xEEF51454), 'encrypted'),
            ('a missing string', dict(strings={'https://auth.hitman.io': 'https://auth.other.io'}), 'https://auth.hitman.io'),
            ('a string that is there twice', dict(strings={'https://{0}/x': 'https://{0}'}), 'there 2 times'),
            ('a missing import', dict(without='KI4dHLlTNl0'), 'sceNpAuthGetAuthorizationCodeV3'),
            ('no static init', dict(strings={}, init_at=0x3000), 'online_VersionConfigDomain')):
        got = learn(tmp, '2', eboot(**kw)[0])
        check(f'refused: {name}', got[0] == 'no' and reason in got[1], got)
    data = eboot()[0]
    for name, junk in (('half a file', data[:len(data) // 2]), ('an empty file', b''), ('no eboot at all', b'x' * 0x8000)):
        got = learn(tmp, '2', junk)
        check(f'refused: {name}', got[0] == 'no' and len(got[1]) > 6, got)
    check('a refused one is not kept', open(f'{tmp}/builds.json').read() == before)
    data, want = eboot(text_end=0x86000)
    learn(tmp, '3', data)
    old = [b for b in json.load(open(f'{tmp}/builds.json')) if b['version'] == '3']
    del old[0]['np']
    json.dump(old, open(f'{tmp}/builds.json', 'w'))
    check('one kept by 0.5.0 is found again', learn(tmp, '3', data) == ('learned', '3', want), learn(tmp, '3', data))
    data = eboot()[0]
    open(f'{tmp}/builds.json', 'w').write('[{"eboot":"00","version":"x"}, 3')
    check('a damaged builds.json is ignored', learn(tmp, '01.026.000', data)[0] == 'learned')

    src = open(os.path.join(HERE, '../server/src/builds.c')).read()
    tables = {m[1]: [int(x, 0) for x in re.findall(r'0x[0-9a-f]+|\b\d+\b', m[2].replace('{', ' '))]
              for m in re.finditer(r'\{"(\d\d\.\d\d\d\.\d\d\d)",(.*?)\},\n', src, re.S)}
    for item in os.environ.get('BOND_EBOOTS', '').split():
        version, path = item.split('=', 1)
        got = learn(tmp, version, path)
        check(f'{version}: recognised', got[:2] == ('known', version), got)
        # the same file as an unknown build: its id is new and the hand-made table is skipped
        r = subprocess.run([BIN, '--find', path, '-'], capture_output=True, text=True, timeout=60)
        check(f'{version}: the finder gets the hand-checked table', [int(x, 0) for x in r.stdout.split()] == tables[version], r.stdout + r.stderr)
print('builds:', 'all ok' if not fails else f'{fails} failed')
sys.exit(bool(fails))
