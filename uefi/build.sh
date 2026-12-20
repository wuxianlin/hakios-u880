#!/bin/bash
# uefi/build.sh -- the tablet's UEFI in the build container (docker/run.sh makes it), after uefi/apply.sh; the three files a boot
# image is made of go to build/uefi/: SILICIUM_UEFI.fd, BootShim.bin (built once more with PAYLOAD_BASE: the shim that copies the
# payload on, 0xBFA00000), device-tree.dtb.  Mu-Silicium's own build (build_uefi.py, RELEASE, CLANGPDB).
set -e
REPO=$(cd "$(dirname "$0")/.." && pwd -P)
NAME="${HAKIOS_CTR:-hakios-u880-build}"
[ "$(docker inspect -f '{{.State.Running}}' "$NAME" 2>/dev/null)" = true ] || "$REPO/docker/run.sh"
docker exec -u "$(id -u):$(id -g)" "$NAME" bash -c '
	source /repo/docker/env.sh
	cd /repo/build/Mu-Silicium || { echo "build.sh: no tree: uefi/apply.sh first" >&2; exit 1; }
	[ -f Silicon/Silicium/SiliciumPkg/Library/BootManagerLib/XnuLoader.c ] || /repo/uefi/apply.sh
	# The tools of Mu as build_uefi.py fetches them (the external dependencies of stuart: BaseTools built, the binaries of the
	# crypto library): it does so on a tree without a Build/ directory, so the first time there is none
	[ -d venv ] || { rm -rf Build; python3 -m venv venv && venv/bin/pip -q install -r /repo/uefi/pip-requirements.txt; }
	# nasm is the one of the container, standing where stuart looks for one it installed: stuart would fetch mu_nasm as a NuGet
	# package, which wants Mono.  The state file names the version of the descriptor (BaseTools/Bin/nasm_ext_dep.yaml), the
	# directory the name of the host as stuart composes it (Linux-x86-64: os, arch, bit)
	N=Mu_Basecore/BaseTools/Bin/mu_nasm_extdep
	V=$(python3 -c "import json, sys; s = open(sys.argv[1]).read(); print(json.loads(s[s.index(\"{\"):])[\"version\"])" Mu_Basecore/BaseTools/Bin/nasm_ext_dep.yaml)
	mkdir -p "$N/Linux-x86-64" && echo "version: $V" > "$N/extdep_state.yaml"
	ln -sf /usr/bin/nasm "$N/Linux-x86-64/nasm"; ln -sf /usr/bin/ndisasm "$N/Linux-x86-64/ndisasm"
	export CLANGPDB_AARCH64_PREFIX=aarch64-linux-gnu- GCC_AARCH64_PREFIX=aarch64-linux-gnu-
	venv/bin/python build_uefi.py -d u880 -r RELEASE > /tmp/uefi-build.log 2>&1 || { tail -30 /tmp/uefi-build.log; exit 1; }
	grep -q "PROGRESS - Success" /tmp/uefi-build.log || { tail -8 /tmp/uefi-build.log; exit 1; }
	make -B -C BootShim REQUIRES_KERNEL_HEADER=1 FD_BASE=0xa7100000 FD_SIZE=0x300000 CFLAGS="--target=aarch64-linux-gnu -DPAYLOAD_BASE=0xBFA00000ULL" > /dev/null
	ls -la Build/u880Pkg/RELEASE_CLANGPDB/FV/SILICIUM_UEFI.fd BootShim/BootShim.bin'
mkdir -p "$REPO/build/uefi"
cp "$REPO/build/Mu-Silicium/Build/u880Pkg/RELEASE_CLANGPDB/FV/SILICIUM_UEFI.fd" "$REPO/build/Mu-Silicium/BootShim/BootShim.bin" "$REPO/build/uefi/"
cp "$REPO/uefi/overlay/Resources/DTBs/u880.dtb" "$REPO/build/uefi/device-tree.dtb"
ls -la "$REPO/build/uefi/" | awk 'NR > 3 {print "   " $5, $9}'
