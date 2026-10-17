#!/usr/bin/env python3
"""Extract files from a Go embed.FS inside a PE/ELF binary.
embed.FS file entries are {name string, data string, hash [16]byte} = 48 bytes on amd64.
We locate entries by scanning for (ptr,len) pairs whose name string is printable and
ends with a known extension. Usage: go_embed_extract.py BIN OUTDIR"""
import struct, sys, os

def pe_sections(b):
    pe = struct.unpack_from('<I', b, 0x3c)[0]
    nsec = struct.unpack_from('<H', b, pe + 6)[0]
    optsz = struct.unpack_from('<H', b, pe + 20)[0]
    base = struct.unpack_from('<Q', b, pe + 24 + 24)[0]
    secs = []
    off = pe + 24 + optsz
    for i in range(nsec):
        name, vsz, va, rsz, raw = struct.unpack_from('<8sIIII', b, off + 40 * i)
        secs.append((base + va, vsz, raw, rsz))
    return secs

def main():
    b = open(sys.argv[1], 'rb').read()
    out = sys.argv[2]
    secs = pe_sections(b)
    def v2o(va):
        for sva, vsz, raw, rsz in secs:
            if sva <= va < sva + min(vsz, rsz):
                return raw + (va - sva)
        return None
    found = 0
    for _, _, raw, rsz in secs:
        for o in range(raw, raw + rsz - 48, 8):
            np, nl, dp, dl = struct.unpack_from('<QQQQ', b, o)
            if not (3 < nl < 200 and 0 <= dl < 50_000_000):
                continue
            no = v2o(np)
            if no is None:
                continue
            name = b[no:no + nl]
            if name.startswith((b'/', b'http')) or not name.endswith((b'.json', b'.txt', b'.pem', b'.html')) or not all(32 < c < 127 for c in name):
                continue
            do = v2o(dp) if dl else None
            if dl and do is None:
                continue
            data = b[do:do + dl] if dl else b''
            path = os.path.join(out, name.decode())
            os.makedirs(os.path.dirname(path) or out, exist_ok=True)
            open(path, 'wb').write(data)
            print(f'{name.decode()}\t{dl}')
            found += 1
    print(f'{found} files', file=sys.stderr)

main()
