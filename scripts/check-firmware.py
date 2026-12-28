#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 theghostonline
"""Stops a release whose payloads don't start on every firmware below.

  scripts/check-firmware.py <elf, zip or folder>...

The payload SDK's start code compares the console's firmware with each version it knows and returns before main()
on any other, so a payload built with an old SDK does nothing on a newer console and says nothing. Each version is one compare
instruction with that number, in an executable segment: this looks for them. Zips and zips in zips are read too.
"""
import io
import struct
import sys
import zipfile
from pathlib import Path

FIRMWARE = '''5.50 6.02 6.50 7.20 7.40 7.61 8.40 8.60 9.00 9.05 9.20 9.40 9.60 10.01
            10.20 10.40 10.60 11.00 11.40 11.60 12.00 12.02 12.20 12.40 12.60 12.70 13.00 13.20
            13.40 13.42 13.60 14.00 14.10 14.20 14.22 14.23 14.40 14.42'''.split()


def number(name):
    """'14.23' -> 0x14230000, the kernel's own form"""
    major, minor = name.split('.')
    return int(major, 16) << 24 | int(minor, 16) << 16


def code_of(data):
    offset, size, count = struct.unpack_from('<Q', data, 32)[0], *struct.unpack_from('<HH', data, 54)
    parts = []
    for i in range(count):
        kind, flags, start = struct.unpack_from('<IIQ', data, offset + i * size)
        length = struct.unpack_from('<Q', data, offset + i * size + 32)[0]
        if kind == 1 and flags & 1:
            parts.append(data[start:start + length])
    return parts


def compares(code, value):
    """cmp eax, value (3d) or cmp r32, value (81 /7)"""
    wanted, at = struct.pack('<I', value), -1
    while (at := code.find(wanted, at + 1)) >= 0:
        if at >= 1 and code[at - 1] == 0x3d:
            return True
        if at >= 2 and code[at - 2] == 0x81 and code[at - 1] >> 3 == 0x1f:
            return True
    return False


def missing(data):
    parts = code_of(data)
    return [name for name in FIRMWARE if not any(compares(code, number(name)) for code in parts)]


def helpers(name, data):
    """(name, bytes) of every payload in a file, zips opened"""
    if name.endswith('.elf') and data[:4] == b'\x7fELF':
        yield name, data
    elif name.endswith('.zip'):
        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            for item in archive.namelist():
                if item.endswith(('.elf', '.zip')):
                    yield from helpers(f'{name}/{item}', archive.read(item))


def files(path):
    if path.is_dir():
        return sorted(p for p in path.rglob('*') if p.is_file() and p.suffix in ('.elf', '.zip'))
    return [path]


def check(paths):
    """[(name, firmware it lacks)] for every helper under the paths"""
    found = []
    for path in map(Path, paths):
        for file in files(path):
            found += [(name, missing(data)) for name, data in helpers(str(file), file.read_bytes())]
    return found


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    found = check(sys.argv[1:])
    late = [(name, lacks) for name, lacks in found if lacks]
    for name, lacks in late:
        print(f"{name}: doesn't start on {', '.join(lacks)}", file=sys.stderr)
    if late:
        sys.exit('build these with a newer ps5-payload-sdk (see server/Makefile)')
    if not found:
        sys.exit('check-firmware: no helper found in ' + ' '.join(sys.argv[1:]))
    print(f'check-firmware: {len(found)} helper{"s" if len(found) != 1 else ""} know {FIRMWARE[0]} to {FIRMWARE[-1]}')


if __name__ == '__main__':
    main()
