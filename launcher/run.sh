#!/bin/bash
# launcher/run.sh [SECONDS] -- HakiOS once, from Android back to Android, with nothing flashed: the system image's place on the
# tablet's storage made if it is not there yet (once an image; the tablet's root), then one run of SECONDS -- the image's own
# length if none is given --, after which the tablet is in Android again by itself.  The tablet in Android, USB debugging on.
#
# Beside this script: boot.img, u880.payload and system.apfs of a release, hakios-pin and lpmeta.py (tools/), and platform-tools
# (adb, fastboot) in a platform-tools/ folder or in PATH.  The other commands -- put, log, screenshot, reboot, state -- are
# hackios.py's own (launcher/README.md).
set -e
cd "$(dirname "$(readlink -f "$0")")"
command -v python3 >/dev/null 2>&1 || { echo "run.sh: no python3 (3.10 or newer is needed)" >&2; exit 1; }
[ -f system.apfs ] || { echo "run.sh: no system.apfs beside this script" >&2; exit 1; }
python3 hackios.py check
python3 hackios.py put --if-needed system.apfs
python3 hackios.py boot "$@"
