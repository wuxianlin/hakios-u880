#!/bin/bash
# tools/trollstore/build.sh [STEP...] -- TrollStore, the application installer, and its root helper, in the build container
# (every step: docker/build.sh image trollstore, which is tools/ios-build.sh's step of that name; one step alone:
# docker/build.sh run 'tools/trollstore/build.sh sign'), after the kernel is built (the cross compiler xnu-clang, XNUDEPS) and
# the step `libraries' of tools/ios-build.sh (IOS=; darwin/userland/env.sh is sourced as tools/gpu/build.sh does).
#
# TrollStore (github.com/opa334/TrollStore; here iola1999's branch of it, which keeps the first generation's Objective-C
# interface and follows iPadOS 26) installs applications from .ipa files that are not encrypted: an application as the App Store
# delivers it is encrypted for FairPlay, which runs only where Apple's FairPlay kexts are, and neither Apple's FairPlay nor the
# App Store's own login is to be reproduced here (docs/DESIGN.md).  It is built of its source at the commit named below with the
# port's patches beside it (patches/), as the port's own programs are -- xnu-clang, the 16.5 SDK, ld64, pac_strip, ldid with
# TrollStore's own entitlements files --, and what comes out goes where the images take it from ($OBJ, the small image's and the
# system image's):
#
#   fetch     the source into build/trollstore/TrollStore: the commit alone, from GitHub (TS_URL= names another place: a mirror,
#             or a checkout on the build machine), with the port's two patches by git apply
#   helper    trollstorehelper, the root helper (RootHelper/, Shared/): build/trollstore/out/trollstorehelper, as the compiler
#             made it
#   app       the application (TrollStore/, Shared/) with its resources: build/trollstore/out/TrollStore.app, as the compiler
#             made it
#   sign      both through pac_strip and ldid into $OBJ: trollstorehelper, and TrollStore.app with a copy of the helper in it
#
# What the images do with them: the system image puts TrollStore.app into /Applications, a system application (the tree's
# darwin/tools/mkimage26.py), where LaunchServices finds it as it finds the system's own there when it builds its databases; the
# small image puts the helper in /hakios/bin (darwin/userland/root26-darwin.sh), for a job list or a shell as root.  TrollStore
# starts the helper itself when it has work for it -- the copy in its own bundle, as root through a persona spawn (Shared/
# TSUtil.m: spawnRoot; its entitlement com.apple.private.persona-mgmt, which the kernel reads from its signature) --; it has no
# launchd job of its own, and none is made for it.
#
#   tools/trollstore/build.sh              fetch helper app sign
#   tools/trollstore/build.sh sign         one step alone (after a change to a patch, or to this script)
#
# Each step is made again only when what it is made of changed (its stamp: the source as the patches left it, this script, the
# compiler's line, and what the step takes) or when what it made is gone.  What the steps leave is under build/trollstore/.
set -eo pipefail
HERE=$(cd "$(dirname "$(readlink -f "$0")")" && pwd -P)
REPO=$(cd "$HERE/../.." && pwd -P)
TREE=$REPO/build/hakios-xnu-kernel
IOS=${IOS:-$("$REPO/tools/ios-build.sh" --dir)}    # where the IPSW is unpacked (tools/ios-build.sh)
G=$REPO/build/trollstore
[ -f "$TREE/Makefile" ] || { echo "trollstore/build.sh: no tree at $TREE (kernel/apply.sh makes it)" >&2; exit 1; }
export IOS
# shellcheck source=../../build/hakios-xnu-kernel/darwin/userland/env.sh
source "$TREE/darwin/userland/env.sh"          # DYN (xnu-clang as the port's programs are built: arm64e, ld64), OBJ=$IOS/obj, LDID, pac_strip

# TS_URL: where TrollStore is fetched from.  The default is GitHub; a path is a repository on the build machine (a checkout, a
# mirror) -- for a network that does not reach GitHub --, read as file:// so that the commit alone is fetched from it, as from
# GitHub (a bare path would be copied with its history).
TS_URL=${TS_URL:-https://github.com/iola1999/TrollStore.git}
case $TS_URL in /*) TS_URL=file://$TS_URL ;; esac
TS_PIN=0aa937c4a0cf3a0cf043f099f7bb5c2c67dae964     # iola1999/TrollStore, 2026-12-02: "diagnostics: send IPA timing to the capture log"
# the port's patches, in the order of their names (a patch that does not apply stops the build)
TS_PATCHES=("$HERE"/patches/*.patch)
N=$G/TrollStore                              # the source, at the pin, with the patches
O=$G/out                                     # what helper and app make, as the compiler made it
# No git command is run in $N before it is a repository of its own (below); and should one be, git must not take the repository
# around it for it: build/ is inside this repository's working tree, and a fetch there would check TrollStore's tree out over
# the repository's (2026-12-23).  A ceiling directory is one git does not go up into when it looks for a repository.
export GIT_CEILING_DIRECTORIES="${GIT_CEILING_DIRECTORIES:+$GIT_CEILING_DIRECTORIES:}$REPO/build"

retry() { # what to do, up to four times: the network ends connections at times
	local try
	for try in 1 2 3 4; do "$@" && return 0; sleep 3; done
	return 1
}

sum() { # [FILE-or-DIRECTORY...] -- a sum of what a step takes: the pin, this script, the compiler's line, the source as the
	# patches left it (every file git tracks there: its one directory it tracks as a gitlink, ChOma, is not one), and what is named
	{ echo "$TS_PIN"; cat "$HERE/build.sh"; echo "$DYN" "$LDID"; (cd "$N" && git ls-files | LC_ALL=C sort | while IFS= read -r f; do [ -f "$f" ] && cat "$f"; done)
		for f in "$@"; do
			if [ -d "$f" ]; then (cd "$f" && find . -type f | LC_ALL=C sort | xargs cat); else cat "$f"; fi
		done; } | sha256sum | cut -d' ' -f1
}

# TrollStore's own build lines (RootHelper/Makefile, TrollStore/Makefile) as the reference port's build_k90.sh has them for
# a cross build, with the port's compiler: each with the sources it is made of, and its frameworks in that order -- the
# application's as its Makefile names them and the private ones its code asks for; the helper's with RunningBoardServices, which
# the application does not use --, the private frameworks and libarchive being the tree's own stubs (PrivateSDK/: what is linked
# against here; dyld finds the frameworks themselves in the system's).  So linked and signed (the step sign), both are the bytes
# of the build the tablet ran on 2026-12-23, byte for byte.
COMMON_FLAGS=(-fobjc-arc -O2 -Wno-deprecated-declarations -Wno-unused-function -Wno-nullability-completeness -DTROLLSTORE_MAIN
	-IPrivateSDK/include -IShared -ITrollStore -IRootHelper -FPrivateSDK/PrivateFrameworks -LPrivateSDK/lib)
HELPER_SOURCES=(RootHelper/main.m RootHelper/uicache.m RootHelper/unarchive.m RootHelper/sign.m RootHelper/jit.m RootHelper/devmode.m
	RootHelper/uninstall.m Shared/TSUtil.m)
HELPER_LINKS=(-larchive -framework Foundation -framework CoreServices -framework CoreTelephony -framework Security -framework UIKit
	-framework BackBoardServices -framework FrontBoardServices -framework MobileContainerManager -framework RunningBoardServices)
APP_SOURCES=(TrollStore/main.m TrollStore/TSAppDelegate.m TrollStore/TSSceneDelegate.m TrollStore/TSRootViewController.m
	TrollStore/TSAppTableViewController.m TrollStore/TSAppInfo.m TrollStore/TSApplicationsManager.m TrollStore/TSInstallationController.m
	TrollStore/TSSettingsListController.m TrollStore/TSSettingsAdvancedListController.m TrollStore/TSDonateListController.m
	Shared/TSUtil.m Shared/TSPresentationDelegate.m Shared/TSListControllerShared.m)
APP_LINKS=(-larchive -framework Foundation -framework UIKit -framework CoreGraphics -framework QuartzCore -framework CoreServices
	-framework CoreTelephony -framework Security -framework UniformTypeIdentifiers -framework Preferences -framework BackBoardServices
	-framework FrontBoardServices -framework MobileContainerManager -framework MobileIcons)

for step in ${*:-fetch helper app sign}; do
	case $step in
	fetch)
		echo "== TrollStore $TS_PIN, begun $(date '+%T')"
		mkdir -p "$G"
		stamp=$( { echo "$TS_PIN"; cat "${TS_PATCHES[@]}"; } | sha256sum | cut -d' ' -f1)
		if [ ! -d "$N/.git" ] || [ "$(git -C "$N" rev-parse HEAD 2>/dev/null)" != "$TS_PIN" ]; then
			# a repository of its own first, and only then the rest: see GIT_CEILING_DIRECTORIES above.  (The revision alone is
			# fetched, without history and without the submodule the tree names, ChOma: nothing here compiles it.)
			rm -rf "$N"
			git init -q "$N"
			[ "$(git -C "$N" rev-parse --show-toplevel)" = "$(cd "$N" && pwd -P)" ] ||
				{ echo "trollstore/build.sh: $N is not a repository of its own: nothing is fetched into it" >&2; exit 1; }
			# (uploadpack.allowAnySHA1InWant: what GitHub answers by itself -- the commit is asked for by its name, not by a
			# ref's --, and what a repository on the build machine answers only when told)
			retry git -c uploadpack.allowAnySHA1InWant=true -C "$N" fetch -q --depth 1 "$TS_URL" "$TS_PIN" ||
				{ echo "trollstore/build.sh: TrollStore $TS_PIN did not come from $TS_URL" >&2; exit 1; }
			git -C "$N" checkout -q FETCH_HEAD
		elif [ "$(cat "$N/.hakios-patches" 2>/dev/null)" = "$stamp" ]; then
			echo "   TrollStore: $(git -C "$N" rev-parse --short HEAD) + ${#TS_PATCHES[@]} patches, as the last time, done $(date '+%T')"
			continue
		else
			git -C "$N" reset -q --hard            # (the source is the pin's; the patches are laid on again)
			git -C "$N" clean -qfd
		fi
		for p in "${TS_PATCHES[@]}"; do
			git -C "$N" apply --whitespace=nowarn "$p" || { echo "trollstore/build.sh: $(basename "$p") does not apply to TrollStore $TS_PIN" >&2; exit 1; }
		done
		echo "$stamp" > "$N/.hakios-patches"
		echo "   TrollStore: $(git -C "$N" rev-parse --short HEAD) + ${#TS_PATCHES[@]} patches, done $(date '+%T')"
		;;
	helper)
		echo "== trollstorehelper, begun $(date '+%T')"
		again=
		[ -d "$N/.git" ] && [ -f "$N/.hakios-patches" ] || { echo "trollstore/build.sh: no TrollStore under $G, or not fetched whole: the step fetch first" >&2; exit 1; }
		stamp=$(sum "$PACSTRIP")
		if [ ! -s "$O/trollstorehelper" ] || [ "$(cat "$O/.stamp.helper" 2>/dev/null)" != "$stamp" ]; then
			mkdir -p "$O"
			# shellcheck disable=SC2086  (each variable: several words)
			(cd "$N" && $DYN "${COMMON_FLAGS[@]}" "${HELPER_SOURCES[@]}" "${HELPER_LINKS[@]}" -o "$O/trollstorehelper") > "$O/helper.log" 2>&1 ||
				{ tail -30 "$O/helper.log" >&2; echo "trollstore/build.sh: trollstorehelper did not build ($O/helper.log)" >&2; exit 1; }
			chmod 0755 "$O/trollstorehelper"
			echo "$stamp" > "$O/.stamp.helper"
			again="made again"
		fi
		echo "   trollstorehelper: $O/trollstorehelper ($(stat -c %s "$O/trollstorehelper") bytes, as the compiler made it${again:+, $again}), done $(date '+%T')"
		;;
	app)
		echo "== TrollStore.app, begun $(date '+%T')"
		again=
		[ -d "$N/.git" ] && [ -f "$N/.hakios-patches" ] || { echo "trollstore/build.sh: no TrollStore under $G, or not fetched whole: the step fetch first" >&2; exit 1; }
		A=$O/TrollStore.app
		stamp=$(sum)
		if [ ! -s "$A/TrollStore" ] || [ "$(cat "$O/.stamp.app" 2>/dev/null)" != "$stamp" ]; then
			mkdir -p "$O"
			# shellcheck disable=SC2086  (each variable: several words)
			(cd "$N" && $DYN "${COMMON_FLAGS[@]}" "${APP_SOURCES[@]}" "${APP_LINKS[@]}" -o "$O/TrollStore") > "$O/app.log" 2>&1 ||
				{ tail -30 "$O/app.log" >&2; echo "trollstore/build.sh: TrollStore did not build ($O/app.log)" >&2; exit 1; }
			chmod 0755 "$O/TrollStore"
			rm -rf "$A" && mkdir -p "$A"
			mv "$O/TrollStore" "$A/TrollStore"
			cp -R "$N/TrollStore/Resources/." "$A/"
			echo "$stamp" > "$O/.stamp.app"
			again="made again"
		fi
		echo "   TrollStore.app: $A ($(find "$A" -type f | wc -l) files; TrollStore $(stat -c %s "$A/TrollStore") bytes, as the compiler made it${again:+, $again}), done $(date '+%T')"
		;;
	sign)
		echo "== TrollStore.app and trollstorehelper signed, into $OBJ, begun $(date '+%T')"
		again=
		for f in "$O/trollstorehelper" "$O/TrollStore.app/TrollStore"; do
			[ -s "$f" ] || { echo "trollstore/build.sh: no $(basename "$f") under $O: the steps helper and app first" >&2; exit 1; }
		done
		[ -x "$LDID" ] || { echo "trollstore/build.sh: no ldid ($LDID)" >&2; exit 1; }
		[ -d "$N/.git" ] && [ -f "$N/RootHelper/entitlements.plist" ] || { echo "trollstore/build.sh: no TrollStore under $G: the step fetch first" >&2; exit 1; }
		A=$OBJ/TrollStore.app
		H=$OBJ/trollstorehelper
		# (the entitlements are files of the source: in the sum through it)
		stamp=$(sum "$PACSTRIP" "$O/TrollStore.app" "$O/trollstorehelper")
		if [ ! -s "$H" ] || [ ! -s "$A/TrollStore" ] || [ "$(cat "$O/.stamp.sign" 2>/dev/null)" != "$stamp" ]; then
			# made in a place of their own, under the names they will have (ldid takes the identifier of a signature from the
			# file's name where the entitlements give none, as the helper's do not), then moved into $OBJ
			W=$O/.signed
			rm -rf "$W"
			mkdir -p "$W/TrollStore.app" "$OBJ"
			cp -R "$O/TrollStore.app/." "$W/TrollStore.app/"
			cp "$O/trollstorehelper" "$W/trollstorehelper"
			# as the port's own programs before they go into an image (darwin/userland/env.sh): their pointer authentication taken
			# out by pac_strip -- the tablet's cores run without it --, then ldid with TrollStore's entitlements, as TrollStore's
			# own build signs them (its Makefiles: --entitlements entitlements.plist).  The helper is started as root by the
			# application's persona spawn, which the kernel allows to a task whose signature says com.apple.private.persona-mgmt.
			pac_strip "$W/TrollStore.app/TrollStore"
			pac_strip "$W/trollstorehelper"
			"$LDID" -S"$N/TrollStore/entitlements.plist" "$W/TrollStore.app/TrollStore"
			"$LDID" -S"$N/RootHelper/entitlements.plist" "$W/trollstorehelper"
			chmod 0755 "$W/TrollStore.app/TrollStore" "$W/trollstorehelper"
			cp "$W/trollstorehelper" "$W/TrollStore.app/trollstorehelper"     # what the application starts (Shared/TSUtil.m: rootHelperPath)
			rm -rf "$A" "$H"
			mv "$W/TrollStore.app" "$A" && mv "$W/trollstorehelper" "$H"
			rm -rf "$W"
			echo "$stamp" > "$O/.stamp.sign"
			again="made again"
		fi
		[ -n "${again:-}" ] || again="signed as the last time"
		echo "   TrollStore.app: $A ($(find "$A" -type f | wc -l) files; TrollStore $(stat -c %s "$A/TrollStore") bytes, trollstorehelper $(stat -c %s "$A/trollstorehelper") bytes), done $(date '+%T')"
		echo "   trollstorehelper: $H ($(stat -c %s "$H") bytes; $again), done $(date '+%T')"
		;;
	*) echo "trollstore/build.sh: no such step: $step (fetch | helper | app | sign)" >&2; exit 2 ;;
	esac
done
