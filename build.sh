#!/bin/bash
# build.sh [IPSW] -- everything a boot is made of, from this repository and an IPSW of Apple's, on this machine: the kernel, the
# UEFI, the images, the boot image, the package.  The same steps, in the same order, as the CI runs them (.github/workflows/
# build.yml); each runs in the build container, which docker/run.sh makes the first time (BUILDING.md: theos beside it).
#
#   ./build.sh iPad16,1,iPad16,2_26.6.2_23G90_Restore.ipsw    the IPSW linked (or copied) under build/ipsw/, and kept there
#   ./build.sh                                                 the IPSW that is under build/ipsw/ already
#
#   1. the kernel      docker/build.sh kernel (kernel/apply.sh makes the tree of hakios-xnu-kernel under build/)
#   2. the UEFI        uefi/apply.sh, uefi/build.sh: the firmware's three files under build/uefi/
#   3. the images      docker/build.sh image: the IPSW unpacked, the loader, the libraries, the small image, the system image,
#                      the camera resources, the small image once more, the boot image (build/images/)
#   4. the package     package.sh: dist/hakios-u880-<version>/ and its zip
#
#   HAKIOS_MU=DIR     a checkout of Mu-Silicium to clone from instead of GitHub (uefi/apply.sh)
set -e
REPO=$(cd "$(dirname "$(readlink -f "$0")")" && pwd -P)
cd "$REPO"
if [ -n "${1:-}" ]; then
	[ -f "$1" ] || { echo "build.sh: $1: no such IPSW" >&2; exit 1; }
	mkdir -p build/ipsw
	ln -f "$(readlink -f "$1")" build/ipsw/ 2>/dev/null || cp "$(readlink -f "$1")" build/ipsw/
fi
echo "== 1. the kernel"
docker/build.sh kernel
echo "== 2. the UEFI"
bash uefi/apply.sh && bash uefi/build.sh
echo "== 3. the images"
docker/build.sh image
echo "== 4. the package"
./package.sh
