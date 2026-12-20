#!/bin/bash
# uefi/binaries/pull.sh [SERIAL] -- the tablet's UEFI image read again, and its DXE drivers with the port's patches made anew:
# the one command for a new firmware of the tablet.  The tablet in Android, USB debugging on, with root (the partitions are
# root's to read); nothing is written to it.
#
#   1. the `uefi_a` partition (5 MB: the DXE drivers, BOOT.MXF in the firmware of 2026-12) is read into build/uefi-stock/uefi_a.bin
#   2. uefi/binaries/fvls.py takes every PE32 out of it, under its name, into build/uefi-stock/xbl/
#   3. uefi/binaries/patch-drivers.py --write makes the seven drivers the package patches from that extract (patches.json: each patch
#      where its bytes are; refused, and said, where they are not) into uefi/binaries/QcomPkg/Drivers/
#   4. what changed is left for git: `git status uefi/binaries` (the drivers of another build differ in more than the patches:
#      copy the ones without a patch by hand from build/uefi-stock/xbl/, and keep uefi/binaries/stock/ as the extract it made them of)
set -e
HERE=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)
S=${1:-}
adb() {	# the tablet by its serial, or the one tablet adb sees
	if [ -n "$S" ]; then command adb "$@"; else command adb "$@"; fi
}
OUT=$(cd "$HERE/../../build" 2>/dev/null && pwd)/uefi-stock
mkdir -p "$OUT"
adb shell "su -c 'id -u'" 2>/dev/null | tr -d '\r' | grep -q '^0$' || { echo "pull.sh: no root on the tablet (adb shell su)" >&2; exit 1; }
echo "== the uefi_a partition, read through root"
adb exec-out "su -c 'dd if=/dev/block/by-name/uefi_a bs=4096 count=1280 status=none'" > "$OUT/uefi_a.raw"
# (adb's pipe has brought some zero bytes after the partition's end once: what is past it is nothing of the partition's)
size=$(stat -c %s "$OUT/uefi_a.raw")
[ "$size" -ge 5242880 ] || { echo "pull.sh: $OUT/uefi_a.raw is $size bytes, not the partition's 5242880" >&2; exit 1; }
[ -z "$(tail -c +5242881 "$OUT/uefi_a.raw" | tr -d '\000')" ] || { echo "pull.sh: bytes past the partition's end are not zeros ($size bytes read)" >&2; exit 1; }
head -c 5242880 "$OUT/uefi_a.raw" > "$OUT/uefi_a.bin" && rm -f "$OUT/uefi_a.raw"
echo "== the drivers taken out: $OUT/xbl/"
rm -rf "$OUT/xbl" && python3 "$HERE/fvls.py" "$OUT/uefi_a.bin" "$OUT/xbl" > "$OUT/fvls.log" 2>&1 || { tail -5 "$OUT/fvls.log"; exit 1; }
echo "   $(find "$OUT/xbl" -name '*.efi' | wc -l) PE32 files"
echo "== the seven drivers patched (patches.json)"
python3 "$HERE/patch-drivers.py" "$OUT/xbl" --write
echo "== what changed: git status of uefi/binaries (the stock/ of the repository is the extract of 2026-12: refresh it with $OUT/xbl when the firmware is another)"
