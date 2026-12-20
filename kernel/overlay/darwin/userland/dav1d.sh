#!/bin/bash
# dav1d, VideoLAN's AV1 decoder, for iOS as one static library: $XNUDEPS/build/dav1d/build-arm64/src/libdav1d.a, which
# darwin/userland/vt26.sh links into the VideoToolbox plug-in of a video decoder whose firmware makes no AV1 session
# (Qualcomm's Iris: drivers/board/iris*.c, "AV1 by software").
#
# The version and the hash of its tarball are here; the tarball is fetched once and kept under the build's directory
# (kernel/env.sh: XNUDEPS).  Nothing of dav1d's is in this repository.
set -eo pipefail
RN=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=env.sh
source "$RN/env.sh"                   # (XNUDEPS, THEOS, the cross compiler's place: kernel/env.sh through it)
VERSION=1.5.5
SHA256=ca96b1d0ba3f01f55de7231d775892b64994ba061aaeeaaa4f662a390b3abf9e
CC=$XNUDEPS/host/bin/xnu-clang
[ -x "$CC" ] || { echo "dav1d.sh: no $CC: build the kernel first (kernel/build.sh)" >&2; exit 1; }
[ -d "$SDK" ] || { echo "dav1d.sh: no SDK at $SDK" >&2; exit 1; }
B=$XNUDEPS/build/dav1d
mkdir -p "$B"
cd "$B"
[ -f dav1d-$VERSION.tar.xz ] || curl -sL --fail -o dav1d-$VERSION.tar.xz "https://downloads.videolan.org/pub/videolan/dav1d/$VERSION/dav1d-$VERSION.tar.xz"
echo "$SHA256  dav1d-$VERSION.tar.xz" | sha256sum -c --quiet -
[ -d dav1d-$VERSION ] || { rm -rf dav1d-$VERSION; tar xJf dav1d-$VERSION.tar.xz; }

cat > cross-arm64.ini <<INI
[binaries]
c = ['$CC', '-arch', 'arm64', '-isysroot', '$SDK']
ar = 'llvm-ar'
ranlib = 'llvm-ranlib'
strip = 'llvm-strip'
pkg-config = 'false'

[host_machine]
system = 'darwin'
subsystem = 'ios'
cpu_family = 'aarch64'
cpu = 'arm64'
endian = 'little'

[properties]
needs_exe_wrapper = true
INI

BUILD=build-arm64
[ -f $BUILD/build.ninja ] || meson setup $BUILD dav1d-$VERSION --cross-file cross-arm64.ini --wrap-mode=nofallback \
	--prefix=/hakios --libdir=lib --default-library=static --buildtype=release -Db_ndebug=true \
	-Denable_asm=true -Denable_tests=false -Denable_tools=false -Denable_examples=false -Denable_docs=false \
	-Dtestdata_tests=false -Dfuzzing_engine=none > meson-setup.log 2>&1 || { tail -20 meson-setup.log >&2; exit 1; }
ninja -C $BUILD src/libdav1d.a > ninja.log 2>&1 || { tail -20 ninja.log >&2; exit 1; }
[ -s $BUILD/src/libdav1d.a ] || { echo "dav1d.sh: no $BUILD/src/libdav1d.a" >&2; exit 1; }
[ -f dav1d-$VERSION/include/dav1d/version.h ] && [ -f $BUILD/include/vcs_version.h ] || { echo "dav1d.sh: the headers are not where they should be" >&2; exit 1; }
if [ "$(uname -s)" = Darwin ]; then SIZE=$(stat -f %z "$B/$BUILD/src/libdav1d.a"); else SIZE=$(stat -c %s "$B/$BUILD/src/libdav1d.a"); fi
echo "  dav1d $VERSION for arm64 iOS: $SIZE bytes, $(ar t $BUILD/src/libdav1d.a | wc -l) objects, in $B/$BUILD/src/libdav1d.a"
