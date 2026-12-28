#!/bin/bash
# tools/gpu/native-metal/build.sh [STEP...] -- NativeMetal for the tablet's Adreno 732, in the build container
# (docker/build.sh gpu native [STEP...]), after the kernel is built (the cross compiler xnu-clang, XNUDEPS: source
# darwin/userland/env.sh as tools/gpu/build.sh does) and the step `libraries' of tools/ios-build.sh (IOS=).
#
# NativeMetal (github.com/UniXNU/NativeMetal, BSD-2-Clause-Patent) is UniXNU's native Metal driver for the Adreno: Apple's
# Metal -> its Objective-C++ frontend -> Apple's AIR compiled straight to the Adreno's shaders (AIR -> Mesa NIR -> IR3) ->
# its own PM4 command streams -> a kernel. No Vulkan, no Turnip, no metal2vulkan: the road the GPU is on today
# (tools/gpu/build.sh) translated through all three, and metal2vulkan cost 0.7 s of processor time in every 5 s of the
# window server (measured on the tablet). The kernel it was written for is UniXNU's; ours speaks Linux msm's requests
# through HakiosGPU (drivers/iokit/BoardGPU.cpp), so between the two is a small crate of the port's own that answers
# NativeMetal's 21 kernel calls on it (rust/backend-hakios-adreno7, overlay/), and the numbers that are the Adreno 732's
# and not the 740's (its GMEM is half, it has three CCUs) are the port's patch too (patches/0002). One line is said
# when a device is not made, with what the transport remembers (patches/0004); each step of the making says so in a
# diagnostic bundle (NM_V2_HAKIOS_DIAG=1, below).
#
#   fetch     NativeMetal at NM_PIN (that revision alone: from a mirror of it under $G/mirrors/, else from GitHub), the
#             port's patches on it (patches/), the port's files over it (overlay/); Mesa at the commit NativeMetal pins
#             (manifests/mesa_pin.json: 26.2.0-devel) as one archive of that revision from the pin's own mirror, proven by
#             git's tree of the commit (MESA_TREE), with UniXNU's recorded Mesa patches
#   rust      the Rust side for aarch64-apple-ios (Rust 1.98 or later, the target aarch64-apple-ios: as tools/gpu/build.sh
#             finds it), with the port's transport (cargo feature hakios-adreno7): build/gpu/native-metal/out/libnative_metal_v2_ffi.a
#   mesa      Mesa's compiler for iOS arm64: the 14 archives NativeMetal links, with the port's compiler (clang 20, the
#             iPhoneOS 16.5 SDK; UniXNU's flags otherwise): needs meson >= 1.4, ninja, glslangValidator >= 12.2, bison, flex
#   cpp       cpp/pm4-a740, cpp/compiler-shim and cpp/air-to-nir for iOS arm64 against them
#   bundle    NativeAdrenoMetal.bundle: the frontend, with what the 16.5 SDK has not of Metal's newer declarations
#             (overlay/objc/hakios-metal-sdk-compat.h) forced in, linked with all the above -- arm64, ld64, chained fixups,
#             the header named arm64e, pac_strip, ldid, as the HakiosMetal plug-in is (tools/gpu/build.sh, `metal') --
#             into $OBJ/NativeAdrenoMetal.bundle. The images: darwin/tools/mkimage26.py copies it, when it was built, onto
#             the system volume itself, as /System/Library/Extensions/NativeAdrenoMetal.bundle, where Metal opens it (the
#             small image has no room for both plug-ins: with them its payload was 68760840 bytes, and the loader takes
#             66060288 over USB); the kernel's boot-args metal=1 metal_plugin=NativeAdrenoMetal send Metal to it. With
#             NM_V2_HAKIOS_DIAG=1 in the environment the frontend is the diagnostic one (patches/0004): each step of -initWithAcceleratorPort:
#             says on stderr what it answered -- the marker and its paths, the kernel's answers, the class, the
#             instance's size --, for a tablet that is handed no device. It is put where the plain one is.
#   test      (asked for by name) on the build machine, with no GPU: the port's Rust tests (the translation against a model of
#             the kernel, and upstream's backend over it), upstream's C++ tests and the Adreno 732's
#   nmtest     (asked for by name: no test tool in an image by default) nmtest: the first pixels, in one process
#             (nmtest/nmtest.m) -- the Adreno 732 drawing through NativeMetal step by step through Metal's public API: a
#             device, a buffer and the GPU's copy of it (the first submission), a clear, a compute kernel and a triangle from
#             source (the compiler at run time), and with --frame a frame at the panel's size put on the panel the port's
#             own way -- each step said on stderr. $OBJ/nmtest, and NMTEST_OUT (default $IOS/extra/bin: where the local
#             test images take /hakios/bin from)
#
#   tools/gpu/native-metal/build.sh              fetch rust mesa cpp bundle
#
# What is the port's own is here: patches/ (on UniXNU's source, at its pin), overlay/ (new files), this script; what is
# taken from elsewhere is at the revision and the proof named below, fetched where the build is.
#
# The sources (2026-12-23), each named by the environment -- for a mirror, or for a build without a network -- and what is
# seeded under $G is taken before the network is asked; nothing is trusted past its check:
#   NM_URL       NativeMetal's repository. The default is a mirror of it seeded as $G/mirrors/NativeMetal.git (a bare
#                repository with NM_PIN: `git clone --bare <a clone at NM_PIN> $G/mirrors/NativeMetal.git`), when there is
#                one; else GitHub. From wherever it comes, a tree not at NM_PIN is refused.
#   MESA_URL     the archive of Mesa at MESA_PIN, by default the pin's own mirror. $G/mesa/mesa-$MESA_PIN.tar.gz, seeded
#                or downloaded by an earlier run, is not asked for again; it stays after it is unpacked.
#   UNIXNU_RAW   the base of UniXNU's raw files at UNIXNU_PIN. A file that $G/mesa-patches/ holds, not empty
#                (adreno-compiler-inputs.json and each of the patches it lists), is not asked for again.
# The Rust step needs no network: the workspace has no crate outside it. So a host without a network is brought to build
# by seeding the mirror, the archive and the patches under $G (from any download of them: each is proven here, or refused)
# before the first fetch.
set -eo pipefail
HERE=$(cd "$(dirname "$(readlink -f "$0")")" && pwd -P)
REPO=$(cd "$HERE/../../.." && pwd -P)
TREE=$REPO/build/hakios-xnu-kernel
G=$REPO/build/gpu/native-metal
IOS=${IOS:-$("$REPO/tools/ios-build.sh" --dir)}
export IOS
# shellcheck source=../../build/hakios-xnu-kernel/darwin/userland/env.sh
source "$TREE/darwin/userland/env.sh"          # XNUDEPS, xnu-clang, OBJ=$IOS/obj, the SDK, ld64, ldid, pac_strip

NM_PIN=7b8620cbd28a257d87d67d1ce3298dd4ad7f8911
NM_PATCHES="0001-hakios-adreno7-transport.patch 0002-adreno-732-profile.patch 0003-hakios-iosurface-note-and-publish-marker.patch 0004-hakios-init-diagnostics.patch 0005-hakios-fastsync-opt-in-and-cache-contract.patch 0006-hakios-ir3-disk-cache.patch 0007-hakios-air-pipeline-cache-kept.patch 0008-hakios-ycbcr-converted-copy.patch 0009-hakios-ir3-ei-cache-tags.patch"
# Mesa as NativeMetal pins it (manifests/mesa_pin.json and UniXNU's scripts/data/adreno-compiler-inputs.json), and the
# patches UniXNU records for it (patches/mesa/* of UniXNU at UNIXNU_PIN: its scripts/build-native-metal-plugin.py applies
# them all). The archive is of that revision alone, from the mirror the pin names: gitlab.freedesktop.org is not reached
# from here, and the GitHub mirror mesa3d/mesa has not the revision (2026-12-23).
MESA_PIN=85fda3b36405bcaea8bffc64aa4f2651dc90770d    # 26.2.0-devel, 2026-06-30
UNIXNU_PIN=24d4779e28a6536f18d42bdcb1ea5ce8f5a09009
# What proves Mesa is git's tree of that commit -- which the mirror names with the commit itself
# (chromium.googlesource.com/external/gitlab.freedesktop.org/mesa/mesa/+/MESA_PIN?format=JSON: "tree"), and which the
# archive unpacks to, file for file (git add -A -f: 12742 entries, the ten symlinks and the 37 files that Mesa's
# .gitignore would hide among them). The archive's own sum proves nothing: the mirror writes it as it is asked for, and
# three downloads of 2026-12-23 gave three (121,396,042 B, d3441986...; 121,394,887 B, 2bdec34b...; 121,398,311 B) for
# that one tree. So the archive is proven by what it unpacks to, and a tree that is under $G/mesa/mesa already (of an
# earlier run, or seeded) by its HEAD's tree: one check for both.
MESA_TREE=b72ff1eb2138026ed6aba524770899faabf7d7c8
# The sources, as the header says; the environment may name each otherwise.
NM_URL=${NM_URL:-$( [ -d "$G/mirrors/NativeMetal.git" ] && echo "$G/mirrors/NativeMetal.git" || echo https://github.com/UniXNU/NativeMetal.git )}
MESA_URL=${MESA_URL:-https://chromium.googlesource.com/external/gitlab.freedesktop.org/mesa/mesa/+archive/$MESA_PIN.tar.gz}
UNIXNU_RAW=${UNIXNU_RAW:-https://raw.githubusercontent.com/UniXNU/UniXNU/$UNIXNU_PIN/}
# the compiler archives NativeMetal links (UniXNU's build-native-metal-plugin.py, MESA_COMPILER_ARCHIVES)
MESA_ARCHIVES="src/freedreno/ir3/libfreedreno_ir3.a src/freedreno/isa/libir3encode.a src/freedreno/isa/libir3decode.a \
src/freedreno/common/libfreedreno_common.a src/freedreno/fdl/libfreedreno_layout.a src/compiler/spirv/libvtn.a \
src/compiler/nir/libnir.a src/compiler/libcompiler.a src/compiler/isaspec/libisaspec.a src/util/libmesa_util.a \
src/c11/impl/libmesa_util_c11.a src/util/libmesa_util_simd.a src/util/blake3/libblake3.a src/util/libxmlconfig.a"

retry() { # what to do, up to four times: the network ends connections at times
	local try
	for try in 1 2 3 4; do "$@" && return 0; sleep 3; done
	return 1
}

overlay_stamp() { # what the port lays over NativeMetal, as one sum: the revision, the patches, the overlay's files
	# shellcheck disable=SC2086  ($NM_PATCHES: several words)
	{ echo "$NM_PIN"; cat $HERE/patches/000[123456789]-*.patch; cd "$HERE/overlay" && find . -type f | sort | xargs cat; } | sha256sum | cut -d' ' -f1
}

overlay() { # the port's files over the tree: the crates beside upstream's, the rest at their paths
	local f dest
	(cd "$HERE/overlay/rust" && find . -type f) | while read -r f; do mkdir -p "$N/rust/$(dirname "$f")"; cp "$HERE/overlay/rust/$f" "$N/rust/$f"; done
	[ -d "$HERE/overlay/tree" ] || return 0
	(cd "$HERE/overlay/tree" && find . -type f) | while read -r f; do mkdir -p "$N/$(dirname "$f")"; cp "$HERE/overlay/tree/$f" "$N/$f"; done
	dest=objc/NativeAdrenoMetalV2
	[ -d "$HERE/overlay/objc" ] || return 0
	(cd "$HERE/overlay/objc" && find . -type f) | while read -r f; do mkdir -p "$N/$dest/$(dirname "$f")"; cp "$HERE/overlay/objc/$f" "$N/$dest/$f"; done
}

rust_toolchain() { # rustup's toolchain that has the target aarch64-apple-ios (stable, 1.98 or later), as tools/gpu/build.sh
	# finds it -- its cargo is named directly, not rustup's proxy (which wants RUSTUP_HOME writable, root's in the
	# container; and docker/env.sh's PATH has no cargo at all, 2026-12-23); CARGO= names another, a toolchain of one's own
	if [ -n "${CARGO:-}" ]; then
		echo "$CARGO"
		return 0
	fi
	local d
	for d in ${RUSTUP_HOME:-/usr/local/rustup}/toolchains/*/bin; do
		if [ -d "${d%/bin}/lib/rustlib/aarch64-apple-ios" ]; then
			echo "$d/cargo"       # (the directory is …/bin: its cargo is in it -- "…/cargo" of the directory above is nothing, as the port's container said, 2026-12-23)
			return 0
		fi
	done
	return 1
}

fetch_sources() { # the step `fetch': NativeMetal at its pin with the port's patches and overlay under $G/NativeMetal,
	             # UniXNU's list and patches, Mesa at its pin: all proven as each is taken (a step that needs the tree asks for
	             # it first through need_sources, so that a change under patches/ or overlay/ is never built stale)
	echo "== NativeMetal $NM_PIN and Mesa $MESA_PIN, begun $(date '+%T')"
	N=$G/NativeMetal
	mkdir -p "$G" "$G/out"
	stamp=$(overlay_stamp)
	state="as it was"
	if [ ! -d "$N/.git" ] || [ "$(git -C "$N" rev-parse HEAD)" != "$NM_PIN" ] || [ "$(cat "$N/.hakios-patches" 2>/dev/null)" != "$stamp" ]; then
		state="made again"
		rm -rf "$N"
		mkdir -p "$N"
		# (a repository of its own first: of a directory that is not one, git -C asks the repository around it, and would fetch
		# into it and check a foreign tree out over its working tree -- as it nearly did over this repository's, 2026-12-23)
		git -C "$N" init -q
		retry git -C "$N" fetch -q --depth 1 "$NM_URL" "$NM_PIN" || { echo "native-metal/build.sh: NativeMetal $NM_PIN did not come from $NM_URL" >&2; exit 1; }
		git -C "$N" checkout -q FETCH_HEAD
		# from wherever it came: the tree is NM_PIN's, or it is not taken
		[ "$(git -C "$N" rev-parse HEAD)" = "$NM_PIN" ] || { echo "native-metal/build.sh: $NM_URL gave $(git -C "$N" rev-parse HEAD), not NativeMetal $NM_PIN: refused" >&2; exit 1; }
		for p in $NM_PATCHES; do
			git -C "$N" apply --whitespace=nowarn "$HERE/patches/$p" || { echo "native-metal/build.sh: $p does not apply to NativeMetal $NM_PIN" >&2; exit 1; }
		done
		# the port's files over the tree: the crates beside upstream's, the rest at their paths
		overlay
		echo "$stamp" > "$N/.hakios-patches"
	fi
	echo "   NativeMetal: $state: $(git -C "$N" rev-parse --short HEAD) + $(echo $NM_PATCHES | wc -w) patches + overlay ($(cd "$HERE/overlay" && find . -type f | wc -l) files), from $NM_URL, done $(date '+%T')"
	# UniXNU's list of Mesa patches, and each of the patches it lists: one that is under $G/mesa-patches already, not
	# empty, is not asked for again (one seeded there is taken as one downloaded: what it is, is UNIXNU_RAW's to say, and
	# the mesa step's `git apply` is the last word)
	mkdir -p "$G/mesa-patches"
	J=$G/mesa-patches/adreno-compiler-inputs.json
	if [ ! -s "$J" ]; then
		retry curl -fsSL --max-time 120 -o "$J.part" "$UNIXNU_RAW/scripts/data/adreno-compiler-inputs.json" || { echo "native-metal/build.sh: UniXNU's adreno-compiler-inputs.json did not come from $UNIXNU_RAW" >&2; rm -f "$J.part"; exit 1; }
		mv "$J.part" "$J"
	fi
	for p in $(python3 -c "import json,sys; [print(x) for x in json.load(open(sys.argv[1]))['patches']]" "$J"); do
		f=$G/mesa-patches/$(basename "$p")
		if [ ! -s "$f" ]; then
			retry curl -fsSL --max-time 120 -o "$f.part" "$UNIXNU_RAW/$p" || { echo "native-metal/build.sh: UniXNU's $p did not come from $UNIXNU_RAW" >&2; rm -f "$f.part"; exit 1; }
			mv "$f.part" "$f"
		fi
	done
	M=$G/mesa/mesa
	A=$G/mesa/mesa-$MESA_PIN.tar.gz
	if [ ! -d "$M/.git" ] || [ "$(cat "$M/.hakios-pin" 2>/dev/null)" != "$MESA_PIN $UNIXNU_PIN" ] || [ "$(git -C "$M" rev-parse 'HEAD^{tree}')" != "$MESA_TREE" ]; then
		# the tree is made again, from the archive: the one that is there (seeded, or of an earlier run), else downloaded --
		# in one go: the mirror writes the archive as it is asked for and answers no byte range, so there is nothing to resume;
		# it is kept after unpacking, that a tree made again never needs the network for it
		mkdir -p "$G/mesa"
		if [ ! -s "$A" ]; then
			retry curl -fSL --speed-limit 1000 --speed-time 300 -o "$A.part" "$MESA_URL" || { echo "native-metal/build.sh: Mesa $MESA_PIN's archive did not come from $MESA_URL" >&2; rm -f "$A.part"; exit 1; }
			mv "$A.part" "$A"
		fi
		rm -rf "$M" && mkdir -p "$M"
		tar xzf "$A" -C "$M" || { echo "native-metal/build.sh: $A is no gzip archive of a tree: removed" >&2; rm -rf "$M" "$A"; exit 1; }
		(cd "$M" && git init -q && git add -A -f >/dev/null 2>&1 && git -c user.name=hakios-u880 -c user.email=hakios@invalid commit -q -m "Mesa $MESA_PIN") || { echo "native-metal/build.sh: $A did not make a repository of its tree" >&2; rm -rf "$M" "$A"; exit 1; }
		# the proof (MESA_TREE, above): git's tree of what the archive unpacked to is the commit's own
		[ "$(git -C "$M" rev-parse 'HEAD^{tree}')" = "$MESA_TREE" ] || { echo "native-metal/build.sh: $A unpacks to git's tree $(git -C "$M" rev-parse 'HEAD^{tree}'), not MESA_TREE ($MESA_TREE), the tree of Mesa $MESA_PIN: refused" >&2; rm -rf "$M" "$A"; exit 1; }
		# Turnip's darwin kernel backend includes NativeAdrenoABI.h from this directory; nothing of the compiler does
		mkdir -p "$G/mesa/adreno740-abi"
		printf '/* a stand-in: the compiler archives include nothing of it (tu_knl_darwin.cc does) */\n' > "$G/mesa/adreno740-abi/NativeAdrenoABI.h"
		echo "$MESA_PIN $UNIXNU_PIN" > "$M/.hakios-pin"
	fi
	echo "   Mesa: $(cat "$M/VERSION") at $MESA_PIN (git's tree $(git -C "$M" rev-parse --short 'HEAD^{tree}'): MESA_TREE) with $(ls "$G/mesa-patches"/*.patch | wc -l) of UniXNU's patches beside it, done $(date '+%T')"
}

need_sources() { # the tree as the overlay says it is now: made again first when it is not (2026-12-23: `bundle' alone
	# said "as it was made, and left alone" after a change under overlay/: the stamp it kept was the fetch step's,
	# and the fetch step had not run)
	[ -d "$G/NativeMetal/.git" ] && [ "$(cat "$G/NativeMetal/.hakios-patches" 2>/dev/null)" = "$(overlay_stamp)" ] || fetch_sources
}

for step in ${*:-fetch rust mesa cpp bundle}; do
	case $step in
	fetch)
		fetch_sources
		;;
	rust)
		echo "== the Rust side (aarch64-apple-ios), begun $(date '+%T')"
		N=$G/NativeMetal
		need_sources
		[ -f "$N/Cargo.toml" ] || { echo "native-metal/build.sh: no NativeMetal under $G: the step fetch first" >&2; exit 1; }
		# the toolchain by rust_toolchain (above); the registry is this build's own -- and nothing is ever fetched into
		# it: the workspace has no crate outside it (Cargo.lock names no source)
		TC=$(rust_toolchain) || true
		[ -x "$TC" ] || { echo "native-metal/build.sh: no cargo (rustup's stable, 1.98 or later, with the target aarch64-apple-ios; or CARGO=, a toolchain of one's own)" >&2; exit 1; }
		export CARGO_HOME=$G/cargo-home PATH="$(dirname "$TC"):$PATH"
		mkdir -p "$CARGO_HOME"
		SDKROOT="$SDK" IPHONEOS_DEPLOYMENT_TARGET=16.0 \
			cargo build --release --manifest-path "$N/Cargo.toml" --target aarch64-apple-ios --target-dir "$G/target" \
				-p native-metal-v2-ffi --features hakios-adreno7 > "$G/out/cargo.log" 2>&1 || { tail -40 "$G/out/cargo.log" >&2; exit 1; }
		cp "$G/target/aarch64-apple-ios/release/libnative_metal_v2_ffi.a" "$G/out/"
		echo "   libnative_metal_v2_ffi.a ($(stat -c %s "$G/out/libnative_metal_v2_ffi.a") bytes), done $(date '+%T')"
		;;
	mesa)
		echo "== Mesa's compiler for iOS arm64, begun $(date '+%T')"
		M=$G/mesa/mesa; MB=$G/mesa/build-ios
		[ -f "$M/VERSION" ] || { echo "native-metal/build.sh: no Mesa under $G: the step fetch first" >&2; exit 1; }
		[ -d "$M/.git" ] || { echo "native-metal/build.sh: $M is no repository of its own (git -C of it would ask this repository's): the step fetch first" >&2; exit 1; }
		command -v glslangValidator >/dev/null || { echo "native-metal/build.sh: no glslangValidator >= 12.2 (the package glslang-tools)" >&2; exit 1; }
		# ...and the port's own on the compiler after them (patches/mesa/*.patch).  Both sets once, as their stamps say; a set of
		# the port's other than the one applied (a patch added or changed): the tree back to the pin first, .hakios-pin kept,
		# and both applied again.  (2026-12-26: the first of them says a compile that took a while, and where its time went.)
		port_stamp=$(cat "$HERE"/patches/mesa/*.patch | sha256sum | cut -d' ' -f1)
		if [ ! -f "$M/.hakios-patched" ] || [ "$(cat "$M/.hakios-patched-port" 2>/dev/null)" != "$port_stamp" ]; then
			git -C "$M" reset -q --hard HEAD && git -C "$M" clean -qfd -e .hakios-pin
			for p in $(python3 -c "import json,sys; [print(x) for x in json.load(open(sys.argv[1]))['patches']]" "$G/mesa-patches/adreno-compiler-inputs.json"); do
				git -C "$M" apply --whitespace=nowarn "$G/mesa-patches/$(basename "$p")" || { echo "native-metal/build.sh: $(basename "$p") does not apply to Mesa $MESA_PIN" >&2; exit 1; }
			done
			for p in "$HERE"/patches/mesa/*.patch; do
				git -C "$M" apply --whitespace=nowarn "$p" || { echo "native-metal/build.sh: $(basename "$p") does not apply to Mesa $MESA_PIN as UniXNU's patches leave it" >&2; exit 1; }
			done
			date > "$M/.hakios-patched"
			echo "$port_stamp" > "$M/.hakios-patched-port"
		fi
		# the Python modules of the build (mako, pyyaml, packaging): the compiler step's venv; a private one where there is
		# none -- as tools/gpu/build.sh. meson itself is the container's (docker/Dockerfile: 1.12.1 by pip; Mesa 26.2
		# wants 1.4). Turnip is configured as UniXNU configures it (the options of its build-turnip-darwin.py) -- which is
		# what makes Mesa build ir3 at all: with no Vulkan driver there is no such target -- and only the compiler's
		# archives are built from it. Its appleframeworks dependency (-framework IOKit ...) is probed by the cross compiler
		# (meson's AppleFrameworks.links), so it needs nothing of the build machine. HAVE_STRUCT_TIMESPEC / HAVE_TIMESPEC_GET:
		# as UniXNU's compile lines define them for its compiler; with -std=c11 the SDK's headers show no struct timespec,
		# and Mesa's src/c11/time.h would define its own over the SDK's. (2026-12-23, tested: with xnu-clang and with the
		# container's clang, 425 objects in the 14 archives, all Mach-O arm64.)
		VENV=$XNUDEPS/build/mesa/venv
		if [ ! -x $VENV/bin/python3 ]; then
			VENV=$G/mesa-venv
			[ -x $VENV/bin/python3 ] || { python3 -m venv $VENV; $VENV/bin/pip -q install mako pyyaml packaging; }
		fi
		export PATH=$VENV/bin:$PATH
		# every argument one element of a list (one quoted string of several would be one argument to meson)
		cat > "$G/mesa/cross-ios.ini" <<INI
[binaries]
c = ['${XNUDEPS}/host/bin/xnu-clang', '-arch', 'arm64', '-isysroot', '$SDK', '-D_DARWIN_C_SOURCE', '-DHAVE_STRUCT_TIMESPEC=1', '-DHAVE_TIMESPEC_GET=1']
cpp = ['${XNUDEPS}/host/bin/xnu-clang++', '-arch', 'arm64', '-isysroot', '$SDK', '-D_DARWIN_C_SOURCE', '-DHAVE_STRUCT_TIMESPEC=1', '-DHAVE_TIMESPEC_GET=1', '-fuse-cxa-atexit']
objc = ['${XNUDEPS}/host/bin/xnu-clang', '-arch', 'arm64', '-isysroot', '$SDK', '-D_DARWIN_C_SOURCE', '-DHAVE_STRUCT_TIMESPEC=1', '-DHAVE_TIMESPEC_GET=1']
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
		# (Mesa's disk cache of compiled variants is built -- shader-cache: in libmesa_util, and ir3's use of it --, and the plug-in
		# gives each of its compilers one (patch 0006): a pipeline compiled at a boot is not compiled again at the next.  zlib, which
		# it compresses with, is the SDK's own: meson finds it without a pkg-config.  2026-12-26.)  The options as one sum
		# ($G/mesa/.hakios-options): a tree configured with others is made again from nothing, as one never configured was.
		MESON_OPTIONS=(-Dgallium-drivers= -Dvulkan-drivers=freedreno -Dfreedreno-kmds=darwin -Dtu-darwin-abi-dir="$G/mesa/adreno740-abi"
			-Dplatforms= -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled
			-Dllvm=disabled -Dshared-glapi=disabled -Dxmlconfig=disabled -Dshader-cache=enabled -Dtools= -Dbuild-tests=false
			-Dvideo-codecs= -Dvulkan-layers= -Dlibunwind=disabled -Dlmsensors=disabled -Dvalgrind=disabled -Dexpat=disabled
			-Dzstd=disabled -Dbuildtype=release -Db_ndebug=true)
		options=$(printf '%s\n' "${MESON_OPTIONS[@]}" | sha256sum | cut -d' ' -f1)
		if [ ! -f "$MB/build.ninja" ] || [ "$(cat "$G/mesa/.hakios-options" 2>/dev/null)" != "$options" ]; then
			rm -rf "$MB"
			meson setup "$MB" "$M" --cross-file "$G/mesa/cross-ios.ini" --wrap-mode=nodownload "${MESON_OPTIONS[@]}" \
				> "$G/out/mesa-setup.log" 2>&1 || { tail -30 "$G/out/mesa-setup.log" >&2; exit 1; }
			echo "$options" > "$G/mesa/.hakios-options"
		fi
		ninja -C "$MB" -j"$(nproc)" $MESA_ARCHIVES > "$G/out/mesa-ninja.log" 2>&1 || { tail -30 "$G/out/mesa-ninja.log" >&2; exit 1; }
		mkdir -p "$G/out/mesa"
		# each archive, and that every object in it is Mach-O arm64 (macho-symbols.py --arm64): a cross file meson does not
		# take makes it use the build machine's compiler instead, which ends in x86-64 ELF archives that look built
		# (2026-12-23)
		for a in $MESA_ARCHIVES; do
			cp "$MB/$a" "$G/out/mesa/"
			python3 "$HERE/macho-symbols.py" --arm64 "$MB/$a" | sed 's/^/   /' || exit 1
		done
		(cd "$G/out/mesa" && sha256sum *.a) > "$G/out/mesa.sha256"
		echo "   $(echo $MESA_ARCHIVES | wc -w) archives of $(cat "$M/VERSION") in $G/out/mesa ($(du -sh "$G/out/mesa" | cut -f1)), done $(date '+%T')"
		;;
	cpp)
		echo "== pm4-a740, compiler-shim and air-to-nir for iOS arm64, begun $(date '+%T')"
		N=$G/NativeMetal
		need_sources
		[ -d "$G/out/mesa" ] || { echo "native-metal/build.sh: no Mesa archives under $G/out/mesa: the step mesa first" >&2; exit 1; }
		O=$G/out/cpp; rm -rf "$O"; mkdir -p "$O"
		M=$G/mesa/mesa; MB=$G/mesa/build-ios
		# UniXNU's compile lines for its bundle (build-native-metal-plugin.py: release, -Werror), for arm64 with the 16.5 SDK;
		# clang 20's -Wextra warns of the designated initializers of the generated register headers that leave a field out
		# (they are zero, by design), which UniXNU's clang does not: that warning is off
		CXX="${XNUDEPS}/host/bin/xnu-clang++ -arch arm64 -isysroot $SDK -O3 -DNDEBUG -fno-exceptions -fno-cxx-exceptions -fno-unwind-tables
			-fno-asynchronous-unwind-tables -fno-rtti -fno-stack-protector -fvisibility-inlines-hidden"
		CC="${XNUDEPS}/host/bin/xnu-clang -arch arm64 -isysroot $SDK -O3 -DNDEBUG -fno-exceptions -fno-unwind-tables -fno-asynchronous-unwind-tables"
		LATE="-Wno-missing-designated-field-initializers -Wno-missing-field-initializers"
		DEF="-DHAVE_FUNC_ATTRIBUTE_PACKED=1 -DUTIL_ARCH_LITTLE_ENDIAN=1 -DUTIL_ARCH_BIG_ENDIAN=0 -DHAVE_PTHREAD=1 -DHAVE_TIMESPEC_GET=1 -DHAVE_STRUCT_TIMESPEC=1"
		MINC="-isystem $M/include -isystem $M/src -isystem $M/src/compiler -isystem $M/src/compiler/nir -isystem $M/src/compiler/spirv
			-isystem $M/src/freedreno -isystem $M/src/freedreno/common -isystem $M/src/freedreno/ir3 -isystem $MB/src -isystem $MB/src/compiler
			-isystem $MB/src/compiler/nir -isystem $MB/src/compiler/spirv -isystem $MB/src/freedreno/ir3 -isystem $MB/src/freedreno/isa"
		mkdir -p "$O/pm4" "$O/air" "$O/shim"
		# shellcheck disable=SC2086  (several words each)
		for src in "$N"/cpp/pm4-a740/src/*.cpp; do
			$CXX -std=c++20 -Wall -Wextra -Werror -Wno-unused-parameter $LATE -I "$N/schema/include" -I "$N/cpp/pm4-a740/include" \
				-I "$N/cpp/pm4-a740/third_party/mesa-registers/generated" -I "$N/cpp/pm4-a740/third_party/mesa-registers" -c "$src" \
				-o "$O/pm4/$(basename "$src" .cpp).o" || exit 1
		done
		llvm-ar rcs "$G/out/libpm4_a740.a" "$O"/pm4/*.o
		for src in "$N"/cpp/air-to-nir/src/*.cpp; do
			$CXX -std=c++20 -Wall -Wextra -Werror -Wno-unused-parameter $LATE -DNM_AIR_HAS_MESA=1 $DEF -I "$N/schema/include" \
				-I "$N/cpp/air-to-nir/include" -I "$N/cpp/air-to-nir/src" $MINC -c "$src" -o "$O/air/$(basename "$src" .cpp).o" || exit 1
		done
		llvm-ar rcs "$G/out/libair_to_nir.a" "$O"/air/*.o
		# the shim: a .c is C11 and a .cpp is C++20, as UniXNU's script tells them apart (the shim at the pin is a .cpp)
		for src in "$N"/cpp/compiler-shim/src/*; do
			case "$src" in
			*.c) $CC -std=c11 -DNM_COMPILER_HAS_MESA=1 $DEF -I "$N/schema/include" -I "$N/cpp/compiler-shim/include" $MINC \
				-c "$src" -o "$O/shim/$(basename "$src" .c).o" || exit 1 ;;
			*.cpp) $CXX -std=c++20 $LATE -DNM_COMPILER_HAS_MESA=1 $DEF -I "$N/schema/include" -I "$N/cpp/compiler-shim/include" $MINC \
				-c "$src" -o "$O/shim/$(basename "$src" .cpp).o" || exit 1 ;;
			esac
		done
		llvm-ar rcs "$G/out/libcompiler_shim.a" "$O"/shim/*.o
		echo "   libpm4_a740.a ($(stat -c %s "$G/out/libpm4_a740.a") B), libair_to_nir.a ($(stat -c %s "$G/out/libair_to_nir.a") B), libcompiler_shim.a ($(stat -c %s "$G/out/libcompiler_shim.a") B), done $(date '+%T')"
		;;
	bundle)
		echo "== NativeAdrenoMetal.bundle (arm64), begun $(date '+%T')"
		N=$G/NativeMetal
		need_sources
		for f in "$G/out/libnative_metal_v2_ffi.a" "$G/out/libpm4_a740.a" "$G/out/libair_to_nir.a" "$G/out/libcompiler_shim.a"; do
			[ -f "$f" ] || { echo "native-metal/build.sh: no $(basename "$f") under $G/out: the steps rust, mesa, cpp first" >&2; exit 1; }
		done
		B="$OBJ/NativeAdrenoMetal.bundle"
		# NM_V2_HAKIOS_DIAG=1: the diagnostic frontend (patches/0004), over the same everything else
		DIAG=(); [ "${NM_V2_HAKIOS_DIAG:-0}" = 1 ] && DIAG=(-DNM_V2_HAKIOS_DIAG)
		# What a bundle is made of, as one sum: the frontend's tree (the fetch step's stamp of it), the libraries, the
		# plist, and which frontend -- plain or diagnostic. The bundle in $OBJ, made of the same and not replaced since
		# (its sum is kept too), is left as it is; anything else and it is linked again. So `build.sh bundle' with
		# nothing in the environment always ends with the plain one in $OBJ, where a diagnostic one stood or not
		# (2026-12-23: the tablet's runs take whichever is there).
		stamp=$( { cat "$N/.hakios-patches"; cat "$HERE/NativeAdrenoMetal.plist"; sha256sum "$G/out/libnative_metal_v2_ffi.a" \
			"$G/out/libpm4_a740.a" "$G/out/libcompiler_shim.a" "$G/out/libair_to_nir.a" "$G"/out/mesa/*.a; echo "diagnostic=${DIAG[*]:-0}"; } | sha256sum | cut -d' ' -f1)
		if [ -s "$B/NativeAdrenoMetal" ] && [ "$(cat "$G/out/bundle.stamp" 2>/dev/null)" = "$stamp" ] && \
		    [ "$(sha256sum < "$B/NativeAdrenoMetal" | cut -d' ' -f1)" = "$(cut -d' ' -f1 "$G/out/bundle.sha256" 2>/dev/null)" ]; then
			echo "   NativeAdrenoMetal.bundle: as it was made, the $(cat "$G/out/bundle.kind" 2>/dev/null) frontend, and left alone: $B ($(stat -c %s "$B/NativeAdrenoMetal") bytes), done $(date '+%T')"
			continue
		fi
		rm -rf "$B" "$B.new" && mkdir -p "$B.new"
		# the frontend: UniXNU's compile line for it (release, -fobjc-arc), with the port's compat header forced in, as
		# tools/gpu/build.sh forces ios16-compat.h into AdrenoMetal's frontend; then everything linked by ld64 with
		# chained fixups as the HakiosMetal plug-in is (its `metal' step).
		# What the frontend imports and the 16.5 SDK has not -- the class MTLFunctionReflection, iOS 17's (its .tbd has
		# the protocol only), which the compat header declares -- is left to dyld to find in the system's Metal, as the
		# port leaves the newer Metal functions of its bridge to it (darwin/userland/metal.sh: -Wl,-U,_native_bridge_metal_*).
		# After the link macho-symbols.py says these two and nothing else are wanted of the system beyond the SDK.
		NEWER=('_OBJC_CLASS_$_MTLFunctionReflection' '_OBJC_METACLASS_$_MTLFunctionReflection')
		LEFT=(); for s in "${NEWER[@]}"; do LEFT+=("-Wl,-U,$s"); done
		# shellcheck disable=SC2086  (several words each)
		xnu-clang -arch arm64 -isysroot "$SDK" -O2 -mios-version-min=16.0 --ld-path="$DARWIN_LD" -Wl,-fixup_chains -bundle \
			"${DIAG[@]}" -std=c++20 -fobjc-arc -DNDEBUG -Wno-everything -include "$HERE/overlay/objc/hakios-metal-sdk-compat.h" \
			-I "$N/objc/NativeAdrenoMetalV2" -I "$N/schema/include" -I "$N/cpp/air-to-nir/include" -I "$N/cpp/air-to-nir/src" \
			-I "$N/cpp/pm4-a740/include" -I "$N/cpp/pm4-a740/third_party/mesa-registers/generated" \
			-x objective-c++ "$N/objc/NativeAdrenoMetalV2/NativeAdrenoMetalV2.mm" -x none \
			"$G/out/libnative_metal_v2_ffi.a" "$G/out/libpm4_a740.a" "$G/out/libcompiler_shim.a" "$G/out/libair_to_nir.a" \
			$(for a in $MESA_ARCHIVES; do echo "$G/out/mesa/$(basename "$a")"; done) \
			"${LEFT[@]}" -Wl,-dead_strip -lobjc -lz -lc++ -framework Foundation -framework Metal -framework IOSurface \
			-framework IOKit -o "$B.new/NativeAdrenoMetal" || exit 1
		# what the bundle wants of the system beyond the SDK: the two above, and no third (a newer declaration the compat
		# header added that the system has not would be the tablet's to find at load: better here)
		python3 "$HERE/macho-symbols.py" "$B.new/NativeAdrenoMetal" --check "$SDK" > "$G/out/beyond-the-sdk.txt"
		if [ "$(sort "$G/out/beyond-the-sdk.txt" | tr '\n' ' ')" != "$(printf '%s\n' "${NEWER[@]}" | sort | tr '\n' ' ')" ]; then
			echo "native-metal/build.sh: the bundle wants of the system what the 16.5 SDK has not, beyond $(printf '%s ' "${NEWER[@]}"):" >&2
			cat "$G/out/beyond-the-sdk.txt" >&2; exit 1
		fi
		python3 "$HERE/macho-symbols.py" "$B.new/NativeAdrenoMetal" > "$G/out/bundle-symbols.txt"
		cp "$HERE/NativeAdrenoMetal.plist" "$B.new/Info.plist"
		# the marker the frontend looks for beside its bundle before it makes a device (NativeAdrenoMetalV2.mm,
		# nm_check_publish_marker: the port's patch lets it be in the bundle's own directory)
		: > "$B.new/NativeAdrenoMetal.publish"
		# cpusubtype: the pointer-authentication ABI's bits (0x80000002), by which iOS 26's dyld loads it into its arm64e
		# processes: what pac_strip then keeps, renaming the header (tools/gpu/build.sh)
		python3 - "$B.new/NativeAdrenoMetal" <<'PY'
import struct, sys
f = open(sys.argv[1], 'r+b'); h = f.read(12)
if struct.unpack('<III', h) == (0xfeedfacf, 0x0100000c, 0):
	f.seek(8); f.write(struct.pack('<I', 0x80000002))
PY
		pac_strip "$B.new/NativeAdrenoMetal"
		"$LDID" -Cadhoc -S "$B.new/NativeAdrenoMetal"
		rm -rf "$B" && mv "$B.new" "$B"
		# the frontend in the bundle is the one that was asked for: the diagnostic one says so in its strings, the plain
		# one has none of them; and what this bundle is made of is kept beside the libraries
		kind=plain; [ -n "${DIAG[*]}" ] && kind=diagnostic
		said=$(grep -a -c "hakios init: the bundle is loaded" "$B/NativeAdrenoMetal" || true)
		if { [ "$kind" = plain ] && [ "$said" != 0 ]; } || { [ "$kind" = diagnostic ] && [ "$said" = 0 ]; }; then
			echo "native-metal/build.sh: the bundle at $B does not hold the $kind frontend" >&2; exit 1
		fi
		echo "$stamp" > "$G/out/bundle.stamp"
		sha256sum < "$B/NativeAdrenoMetal" | cut -d' ' -f1 > "$G/out/bundle.sha256"
		echo "$kind" > "$G/out/bundle.kind"
		echo "   NativeAdrenoMetal.bundle (the $kind frontend$( [ "$kind" = diagnostic ] && echo ": NM_V2_HAKIOS_DIAG=1" )): $B ($(file -b "$B/NativeAdrenoMetal" | cut -c1-70), $(stat -c %s "$B/NativeAdrenoMetal") bytes), done $(date '+%T')"
		;;
	nmtest)
		echo "== nmtest (arm64), begun $(date '+%T')"
		# The port's own way of a tool of the image (ios26-ipad/build-nmprobe.sh): env.sh's $DYN -- xnu-clang for arm64e,
		# ld64 --, then the pointer authentication taken out of it (the tablet's cores have none) and the signature ad
		# hoc. nmtest asks Metal's public API alone: nothing of the compat header, nothing of NativeMetal's, nothing of
		# HakiosMetal's; only the kernel's GPU service for --frame's panel (IOKit, as metal_drv_test.m's --picture).
		[ -n "${DYN:-}" ] || DYN="xnu-clang -arch arm64e -isysroot $SDK -O1 -mios-version-min=16.0 --ld-path=$DARWIN_LD"
		rm -f "$OBJ/nmtest.new"
		# shellcheck disable=SC2086  ($DYN: several words)
		$DYN -fobjc-arc -Wall -framework Foundation -framework Metal -framework IOSurface -framework IOKit -lobjc \
			-o "$OBJ/nmtest.new" "$HERE/nmtest/nmtest.m" || exit 1
		pac_strip "$OBJ/nmtest.new"
		"$LDID" -Cadhoc -S "$OBJ/nmtest.new"
		mv -f "$OBJ/nmtest.new" "$OBJ/nmtest"
		# and where the local test images take /hakios/bin from
		OUT=${NMTEST_OUT:-$IOS/extra/bin}
		mkdir -p "$OUT" && cp "$OBJ/nmtest" "$OUT/nmtest"
		# nothing of what it wants of the system is beyond the 16.5 SDK's (an executable that imports what is not there
		# does not even start)
		python3 "$HERE/macho-symbols.py" "$OBJ/nmtest" --check "$SDK" > "$G/out/nmtest-beyond-the-sdk.txt"
		if [ -s "$G/out/nmtest-beyond-the-sdk.txt" ]; then
			echo "native-metal/build.sh: nmtest wants of the system what the 16.5 SDK has not:" >&2
			cat "$G/out/nmtest-beyond-the-sdk.txt" >&2; exit 1
		fi
		echo "   nmtest: $OBJ/nmtest ($(stat -c %s "$OBJ/nmtest") bytes) and $OUT/nmtest, done $(date '+%T')"
		;;
	test)
		echo "== the tests, on this machine (no GPU)"
		N=$G/NativeMetal
		need_sources
		TC=$(rust_toolchain) || true
		[ -x "$TC" ] || { echo "native-metal/build.sh: no cargo for the tests (rust_toolchain, above)" >&2; exit 1; }
		export CARGO_HOME=$G/cargo-home PATH="$(dirname "$TC"):$PATH"
		(cd "$N" && cargo test -p backend-hakios-adreno7 --features fake-kernel --target-dir "$G/target" 2>&1 | grep -E "^test result|FAILED|panicked") || exit 1
		(cd "$N" && cargo test -p hakios-adreno7-integration --target-dir "$G/target" 2>&1 | grep -E "^test result|FAILED|panicked") || exit 1
		(cd "$N" && NM_V2_DISABLE_PM4_RING=1 cargo test -p hakios-adreno7-integration --target-dir "$G/target" -- --ignored 2>&1 | grep -E "^test result|FAILED|panicked") || exit 1
		# upstream's C++ tests and the Adreno 732's, as tools/run_cpp_tests.py compiles them (ASan, UBSan)
		P="$N/cpp/pm4-a740"
		g++ -std=c++20 -Wall -Wextra -Wno-missing-field-initializers -Werror -fsanitize=address,undefined -fno-omit-frame-pointer \
			-I "$N/schema/include" -I "$P/include" -I "$P/third_party/mesa-registers/generated" "$P"/src/*.cpp "$P/tests/pm4_a740_test.cpp" \
			-o "$G/out/pm4_a740_test" && (cd "$G/out" && ./pm4_a740_test a.rd b.rd c.rd d.rd e.rd f.rd g.rd h.rd i.rd j.rd) || exit 1
		g++ -std=c++20 -Wall -Wextra -Wno-missing-field-initializers -Werror -fsanitize=address,undefined -fno-omit-frame-pointer \
			-I "$N/schema/include" -I "$P/include" -I "$P/third_party/mesa-registers/generated" "$P"/src/*.cpp "$P/tests/pm4_a732_profile_test.cpp" \
			-o "$G/out/pm4_a732_profile_test" && "$G/out/pm4_a732_profile_test" || exit 1
		echo "   upstream's C++ tests and the Adreno 732's: PASS"
		;;
	*) echo "native-metal/build.sh: no such step: $step (fetch | rust | mesa | cpp | bundle | nmtest | test)" >&2; exit 2 ;;
	esac
done
