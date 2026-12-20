#!/bin/bash
# kernel/apply.sh [CHECKOUT] -- the tree of hakios-xnu-kernel as the Alldocube U880's port has it.
#
# The upstream repository's branch common at the commit kernel/BASE; the six patches of kernel/series applied in their order
# (each one a big feature of the port, and each only what had to change in the repository's own files: the loader and the board,
# the kernel's own, the storage, the GPU and IOKit and the Metal plug-in, the other drivers, the user space and the documents);
# the port's own files laid over the tree as they are, from kernel/overlay/ (the drivers that are this tablet's -- the Iris
# video decoder, the Adreno 732, the Novatek touch screen, the microphone, the haptics --, the VideoToolbox plug-in, the
# tools, the tests: upstream has no device-level drivers, so what is new is a file over the tree, not a patch); and this
# repository's device package (board.dts and soc.dtsi) as arch/arm64/boot/dts/u880/ of the tree, where the kernel's build
# reads a board.
#
#   CHECKOUT   where the tree is or is to be made: an existing checkout of the repository (it is brought to BASE first),
#              else a clone is made there, of the one commit, without the history.  Default: build/hakios-xnu-kernel
#              beside this repository's root.
#
#   HAKIOS_UPSTREAM   the repository's address (default: oosexgang/hakios-xnu-kernel on GitHub)
#
# Nothing of upstream is kept in this repository but these patches: this script makes the tree anew each time it is run
# elsewhere.  A tree the series was applied to already (the series' digest is written into .u880-series) is left as it is; one of
# another series is made anew, as a tree from nothing would be.
# Then, in the build environment (BUILDING.md): kernel/build.sh there makes the kernel.
set -e
HERE=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
CHECKOUT=${1:-$ROOT/build/hakios-xnu-kernel}
URL=${HAKIOS_UPSTREAM:-https://github.com/oosexgang/hakios-xnu-kernel.git}
BASE=$(cat "$HERE/BASE")
DIGEST=$( { cat "$HERE/BASE" "$HERE/series" "$HERE"/patches/*.patch; find "$HERE/overlay" -type f | LC_ALL=C sort | xargs cat; } | sha256sum | cut -c1-16)

mkdir -p "$(dirname "$CHECKOUT")"
if [ -e "$CHECKOUT/.git" ]; then          # (a directory, or the file of a work tree: a checkout either way)
	# the base fetched for the tree to be sure of it; a tree that has it already is not stopped by a network that is not there
	git -C "$CHECKOUT" fetch -q origin "$BASE" 2>/dev/null || git -C "$CHECKOUT" cat-file -e "$BASE^{commit}" 2>/dev/null ||
		git -C "$CHECKOUT" fetch -q origin common
	git -C "$CHECKOUT" checkout -q "$BASE"
else
	rm -rf "$CHECKOUT"
	git init -q "$CHECKOUT"
	git -C "$CHECKOUT" remote add origin "$URL"
	git -C "$CHECKOUT" fetch -q --depth 1 origin "$BASE"
	git -C "$CHECKOUT" checkout -q FETCH_HEAD
fi
if [ -f "$CHECKOUT/.u880-series" ] && [ "$(cat "$CHECKOUT/.u880-series")" = "$DIGEST" ]; then
	echo "== $CHECKOUT has the series ($DIGEST) already"
else
	# (a tree an earlier series was applied to is put back first: upstream's files as they are at BASE, the files the overlay laid
	# the time before gone -- .u880-overlay is their list --, so that what is made here is what a fresh clone would have)
	git -C "$CHECKOUT" reset -q --hard "$BASE"
	if [ -f "$CHECKOUT/.u880-overlay" ]; then
		(cd "$CHECKOUT" && xargs -d '\n' rm -f -- < .u880-overlay)
	fi
	echo "== the series on $(git -C "$CHECKOUT" rev-parse --short HEAD):"
	while read -r patch; do
		printf '   %s\n' "$patch"
		git -C "$CHECKOUT" apply --whitespace=nowarn "$HERE/patches/$patch"
	done < "$HERE/series"
	cp -a "$HERE/overlay/." "$CHECKOUT/"
	(cd "$HERE/overlay" && find . -type f | sed 's|^\./||' | LC_ALL=C sort) > "$CHECKOUT/.u880-overlay"
	printf '%s\n' "$DIGEST" > "$CHECKOUT/.u880-series"
fi
echo "== the device package as arch/arm64/boot/dts/u880/"
mkdir -p "$CHECKOUT/arch/arm64/boot/dts/u880"
cp "$ROOT/board.dts" "$ROOT/soc.dtsi" "$CHECKOUT/arch/arm64/boot/dts/u880/"
echo "== done: $CHECKOUT"
echo "   next: the build environment (BUILDING.md), and kernel/build.sh there"
