#!/bin/sh
# Release build for the PS5-only setup: the console payload and its complete source.
#
#   scripts/package-console.sh <version>      output in dist/
#
#   bond-server-<version>.elf     game patch + the whole backend, with the game content built in
#   007-ps5-src-<version>.zip     everything it is built from, content included (runtime/data)
#
# Needs the backend content in runtime/data (tools/build_data.py, see README).
set -eu

VERSION="${1:?usage: $0 <version>}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DIST="$ROOT/dist"
NAME="007-ps5-src-$VERSION"

have=$(sed -n 's/^#define HS_VERSION "\(.*\)"/\1/p' "$ROOT/server/src/hs.h")
[ "$have" = "$VERSION" ] || { echo "HS_VERSION in server/src/hs.h is $have, not $VERSION"; exit 1; }
[ -f "$ROOT/runtime/data/menucontent.json" ] || { echo "no content in runtime/data: run tools/build_data.py"; exit 1; }

mkdir -p "$DIST"
make -C "$ROOT/server" -B bond-server.elf > "$DIST/build-$VERSION.log" 2>&1 || { tail -20 "$DIST/build-$VERSION.log"; exit 1; }
cp "$ROOT/server/bond-server.elf" "$DIST/bond-server-$VERSION.elf"
if strings -a "$DIST/bond-server-$VERSION.elf" | grep -E "/Users/|/home/[a-qs-z]|/home/r[a-tv-z]|$(id -un)" > /dev/null; then
  echo "the ELF contains build machine paths:"; strings -a "$DIST/bond-server-$VERSION.elf" | grep -E "/Users/|/home/[a-qs-z]|/home/r[a-tv-z]|$(id -un)" | sort -u | head; exit 1
fi

tmp="$(mktemp -d)"
out="$tmp/$NAME"
mkdir -p "$out/runtime/data"
git -C "$ROOT" ls-files -z -- LICENSE README.md .gitignore scripts/package-console.sh server/Makefile \
    server/src tools/build_data.py tools/build_table.py tools/embed_content.py tools/import_backend.py |
  (cd "$ROOT" && xargs -0 tar cf -) | (cd "$out" && tar xf -)
cp "$ROOT"/runtime/data/*.json "$out/runtime/data/"
python3 -I - "$out/server/Makefile" <<'PY'
import re, sys
p = sys.argv[1]
out, skip = [], False
for ln in open(p).read().split("\n"):
    if re.match(r"^(PS5_HOST|PM_PORT)\s*\?=", ln) or re.match(r"^#\s+make (test|deploy)\b", ln):
        continue
    if re.match(r"^(test|deploy)\s*:", ln):
        skip = True
        continue
    if skip:
        if ln.startswith("\t"):
            continue
        skip = False
        if not ln.strip():
            continue
    out.append(ln)
s = "\n".join(out)
s = re.sub(r"\.PHONY:.*", lambda m: ".PHONY: " + " ".join(t for t in m.group(0).split()[1:] if t not in ("test", "deploy")), s)
s = re.sub(r"(?m)^# (Backs up|payloads/local|instance takes over|\.\./scripts/deploy).*\n", "", s)
open(p, "w").write(re.sub(r"\n{3,}", "\n\n", s))
PY
find "$tmp" -name .DS_Store -delete
rm -f "$DIST/$NAME.zip"
(cd "$tmp" && zip -qr -9 "$DIST/$NAME.zip" "$NAME")
rm -rf "$tmp"
(cd "$DIST" && shasum -a 256 "bond-server-$VERSION.elf" "$NAME.zip")
