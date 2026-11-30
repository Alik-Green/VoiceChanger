#!/usr/bin/env bash
# Dev helper: builds a header-only "sysroot" so the JUCE GUI app (and the
# --screenshots mode) can be compiled on a Linux box that has the X11 /
# freetype / fontconfig RUNTIME libraries but no -dev packages and no apt.
# Headers come from GitHub source mirrors; libraries are symlinked to the
# system .so files. Output: build/sysroot (gitignored). Not used by CI.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
S="$root/build/sysroot"
src="$root/build/sysroot-src"
libdir=/usr/lib/x86_64-linux-gnu
mkdir -p "$S/include/X11/extensions" "$S/lib" "$S/pkgconfig" "$src"

fetch() { # repo ref dir
  [ -d "$src/$3" ] && return
  mkdir -p "$src/$3"
  curl -fsSL "https://codeload.github.com/$1/tar.gz/$2" | tar xz -C "$src/$3" --strip-components=1
}
fetch X11Libre/mirror.fdo.libX11      HEAD        libx11
fetch X11Libre/mirror.fdo.xorgproto   HEAD        proto
fetch X11Libre/mirror.fdo.libXfixes   HEAD        xfixes
fetch deepin-community/libxext        HEAD        xext
fetch deepin-community/libxrandr      HEAD        xrandr
fetch deepin-community/libxinerama    HEAD        xinerama
fetch deepin-community/libxrender     HEAD        xrender
fetch deepin-community/libxcursor     HEAD        xcursor
fetch freetype/freetype               VER-2-12-1  freetype
fetch deepin-community/fontconfig     HEAD        fontconfig

cp -r "$src/proto/include/X11/." "$S/include/X11/"
cp -r "$src/libx11/include/X11/." "$S/include/X11/"
for d in xfixes xext xrandr xinerama xrender; do cp -r "$src/$d/include/X11/." "$S/include/X11/"; done
mkdir -p "$S/include/X11/Xcursor" && cp "$src/xcursor/include/X11/Xcursor/"*.h "$S/include/X11/Xcursor/"
# Generated headers (what ./configure would write on x86-64 Linux).
cat > "$S/include/X11/XlibConf.h" <<'H'
#ifndef _XLIBCONF_H_
#define _XLIBCONF_H_
#define XTHREADS 1
#define XUSE_MTSAFE_API 1
#endif
H
sed 's/#undef \(.*\)/#define \1 1/' "$src/proto/include/X11/Xpoll.h.in" > "$S/include/X11/Xpoll.h" 2>/dev/null || true
[ -f "$S/include/X11/Xfuncproto.h" ] || sed -e 's/#undef NARROWPROTO/#define NARROWPROTO/' -e 's/#undef FUNCPROTO/#define FUNCPROTO 15/' \
  "$src/proto/include/X11/Xfuncproto.h.in" > "$S/include/X11/Xfuncproto.h"
cp -r "$src/freetype/include" "$S/include/freetype2"
mkdir -p "$S/include/fontconfig"
cp "$src/fontconfig/fontconfig/fcfreetype.h" "$src/fontconfig/fontconfig/fcprivate.h" "$S/include/fontconfig/"
sed -e 's/@FC_VERSION_MAJOR@/2/; s/@FC_VERSION_MINOR@/13/; s/@FC_VERSION_MICRO@/1/; s/@CACHE_VERSION@/8/' \
    -e 's/@FC_MAJOR@/2/; s/@FC_MINOR@/13/; s/@FC_REVISION@/1/' \
    "$src/fontconfig/fontconfig/fontconfig.h.in" > "$S/include/fontconfig/fontconfig.h"

ln -sf "$libdir/libfreetype.so.6" "$S/lib/libfreetype.so"
ln -sf "$libdir/libfontconfig.so.1" "$S/lib/libfontconfig.so"
for pc in "freetype2:-I$S/include/freetype2:-lfreetype" "fontconfig:-I$S/include:-lfontconfig" "alsa::"; do
  IFS=: read -r name cflags libs <<<"$pc"
  printf 'Name: %s\nDescription: sysroot stub\nVersion: 99\nCflags: %s\nLibs: -L%s/lib %s\n' "$name" "$cflags" "$S" "$libs" > "$S/pkgconfig/$name.pc"
done
echo "sysroot ready: $S"
