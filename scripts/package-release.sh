#!/bin/sh
# Assembles a release: the payload, one backend zip per OS, and the backend source zip.
#
#   scripts/package-release.sh <version>      output in dist/
#
# Needs a payload build (make -C server) and the content data (scripts/backend.sh build). The
# backend is a single Go binary per OS, so nothing else is bundled.
set -eu

VERSION="${1:?usage: $0 <version>}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$ROOT/upstream/octopussy"
DATA="$ROOT/runtime/data"
DIST="$ROOT/dist"

[ -f "$ROOT/server/bond-server.elf" ] || { echo "no payload build: run make -C server"; exit 1; }
[ -f "$DATA/menucontent.json" ] || { echo "no content data: run scripts/backend.sh build"; exit 1; }
grep -q "HS_VERSION \"$VERSION\"" "$ROOT/server/src/hs.h" || { echo "server/src/hs.h is not at $VERSION"; exit 1; }
# AGPL: the source zip is `git archive HEAD`, so uncommitted edits would ship in the build but not the source.
[ -z "$(git -C "$SRC" status --porcelain --untracked-files=no)" ] || { echo "upstream/octopussy has uncommitted changes: commit them first"; exit 1; }
COMMIT="$(git -C "$SRC" rev-parse --short HEAD)"

rm -rf "$DIST"
mkdir -p "$DIST"
cp "$ROOT/server/bond-server.elf" "$DIST/bond-server-$VERSION.elf"

build() {  # build <suffix> <GOOS> <GOARCH>
  name="007-ps5-backend-$VERSION-$1"
  out="$DIST/$name"
  mkdir -p "$out"
  exe=007-backend
  [ "$2" = windows ] && exe=007-backend.exe
  (cd "$SRC" && CGO_ENABLED=0 GOOS="$2" GOARCH="$3" go build -trimpath -ldflags "-s -w" -o "$out/$exe" .)
  cp -R "$DATA" "$out/data"
  cp "$SRC/LICENSE" "$SRC/PS5-CHANGES.md" "$ROOT/release/config.ini" "$out/"
  case "$2" in
    windows) cp "$ROOT/release/Start Server.cmd" "$out/" ;;
    darwin) cp "$ROOT/release/start.sh" "$ROOT/release/start.command" "$out/" ;;
    *) cp "$ROOT/release/start.sh" "$out/" ;;
  esac
  printf '%s\n' "$VERSION" > "$out/VERSION"
  cp "$DIST/$src.zip" "$out/source-code.zip"
  cat > "$out/SOURCE.txt" <<EOF
007 First Light PS5 backend $VERSION, AGPL-3.0 (see LICENSE). Includes code from Octopussy
(https://github.com/thepeacockproject/Octopussy), changes listed in PS5-CHANGES.md.
The full source code of this backend, with every change made to Octopussy (commit $COMMIT), is in
source-code.zip in this folder. It is also on the release page as 007-ps5-backend-src-$VERSION.zip:
https://theghostonline.dev/theghostonline/007-First-Light-PS5/releases/tag/v$VERSION
EOF
  find "$out" -name .DS_Store -delete
  (cd "$DIST" && zip -qr -9 "$name.zip" "$name" && rm -rf "$name")
  echo "$DIST/$name.zip $(du -h "$DIST/$name.zip" | cut -f1)"
}

# AGPL: the source of the backend, plus the launcher files and this script. Built first so every
# backend zip carries a copy (source-code.zip).
src="007-ps5-backend-src-$VERSION"
git -C "$SRC" archive --format=zip --prefix="$src/" -o "$DIST/$src.zip" HEAD
tmp="$(mktemp -d)"
mkdir -p "$tmp/$src/007-ps5/scripts" "$tmp/$src/007-ps5/tools"
cp -R "$ROOT/release" "$ROOT/LICENSE" "$tmp/$src/007-ps5/"
cp "$ROOT/scripts/package-release.sh" "$tmp/$src/007-ps5/scripts/"
cp "$ROOT/tools/build_data.py" "$ROOT/tools/go_embed_extract.py" "$tmp/$src/007-ps5/tools/"
find "$tmp" -name .DS_Store -delete
(cd "$tmp" && zip -qr -9 "$DIST/$src.zip" "$src")
rm -rf "$tmp"

build windows-x64 windows amd64
build macos-arm64 darwin arm64
build macos-x64 darwin amd64
build linux-x64 linux amd64

echo "$DIST/$src.zip"
echo "$DIST/bond-server-$VERSION.elf"
