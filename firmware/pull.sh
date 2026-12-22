#!/bin/bash
# firmware/pull.sh [SERIAL] -- the U880's firmware, read again off the tablet and laid over firmware/u880/: what a build puts
# into the small image as /fw/.  The tablet in Android, USB debugging on, with root (the firmware partitions are root's to read);
# nothing is written to it.  Every file is compared with the tablet's and what differs is said; **nothing is replaced unless
# --write is given** (the repository's set is the one the system runs with: a difference is a fact to read, not to follow).
#
#   firmware/pull.sh [SERIAL]           what differs, said (the tablet by its serial, or the one tablet adb sees)
#   firmware/pull.sh [SERIAL] --write   ... and the tablet's copies laid over firmware/u880/, and, for a look, the sensors'
#                                       registry of this tablet read into build/firmware-tablet/sensors/ (never in the
#                                       repository: its calibration; no image takes it from there -- the launcher reads it off
#                                       the tablet itself at `put')
#
# Where each is on the tablet (firmware/README.md has the table): the audio DSP's images and the Wi-Fi's in
# /vendor/firmware_mnt/image (the Wi-Fi's under qca6750/), the GPU's, the video decoder's, the amplifiers', the touch screen's and
# the battery manager's in /vendor/firmware, the Bluetooth controller's in /vendor/bt_firmware/image; the sensors' tree's own
# files (sensors-tree/vendor/) where Android keeps them under /vendor.  Not pulled here, made by
# their tools of the tablet's own files: the cameras' tables (tools/); and the sensors' registry, which is this tablet's own (below).
set -e
HERE=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)
S=
CHECK=${CHECK:-1}
for a in "$@"; do
	case $a in --write) CHECK=;; *) S=$a;; esac
done
adb() {	# the tablet by its serial, or the one tablet adb sees
	if [ -n "$S" ]; then command adb "$@"; else command adb "$@"; fi
}
adb shell "su -c 'id -u'" 2>/dev/null | tr -d '\r' | grep -q '^0$' || { echo "pull.sh: no root on the tablet (adb shell su)" >&2; exit 1; }
where() {	# a file of firmware/u880 (its path from there): the directory it is read from on the tablet; nothing for what is not
	case $1 in
	sensors-tree/vendor/*) d=/vendor/${1#sensors-tree/vendor/}; echo "${d%/*}" ;;	# Android's /vendor, as the tree keeps it
	sensors-tree/*) ;;				# (the registry's: this tablet's own, read below)
	adsp2*|adsp*.jsn) echo /vendor/firmware_mnt/image ;;
	wpss.*|regdb.bin|bdwlan.elf) echo /vendor/firmware_mnt/image/qca6750 ;;
	msnv12.bin|msbtfw12.mbn) echo /vendor/bt_firmware/image ;;
	*) echo /vendor/firmware ;;
	esac
}
# Read as the port's scripts always read firmware: with root the files are copied into /data/local/tmp (the one place on the
# tablet anything is written, and it is removed at once), and `adb pull` brings the directory over as it is.  (`adb exec-out
# su -c cat` goes through a terminal, which turns every line's end into two bytes: a binary comes out changed.)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
R=/data/local/tmp/hakios-firmware
same=0; changed=0; missing=0
find "$HERE/u880" -type f | LC_ALL=C sort > "$tmp/files"
for dir in $(while IFS= read -r f; do where "${f#"$HERE/u880/"}"; done < "$tmp/files" | LC_ALL=C sort -u); do
	names=$(while IFS= read -r f; do
		rel=${f#"$HERE/u880/"}
		[ "$(where "$rel")" = "$dir" ] && echo "$rel"
	done < "$tmp/files"
	true)
	[ -n "$names" ] || continue
	sub=$(echo "$dir" | tr / _)
	# shellcheck disable=SC2086
	list=$(for rel in $names; do echo "${rel##*/}"; done | tr '\n' ' ')        # their names, one line: a line's end in the tablet's shell would end the command
	adb shell "su -c 'mkdir -p $R/$sub; cd $dir && cp $list $R/$sub/; chmod -R a+rX $R'" >/dev/null 2>&1 || true
	rm -rf "$tmp/pulled"
	adb pull -q "$R/$sub" "$tmp/pulled" >/dev/null 2>&1 || true
	for rel in $names; do
		name=${rel##*/}; f=$HERE/u880/$rel
		if [ ! -s "$tmp/pulled/$name" ]; then
			echo "   not on the tablet: $rel"; missing=$((missing + 1)); continue
		fi
		if cmp -s "$tmp/pulled/$name" "$f"; then
			same=$((same + 1))
		else
			changed=$((changed + 1))
			echo "   DIFFERS: ${f#"$HERE/u880/"}: the repository's $(sha256sum < "$f" | cut -c1-12) ($(stat -c %s "$f") bytes), the tablet's $(sha256sum < "$tmp/pulled/$name" | cut -c1-12) ($(stat -c %s "$tmp/pulled/$name") bytes)"
			[ -z "$CHECK" ] && cp "$tmp/pulled/$name" "$f"
		fi
	done
done
# The sensors' registry: this tablet's own (its calibration), which the DSP's sensors hub knows its sensors by -- never in the
# repository.  Read here for a look, into build/firmware-tablet/sensors/: no image takes it from there (an image carries what is
# every tablet's of the board); the launcher reads it off the tablet itself at `put' (launcher/hackios.py: /data/hakios/fw,
# which the kernel serves before the image's files: board/tablet_fw.c of the kernel's repository).
TABLET=$(cd "$HERE/.." && pwd)/build/firmware-tablet
adb shell "su -c 'mkdir -p $R/persist; cp -r /mnt/vendor/persist/sensors/. $R/persist/ 2>/dev/null; chmod -R a+rX $R'" >/dev/null 2>&1 || true
if [ -z "$CHECK" ]; then
	rm -rf "$TABLET" && mkdir -p "$TABLET"
	adb pull -q "$R/persist" "$TABLET/sensors" >/dev/null 2>&1 && echo "pull.sh: the sensors' registry of this tablet: $(find "$TABLET/sensors" -type f | wc -l) files in $TABLET/sensors (not in the repository: the tablet's own)"
fi
adb shell "su -c 'rm -rf $R'" >/dev/null 2>&1 || true
echo "pull.sh: $same as the tablet's in these directories, $changed differ$([ -n "$CHECK" ] && echo ' (said only: --write replaces)'), $missing not on the tablet (made by their tools: the cameras' tables, the battery manager's file); the sensors' registry is this tablet's own: read with --write"
[ "$missing" = 0 ]
