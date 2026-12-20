#!/bin/bash
# uefi/apply.sh [CHECKOUT] -- Mu-Silicium as the tablet's port has it, made anew from this repository.
#
#   CHECKOUT   where Mu-Silicium is or is to be cloned (default: build/Mu-Silicium): the upstream at uefi/BASE, of the one commit,
#              with the submodules the build needs at the commits of uefi/SUBMODULES (not Binaries, not Silicium-ACPI: the tablet's
#              are here), then, in this order:
#     uefi/overlay/     the port's own files over the tree (the platform package of the tablet, HakiOS's stage and its watchdog)
#     0001-u880.patch   what the tablet needed of Mu-Silicium's own files
#     0002-hakios.patch what HakiOS needs (the shim's copy of the payload, the stage that starts the loader, the reservation)
#     0003-mu-basecore.patch   the same in Mu_Basecore
#     uefi/binaries/    Binaries/u880/ of the tree: the DXE drivers taken from the tablet's own firmware (uefi/binaries/README.md)
#     uefi/acpi/        Silicium-ACPI/Platforms/Alldocube/u880/ of the tree: the DSDT
#
#   HAKIOS_MU   the upstream's address (default: Project-Silicium/Mu-Silicium)
#   HAKIOS_MU_NOSUBMODULES=1   the submodules are not fetched and 0003 not applied (a check of the patches alone)
set -eo pipefail
HERE=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
CHECKOUT=${1:-$ROOT/build/Mu-Silicium}
URL=${HAKIOS_MU:-https://github.com/Project-Silicium/Mu-Silicium.git}
BASE=$(cat "$HERE/BASE")
DIGEST=$( { cat "$HERE/BASE" "$HERE/series" "$HERE/patches/"*.patch "$HERE/SUBMODULES"; find "$HERE/overlay" "$HERE/binaries" "$HERE/acpi" -type f | LC_ALL=C sort | xargs cat; } | sha256sum | cut -c1-16)

mkdir -p "$(dirname "$CHECKOUT")"
if [ -e "$CHECKOUT/.git" ]; then
	git -C "$CHECKOUT" fetch -q origin "$BASE" 2>/dev/null || git -C "$CHECKOUT" fetch -q origin main
	git -C "$CHECKOUT" checkout -q "$BASE"
else
	rm -rf "$CHECKOUT"
	git init -q "$CHECKOUT"
	git -C "$CHECKOUT" remote add origin "$URL"
	git -C "$CHECKOUT" fetch -q --depth 1 origin "$BASE"
	git -C "$CHECKOUT" checkout -q FETCH_HEAD
fi
ready=0
if [ -f "$CHECKOUT/.u880-series" ] && [ "$(cat "$CHECKOUT/.u880-series")" = "$DIGEST" ]; then
	ready=1
	if [ -z "${HAKIOS_MU_NOSUBMODULES:-}" ]; then
		while read -r mode type commit path; do
			[ "$mode" = 160000 ] && [ ! -e "$CHECKOUT/$path/.git" ] && ready=0       # (a clone that failed the time before)
		done < "$HERE/SUBMODULES"
	fi
fi
if [ "$ready" = 1 ]; then
	echo "== $CHECKOUT has the port already ($DIGEST)"
	exit 0
fi
echo "== the submodules the build needs, at BASE's commits (not Binaries: the tablet's drivers are here)"
while read -r mode type commit path; do
	[ "$mode" = "160000" ] || continue
	# (a directory of a submodule's path that is no checkout is what an earlier series laid there: gone, for the clone)
	[ -n "${HAKIOS_MU_NOSUBMODULES:-}" ] || { [ -e "$CHECKOUT/$path/.git" ] || rm -rf "$CHECKOUT/$path"; }
	[ -n "${HAKIOS_MU_NOSUBMODULES:-}" ] || git -C "$CHECKOUT" submodule update --init --quiet -- "$path" 2>&1 | tail -2
done < "$HERE/SUBMODULES"
# (not --recursive: what the build reads is taken one by one -- Mu_Basecore's four, and the openssl under Silicon for
# OpensslLib; the rest of what they list is for tests and for SPDM, and among them openssl's whole history, a gigabyte)
for path in Silicon/Silicium/OpensslPkg/Library/OpensslLib/openssl; do
	[ -n "${HAKIOS_MU_NOSUBMODULES:-}" ] || git -C "$CHECKOUT" submodule update --init --quiet -- "$path" 2>&1 | tail -2
done
for path in BaseTools/Source/C/BrotliCompress/brotli MdeModulePkg/Library/BrotliCustomDecompressLib/brotli \
	MdePkg/Library/BaseFdtLib/libfdt MdeModulePkg/Universal/RegularExpressionDxe/oniguruma; do
	[ -n "${HAKIOS_MU_NOSUBMODULES:-}" ] || git -C "$CHECKOUT/Mu_Basecore" submodule update --init --quiet -- "$path" 2>&1 | tail -2
done
if [ -z "${HAKIOS_MU_NOSUBMODULES:-}" ]; then
	while read -r mode type commit path; do
		[ "$mode" = 160000 ] || continue
		[ "$(git -C "$CHECKOUT/$path" rev-parse HEAD)" = "$commit" ] || {
			echo "uefi/apply.sh: $path is not at the commit of uefi/SUBMODULES" >&2; exit 1; }
	done < "$HERE/SUBMODULES"
fi
echo "== the overlay, the patches, the drivers, the DSDT"
# (a tree of another series is put back first: upstream's files as they are at BASE, here and in Mu_Basecore, and the files the
# overlay laid the time before gone -- .u880-overlay is their list --, so that what is made here is what a clone from nothing has)
git -C "$CHECKOUT" reset -q --hard "$BASE"
git -C "$CHECKOUT/Mu_Basecore" reset -q --hard
if [ -f "$CHECKOUT/.u880-overlay" ]; then
	(cd "$CHECKOUT" && xargs -d '\n' rm -f -- < .u880-overlay)
fi
cp -a "$HERE/overlay/." "$CHECKOUT/"
(cd "$HERE/overlay" && find . -type f | sed 's|^\./||' | LC_ALL=C sort) > "$CHECKOUT/.u880-overlay"
for p in 0001-u880.patch 0002-hakios.patch; do
	printf '   %s\n' "$p"
	git -C "$CHECKOUT" apply --whitespace=nowarn "$HERE/patches/$p"
done
[ -n "${HAKIOS_MU_NOSUBMODULES:-}" ] || git -C "$CHECKOUT/Mu_Basecore" apply --whitespace=nowarn "$HERE/patches/0003-mu-basecore.patch"
mkdir -p "$CHECKOUT/Binaries" "$CHECKOUT/Silicium-ACPI/Platforms/Alldocube"
rm -rf "$CHECKOUT/Binaries/u880" "$CHECKOUT/Silicium-ACPI/Platforms/Alldocube/u880"
mkdir -p "$CHECKOUT/Binaries/u880"
cp -a "$HERE/binaries/QcomPkg" "$HERE/binaries/RawFiles" "$CHECKOUT/Binaries/u880/"
cp -a "$HERE/acpi/Platforms/Alldocube/u880" "$CHECKOUT/Silicium-ACPI/Platforms/Alldocube/"
printf '%s\n' "$DIGEST" > "$CHECKOUT/.u880-series"
echo "== done: $CHECKOUT"
echo "   next: uefi/build.sh"
