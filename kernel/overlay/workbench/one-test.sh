#!/bin/bash
# One driver test of workbench/, built and run as workbench/run.sh builds and runs it (the kernel's view of the
# sources, the tests' phones' tables, the placeholder identity), without the whole suite:
#
#   workbench/one-test.sh TEST      (workbench/TEST.c; every scenario, under the sanitizers where the compiler has them)
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-cc}
TEST=$1
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
"$HERE/../tools/kernel-view.sh" "$WORK/kernel"
SRC=$WORK/kernel/bsd/dev
mkdir -p "$WORK/identity"
python3 "$HERE/../arch/arm64/boot/mkidentity.py" --placeholder > "$WORK/identity/identity.h"
BOARDS=$WORK/boards
"$HERE/../tools/boards.py" --devices "$HERE/devices" check
"$HERE/../tools/gen_headers.py" --devices "$HERE/devices" --out "$BOARDS" hakios
(source "$HERE/../kernel/lib.sh" && focaltech_stub > "$BOARDS/focaltech_fw.h")
SANITIZE=()
if echo 'int main(void) { return 0; }' | "$CC" -fsanitize=address,undefined -x c - -o "$WORK/sanitizers" 2> /dev/null; then
	SANITIZE=(-O1 '-fsanitize=address,undefined' -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
	export ASAN_OPTIONS=detect_leaks=0
fi
FLAGS=(-std=gnu11 -Wall -Wextra -Wno-unknown-pragmas -Wno-unused-parameter -O2 -pthread
	-I"$HERE" -I"$HERE/fakekernel" -I"$SRC" -I"$SRC/.." -I"$BOARDS" -I"$WORK/identity" -I"$HERE/../arch/arm64/boot" "$HERE/fakekernel/fakekernel.c")
failed=0
for variant in plain sanitized; do
	if [ $variant = sanitized ] && [ ${#SANITIZE[@]} -eq 0 ]; then continue; fi
	binary=$WORK/$TEST
	echo "== $TEST ($variant)"
	"$CC" "${FLAGS[@]}" "${SANITIZE[@]}" "$HERE/$TEST.c" -o "$binary"
	for scenario in $("$binary"); do
		if timeout 120 "$binary" "$scenario"; then :; else failed=1; fi
	done
done
exit $failed
