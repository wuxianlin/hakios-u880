#!/bin/bash
# The packing of dav1d's pictures into pixel buffers, tried on the host (2026-12-20, the Alldocube U880): videotoolbox_iris_pack_test.c
# against what ffmpeg decodes the same AV1 films to -- films made here with libaom: of eight bits (NV12), of ten (P010), monochrome,
# with pictures held back and reordered (libaom's lag), of a size that is no multiple of sixteen, with one thread and with four; and the
# films of the tablet's tests (iris-stream's) with their file of what is to be. The films in MP4 beside (for vtcheck on the tablet).
#
#   bash hakios-xnu-kernel/userland/userland/src/videotoolbox_iris_pack_test.sh [CASE...]
#
#   FFMPEG   ffmpeg with libaom-av1 (default: ffmpeg on the path, else the imageio-ffmpeg wheel's: pip install imageio-ffmpeg)
#   DAV1D    the sources' directory (default: xnu-12377-hakios-deps/build/dav1d beside the tree, where the VideoToolbox plug-in's
#            build keeps them; the host's build of them, without assembly, is made beside: host/)
#   FILMS, EXPECTED   the films of the tablet's tests (.ivf, .yuv, .mp4) and their files of what is to be (.bin): without
#            both, that case is left out
#   OUT      where the films go (default: the tree's build/pack-test)
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
OUT=${OUT:-$ROOT/build/pack-test}
DAV1D=${DAV1D:-}
if [ -z "$DAV1D" ]; then
	DAV1D="$HERE/../../../xnu-12377-hakios-deps/build/dav1d"
	[ -d "$DAV1D" ] || DAV1D="$HERE/../../../../xnu-12377-hakios-deps/build/dav1d"
fi
SRC=$(ls -d "$DAV1D"/dav1d-*/ 2>/dev/null | head -1)
[ -n "$SRC" ] || { echo "videotoolbox_iris_pack_test.sh: no dav1d sources under $DAV1D (dav1d 1.5.5: https://code.videolan.org/videolan/dav1d)" >&2; exit 2; }
find_ffmpeg() {	# the imageio-ffmpeg wheel's binary, where the Python it is installed for keeps it (its API changed between versions; the place did not)
	python3 - <<'PY' 2>/dev/null || true
import glob, os, sys
for at in sys.path:
	found = sorted(glob.glob(os.path.join(at, 'imageio_ffmpeg', 'binaries', 'ffmpeg*')))
	if found:
		print(found[0])
		break
PY
}
if [ -z "${FFMPEG:-}" ]; then
	FFMPEG=$(command -v ffmpeg || true)
	[ -n "$FFMPEG" ] || FFMPEG=$(find_ffmpeg)
	[ -n "$FFMPEG" ] || { echo "videotoolbox_iris_pack_test.sh: no ffmpeg with libaom-av1 (FFMPEG=..., or Python's imageio-ffmpeg wheel)" >&2; exit 2; }
fi
mkdir -p "$OUT"

# the host's build of dav1d, without assembly (the test is of the packing, and of the decoder's way of handing pictures out)
if [ ! -s "$DAV1D/host/src/libdav1d.a" ]; then
	meson setup "$DAV1D/host" "${SRC%/}" --default-library=static --buildtype=release -Denable_asm=false -Denable_tests=false \
		-Denable_tools=false -Denable_examples=false > "$OUT/meson-host.log" 2>&1
	ninja -C "$DAV1D/host" > "$OUT/ninja-host.log" 2>&1
fi
cc -O2 -Wall -Wno-unused-parameter -I "${SRC%/}/include" -o "$OUT/pack_test" "$HERE/videotoolbox_iris_pack_test.c" "$DAV1D/host/src/libdav1d.a" -lpthread -lm -lz

# a film: FFMPEG's options after the size and the count; its reference in the pixel format named; the test run with the threads named
film() { # NAME WIDTH HEIGHT FRAMES PIX_FMT ENCODER-OPTIONS... ; then -- THREADS... ; then -- EXPECTED.bin
	local name=$1 width=$2 height=$3 frames=$4 pixfmt=$5
	shift 5
	local enc=() threads=() expected=
	while [ $# != 0 ]; do
		if [ "$1" = -- ]; then
			shift
			break
		fi
		enc+=("$1")
		shift
	done
	while [ $# != 0 ] && [ "$1" != -- ]; do
		threads+=("$1")
		shift
	done
	[ $# -lt 2 ] || expected=$2
	local refkind
	if [ "$pixfmt" = yuv420p10le ]; then refkind=p010le; else refkind=nv12; fi
	local ivf="$OUT/$name.ivf" ref="$OUT/$name-$refkind.raw"
	if [ ! -s "$ivf" ] || [ ! -s "$ref" ]; then
		"$FFMPEG" -y -loglevel error -f lavfi -i "testsrc2=size=${width}x${height}:rate=30" -frames:v "$frames" -pix_fmt "$pixfmt" \
			-c:v libaom-av1 -b:v 0 "${enc[@]}" -f ivf "$ivf"
		if [ "$pixfmt" = gray ]; then
			# a gray film is flagged as of the full range: ffmpeg would take its light over to the limited one in making NV12 of it, so the
			# reference is its own light as it is, with the chroma of the middle (what the packing makes of a picture of one plane)
			"$FFMPEG" -y -loglevel error -i "$ivf" -f rawvideo -pix_fmt gray "$OUT/$name-gray.raw"
			python3 - "$OUT/$name-gray.raw" "$ref" "$width" "$height" <<PY
import sys
gray, nv12, w, h = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
plane = w * h
data = open(gray, 'rb').read()
assert len(data) % plane == 0, len(data)
with open(nv12, 'wb') as out:
	for at in range(0, len(data), plane):
		out.write(data[at:at + plane])
		out.write(b'\x80' * (plane // 2))
PY
		else
			"$FFMPEG" -y -loglevel error -i "$ivf" -f rawvideo -pix_fmt "$refkind" "$ref"
		fi
	fi
	[ -s "$OUT/$name.mp4" ] || "$FFMPEG" -y -loglevel error -i "$ivf" -c:v copy -movflags +faststart "$OUT/$name.mp4"
	local rc=0
	for t in "${threads[@]}"; do
		echo "--- $name, $t thread(s):"
		"$OUT/pack_test" "$ivf" "$ref" "$refkind" "$t" ${expected:+"$expected"} || rc=1
	done
	return $rc
}

rc=0
want=" $* "
has() { [ "$want" = "  " ] || [[ "$want" == *" $1 "* ]]; }
if has eight; then
	film eight-320x240 320 240 60 yuv420p -cpu-used 8 -crf 30 -lag-in-frames 0 -- 1 4 || rc=1
fi
if has ten; then
	film ten-320x240 320 240 60 yuv420p10le -cpu-used 8 -crf 30 -lag-in-frames 0 -- 1 4 || rc=1
fi
if has mono; then
	film mono-320x240 320 240 30 gray -cpu-used 8 -crf 30 -lag-in-frames 0 -- 1 || rc=1
fi
if has lag; then
	film lag-320x240 320 240 120 yuv420p -cpu-used 8 -crf 30 -- 1 4 || rc=1
fi
if has odd; then
	film odd-322x242 322 242 60 yuv420p -cpu-used 8 -crf 30 -lag-in-frames 0 -- 1 || rc=1
fi
if has films; then
	# the films of the tablet's tests (vtcheck's: the MP4's samples against the file of what is to be), in the order of the display
	for name in 320x240-av1 1280x720-av1; do
		[ -n "${FILMS:-}" ] && [ -n "${EXPECTED:-}" ] || continue
		bin=$EXPECTED/$name.bin
		case $name in
		320x240-av1) mp4=$FILMS/$name.mp4; ivf=$OUT/$name.ivf; ref=$OUT/$name-nv12.raw ;;
		1280x720-av1) ivf=$FILMS/1280x720-60-av1.ivf; ref=$FILMS/1280x720-60-av1.yuv; mp4=$OUT/$name.mp4 ;;
		esac
		[ -s "$bin" ] && { [ -s "$ivf" ] || [ -s "$mp4" ]; } || continue
		[ -s "$ivf" ] || "$FFMPEG" -y -loglevel error -i "$mp4" -c:v copy -f ivf "$ivf"
		[ -s "$mp4" ] || "$FFMPEG" -y -loglevel error -i "$ivf" -c:v copy -movflags +faststart "$mp4"
		[ -s "$ref" ] || "$FFMPEG" -y -loglevel error -i "$ivf" -f rawvideo -pix_fmt nv12 "$ref"
		echo "--- the film $name (the tablet's tests') with its file of what is to be:"
		"$OUT/pack_test" "$ivf" "$ref" nv12 4 "$bin" || rc=1
	done
fi
ls -la "$OUT"/*.mp4 2>/dev/null | awk '{print "   " $5, $9}'
exit $rc
