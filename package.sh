#!/bin/bash
# package.sh -- the release: what a boot is made of and the launcher, in dist/hakios-u880-<version>/ and its zip.  The same the
# CI publishes (.github/workflows/build.yml), after build.sh (or the steps it names): build/image, the system image (tools/ios-build.sh --dir names it),
# the kernel, tools/hakios-pin/hakios-pin (tools/hakios-pin/build.sh).
#
#   dist/hakios-u880-<version>/
#     boot.img, u880.payload      the firmware with the loader, kept on USB; and the kernel, the small image (/hakios), the loader
#                                 and the boot arguments -- what `fastboot boot` starts, and what goes over USB before `oem run`
#     system.apfs                 iPadOS of the IPSW with our launchd jobs: the system volume, put on the tablet's storage once
#     kernel.bin                  the kernel as it was built, for a look and for a report
#     hakios-pin, lpmeta.py       the launcher's on the tablet and on the host (tools/)
#     hackios.py, run.sh, run.bat, README.txt   the launcher (launcher/)
#     NOTICE.md                   the licences of what the release carries that is not its own (TrollStore; NativeMetal and its Mesa where `gpu native' was asked for)
set -e
cd "$(dirname "$(readlink -f "$0")")"
VER=$(git describe --tags --always 2>/dev/null || echo dev)
NAME=hakios-u880-$VER
S=$(tools/ios-build.sh --dir)/system.apfs       # the system image where the IPSW was unpacked (27.2: build/ios27)
for f in build/image/boot.img build/image/u880.payload "$S" \
		build/xnu-12377-hakios/BUILD/obj/mach.development.bcm2837 tools/hakios-pin/hakios-pin; do
	[ -s "$f" ] || { echo "package.sh: no $f (build.sh makes everything; tools/hakios-pin/build.sh the pin)" >&2; exit 1; }
done
rm -rf dist && mkdir -p "dist/$NAME"
cp build/image/boot.img build/image/u880.payload "dist/$NAME/"
# the system image, 5 GB, is linked rather than copied where the file system lets it be (the image is never written
# through: mkimage26.py writes a new file and puts it over the old one -- so the link keeps the image of this release)
ln "$S" "dist/$NAME/system.apfs" 2>/dev/null || cp "$S" "dist/$NAME/system.apfs"
cp build/xnu-12377-hakios/BUILD/obj/mach.development.bcm2837 "dist/$NAME/kernel.bin"
cp tools/hakios-pin/hakios-pin tools/lpmeta.py launcher/hackios.py launcher/run.sh launcher/run.bat "dist/$NAME/"
cp NOTICE.md "dist/$NAME/"
chmod +x "dist/$NAME/run.sh"
cat > "dist/$NAME/README.txt" <<'EOF'
HakiOS for the Alldocube U880 (iPlay 70 mini Ultra): iPadOS booted over fastboot, nothing flashed.

The tablet: in Android with USB debugging on, rooted (adb shell su: APatch, KernelSU or Magisk), and at 25 % of
battery or more; its bootloader one that takes `fastboot boot` (an unlocked one).
The computer: python3 (3.10 or newer) and Android's platform-tools (adb and fastboot), in PATH or in a
platform-tools/ folder beside these files: https://developer.android.com/studio/releases/platform-tools

  1. Everything is here: system.apfs (the system volume), boot.img and u880.payload (the firmware, the loader,
     the kernel and the small image), hakios-pin and lpmeta.py (the launcher's).            (nothing to prepare)
  2. Linux, macOS: ./run.sh          Windows: run.bat          (every boot; the first one is the long one)
     Or by hand:  python3 hackios.py check
                   python3 hackios.py put system.apfs      once per system image: its place on the tablet's storage
                   python3 hackios.py boot 600              a run of 600 s (the image's own length without a number)
     python3 hackios.py reboot       back to Android from wherever the tablet is
     python3 hackios.py log          the last run's log (logs/last-run.log)

The first run.sh writes the system image into a file it makes for it in /data (5.1 GB over USB, three minutes or
so), reads it back and proves it, and boots in a second session.  A run starts in Android and ends in Android by
itself: the kernel hands control back when its time is up, a hang is the watchdog's, and the launcher's last word is
always `fastboot reboot`.  Nothing is flashed and no partition is written: the tablet's partitions stay Android's,
and what the launcher makes on the tablet is in /data/hakios, /metadata/hakios and (for a moment) /data/local/tmp.

What works, what does not, and how it is made: the repository's README and docs/.
EOF
( cd dist && python3 -c "
import os, sys, zipfile
name = sys.argv[1]
# the system image (its files are zlib inside it) and the payload (the kernel in LZ4, the small image) are compressed
# already: deflating their 5 GB again made the zip a little smaller for two minutes of a runner's time
stored = ('system.apfs', 'u880.payload')
with zipfile.ZipFile(name + '.zip', 'w', zipfile.ZIP_DEFLATED) as z:
    for root, _, files in os.walk(name):
        for f in sorted(files):
            p = os.path.join(root, f)
            z.write(p, p, zipfile.ZIP_STORED if f in stored else zipfile.ZIP_DEFLATED)
" "$NAME" )
# for a GitHub Release, which takes 2 GB a file: the zip in parts (`split -b 1900m -d -a 2` in the CI), and how they are joined
cat > dist/HOW-TO-JOIN.txt <<'EOF'
The release is one zip in parts of 1900 MB (GitHub takes 2 GB a file): hakios-u880-parts.00, .01, ...  Join them, then unzip.

  Linux, macOS:   cat hakios-u880-parts.* > hakios-u880.zip && unzip hakios-u880.zip
  Windows (cmd):  copy /b hakios-u880-parts.00 + hakios-u880-parts.01 + hakios-u880-parts.02 hakios-u880.zip
                  (every part there is, joined with +; the last number is in the listing of the release)

In the directory hakios-u880-<version>/: README.txt first, then run.sh (Linux, macOS) or run.bat (Windows).
EOF
echo "package.sh: $(pwd)/dist/$NAME.zip"
python3 -m zipfile -l "dist/$NAME.zip" | tail -12
