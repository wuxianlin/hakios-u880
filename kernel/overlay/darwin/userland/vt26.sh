#!/bin/bash
# The VideoToolbox plug-in of Qualcomm's Iris video decoder (drivers/board/iris*.c) for iOS 26/27, into $OBJ (darwin/userland/
# env.sh): libhakios-vt.dylib, which the small image's etc/inject.conf gives to videocodecd, mediaplaybackd and mediaserverd
# (root26-darwin.sh: INJECT_MORE).  It is userland/userland/src/videotoolbox_iris.c, with AV1 decoded by dav1d in the process
# itself (videotoolbox_iris_sw.inc: IRIS_VT_DAV1D; the firmware of a tablet makes no AV1 session), the decoder being the
# library darwin/userland/dav1d.sh built.  Without dav1d (no library there): say so and stop, rather than make a plug-in that
# refuses every AV1 film where the one before it decoded them.
#
# Built as arm64 with chained fixups against the 16.5 SDK and named arm64e afterwards, as env.sh says of a library built
# without ld64: dav1d's objects are arm64, and there is no pointer authentication in arm64 code for pacstrip to take out.
set -eo pipefail
RN=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=env.sh
source "$RN/env.sh"
O=$OBJ
S=$RN/../../userland/userland/src
mkdir -p "$O/src"
cp "$S/videotoolbox_iris.c" "$S/videotoolbox_iris_sw.inc" "$S/videotoolbox_iris_pack.h" "$O/src/"
DAV1D=$XNUDEPS/build/dav1d
[ -s "$DAV1D/build-arm64/src/libdav1d.a" ] || "$RN/dav1d.sh"
DAV1D_INC=$(ls -d "$DAV1D"/dav1d-*/include | head -1)
[ -f "$DAV1D_INC/dav1d/dav1d.h" ] || { echo "vt26.sh: no dav1d/dav1d.h under $DAV1D" >&2; exit 1; }
xnu-clang -arch arm64 -isysroot "$SDK" -Os -mios-version-min=16.0 --ld-path="$DARWIN_LD" -Wl,-fixup_chains -dynamiclib \
	-install_name /hakios/lib/libhakios-vt.dylib -Wno-four_char-constants -DIRIS_VT_DAV1D -I "$DAV1D_INC" \
	-framework CoreFoundation -framework CoreMedia -framework CoreVideo -framework VideoToolbox -framework IOSurface \
	-o "$O/libhakios-vt.arm64.dylib" "$O/src/videotoolbox_iris.c" "$DAV1D/build-arm64/src/libdav1d.a"
python3 - "$O/libhakios-vt.arm64.dylib" <<'PY'
import struct, sys
f = open(sys.argv[1], "r+b"); h = f.read(12)
if struct.unpack("<III", h) == (0xfeedfacf, 0x0100000c, 0):
	f.seek(8); f.write(struct.pack("<I", 0x80000002))          # the CPU subtype of arm64e with its pointer authentication ABI
else:
	sys.exit("vt26.sh: not a plain arm64 dylib: %r" % (struct.unpack("<III", h),))
PY
pac_strip "$O/libhakios-vt.arm64.dylib" "$O/libhakios-vt.dylib"
"$LDID" -Cadhoc -S "$O/libhakios-vt.dylib"
rm -f "$O/libhakios-vt.arm64.dylib"
if [ "$(uname -s)" = Darwin ]; then SIZE=$(stat -f %z "$O/libhakios-vt.dylib"); else SIZE=$(stat -c %s "$O/libhakios-vt.dylib"); fi
echo "  libhakios-vt.dylib: $(file -b "$O/libhakios-vt.dylib" | cut -c1-60), $SIZE bytes, AV1 by dav1d"
