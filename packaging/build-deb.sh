#!/usr/bin/env bash
# Build build/nethack-cz_<version>_arm64.deb from build/nethack-cz.
set -euo pipefail
cd "$(dirname "$0")/.."

PKG=nethack-cz
VERSION="${VERSION:-$(python3 -c 'import json;print(json.load(open("app-builder.json"))["version"])')}"
ARCH="${ARCH:-arm64}"
MAINTAINER="${MAINTAINER:-T0-M <86281581+T0-M@users.noreply.github.com>}"
STAGE=build/deb
OUT="build/${PKG}_${VERSION}_${ARCH}.deb"

[[ -x build/nethack-cz ]] || { echo "build/nethack-cz missing: run make first" >&2; exit 1; }

rm -rf "$STAGE"
install -D -m 0755 build/nethack-cz                 "$STAGE/usr/bin/nethack-cz"
install -D -m 0644 packaging/nethack-cz.desktop     "$STAGE/usr/share/APPLaunch/applications/nethack-cz.desktop"
install -D -m 0644 assets/nethack-cz.png            "$STAGE/usr/share/APPLaunch/share/images/nethack-cz.png"
install -D -m 0644 README.md                        "$STAGE/usr/share/doc/$PKG/README.md"
install -D -m 0644 packaging/copyright              "$STAGE/usr/share/doc/$PKG/copyright"
${STRIP:-strip} --strip-unneeded "$STAGE/usr/bin/nethack-cz" 2>/dev/null || true

SIZE=$(du -sk "$STAGE" | cut -f1)
mkdir -p "$STAGE/DEBIAN"
cat > "$STAGE/DEBIAN/control" <<CTRL
Package: $PKG
Version: $VERSION
Architecture: $ARCH
Maintainer: $MAINTAINER
Installed-Size: $SIZE
Depends: libc6 (>= 2.34), nethack-console, openssh-client
Recommends: telnet
Section: games
Priority: optional
Homepage: https://github.com/T0-M/nethack-cz
Description: NetHack for the M5Stack CardputerZero
 Full-screen front end for the CardputerZero's 320x170 display and keyboard.
 Plays the distribution's nethack-console package locally, or connects to the
 public server nethack.alt.org over SSH (or telnet), always at a true 80x24
 terminal size. A Fit view shows the whole screen with a 4x7 pixel font;
 Medium, Large and Extra large views zoom in and follow the cursor.
CTRL

dpkg-deb --root-owner-group --build "$STAGE" "$OUT"
echo "built $OUT"
