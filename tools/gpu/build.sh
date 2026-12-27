#!/bin/bash
# tools/gpu/build.sh [STEP...] -- the user space of the GPU: Metal on the tablet's Adreno 732 over Vulkan, in the build
# container (docker/build.sh gpu [STEP...]), after the kernel is built (the cross compiler xnu-clang, XNUDEPS) and the
# step `libraries' of tools/ios-build.sh (IOS=).  What a boot with gpu=1 metal=1 metal_m2v=1 needs beside the kernel's
# driver (drivers/board/adreno7.c), which the repository did not build until 2026-12-21: three things, each of a source
# taken at a version named here, with the port's changes as patches beside it, and what comes out goes where the small
# image takes it from ($OBJ: root26-darwin.sh puts every library of it into /hakios/lib, and HakiosMetal.bundle).
#
#   compiler   components/metal/plugin/tools/mk-mesa.sh, the tree's own: Mesa 25.0.7's shader compiler (the AIR front end
#              and ir3, with the tree's patches) for arm64, into $XNUDEPS/build/mesa -- where the other steps take the
#              Python modules of a Mesa build (its venv) and the Vulkan headers the frontend is compiled against
#   turnip     Mesa 26.3.2's Vulkan driver for the Adreno, with the port's six Darwin patches (tools/gpu/mesa) and hakios-drm,
#              the stand-in for libdrm over the kernel's GPU service: $OBJ/libvulkan_freedreno.dylib
#   m2v        UniXNU's Metal on Vulkan: AdrenoMetal's frontend (the Metal objects) and its bridge to steelbrain's
#              metal2vulkan runtime (Rust), each at the commit named below with the port's patches (tools/gpu/m2v):
#              build/gpu/m2v/out/frontend.o and libadreno_metal_bridge.a
#   metal      the tree's Metal plug-in (components/metal/plugin: HakiosMetalCA.m over its driver and Mesa's compiler) in
#              arm64, the runtime's architecture, with those linked in -- darwin/userland/metal.sh's build without them
#              (the plug-in imports the five native_bridge_metal_* functions weakly): $OBJ/HakiosMetal
#
#   native    (asked for by name: not among the defaults) UniXNU's NativeMetal, native Metal for the Adreno -- AIR to
#              ir3 by Mesa, PM4 of its own, no Vulkan -- over the port's transport, in arm64: tools/gpu/native-metal/build.sh,
#              whose own steps are fetch rust mesa cpp bundle test: $OBJ/NativeAdrenoMetal.bundle, which a boot with
#              metal=1 metal_plugin=NativeAdrenoMetal loads instead of HakiosMetal
#
#   tools/gpu/build.sh              every step, in the order above: compiler turnip m2v metal
#   tools/gpu/build.sh native       NativeMetal's every step (one of its steps: tools/gpu/native-metal/build.sh STEP)
#
# Needs in the container what docker/Dockerfile has: meson, ninja, glslangValidator (Turnip's own shaders), llvm-ar,
# xnu-clang's install_name_tool, and Rust (rustup's stable, 1.98 or later) with its target aarch64-apple-ios.  The network:
# Mesa's release archive from archive.mesa3d.org, by its hash; the two repositories at their commits from GitHub; the
# crates of the bridge from crates.io, as the lockfile of metal2vulkan names them.
set -eo pipefail
# A file the build makes again at every run from what did not change (hakios-drm's files in Mesa's tree, the bridge's .air
# fixtures) is written only where it differs from the one there: ninja and cargo go by files' times, and a build tree put
# back from a cache (the CI's: .github/workflows/build.yml) then has nothing to make of it -- as a tree that was never
# away has not.
fresh() { if cmp -s "$1.new" "$1"; then rm "$1.new"; else mv -f "$1.new" "$1"; fi; }
REPO=$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd -P)
HERE=$REPO/tools/gpu
TREE=$REPO/build/hakios-xnu-kernel
IOS=${IOS:-$("$REPO/tools/ios-build.sh" --dir)}    # where the IPSW is unpacked (tools/ios-build.sh)
G=$REPO/build/gpu
[ -f "$TREE/Makefile" ] || { echo "gpu/build.sh: no tree at $TREE (kernel/apply.sh makes it)" >&2; exit 1; }
export IOS
# shellcheck source=../../build/hakios-xnu-kernel/darwin/userland/env.sh
source "$TREE/darwin/userland/env.sh"          # XNUDEPS, xnu-clang, OBJ=$IOS/obj, the SDK, ld64, ldid, pac_strip

MESA_VERSION=26.3.2
MESA_SHA256=a517285df253e605b5f5cb3ed600c2b2d44540e32ce46aa118d244bec89b103d
TURNIP_PATCHES="freedreno-darwin.patch turnip-darwin.patch turnip-fbgmem.patch turnip-utrace-file.patch \
ir3-round-default.patch ir3-ssbo-subdword.patch"
AM_PIN=243d63cf43305a85c8119b66b49cb7df4b30b019             # github.com/UniXNU/AdrenoMetal
M2V_PIN=624bab3918de5b978e1101517abca2b4fa426565            # github.com/steelbrain/metal2vulkan, branch development
AM_PATCHES="adrenometal-ios16.patch adrenometal-hakios-imageblock-size.patch adrenometal-hakios-buffer-iosurface.patch \
adrenometal-hakios-renderbox-family.patch adrenometal-hakios-heap-made.patch adrenometal-hakios-replaceregion-log.patch \
adrenometal-hakios-replaceregion-row.patch adrenometal-hakios-newfunction-pipelinelib.patch"
M2V_PATCHES="metal2vulkan-hakios.patch metal2vulkan-hakios-diag.patch metal2vulkan-hakios-imageblock-stride.patch \
metal2vulkan-hakios-private-resource-bits.patch"

for step in ${*:-compiler turnip m2v metal}; do
	case $step in
	compiler)
		echo "== the Metal plug-in's compiler (the tree's mk-mesa.sh, arm64)"
		mkdir -p "$G"
		export IOS_ARCH=arm64
		# (every time: it copies the front end in again and ninja rebuilds what changed)
		"$TREE/components/metal/plugin/tools/mk-mesa.sh" > "$G/mk-mesa-arm64.log" 2>&1 || {
			# (mk-mesa.sh keeps what its long steps say in files of its own -- meson's setup, ninja --, and its curl is silent: where
			# it fails there, its own log says nothing.  Said here too, from where nothing was built from nothing before: the CI
			# of 2026-12-27 ended this step with an empty log)
			for l in "$G/mk-mesa-arm64.log" "$XNUDEPS"/build/mesa/meson-setup-arm64.log "$XNUDEPS"/build/mesa/ninja-arm64.log; do
				[ -f "$l" ] || continue
				echo "--- $(basename "$l") ($(wc -l < "$l") lines), its last 40:" >&2
				tail -40 "$l" >&2
			done
			exit 1
		}
		;;
	turnip)
		echo "== Turnip (Mesa $MESA_VERSION), begun $(date '+%T')"
		B=$G/turnip
		mkdir -p "$B/out"
		cd "$B"
		# the sources are unpacked and patched again whenever a patch, or hakios-drm, changes
		STAMP=$( (cd "$HERE/mesa" && cat $TURNIP_PATCHES hakios-drm/*) | sha256sum | cut -d' ' -f1)
		if [ ! -d mesa-$MESA_VERSION ] || [ "$(cat mesa-$MESA_VERSION/.hakios-patches 2>/dev/null)" != "$STAMP" ]; then
			[ -f mesa-$MESA_VERSION.tar.xz ] ||
				curl -fsSL --retry 5 --retry-delay 10 -o mesa-$MESA_VERSION.tar.xz "https://archive.mesa3d.org/mesa-$MESA_VERSION.tar.xz"
			echo "$MESA_SHA256  mesa-$MESA_VERSION.tar.xz" | sha256sum -c --quiet
			rm -rf mesa-$MESA_VERSION build-turnip
			tar xJf mesa-$MESA_VERSION.tar.xz
			for p in $TURNIP_PATCHES; do
				patch -s -f --no-backup-if-mismatch -d mesa-$MESA_VERSION -p1 < "$HERE/mesa/$p" ||
					{ echo "gpu/build.sh: $p does not apply to Mesa $MESA_VERSION" >&2; exit 1; }
			done
			echo "$STAMP" > mesa-$MESA_VERSION/.hakios-patches
		fi
		# (a file only where it differs: the stamp above says the set of them is the one the tree was unpacked for)
		(cd "$HERE/mesa/hakios-drm" && find . -type f) | while read -r f; do
			d=mesa-$MESA_VERSION/src/hakios-drm/$f
			mkdir -p "$(dirname "$d")"; cmp -s "$HERE/mesa/hakios-drm/$f" "$d" || cp "$HERE/mesa/hakios-drm/$f" "$d"
		done
		# the Python modules of the build (mako, pyyaml, packaging): the compiler step's venv; a private one where there is none
		VENV=$XNUDEPS/build/mesa/venv
		if [ ! -x $VENV/bin/python3 ]; then
			VENV=$B/venv
			[ -x $VENV/bin/python3 ] || { python3 -m venv $VENV; $VENV/bin/pip -q install mako pyyaml packaging; }
		fi
		export PATH=$VENV/bin:$PATH
		command -v glslangValidator >/dev/null || { echo "gpu/build.sh: no glslangValidator (the package glslang-tools)" >&2; exit 1; }
		# Mesa built for Darwin as darwin/userland/mesa26e.sh builds it: arm64e, against the 16.5 SDK
		cat > cross.ini <<INI
[binaries]
c = ['$XNUDEPS/host/bin/xnu-clang', '-arch', 'arm64e', '-isysroot', '$SDK', '-D_DARWIN_C_SOURCE']
cpp = ['$XNUDEPS/host/bin/xnu-clang++', '-arch', 'arm64e', '-isysroot', '$SDK', '-D_DARWIN_C_SOURCE', '-fuse-cxa-atexit']
objc = ['$XNUDEPS/host/bin/xnu-clang', '-arch', 'arm64e', '-isysroot', '$SDK', '-D_DARWIN_C_SOURCE']
ar = 'llvm-ar'
ranlib = 'llvm-ranlib'
strip = 'llvm-strip'
pkg-config = 'false'

[host_machine]
system = 'darwin'
subsystem = 'ios'
cpu_family = 'aarch64'
cpu = 'arm64e'
endian = 'little'

[properties]
needs_exe_wrapper = true
INI
		# (Mesa's disk cache of compiled variants is built -- shader-cache; zlib is the SDK's own --, and on the Metal-on-Vulkan
		# road the Metal plug-in gives Turnip its place, under /private/var/db/turnip (HakiosMetalCA.m), so that a pipeline
		# compiled at a boot is not compiled again at the next: the camera daemon's 324 took a processor for the run's whole
		# length.  2026-12-26.)  The options as one sum (.turnip-options): a tree configured with others is made again from nothing.
		OPTIONS=(--prefix=/hakios --libdir=lib --buildtype=release -Db_ndebug=true
			-Dplatforms= -Dgallium-drivers= -Dvulkan-drivers=freedreno -Dfreedreno-kmds=msm -Dopengl=false -Dgles1=disabled
			-Dgles2=disabled -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dllvm=disabled -Dzstd=disabled -Dxmlconfig=disabled
			-Dexpat=disabled -Dshader-cache=enabled -Dvalgrind=disabled -Dlibunwind=disabled -Dglvnd=disabled -Dvideo-codecs=
			-Dtools= -Dbuild-tests=false)
		options=$(printf '%s\n' "${OPTIONS[@]}" | sha256sum | cut -d' ' -f1)
		if [ ! -f build-turnip/build.ninja ] || [ "$(cat .turnip-options 2>/dev/null)" != "$options" ]; then
			rm -rf build-turnip
			meson setup build-turnip mesa-$MESA_VERSION --cross-file cross.ini --wrap-mode=nofallback "${OPTIONS[@]}" \
				> turnip-setup.log 2>&1 || { tail -30 turnip-setup.log >&2; exit 1; }
			echo "$options" > .turnip-options
		fi
		ninja -C build-turnip src/freedreno/vulkan/libvulkan_freedreno.dylib > turnip-ninja.log 2>&1 ||
			{ tail -60 turnip-ninja.log >&2; exit 1; }
		# as the other libraries of ours before they are in the image: the install name of its place there, its PAC taken out
		# by pac_strip, the signature marked ad hoc (the kernel's AMFI stand-in)
		cp build-turnip/src/freedreno/vulkan/libvulkan_freedreno.dylib "$OBJ/libvulkan_freedreno.new"
		install_name_tool -id /hakios/lib/libvulkan_freedreno.dylib "$OBJ/libvulkan_freedreno.new"
		pac_strip "$OBJ/libvulkan_freedreno.new"
		"$LDID" -Cadhoc -S "$OBJ/libvulkan_freedreno.new"
		mv -f "$OBJ/libvulkan_freedreno.new" "$OBJ/libvulkan_freedreno.dylib"
		echo "   Turnip: $OBJ/libvulkan_freedreno.dylib ($(stat -c %s "$OBJ/libvulkan_freedreno.dylib") bytes), done $(date '+%T')"
		;;
	m2v)
		echo "== Metal on Vulkan (AdrenoMetal $AM_PIN, metal2vulkan $M2V_PIN), begun $(date '+%T')"
		B=$G/m2v
		mkdir -p "$B/out" "$B/obj" "$B/cargo-home"
		cd "$B"
		# rustup's own proxies want RUSTUP_HOME writable, and in the container it is root's: the toolchain's cargo and rustc
		# are named directly where they are; the registry is this build's own
		TC=                                      # rustup's toolchain that has the target aarch64-apple-ios
		for d in ${RUSTUP_HOME:-/usr/local/rustup}/toolchains/*/bin; do
			[ -d "${d%/bin}/lib/rustlib/aarch64-apple-ios" ] && TC=$d && break
		done
		[ -n "$TC" ] || TC=$(dirname "$(command -v cargo)" || true)
		[ -x "$TC/cargo" ] || { echo "gpu/build.sh: no cargo (rustup's stable, 1.98 or later, with the target aarch64-apple-ios)" >&2; exit 1; }
		export CARGO_HOME=$B/cargo-home PATH=$TC:$PATH
		LLVM_AS=$(command -v llvm-as || true)
		[ -n "$LLVM_AS" ] || { echo "gpu/build.sh: no llvm-as" >&2; exit 1; }

		fetch() {       # repository, revision, directory, patches...: the revision alone is fetched (shallow), again on a
			# disconnect; the patches are laid on whenever the checkout or the patches are not those of the last time
			local url=$1 rev=$2 dir=$3
			shift 3
			local stamp
			stamp=$( { echo "$rev"; cat "$@"; } | sha256sum | cut -d' ' -f1)
			if [ -d $dir ] && [ "$(git -C $dir rev-parse HEAD 2>/dev/null)" = "$rev" ] &&
				[ "$(cat $dir/.hakios-patches 2>/dev/null)" = "$stamp" ]; then
				return
			fi
			if [ ! -d $dir ] || [ "$(git -C $dir rev-parse HEAD 2>/dev/null)" != "$rev" ]; then
				rm -rf $dir
				git init -q $dir
				local try
				for try in 1 2 3 4; do
					git -C $dir fetch -q --depth 1 $url $rev && break
					echo "gpu/build.sh: $dir: fetch $try failed; again" >&2
					sleep 3
				done
				git -C $dir checkout -q FETCH_HEAD
			else
				git -C $dir reset -q --hard
				git -C $dir clean -qfd
			fi
			local p
			for p in "$@"; do
				git -C $dir apply "$p" || { echo "gpu/build.sh: $p does not apply to $dir" >&2; exit 1; }
			done
			echo "$stamp" > $dir/.hakios-patches
		}
		# the frontend: the Metal objects, written against the iPadOS 17 SDK (adrenometal-ios16.patch, and ios16-compat.h
		# forced into its files at the compile below: what the 16.5 SDK lacks of 17's), then the port's
		fetch https://github.com/UniXNU/AdrenoMetal.git $AM_PIN AdrenoMetal $(for p in $AM_PATCHES; do echo "$HERE/m2v/$p"; done)
		A=$B/AdrenoMetal
		# the runtime behind AdrenoMetal's bridge: with the patches the bridge carries for it, then the port's
		fetch https://github.com/steelbrain/metal2vulkan.git $M2V_PIN metal2vulkan $A/bridge/patches/00*.patch \
			$(for p in $M2V_PATCHES; do echo "$HERE/m2v/$p"; done)
		S=$B/metal2vulkan

		# the bridge: the runtime behind a C interface, as UniXNU's scripts/build-adreno-metal-bridge.py builds it
		# (the three are among the crate's sources as cargo reads them: made anew only where they differ, or it compiles
		# the crate again -- four minutes of LTO for the same bytes)
		"$LLVM_AS" -o obj/runtime_examples.air.new $S/crates/metal2vulkan-validation/fixtures/public/examples/runtime_examples.ll
		fresh obj/runtime_examples.air
		"$LLVM_AS" -o obj/function_constant.air.new $S/crates/metal2vulkan-validation/fixtures/public/kernel_function_constant_gate_fold.ll
		fresh obj/function_constant.air
		"$LLVM_AS" -o obj/scanout_convert.air.new $A/shaders/scanout_convert.ll
		fresh obj/scanout_convert.air
		mkdir -p bridge
		cat > bridge/Cargo.toml <<CARGO
[package]
name = "adreno-metal-bridge"
version = "0.1.0"
edition = "2024"
rust-version = "1.98"
[workspace]
[lib]
crate-type = ["staticlib"]
path = "$A/bridge/NativeMetalBridge.rs"
[dependencies]
metal2vulkan = { path = "$S/crates/metal2vulkan", features = ["ash"] }
metal2vulkan-runtime = { path = "$S/crates/metal2vulkan-runtime" }
libc = "0.2"
sha2 = { version = "0.10", features = ["asm"] }
[profile.release]
panic = "unwind"
debug = 1
lto = "fat"
codegen-units = 1
CARGO
		CC_aarch64_apple_ios=clang CFLAGS_aarch64_apple_ios="-target arm64-apple-ios16.0 -isysroot $SDK" \
		AR_aarch64_apple_ios=$(command -v llvm-ar) IPHONEOS_DEPLOYMENT_TARGET=16.0 SDKROOT=$SDK \
		NMB_RUNTIME_ID=$(echo $M2V_PIN | cut -c1-32) NMB_FIXTURE_AIR=$B/obj/runtime_examples.air \
		NMB_FC_AIR=$B/obj/function_constant.air NMB_SCANOUT_AIR=$B/obj/scanout_convert.air \
			cargo build --release --manifest-path bridge/Cargo.toml --target aarch64-apple-ios --target-dir target > cargo.log 2>&1 ||
			{ tail -40 cargo.log >&2; exit 1; }
		cp target/aarch64-apple-ios/release/libadreno_metal_bridge.a out/

		# the frontend: the Metal objects (Mesa's include: the Vulkan headers, which Apple's SDK has not)
		clang++ -target arm64-apple-ios16.0 -isysroot $SDK -O2 -std=c++17 -fobjc-arc -Wno-deprecated-declarations \
			-include "$HERE/m2v/ios16-compat.h" -I "$A" -I "$XNUDEPS/build/mesa/mesa-25.0.7/include" \
			-x objective-c++ -c "$A/NativeBridgeMetalFrontend.mm" -o out/frontend.o
		echo "   frontend.o ($(stat -c %s out/frontend.o) bytes), libadreno_metal_bridge.a ($(stat -c %s out/libadreno_metal_bridge.a) bytes), done $(date '+%T')"
		;;
	metal)
		echo "== the Metal plug-in with Metal on Vulkan inside (arm64), begun $(date '+%T')"
		M=$TREE/components/metal/plugin
		V=$G/m2v/out
		{ [ -f $V/frontend.o ] && [ -f $V/libadreno_metal_bridge.a ]; } ||
			{ echo "gpu/build.sh: no frontend.o and libadreno_metal_bridge.a under $V: the step m2v first" >&2; exit 1; }
		[ -d "$XNUDEPS/build/mesa/build-arm64" ] ||
			{ echo "gpu/build.sh: no compiler for arm64 under $XNUDEPS/build/mesa: the step compiler first" >&2; exit 1; }
		export IOS_ARCH=arm64
		# (out/ios may hold the arm64e archives of darwin/userland/metal.sh: its objects are made anew; the probe program
		# that `make ios' links as well is not wanted)
		rm -rf "$M/out/ios"
		make -s -C "$M" out/ios/libhakios-metal.a MESA=1 IOS_ARCH=arm64 XNUDEPS="$XNUDEPS" -j"$(nproc)"
		# shellcheck disable=SC2034  # (make's variables are what is passed; the target prints the one asked)
		MESA_LIBS=$(make -s -C "$M" -f /dev/stdin IOS_ARCH=arm64 XNUDEPS="$XNUDEPS" print <<'MK'
include tools/compiler.mk
print:
	@echo $(HAKIOS_METAL_IOS_MESA_LIBS)
MK
)
		# linked by ld64 with chained fixups, the header named arm64e afterwards by pac_strip, the signature ad hoc
		# shellcheck disable=SC2086  ($MESA_LIBS: several words)
		xnu-clang -arch arm64 -isysroot "$SDK" -O1 -mios-version-min=16.0 --ld-path="$DARWIN_LD" -Wl,-fixup_chains -bundle \
			-framework Foundation -framework IOKit -framework IOSurface -framework Metal -lobjc -I"$M/include" -I"$M/plugin" \
			-o "$G/HakiosMetal.new" "$M/plugin/HakiosMetalCA.m" "$M/plugin/ca_paths.c" "$M/out/ios/libhakios-metal.a" $MESA_LIBS \
			-lc++ "$V/frontend.o" "$V/libadreno_metal_bridge.a" -framework CoreFoundation -Wl,-dead_strip
		# cpusubtype: the pointer-authentication ABI's bits (0x80000002), by which iOS 26's dyld loads it into its arm64e
		# processes: what pac_strip then keeps, renaming the header
		python3 - "$G/HakiosMetal.new" <<'PY'
import struct, sys
f = open(sys.argv[1], 'r+b'); h = f.read(12)
if struct.unpack('<III', h) == (0xfeedfacf, 0x0100000c, 0):
	f.seek(8); f.write(struct.pack('<I', 0x80000002))
PY
		pac_strip "$G/HakiosMetal.new"
		"$LDID" -Cadhoc -S "$G/HakiosMetal.new"
		mv -f "$G/HakiosMetal.new" "$OBJ/HakiosMetal"
		echo "   HakiosMetal: $OBJ/HakiosMetal ($(stat -c %s "$OBJ/HakiosMetal") bytes), done $(date '+%T')"
		;;
	native)
		# everything of it is there: what it takes of this script's environment (env.sh's), its pins and sums, its own
		# tests; when it fails this script stops (set -e), as the steps above do
		"$HERE/native-metal/build.sh"
		;;
	*) echo "gpu/build.sh: no such step: $step (compiler | turnip | m2v | metal | native)" >&2; exit 2 ;;
	esac
done
