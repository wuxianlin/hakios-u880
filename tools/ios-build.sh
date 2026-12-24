#!/bin/bash
# tools/ios-build.sh [STEP...] -- what a boot of iPadOS on the Alldocube U880 is made of, from this repository and an IPSW of
# Apple's (27.2 here; 26.6.2 is built the same way: the tree's tools are named for 26 and take 27 as they take it): run in the
# build container (docker/build.sh image), the kernel built (docker/build.sh kernel) and the firmware of the UEFI built
# (uefi/build.sh).  The steps are the common repository's own, in the order of its Documentation/darwin26-boot.md; what is the
# tablet's is its device package (board.dts: the board of the kernel, the loader and the small image), its firmware
# (firmware/u880: the small image's /fw), the plug-in of its video decoder (darwin/userland/vt26.sh), its jobs (tools/rc.jobs),
# the application installer (TrollStore, tools/trollstore), the boot image of its firmware and its loader (tools/boot-image.py).
#
#   IPSW=FILE      the IPSW (default: the one file under build/ipsw/)
#   IOS=DIR        where it is unpacked and what is made of it (default: build/iosNN, NN the IPSW's major version -- build/ios27
#                  for 27.2 --: the tree's mkjobs.py reads the Darwin version from the name of that directory)
#   SECS=N         how long a session of the boot image runs before the kernel hands control back to the loader (900; the
#                  launcher sets it anew for each run)
#   BOOT_ARGS="--boot-arg NAME=VALUE ..."   an argument of the board's or of phone_u880's replaced, or one added
#   SHARE=1        a small image for somebody else: without the Wi-Fi network (firmware/u880/fw/network, if there is one)
#
#   tools/ios-build.sh --dir        prints IOS for the IPSW (or, the IPSW gone, the one build/iosNN there is) and exits:
#                                    package.sh and the CI name the system image by it
#
#   unpack         darwin/tools/unpack.sh: IOS -- the system volume, the cryptexes, the dyld shared cache, the template of
#                  /private/var, the device tree; then the cache through pacstrip (IOS/dyld-strip: arm64e code made runnable
#                  on cores without pointer authentication) and fips26.py (corecrypto's self-test value)
#   loader         the loader, with the identity of that device tree (arch/arm64/boot/build.sh)
#   libraries      darwin/userland/inj26.sh: the libraries the kernel inserts into processes; darwin/userland/vt26.sh: the
#                  VideoToolbox plug-in of the Iris decoder, AV1 by dav1d
#   gpu            tools/gpu/build.sh: the user space of the GPU -- Mesa's Turnip for the Adreno 732 and the Metal plug-in
#                  over Metal on Vulkan -- into IOS/obj, for the default's gpu=1 metal=1 metal_m2v=1 (build/gpu: its work)
#   trollstore      tools/trollstore/build.sh: TrollStore, the application installer, and its root helper -- TrollStore.app, which
#                  the system image puts in /Applications, trollstorehelper, which the small image puts in /hakios/bin -- into
#                  IOS/obj (build/trollstore: its work)
#   small          the tablet's firmware as /fw, and darwin/userland/root26-darwin.sh: IOS/root26-darwin.apfs (/hakios),
#                  with jobs26 and stage0 for the system image; once more where IOS/extra has the camera resources
#   system         darwin/tools/mkimage26.py --whole --flash: IOS/system.apfs, the system volume of the IPSW as it is -- every
#                  language, font, sound and application, every framework's resources -- with the jobs of jobs26, read from
#                  the tablet's storage by the kernel
#   camera         tools/camera-resources.py: the identity's camera resources off the system image, staged under
#                  IOS/extra/cmcapture for the small image (then `small' once more)
#   boot           tools/boot-image.py: build/image/boot.img and build/image/u880.payload (SECS, BOOT_ARGS)
#
#   tools/ios-build.sh                 every step: unpack loader libraries gpu trollstore small system camera small boot
set -eo pipefail
REPO=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd -P)
BOARD=u880
TREE=$REPO/build/hakios-xnu-kernel
[ -f "$TREE/Makefile" ] || { echo "ios-build.sh: no tree at $TREE (kernel/apply.sh makes it)" >&2; exit 1; }
# what the small image gives the kernel to insert into processes, beside the common repository's own list (root26-darwin.sh:
# INJECT_MORE): the VideoToolbox plug-in of the Iris decoder; Reduce Transparency and Reduce Motion for a SpringBoard whose
# library is another's; the Files app and the services of its document picker, which read a missing boot volume's node without a look
INJECT="/hakios/lib/libhakios-vt.dylib videocodecd mediaplaybackd mediaserverd
/hakios/lib/libhakios-lite.dylib SpringBoard
/hakios/lib/libhakios-files.dylib Files com.apple.DocumentManager.Service com.apple.DocumentManager.DockFolderViewService DockFolderViewService
/hakios/lib/libhakios.dylib iconservicesagent"
EXTRA=
# the IPSW (of this repository: unpack.sh runs in the tree), and where it is unpacked: named by its major version, unless said
IPSW=${IPSW:-$(ls "$REPO"/build/ipsw/*.ipsw 2>/dev/null | head -1 || true)}
[ -z "${IPSW:-}" ] || case $IPSW in /*) ;; *) IPSW=$REPO/$IPSW ;; esac
if [ -z "${IOS:-}" ]; then
	if [ -n "${IPSW:-}" ]; then
		MAJOR=$(unzip -p "$IPSW" BuildManifest.plist |
			python3 -c 'import plistlib, sys; print(plistlib.loads(sys.stdin.buffer.read())["ProductVersion"].split(".")[0])')
		IOS=$REPO/build/ios$MAJOR
	else
		# (the IPSW gone, unpacked: the one directory of an unpacked IPSW under build/)
		found=$(ls -d "$REPO"/build/ios[0-9][0-9] 2>/dev/null || true)
		[ "$(echo "$found" | grep -c .)" = 1 ] ||
			{ echo "ios-build.sh: no IPSW under build/ipsw/ and not exactly one unpacked under build/ ($(echo $found | tr '\n' ' ')): IPSW=FILE or IOS=DIR says which" >&2; exit 1; }
		IOS=$found
	fi
fi
export IOS HAKIOS_BOARD=$BOARD
[ "${1:-}" != --dir ] || { echo "$IOS"; exit 0; }
for step in ${*:-unpack loader libraries gpu trollstore small system camera small boot}; do
	case $step in
	unpack)
		[ -f "${IPSW:-}" ] || { echo "ios-build.sh: no IPSW (IPSW=FILE, or one under build/ipsw/)" >&2; exit 1; }
		echo "== unpack: $(basename "$IPSW")"
		if [ ! -d "$IOS/rootfs/System" ] || [ ! -d "$IOS/cryptex/os" ]; then
			(cd "$TREE" && darwin/tools/unpack.sh "$IPSW" "$IOS")
		fi
		# shellcheck source=../build/hakios-xnu-kernel/darwin/userland/env.sh
		source "$TREE/darwin/userland/env.sh"          # (the cross compiler, the SDK, pacstrip: made if it is not there)
		if [ ! -s "$IOS/dyld-strip/dyld_shared_cache_arm64e" ]; then
			echo "== pacstrip: the dyld shared cache ($(date '+%T'))"
			mkdir -p "$IOS/dyld-strip"               # (pacstrip copies the cache's files there itself, into a directory that is)
			"$PACSTRIP" cache "$IOS/dyld-strip" "$IOS"/dyld/dyld_shared_cache_arm64e "$IOS"/dyld/dyld_shared_cache_arm64e.[0-9]*
			echo "== pacstrip: done ($(date '+%T'))"
		fi
		# (the boot task "fips" checks an HMAC over corecrypto's code, which pacstrip changed: the stored value is put right -- the
		# pairs the tool knows are a cache's each: the iPhone's and the iPad's of 26.6.2, the iPad's of 27.2; another cache gives its two values from
		# the log of a first boot, as the tool's docstring says)
		python3 "$TREE/darwin/tools/fips26.py" "$IOS/dyld-strip"
		python3 - "$IOS/BuildManifest.plist" > "$IOS/model" <<'PY'
import plistlib, sys
m = plistlib.load(open(sys.argv[1], 'rb'))
c = m['BuildIdentities'][0]['Info']['DeviceClass']        # the board: j410ap for an iPad16,1
print(m['ProductBuildVersion'] + ' ' + c + ' ' + c.rstrip('ap').upper())
PY
		echo "   $(cat "$IOS/model")"
		;;
	loader)
		echo "== loader"
		(cd "$TREE" && arch/arm64/boot/build.sh) && ls -la "$TREE/arch/arm64/boot/loader.efi"
		;;
	libraries)
		echo "== libraries"
		(cd "$TREE" && IOS="$IOS" IRIS_ENCODER=1 bash darwin/userland/inj26.sh && bash darwin/userland/vt26.sh)
		;;
	gpu)
		echo "== the GPU's user space"
		bash "$REPO/tools/gpu/build.sh"
		;;
	trollstore)
		echo "== TrollStore and its helper"
		bash "$REPO/tools/trollstore/build.sh"
		;;
	small)
		echo "== the small image"
		# the tablet's firmware as the small image's /fw: the repository's files, and the sensors' tree at Android's paths -- its
		# registry this tablet's own, where firmware/pull.sh --write has read it off the tablet (never in the repository)
		fw=$TREE/firmware/$BOARD/fw
		# (what the camera step staged: taken as it is, when it is there)
		[ -n "$EXTRA" ] || [ ! -d "$IOS/extra" ] || EXTRA=$IOS/extra
		rm -rf "$fw"; mkdir -p "$fw/sensors"
		cp -r "$REPO/firmware/$BOARD/." "$fw/"
		rm -rf "$fw/sensors-tree" "$fw/README.md" "$fw/pull.sh"
		cp -r "$REPO/firmware/$BOARD/sensors-tree/." "$fw/sensors/"
		# (no registry of a tablet's sensors goes in: it is each tablet's own calibration.  The launcher reads it off the tablet
		# at `put' into /data/hakios/fw, and the kernel serves it before these files: launcher/hackios.py, board/tablet_fw.c)
		echo "   firmware of $BOARD: $(find "$fw" -type f | wc -l) files"
		(cd "$TREE" && IOS="$IOS" STAGE0DSU=1 RC_JOBS="$REPO/tools/rc.jobs" INJECT_MORE="$INJECT" EXTRA="$EXTRA" \
			bash darwin/userland/root26-darwin.sh)
		;;
	system)
		echo "== the system image ($(date '+%T'))"
		# --whole: the system volume of the IPSW as it is (the tablet keeps the image on its own storage and reads it as it
		# is needed: no RAM disk, no 4 GiB download into RAM limits what it carries), with --flash, which says so.  The
		# rules of the smaller images (--prune, select-system.py's) stay in the tree for a phone that loads the image into
		# memory.  The image is about twice the pruned one's, and no more than it is wanted on the disk: mkapfs.py keeps the
		# compressed pieces in the image's own file while it lays the image out
		(cd "$TREE" && IOS="$IOS" LAUNCHDAEMONS="$IOS/jobs26" WORK="$IOS/image-tree" python3 darwin/tools/mkimage26.py --whole --flash "$IOS/system.apfs")
		echo "== the system image: done ($(date '+%T'))"; ls -la "$IOS/system.apfs"
		;;
	camera)
		echo "== the camera resources of the identity"
		read -r _ _ model < "$IOS/model"
		python3 "$REPO/tools/camera-resources.py" --tree "$TREE" "$IOS/system.apfs" "$model" "$IOS/extra/cmcapture/$model"
		EXTRA=$IOS/extra
		;;
	boot)
		echo "== the boot image"
		# (the launcher sets the length of a session anew for each run; BOOT_ARGS="--boot-arg NAME=VALUE ...": an argument
		# of the board's or of phone_u880's replaced, or one added)
		python3 "$REPO/tools/boot-image.py" --root "$IOS/root26-darwin.apfs" --uefi "$REPO/build/uefi" \
			--defconfig phone_u880 --secs "${SECS:-900}" ${BOOT_ARGS:-}
		;;
	*) echo "ios-build.sh: no such step: $step (unpack | loader | libraries | gpu | trollstore | small | system | camera | boot)" >&2; exit 2 ;;
	esac
done
