#!/bin/bash
# docker/build.sh WHAT -- build inside the container (docker/run.sh makes it), in the environment of docker/env.sh.
#
#   docker/build.sh kernel       the kernel: build/hakios-xnu-kernel's kernel/build.sh (kernel/apply.sh makes the tree),
#                                with the Wi-Fi driver's object (kernel/lx/build.sh) when it is not there yet;
#                                the kernel comes out at build/xnu-12377-hakios/BUILD/obj/mach.development.bcm2837
#   docker/build.sh loader      the loader: arch/arm64/boot/build.sh, with the board's table (the U880 among them)
#   docker/build.sh check       make check: the tree's own checks and host tests
#   docker/build.sh image [STEP...]
#                                the images of a boot (tools/ios-build.sh, in the container): unpack loader libraries gpu
#                                trollstore small system camera small boot, or the steps named
#   docker/build.sh gpu [STEP...] the user space of the GPU (tools/gpu/build.sh, in the container): compiler turnip m2v metal
#   docker/build.sh run CMD...  anything else, at /repo with the environment set
set -e
REPO=$(cd "$(dirname "$0")/.." && pwd -P)
NAME="${HAKIOS_CTR:-hakios-u880-build}"
[ "$(docker inspect -f '{{.State.Running}}' "$NAME" 2>/dev/null)" = true ] || "$REPO/docker/run.sh"
# (the environment of docker/env.sh is sourced inside; IPSW, SECS, BOOT_ARGS and SHARE are passed on from the host's when set)
inside() { docker exec -u "$(id -u):$(id -g)" -e IPSW -e IOS -e SECS -e BOOT_ARGS -e SHARE "$NAME" bash -c "source /repo/docker/env.sh; $*"; }
case "${1:-kernel}" in
kernel)
	inside '[ -f build/hakios-xnu-kernel/Makefile ] || kernel/apply.sh'
	# the tree's order (Documentation/building.md): the kernel first -- XNU assembled and patched, its dependencies, a
	# kernel without the radio --, then the radio's object, which needs the headers the first step exports, then the kernel
	# again, which links the object when it is there
	inside 'cd build/hakios-xnu-kernel && kernel/build.sh -j${JOBS:-$(nproc)} && { [ -s ../xnu-12377-hakios-deps/build/ath11k/out/ath11k.o ] || /repo/docker/lx-until.sh; } && kernel/build.sh -j${JOBS:-$(nproc)}'
	K=build/xnu-12377-hakios/BUILD/obj/mach.development.bcm2837
	[ -s "$REPO/$K" ] && ls -la "$REPO/$K" && sha256sum "$REPO/$K" | cut -c1-16
	;;
loader)
	inside 'cd build/hakios-xnu-kernel && arch/arm64/boot/build.sh && ls -la arch/arm64/boot/loader.efi'
	;;
check)
	inside 'cd build/hakios-xnu-kernel && make check'
	;;
image)
	shift
	inside '[ -f build/hakios-xnu-kernel/Makefile ] || kernel/apply.sh; tools/ios-build.sh "$@"' "$@"
	;;
gpu)
	shift
	inside '[ -f build/hakios-xnu-kernel/Makefile ] || kernel/apply.sh; tools/gpu/build.sh "$@"' "$@"
	;;
run)
	shift
	inside "$*"
	;;
*) echo "build.sh: no such command: $1 (kernel|loader|check|image|gpu|run CMD)" >&2; exit 2 ;;
esac
