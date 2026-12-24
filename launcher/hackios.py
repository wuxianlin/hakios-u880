#!/usr/bin/env python3
"""HakiOS on the Alldocube U880 from Linux or Windows, with nothing flashed: the system image put once on the tablet's own
storage, then a run from Android back to Android with one command.

  python3 hackios.py check               what is needed is there: adb and fastboot, the tablet, Android as a whole, root,
                                        the battery, the files, the image's place on the tablet
  python3 hackios.py put [SYSTEM.APFS]   the system image's place on the tablet's storage, once an image, the tablet's own
                                        files for /fw read off it, and wifi.txt beside this script, if there is one (root
                                        is needed):
                                        [--var-bytes BYTES] the size of the data volume's file (16 GiB and 4 KiB unless
                                        given, or unless the tablet has one); [--if-needed] only when it is not made yet
  python3 hackios.py boot [SECS]         one run, ending in Android by itself: the kernel runs SECS (the image's own length
                                        when none is given); [--verify] the image on the tablet read back and proved first,
                                        as after a writing; [--resident] it read into memory and mounted from there
  python3 hackios.py install APP.IPA      an application of your own (an .ipa, or a bundle ended in .app): its bundle into
                                        apps/ beside this script, and put on the tablet with the tablet's own files for /fw;
                                        every boot takes it into the system (root is needed: it is a `put`)
  python3 hackios.py reboot              back to Android from wherever the tablet is
  python3 hackios.py log                 the loader's log over USB (logs/last-run.log): while the loader is there, before a
                                        run and after it
  python3 hackios.py screenshot [FILE]   what the tablet shows, as a PNG, while the loader is there
  python3 hackios.py state               where the tablet is: android, fastboot, loader or absent

Beside this script, in a release: boot.img and u880.payload (tools/boot-image.py makes them), system.apfs, hakios-pin and
lpmeta.py (tools/hakios-pin and tools/lpmeta.py: in a checkout the launcher finds them under tools/), and platform-tools
(adb, fastboot) in a platform-tools/ folder or in PATH. Python 3.10 or newer, nothing else.

How the tablet boots (docs/DESIGN.md). `fastboot boot boot.img` starts the firmware and HakiOS's loader from RAM; the
loader stays on USB. The system image is the blocks of a pinned file in userdata (/data/hakios/system), named by liblp
metadata in /metadata/hakios as Android's Dynamic System Updates name theirs: `put` makes the file and the metadata, and
the first `boot` of an image has the loader write it into those blocks and nowhere else (`oem dsu patch`, 32 MB at a
time), then prove it where it lies (`oem dsu crc`: a CRC-32 of every 256 MB of the tablet's blocks, against the image's).
An image proved is trusted until it changes: the kernel reads it from the storage as a page of it is wanted. The data
volume is a second pinned file (/data/hakios/var), kept by the kernel; made by `put` empty, zeros on its blocks (f2fs would
hand a new file the blocks of what was deleted before, and the kernel would find the data volume that was in them).
The tablet's own files for /fw -- its sensors' registry: what is each tablet's own of /fw, its calibration, which no image
has -- are a third (/data/hakios/fw): `put` reads them off the tablet with the root it needs anyway, as one archive, and the
kernel serves them before the image's.  The network the tablet joins is in that archive too when wifi.txt is beside this
script (the name on its first line, the passphrase on its second): a network is its owner's, and no image carries one.
So are the applications you install (`install`, 2026-12-23): each bundle under apps/ of that archive, and at every boot the
small image's `apps` gives each a container of its own -- where the system keeps an application of the user's -- and has
LaunchServices look at it.
Each run: u880.payload (the kernel, the small image, the arguments) over USB, `oem run`, the kernel hands control back
when its time is up and gives its log to USB, `fastboot reboot`.

The rules of a run, as the port's own scripts keep them: nothing is flashed -- the launcher's fastboot is boot, stage,
get_staged, getvar, reboot and five oem commands, and no partition is written but the image's own blocks by the loader
--; under 25 % of battery nothing is run, and nothing before Android is up as a whole; every run ends in Android by
itself (the kernel's loader_return_after, a hang is the watchdog's, the loader resets by itself 180 s after the host's
last word, and the launcher's own `fastboot reboot`); and nothing needs hands at the tablet.
"""
import argparse
import hashlib
import importlib
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
STATE = HERE / 'state'              # what was made on the tablet: the files' maps, the metadata's generation, the image proved
LOGS = HERE / 'logs'                # the loader's logs, a run's log, the picture at the end of a run
REMOTE = '/data/local/tmp'          # the one place on the tablet anything of the launcher's is written; it is removed afterwards

BOOTLOADER = 'pineapple'            # what the tablet's own boot loader says it is (fastboot getvar product: the board's)
LOADER = 'xnuloader'                # what HakiOS's loader says
BATTERY_MIN = 25
SETTLE = 20                         # s given to Android that has just come up as a whole before anything more is asked of it
BLOCK = 4096
CHUNK = 32 << 20                    # the image is written in pieces of this many bytes
CRC_PIECE = 256 << 20               # "oem dsu crc": one CRC-32 of each piece of this many bytes
VAR_BYTES = (16 << 30) + BLOCK      # the data volume's file: two slots of 8 GiB and the marker's block
VAR_MIN = (4 << 30) + BLOCK         # two slots of 2 GiB and the marker's block: the least
ROOM = 4 << 30                      # left to Android in /data beside the files
PAYLOAD_MAGIC = 0x50554E58          # "XNUP" (arch/arm64/boot/mkpayload.py of the kernel's repository)
FASTBOOT_WORDS = ('boot', 'devices', 'getvar', 'get_staged', 'stage', 'reboot', 'oem')       # and nothing that flashes
OEM_WORDS = ('dsu', 'ramdisk', 'run', 'log', 'screenshot')

FASTBOOT = None
ADB = None
lpmeta = None


def say(text=''):
    print(text, flush=True)


def die(text, code=1):
    print(f'hackios: {text}', file=sys.stderr, flush=True)
    sys.exit(code)


# ---- the tools ------------------------------------------------------------------------------------------------------------

def find_tool(name):
    """adb or fastboot: in a platform-tools/ folder beside this script, or wherever PATH has it; None when neither"""
    folder = HERE / 'platform-tools'
    for candidate in (folder / name, folder / f'{name}.exe'):
        if candidate.is_file():
            return str(candidate)
    return shutil.which(name)


def text(data):
    return data.decode('utf-8', 'replace').replace('\r', '')


def call(tool, args, timeout):
    """(out, err, ended well): what the tool wrote, without the ends of lines a terminal adds.  A tool that did not end in
    time is stopped, and what it wrote is had all the same; one that could not start writes why."""
    try:
        done = subprocess.run([tool, *args], stdin=subprocess.DEVNULL, capture_output=True, timeout=timeout)
    except subprocess.TimeoutExpired as expired:
        return text(expired.stdout or b''), text(expired.stderr or b''), False
    except OSError as error:
        return '', str(error), False
    return text(done.stdout), text(done.stderr), done.returncode == 0


def fb(*args, timeout=30):
    """fastboot's words -- its stdout and stderr together: the device's answers come on the second -- and whether it ended
    well.  Only the commands of a run are passed on: nothing that flashes, erases or writes a partition."""
    words = [str(a) for a in args]
    admitted = (words[0] in FASTBOOT_WORDS and (words[0] != 'oem' or words[1] in OEM_WORDS) and
                (words[0] != 'reboot' or len(words) == 1))
    if not admitted:
        die(f'fastboot {" ".join(words)}: not a command of this launcher')
    if FASTBOOT is None:
        die('no fastboot: a platform-tools/ folder beside this script, or PATH '
            '(developer.android.com/studio/releases/platform-tools)')
    out, err, well = call(FASTBOOT, words, timeout)
    return out + err, well


def oem(*args, timeout=30):
    """a command to the loader, answered OKAY"""
    said, _ = fb('oem', *args, timeout=timeout)
    return 'OKAY' in said


def adb(*args, timeout=120):
    if ADB is None:
        die('no adb: a platform-tools/ folder beside this script, or PATH '
            '(developer.android.com/studio/releases/platform-tools)')
    return call(ADB, [str(a) for a in args], timeout)


def as_root(command, timeout=120):
    """a command on the tablet as root, through "adb shell su -c" and with no terminal (the ends of its lines are not
    doubled): (what it said, whether it ended well).  The command is written without a quote of its own: it goes in su's."""
    out, err, well = adb('shell', '-T', f"su -c '{command}'", timeout=timeout)
    return out + err, well


def one_line(said, width=240):
    """what a tool or the tablet said, on one line, so much of it"""
    return re.sub(r'\s+', ' ', said).strip()[:width]


def push(local, name):
    """a file of the host onto the tablet, as /data/local/tmp/NAME"""
    _, err, well = adb('push', str(local), f'{REMOTE}/{name}', timeout=600)
    well or die(f'could not copy {Path(local).name} to the tablet: {one_line(err)}')


def pull(name, local):
    """/data/local/tmp/NAME from the tablet (readable by the shell: made so before) into a file of the host"""
    _, err, well = adb('pull', f'{REMOTE}/{name}', str(local), timeout=600)
    (well and Path(local).is_file()) or die(f'could not read {name} from the tablet: {one_line(err)}')


# ---- where the tablet is ---------------------------------------------------------------------------------------------------

def devices(kind):
    """[(serial, state)] that adb or fastboot sees.  More than one is refused: ANDROID_SERIAL in the environment says which,
    to both of them."""
    out = adb('devices', timeout=30)[0] if kind == 'adb' else fb('devices', timeout=15)[0]
    found = [tuple(line.split('\t', 1)) for line in out.splitlines() if '\t' in line]
    if len(found) > 1:
        die(f'{len(found)} devices on USB ({kind}): ANDROID_SERIAL=<its serial> in the environment says which')
    return found


def product():
    """what the device fastboot sees says it is ("getvar product"): the tablet's own boot loader, the loader; '' when nothing
    answers in time"""
    said, _ = fb('getvar', 'product', timeout=5)
    found = re.search(r'^(?:fastboot: )?product: *(\S+)', said, re.M)
    return found.group(1) if found else ''


def state():
    """where the tablet is: android (its system there, USB debugging on), fastboot (its own boot loader), loader (HakiOS's,
    on USB) or absent"""
    if devices('fastboot'):
        return 'loader' if product() == LOADER else 'fastboot'
    if any(one == 'device' for _, one in devices('adb')):
        return 'android'
    return 'absent'


def android_up():
    """Android's system up as a whole (sys.boot_completed): a tablet that is still starting is not one to run from"""
    out, _, _ = adb('shell', 'getprop', 'sys.boot_completed', timeout=15)
    return out.strip() == '1'


def android_up_unstuck():
    """android_up(); and a host whose adb server holds the tablet "offline" for a minute has the server started again (seen
    2026-12-24, run 959: the tablet was up as a whole, and `adb devices` said offline for minutes after the tablet had been
    the loader, the firmware's fastboot and Android in one session; a new server sees it at once)"""
    if android_up():
        android_up_unstuck.since[0] = None
        return True
    now = time.time()
    if any(one == 'offline' for _, one in devices('adb')):
        since = android_up_unstuck.since
        if since[0] is None:
            since[0] = now
        elif now - since[0] > 60:
            since[0] = None
            say("the host's adb server has held the tablet offline for a minute: the server is started again")
            adb('kill-server', timeout=10)
            time.sleep(2)
            adb('start-server', timeout=30)
    else:
        android_up_unstuck.since[0] = None
    return False


android_up_unstuck.since = [None]


def until(test, seconds, step=0.5):
    """test() until it answers true, or the seconds are over: what it answered last"""
    end = time.time() + seconds
    while True:
        value = test()
        if value or time.time() >= end:
            return value
        time.sleep(step)


def root():
    said, well = as_root('id -u')
    return well and said.strip() == '0'


def charge():
    """the battery's charge in per cent, or None when it could not be read"""
    said, well = as_root('cat /sys/class/power_supply/battery/capacity')
    found = re.search(r'\d+', said)
    return int(found.group()) if well and found else None


def to_android(where):
    """the tablet back to Android from the loader or from its own fastboot: `fastboot reboot`.  The connection drops as the
    tablet resets: there is no OKAY to wait for, so a loader still there four seconds later is said, not promised away."""
    fb('reboot', timeout=30)
    time.sleep(4)
    if state() == where:
        say('the reset was answered and nothing happened: hold the power key for about ten seconds')
        return False
    return True


def gate(what):
    """The tablet in Android, its system up as a whole, with root, and its battery: what nothing is run without -- under
    BATTERY_MIN % nothing is run (a tablet that died in HakiOS has no way back but the power key), and nothing before Android
    is up as a whole.  From the loader or the fastboot of the tablet it is brought back to Android first.  The charge."""
    where = state()
    if where == 'absent':
        say('waiting for the tablet on USB (Android, fastboot or the loader) ...')
        until(lambda: state() != 'absent', 60) or die('the tablet is not on USB')
        where = state()
    if where != 'android':
        to_android(where)
    if not android_up():
        until(android_up_unstuck, 240) or die(f'Android is not up as a whole (sys.boot_completed): not {what}')
        # its start is not over with that: asked for its boot loader two seconds after it was up as a whole, a tablet took a
        # minute and more to shut down, and once came into its boot loader answering nothing (2026-12-21)
        say(f'{clock()} Android up as a whole; {SETTLE} s for its start to settle')
        time.sleep(SETTLE)
    root() or die('no root on the tablet (adb shell su): the place on its storage cannot be made without it')
    left = charge()
    if left is None:
        die('the battery\'s charge could not be read (adb, root)', 3)
    if left < BATTERY_MIN:
        die(f'battery at {left}%, under {BATTERY_MIN}%: not {what}', 3)
    return left


# ---- the files beside the script -------------------------------------------------------------------------------------------

def beside(name):
    path = HERE / name
    path.is_file() or die(f'no {name} beside this script (a release: launcher/README.md)')
    return path


def found(name, under_tools):
    """hakios-pin and lpmeta.py, the port's own tools, where they are -- beside this script in a release, under tools/ in a
    checkout -- or None"""
    return next((path for path in (HERE / name, HERE.parent / 'tools' / under_tools) if path.is_file()), None)


def port_tool(name, under_tools):
    """the same, or the end: a command that needs one of them cannot go on without it"""
    path = found(name, under_tools)
    if path is None:
        die(f'no {name} beside this script and no tools/{under_tools} above (a checkout: tools/hakios-pin/build.sh makes the '
            'program, tools/lpmeta.py is the repository\'s)')
    return path


def load_lpmeta():
    """tools/lpmeta.py as a module: the liblp metadata's byte format is that file's alone, and the launcher makes the file
    through it"""
    path = port_tool('lpmeta.py', 'lpmeta.py')
    sys.path.insert(0, str(path.parent))
    return importlib.import_module('lpmeta')


def kept(name):
    """what state/NAME says, '' when there is none"""
    path = STATE / name
    return path.read_text().strip() if path.is_file() else ''


def keep(name, what):
    STATE.mkdir(exist_ok=True)
    (STATE / name).write_text(f'{what}\n')


def unkeep(name):
    (STATE / name).unlink(missing_ok=True)


def read_map(path, what):
    """lpmeta.read_map, its refusal the launcher's"""
    try:
        return lpmeta.read_map(str(path), what)
    except SystemExit as refused:
        die(str(refused))


def map_triplet(path):
    """(the file's bytes, its extents, the sector of its first) of a map the state keeps: what the loader's word is held to"""
    extents, _, file_bytes = read_map(path, 'image')
    return file_bytes, len(extents), extents[0][0]


def sha256_of(path):
    """the SHA-256 of a file, read in pieces (the system image is 5.1 GB)"""
    digest = hashlib.sha256()
    with open(path, 'rb') as source:
        for data in iter(lambda: source.read(8 << 20), b''):
            digest.update(data)
    return digest.hexdigest()


def stamp():
    return time.strftime('%Y%m%d-%H%M%S')


def clock():
    return time.strftime('%H:%M:%S')


def since(moment):
    return int(time.time() - moment)


# ---- the payload -----------------------------------------------------------------------------------------------------------

def payload_entries(data):
    """[(name, bytes)] of an XNUP container, as the loader reads it (arch/arm64/boot/src/payload.c of the kernel's
    repository)"""
    if len(data) < 8 or struct.unpack_from('<I', data, 0)[0] != PAYLOAD_MAGIC:
        die('u880.payload is not a payload: no XNUP at its start (tools/boot-image.py makes it)')
    size = struct.unpack_from('<I', data, 4)[0]
    if 8 + size > len(data):
        die('u880.payload says it is longer than it is')
    entries, at, end = [], 8, 8 + size
    while at + 24 <= end:
        name, length, _ = struct.unpack_from('<16sII', data, at)
        name = name.split(b'\0')[0].decode(errors='replace')
        if not name:
            break
        if at + 24 + length > end:
            die(f'u880.payload: the entry "{name}" goes past the payload\'s end')
        entries.append((name, data[at + 24:at + 24 + length]))
        at += 24 + length + (-length % 16)
    return entries


def payload_pack(entries):
    """An XNUP container of [(name, bytes)], as tools/image.py of the kernel's repository packs one"""
    body = b''
    for name, data in entries:
        if len(name.encode()) >= 16:
            die(f'an entry name of 16 bytes or more: {name}')
        body += struct.pack('<16sII', name.encode(), len(data), 0) + data + b'\0' * (-len(data) % 16)
    body += b'\0' * 24
    return struct.pack('<II', PAYLOAD_MAGIC, len(body)) + body


def payload_for(secs):
    """u880.payload beside this script as this run needs it: (the seconds the kernel runs, the payload's bytes, its
    arguments).  Its "usb" entry is what keeps the loader on USB, and without it nothing of a run could be seen home: such a
    payload is refused.  Its arguments are the image's, with loader_return_after=SECS (when None is given, the image's own
    value is what the run will be) and, where the image has an epoch=, the clock's now -- the system would otherwise start
    at the time its image was made."""
    data = beside('u880.payload').read_bytes()
    entries = payload_entries(data)
    names = [name for name, _ in entries]
    for needed in ('loader.efi', 'kernel', 'cmdline', 'usb'):
        if needed not in names:
            die(f'u880.payload has no "{needed}" entry: not a payload the launcher can see home (tools/boot-image.py makes one)')
    arguments = dict(entries)['cmdline'].rstrip(b'\0').decode(errors='replace').split()

    def give(key, value):
        """KEY=VALUE among the arguments: the one there replaced by name, or added"""
        nonlocal arguments
        arguments = [a for a in arguments if a.split('=')[0] != key] + [f'{key}={value}']

    own = [a for a in arguments if a.startswith('loader_return_after=')]
    try:
        if secs is None:
            if not own:
                die('the payload\'s arguments have no loader_return_after: say how long the kernel runs (boot SECS)')
            secs = int(own[-1].split('=')[1])
        give('loader_return_after', secs)
    except ValueError:
        die('loader_return_after in the payload is not a number of seconds')
    if any(a.startswith('epoch=') for a in arguments):
        give('epoch', int(time.time()))
    cmdline = ' '.join(arguments)
    packed = payload_pack([(name, cmdline.encode() + b'\0') if name == 'cmdline' else (name, entry) for name, entry in entries])
    return secs, (data if packed == data else packed), cmdline


# ---- what the tablet's storage is told -------------------------------------------------------------------------------------

SYSTEM_SCRIPT = '''set -e
DIR=/data/hakios; FILE=$DIR/system; RAW=/dev/block/by-name/userdata; PIN=/data/local/tmp/hakios-pin; T=/data/local/tmp
SIZE=@BYTES@; FIRST=$(cat /sys/fs/f2fs/$(basename "$(grep ' /data ' /proc/mounts | cut -d' ' -f1)")/main_blkaddr)
mkdir -p $DIR; chmod 700 $DIR
# What hakios-pin's summary line says of the pin: "... pinned", and not "... not pinned".
pinned() { grep -q ' pinned$' "$1" && ! grep -q ' not pinned$' "$1"; }
# The system image's file: kept if it is of this size, pinned and whole (f2fs keeps a pinned file's blocks where they are,
# and the image in them); of another size, or moved, or not pinned any more: unpinned and removed first (its blocks go back
# to Android), and made anew -- hakios-pin pins only an empty file, and alloc reserves the blocks.
state=kept
if [ -e $FILE ]; then
	if [ "$(stat -c %s $FILE)" = "$SIZE" ] && $PIN map $FILE $RAW $FIRST > $T/system-keep.map 2> $T/system-keep.err && pinned $T/system-keep.map; then
		echo "kept: $FILE is of this size, pinned and whole"
	else
		echo "replaced: $FILE was of another size, or moved, or not pinned"
		$PIN unpin $FILE; rm -f $FILE; state=replaced
	fi
fi
if [ ! -e $FILE ]; then
	# the room in /data, read with the tools the port's tablet scripts already ran (df -P: one line, a field a column; no awk)
	free_kb=$(df -Pk $DIR | tail -n 1 | tr -s ' ' | sed 's/^ //' | cut -d' ' -f4)
	[ -n "$free_kb" ] || { echo "ROOM: df said nothing of /data"; exit 5; }
	[ "$free_kb" -gt $(( (SIZE + @ROOM@) / 1024 )) ] || {
		echo "ROOM: $(($free_kb / 1024)) MB free in /data: the image's file needs $(($SIZE / 1048576)) MB, and @ROOMMB@ MB are left to Android beside it"
		exit 5
	}
	$PIN create $FILE
	$PIN pin $FILE
	$PIN alloc $FILE $SIZE
	state=made
fi
echo "FIRST $FIRST"
echo "STATE $state"
$PIN map $FILE $RAW $FIRST
'''

VAR_SCRIPT = '''set -e
DIR=/data/hakios; RAW=/dev/block/by-name/userdata; PIN=/data/local/tmp/hakios-pin; T=/data/local/tmp
SYSIZE=@SYSIZE@; VARSIZE=@VARSIZE@; ROOM=@ROOM@; ROOMMB=@ROOMMB@; FWMAKE=@FWMAKE@
FIRST=$(cat /sys/fs/f2fs/$(basename "$(grep ' /data ' /proc/mounts | cut -d' ' -f1)")/main_blkaddr)
mkdir -p $DIR; chmod 700 $DIR
pinned() { grep -q ' pinned$' "$1" && ! grep -q ' not pinned$' "$1"; }
# The system image's file: looked at and mapped, never touched (a file not there, of another size, or not pinned any more
# is for `put` to place again).
if [ ! -e $DIR/system ]; then
	echo "SYSTEM: there is no $DIR/system"
	exit 3
fi
if [ "$(stat -c %s $DIR/system)" != "$SYSIZE" ]; then
	echo "SYSTEM: $DIR/system is of $(stat -c %s $DIR/system) bytes, not $SYSIZE"
	exit 3
fi
$PIN map $DIR/system $RAW $FIRST > $T/system.map 2> $T/system.err || { echo "SYSTEM: not mapped: $(tail -2 $T/system.err | tr '\\n' ' ')"; exit 3; }
pinned $T/system.map || { echo "SYSTEM: $DIR/system is not pinned any more"; exit 3; }
echo "== system"; sed 's/^/S /' $T/system.map
# The data volume's file: kept if it is of this size -- what it holds stays --, pinned again if f2fs let it go, made if there
# is none, and zeros on its blocks (hakios-pin zeroraw): f2fs gives a new file the blocks of what was deleted before it --
# the data volume replaced --, and var_store takes a slot it finds whole in them for the volume's own; a file of another
# size is unpinned and removed first.
FILE=$DIR/var; state=kept
if [ -e $FILE ] && [ "$(stat -c %s $FILE)" != "$VARSIZE" ]; then
	echo "VAR: replaced: $FILE was of $(stat -c %s $FILE) bytes, not $VARSIZE"
	$PIN unpin $FILE 2>/dev/null || true
	rm -f $FILE
	state=replaced
fi
if [ ! -e $FILE ]; then
	# the room in /data, read with the tools the port's tablet scripts already ran (df -P: one line, a field a column; no awk)
	free_kb=$(df -Pk $DIR | tail -n 1 | tr -s ' ' | sed 's/^ //' | cut -d' ' -f4)
	[ -n "$free_kb" ] || { echo "ROOM: df said nothing of /data"; exit 5; }
	[ "$free_kb" -gt $(( (VARSIZE + ROOM) / 1024 )) ] || {
		echo "ROOM: $(($free_kb / 1024)) MB free in /data: the data volume's file needs $(($VARSIZE / 1048576)) MB, and $ROOMMB MB are left to Android beside it (put --var-bytes makes a smaller one)"
		exit 5
	}
	$PIN create $FILE
	$PIN pin $FILE
	$PIN alloc $FILE $VARSIZE
	$PIN zeroraw $FILE $RAW
	state=made
fi
$PIN map $FILE $RAW $FIRST > $T/var.map 2> $T/var.err || { echo "VAR: not mapped: $(tail -2 $T/var.err | tr '\\n' ' ')"; exit 4; }
if ! pinned $T/var.map; then
	echo "VAR: pinned again: $FILE was not pinned any more (a garbage collection may have moved its blocks: what it holds stays, and its map is taken again)"
	$PIN pin $FILE
	$PIN map $FILE $RAW $FIRST > $T/var.map 2> $T/var.err || { echo "VAR: not mapped: $(tail -2 $T/var.err | tr '\\n' ' ')"; exit 4; }
fi
echo "STATE $state"
echo "== var"; sed 's/^/V /' $T/var.map
# The tablet's own files for /fw -- its sensors' registry, which no image has: one tar archive the launcher made of what it
# read off the tablet (fw_archive), in a pinned file.  At `put' (FWMAKE is the archive's bytes) the file is of that size --
# made, or one of another size unpinned and removed first --, and the launcher writes the archive into it after this script
# (hakios-pin putraw); at a boot (FWMAKE empty) a file there is kept and mapped.  The kernel reads it where the metadata
# names hakios_fw (board/ufs.c, board/tablet_fw.c); with none, the image's files alone are served.
FILE=$DIR/fw; fw=none
if [ -e $FILE ] && [ -n "$FWMAKE" ] && [ "$(stat -c %s $FILE)" != "$FWMAKE" ]; then
	echo "FW: replaced: $FILE was of $(stat -c %s $FILE) bytes, not $FWMAKE"
	$PIN unpin $FILE 2>/dev/null || true
	rm -f $FILE
fi
if [ ! -e $FILE ] && [ -n "$FWMAKE" ]; then
	free_kb=$(df -Pk $DIR | tail -n 1 | tr -s ' ' | sed 's/^ //' | cut -d' ' -f4)
	[ "$free_kb" -gt $(( (FWMAKE + ROOM) / 1024 )) ] || {
		echo "ROOM: $(($free_kb / 1024)) MB free in /data: the tablet's own files need $(($FWMAKE / 1024)) KB, and $ROOMMB MB are left to Android beside them"
		exit 5
	}
	$PIN create $FILE
	$PIN pin $FILE
	$PIN alloc $FILE $FWMAKE
	fw=made
fi
if [ -e $FILE ]; then
	$PIN map $FILE $RAW $FIRST > $T/fw.map 2> $T/fw.err || { echo "FW: not mapped: $(tail -2 $T/fw.err | tr '\n' ' ')"; exit 4; }
	if ! pinned $T/fw.map; then
		echo "FW: pinned again: $FILE was not pinned any more (a garbage collection may have moved its blocks: what it holds stays, and its map is taken again)"
		$PIN pin $FILE
		$PIN map $FILE $RAW $FIRST > $T/fw.map 2> $T/fw.err || { echo "FW: not mapped: $(tail -2 $T/fw.err | tr '\n' ' ')"; exit 4; }
	fi
	[ "$fw" = made ] || fw=kept
	echo "== fw"; sed 's/^/F /' $T/fw.map
fi
echo "FWSTATE $fw"
'''

MARKER = (b'HAKIVAR1' + bytes(56) +
          b'the data volume of hakios on the Alldocube U880: the pinned file /data/hakios/var, two slots of var_store (the kernel\n'
          b'repository: init/var_store.c) and this block beside them; the kernel reads and writes this file through its extents\n'
          b'and nowhere else in userdata.\n')

# The tablet's own files for /fw, read off it as root: what Android's sensors hub keeps of this tablet's chips and their
# calibration (/mnt/vendor/persist/sensors/), copied where the shell may read it and made one tar of the tablet's own making
# (toybox's) -- one file to pull, not 271 --; the host makes of it the archive the kernel reads (fw_archive, below).
FW_READ_SCRIPT = '''R=/data/local/tmp; F=$R/hakios-fw
rm -rf $F; mkdir -p $F
if [ -d /mnt/vendor/persist/sensors ]; then
	cp -r /mnt/vendor/persist/sensors/. $F/ 2>/dev/null; chmod -R a+rX $F
	(cd $F && tar -cf $R/fw-on-tablet.tar .) && chmod 644 $R/fw-on-tablet.tar && echo "FWFILES $(find $F -type f | wc -l)"
else
	echo "FWFILES none"
fi
rm -rf $F
'''

# The network the tablet joins: the kernel reads the file "network" among the tablet's own files for /fw (board/wifi.c of the
# kernel's repository: the name on its first line, the passphrase on its second), and the user's is WIFI_FILE beside this
# script -- a release carries none, and nothing of it is said here or kept under state/ but its digest (that `put
# --if-needed` knows when it changed).
WIFI_FILE = 'wifi.txt'
MACHO_MAGICS = {b'\xcf\xfa\xed\xfe', b'\xce\xfa\xed\xfe', b'\xfe\xed\xfa\xcf', b'\xca\xfe\xba\xbe', b'\xca\xfe\xba\xbf'}   # and fat
APPS_DIR = 'apps'                 # the user's applications, each a bundle (NAME.app) that `install` made of an .ipa or took as it is
NAME_BYTES = (1, 32)              # what the kernel joins: a name of 1 to 32 bytes...
PASSPHRASE_BYTES = (8, 63)        # ... and a WPA2 passphrase of 8 to 63


def network_file():
    """The network to join as the kernel's file "network" has it (the name, a newline, the passphrase, a newline), or None when
    there is no such file beside this script or it is blank; refused -- and never shown -- when it is not a name and a
    passphrase."""
    path = HERE / WIFI_FILE
    if not path.is_file():
        return None
    lines = path.read_bytes().replace(b'\r\n', b'\n').replace(b'\r', b'\n').split(b'\n')
    lines += [b'', b'']
    name, passphrase = lines[0].strip(), lines[1].strip()
    if not name and not passphrase:
        return None
    NAME_BYTES[0] <= len(name) <= NAME_BYTES[1] or die(f'{WIFI_FILE}: its first line is to be the network\'s name, of '
                                                        f'{NAME_BYTES[0]} to {NAME_BYTES[1]} bytes')
    PASSPHRASE_BYTES[0] <= len(passphrase) <= PASSPHRASE_BYTES[1] or die(f'{WIFI_FILE}: its second line is to be the passphrase, '
                                                                         f'of {PASSPHRASE_BYTES[0]} to {PASSPHRASE_BYTES[1]} bytes')
    return name + b'\n' + passphrase + b'\n'


def network_digest(network):
    """what the state keeps of the network put (what state/wifi.sha256 says): a digest, or '' when none was"""
    return hashlib.sha256(network).hexdigest() if network else ''


LEFT_ON_TABLET = ('hakios-pin', 'hakios-probe.sh', 'hakios-prepare.sh', 'hakios-var-prepare.sh', 'hakios-fw-read.sh', 'lp_metadata',
                  'metadata.bin', 'var-marker.bin', 'var-marker.readback', 'system-keep.map', 'system-keep.err', 'system.map',
                  'system.err', 'var.map', 'var.err', 'fw-on-tablet.tar', 'fw.tar', 'fw.map', 'fw.err')


def apps_bundles():
    """The applications' bundles beside this script (apps/NAME.app: what `install` puts there), in order; [] when there are none"""
    place_ = HERE / APPS_DIR
    return sorted(path for path in place_.glob('*.app') if path.is_dir() and not path.is_symlink()) if place_.is_dir() else []


def apps_digest(bundles):
    """What the state keeps of the applications put (state/apps.sha256): a digest of their files' names, modes and contents;
    '' when there are none"""
    digest = hashlib.sha256()
    for bundle in bundles:
        for path in sorted(bundle.rglob('*')):
            name = path.relative_to(HERE).as_posix().encode() + b'\0'
            if path.is_symlink():
                digest.update(name + b'->' + os.readlink(path).encode() + b'\0')
            elif path.is_file():
                digest.update(name + f'{path.stat().st_mode & 0o777:o}\0'.encode())
                with path.open('rb') as source:
                    for chunk in iter(lambda: source.read(1 << 20), b''):
                        digest.update(chunk)
    return digest.hexdigest()


def fw_archive(of_the_tablet, network=None, bundles=()):
    """The tablet's own files for /fw as the kernel reads them (drivers/board/tablet_fw.c of the kernel's repository): a tar
    archive, ustar, not compressed, of every file of the tablet's tar (what it keeps in /mnt/vendor/persist/sensors/) at its
    place under /fw -- "sensors/mnt/vendor/persist/sensors/..." --, of the network to join as the file "network" when one
    is given (network_file), and of the user's applications (BUNDLES, apps/NAME.app beside this script) under "apps/", the
    names in order and each once, nothing in it of an owner's or a time's; zeros to a whole block at the end.  b'' when there
    is no file."""
    import contextlib
    import io
    import tarfile
    if not of_the_tablet and network is None and not bundles:
        return b''
    out = io.BytesIO()
    members = []
    with contextlib.ExitStack() as stack:
        theirs = stack.enter_context(tarfile.open(fileobj=io.BytesIO(of_the_tablet), mode='r:')) if of_the_tablet else None
        if theirs is not None:
            for member in theirs.getmembers():
                if not member.isfile():
                    continue
                name = re.sub(r'^(\./)+', '', member.name).lstrip('/')
                if name and not name.startswith('..') and '..' not in name.split('/'):
                    members.append((name, member))
            members.sort(key=lambda pair: pair[0])
        ours = stack.enter_context(tarfile.open(fileobj=out, mode='w', format=tarfile.USTAR_FORMAT))
        if network is not None:              # ("network" is before "sensors/": first, as the manifest's lines are in order)
            info = tarfile.TarInfo('network')
            info.size, info.mode, info.mtime = len(network), 0o644, 0
            ours.addfile(info, io.BytesIO(network))
        for name, member in members:
            info = tarfile.TarInfo('sensors/mnt/vendor/persist/sensors/' + name)
            info.size, info.mode, info.mtime = member.size, 0o644, 0
            ours.addfile(info, theirs.extractfile(member) if member.size else io.BytesIO(b''))
        for bundle in bundles:             # (after the tablet's own: "apps/" is last, as the manifest's lines are in order)
            for path in sorted(bundle.rglob('*')):
                if path.is_symlink():               # (a framework's Versions: taken out as a link again)
                    info = tarfile.TarInfo(path.relative_to(HERE).as_posix())
                    info.type, info.linkname, info.mode, info.mtime = tarfile.SYMTYPE, os.readlink(path), 0o777, 0
                    ours.addfile(info)
                    continue
                if not path.is_file():
                    continue
                with path.open('rb') as source:
                    info = tarfile.TarInfo(path.relative_to(HERE).as_posix())     # "apps/NAME.app/...", as it lies here
                    info.size, info.mode, info.mtime = path.stat().st_size, 0o755 if path.stat().st_mode & 0o111 else 0o644, 0
                    try:
                        ours.addfile(info, source)
                    except ValueError:
                        die(f'{path}: a path of more than 255 bytes, or a member of more than 100, is more than the archive\'s '
                            'form takes (the kernel reads ustar)')
    data = out.getvalue()
    return data + bytes(-len(data) % BLOCK) if data else b''


def read_tablet_files(work, network=None):
    """The tablet's own files for /fw, read off it as root, with the network to join among them when one is given: (the
    archive the kernel reads, how many of the tablet's files), or None -- said -- when there is nothing to put (the tablet
    keeps none in /mnt/vendor/persist/sensors -- its sensors hub has no registry to be given --, and no network is
    given)."""
    (work / 'hakios-fw-read.sh').write_text(FW_READ_SCRIPT)
    push(work / 'hakios-fw-read.sh', 'hakios-fw-read.sh')
    said, well = as_root(f'sh {REMOTE}/hakios-fw-read.sh', timeout=180)
    found = re.search(r'^FWFILES (\d+|none)$', said, re.M)
    if not well or not found:
        die(f'the tablet\'s own files for /fw could not be read off it: {one_line(said)}')
    count = 0 if found.group(1) == 'none' else int(found.group(1))
    of_the_tablet = b''
    if count:
        pull('fw-on-tablet.tar', work / 'fw-on-tablet.tar')
        of_the_tablet = (work / 'fw-on-tablet.tar').read_bytes()
    elif network is None and not apps_bundles():
        say('   the tablet keeps no files in /mnt/vendor/persist/sensors, and no network is given: none of its own for /fw are put')
        return None
    archive = fw_archive(of_the_tablet, network, apps_bundles())
    return (archive, count) if archive else None


def var_size_valid(size):
    """the data volume's file: a whole number of 4096-byte blocks, at least two slots of 2 GiB and the marker's block, and an odd
    number of blocks (the marker's beside two slots of one size)"""
    return size >= VAR_MIN and size % BLOCK == 0 and (size // BLOCK) % 2 == 1


def said_room(said):
    found = re.search(r'^ROOM: (.*)$', said, re.M)
    if found:
        die(f'the room in /data is not enough: {found.group(1)}')


def map_lines(said, prefix):
    """the map in what hakios-pin said -- its "extent" lines and its summary -- as the file the state keeps; the lines that
    begin with PREFIX (the second script prefixes what it says of each file)"""
    lines = [line[len(prefix):] for line in said.splitlines() if line.startswith(prefix + 'extent')]
    return ''.join(line + '\n' for line in lines)


def on_partition(blob, raw):
    """(verdict, where, older) of the metadata BLOB on the partition as it was read back (RAW).  The verdict: 0, found whole at
    WHERE (a block of the partition) with nothing of its generation or newer beside it; 3, not in one piece (f2fs scattered
    the file), WHERE the blocks it was found whole at; 4, a rival -- another copy of this generation or of a newer one, which
    the loader could keep instead --, WHERE its blocks.  OLDER: the blocks of the copies the loader passes over.  The loader,
    and the kernel, keep of the copies on the partition (an image replaced leaves the copy that described the one before
    there, wherever f2fs left it) the one of the highest generation; two of one generation that differ are none."""
    places = [i for i in range(0, len(raw) - 4, BLOCK) if raw[i:i + 4] == blob[:4]]
    whole = [i for i in places if raw[i:i + len(blob)] == blob]

    def generation_of(block, i=0):
        """of the copy whose geometry block is at i of it: lpmeta.py's number in the block's padding, 0 where there is none"""
        return struct.unpack_from('<Q', block, i + 72)[0] if block[i + 64:i + 72] == b'HAKILP01' else 0

    mine = generation_of(blob)
    if len(whole) != 1:
        return 3, [w // BLOCK for w in whole], sorted({p // BLOCK for p in places})
    at = whole[0]
    rivals = [i for i in places if i not in (at, at + BLOCK) and raw[i:i + len(blob)] != blob and generation_of(raw, i) >= mine]
    if rivals:
        return 4, sorted({r // BLOCK for r in rivals}), []
    older = sorted({i // BLOCK for i in places if i not in (at, at + BLOCK) and generation_of(raw, i) < mine})
    return 0, at // BLOCK, older


def write_metadata(work, tag):
    """The liblp metadata of the maps (work/system.map, work/var.map, and work/fw.map when there is one) into
    /metadata/hakios -- not encrypted --, read
    back from the partition and looked for whole: up to four writings, each under the next generation.  The file is written
    afresh each time (removed, then copied), for f2fs scattered it once; a writing not found whole is made again under the
    next generation, and every copy left behind is then an older one, which is passed over."""
    LOGS.mkdir(exist_ok=True)
    generation = max(int(time.time()), int(kept('lp_metadata.generation') or 0) + 1)
    image, userdata_bytes, image_bytes = read_map(work / 'system.map', 'image')
    volume, userdata_bytes_2, volume_bytes = read_map(work / 'var.map', 'data volume')
    userdata_bytes_2 == userdata_bytes or die('the two maps are of two devices')
    fw, fw_bytes = [], 0
    if (work / 'fw.map').is_file():
        fw, userdata_bytes_3, fw_bytes = read_map(work / 'fw.map', 'the tablet\'s own files for /fw')
        userdata_bytes_3 == userdata_bytes or die('the maps are of two devices')
    for attempt in range(1, 5):
        blob = lpmeta.build(image, volume, userdata_bytes, generation, fw)
        (work / 'lp_metadata').write_bytes(blob)
        push(work / 'lp_metadata', 'lp_metadata')
        said, well = as_root(f'mkdir -p /metadata/hakios; rm -f /metadata/hakios/lp_metadata; '
                             f'cp {REMOTE}/lp_metadata /metadata/hakios/lp_metadata; sync')
        well or die(f'could not write /metadata/hakios/lp_metadata: {one_line(said)}')
        # (the partition read into a file on the tablet and pulled -- adb's own pipe mixes what su says into its output --, the
        # page cache of the block device dropped first: read once since the boot, it would show the partition as it was then)
        as_root(f'sync; echo 3 > /proc/sys/vm/drop_caches; dd if=/dev/block/by-name/metadata of={REMOTE}/metadata.bin '
                f'bs=65536 2>/dev/null; chmod 644 {REMOTE}/metadata.bin', timeout=300)
        pull('metadata.bin', work / 'metadata.bin')
        verdict, where, older = on_partition(blob, (work / 'metadata.bin').read_bytes())
        if verdict == 0:
            (work / 'metadata.bin').unlink()
            keep('lp_metadata.generation', generation)
            say(f'   the metadata is at block {where} of the metadata partition, in one piece ({len(blob)} bytes), generation '
                f'{generation}' + (f'; older copies the loader passes over: at blocks {older}' if older else ''))
            return lpmeta.describe(image, image_bytes, volume, volume_bytes, blob, generation, fw, fw_bytes)
        shutil.move(str(work / 'metadata.bin'), str(LOGS / f'metadata-{tag}-{attempt}.bin'))
        say('   ' + (f'the metadata is not in one piece on the partition (found whole at blocks {where}; its geometry at blocks '
                     f'{older}): f2fs scattered the file' if verdict == 3 else
                     f'another copy of the metadata on the partition is of this generation or a newer one (blocks {where}): '
                     'the loader could keep it') + f' -- logs/metadata-{tag}-{attempt}.bin')
        generation += 1
    die(f'the metadata was not written whole in four tries (logs/metadata-{tag}-*.bin): the loader would find none')


PROBE_SCRIPT = '''for f in /data/hakios/system /data/hakios/var; do
	if [ -e $f ]; then echo "SIZE $f $(stat -c %s $f)"; else echo "SIZE $f none"; fi
done
# the room in /data, read with the tools the port's tablet scripts already ran (df -P: one line, a field a column; no awk)
free_kb=$(df -Pk /data | tail -n 1 | tr -s ' ' | sed 's/^ //' | cut -d' ' -f4)
echo "FREE_KB $free_kb"
'''


def place(work, tag, system_bytes, var_bytes, always, network=None):
    """The place on the tablet's storage, in Android with root -- the port's dsu-put.sh and dsu-var-put.sh, command for
    command.  hakios-pin (a static ARM64 program with the kernel's ABI) is pushed and run as root: it refuses a file whose
    extents carry a flag but "last" and "merged" (encrypted, shared, unwritten), checks every extent against FIBMAP and the
    device, and pins only an empty file.  /data/hakios/system, a pinned file of the image's size: kept when it is that,
    pinned and whole, made else.  /data/hakios/var, a pinned file of VAR_BYTES -- the data volume's: two slots of var_store
    and the marker's block --, kept whatever it holds when it is of its size; made else, with zeros on its blocks (hakios-pin
    zeroraw: f2fs gives a new file the blocks of what was deleted before it, and var_store takes a slot it finds whole in
    them for the volume's own -- seen on the tablet: a volume made anew began where the one before had ended).  The marker
    (HAKIVAR1) in its last block, written whether the file was made or kept.  /data/hakios/fw, the tablet's own files for
    /fw (its sensors' registry, and the network to join when one is given: NETWORK, network_file's) as one tar archive, a
    pinned file: at `put' read off the tablet with root (read_tablet_files),
    the file made of the archive's size (or one of another size replaced), and the archive written into it through its map
    (hakios-pin putraw, read back and compared); at a boot, kept and mapped.  The user's applications (apps/NAME.app beside
    the launcher, `install`) are in that archive, under apps/.  The liblp metadata of the files in
    /metadata/hakios: written when a map is not what the state kept, or always (ALWAYS, for `put`).  The room in /data for
    the files is judged before any is made.  Nothing of the image is written here, and nothing outside /data/hakios and
    /metadata/hakios: the maps and the generation become the state's."""
    push(port_tool('hakios-pin', 'hakios-pin/hakios-pin'), 'hakios-pin')
    as_root(f'chmod 755 {REMOTE}/hakios-pin')[1] or die('hakios-pin could not be made runnable on the tablet')
    try:
        # --- the tablet's own files for /fw (its sensors' registry, the network to join): read off the tablet with root, an
        # archive made of them here -- at `put': a boot keeps what was put
        fw_files = read_tablet_files(work, network) if always else None
        mine = apps_bundles()                 # (the user's applications are among what the archive holds: said with it)
        of_yours = '' if not mine else f' and {len(mine)} application' + ('' if len(mine) == 1 else 's') + ' of yours'

        # --- what is there and what is free, before anything is made
        (work / 'hakios-probe.sh').write_text(PROBE_SCRIPT)
        push(work / 'hakios-probe.sh', 'hakios-probe.sh')
        said, well = as_root(f'sh {REMOTE}/hakios-probe.sh')
        free = re.search(r'^FREE_KB (\d+)$', said, re.M)
        if not well or not free:
            die(f'the room in /data could not be read: {one_line(said)}')
        free = int(free.group(1)) * 1024
        there = {}
        for name in ('system', 'var'):
            found_ = re.search(rf'^SIZE /data/hakios/{name} (\d+|none)$', said, re.M)
            there[name] = None if not found_ or found_.group(1) == 'none' else int(found_.group(1))
        # the data volume's file: of its size as the tablet has it (what it holds stays) unless a size is given
        if var_bytes is None:
            var_bytes = there['var'] if there['var'] is not None and var_size_valid(there['var']) else VAR_BYTES
        elif there['var'] is not None and there['var'] != var_bytes:
            say(f'   the data volume\'s file on the tablet is of {there["var"]} bytes: one of {var_bytes} is made in its place '
                '(what it holds is lost)')
        need = (0 if there['system'] == system_bytes else system_bytes) + (0 if there['var'] == var_bytes else var_bytes)
        if free < need + ROOM:
            wanted = [f'the image\'s file {system_bytes >> 20} MB'] if there['system'] != system_bytes else []
            if there['var'] != var_bytes:
                wanted.append(f'the data volume\'s file {var_bytes >> 20} MB')
            die(f'the room in /data is not enough: {free >> 20} MB free, and {", ".join(wanted)} to make, with {ROOM >> 20} MB '
                'left to Android beside them (--var-bytes makes a smaller data volume)')

        # --- the system image's file
        (work / 'hakios-prepare.sh').write_text(SYSTEM_SCRIPT.replace('@BYTES@', str(system_bytes)).replace('@ROOM@', str(ROOM))
                                                .replace('@ROOMMB@', str(ROOM >> 20)))
        push(work / 'hakios-prepare.sh', 'hakios-prepare.sh')
        said, well = as_root(f'sh {REMOTE}/hakios-prepare.sh', timeout=3600)
        said_room(said)
        for line in said.splitlines():
            if line.startswith(('kept: ', 'replaced: ')):
                say(f'   {line}')
        summary = re.search(rf'^extents (\d+) blocks {system_bytes // BLOCK} file-bytes {system_bytes} device-bytes (\d+) '
                            r'(pinned|not pinned)$', said, re.M)
        how = re.search(r'^STATE (kept|replaced|made)$', said, re.M)
        if not well or not summary or summary.group(3) != 'pinned' or not how:
            die(f'the system image\'s file could not be made and mapped: {one_line(" ".join(said.splitlines()[-2:]))}')
        say(f'   /data/hakios/system: {how.group(1)}, {system_bytes // BLOCK} blocks ({system_bytes} bytes) in '
            f'{int(summary.group(1))} extents of userdata, pinned')
        if how.group(1) != 'kept':
            unkeep('system.sha256')            # (another file: what the tablet was proved to hold is not there any more)
            unkeep('system.written')

        # --- the data volume's file
        (work / 'hakios-var-prepare.sh').write_text(VAR_SCRIPT.replace('@SYSIZE@', str(system_bytes))
                                                    .replace('@VARSIZE@', str(var_bytes)).replace('@ROOM@', str(ROOM))
                                                    .replace('@ROOMMB@', str(ROOM >> 20))
                                                    .replace('@FWMAKE@', str(len(fw_files[0])) if fw_files else ''))
        push(work / 'hakios-var-prepare.sh', 'hakios-var-prepare.sh')
        said, well = as_root(f'sh {REMOTE}/hakios-var-prepare.sh', timeout=3600)
        said_room(said)
        trouble = re.search(r'^SYSTEM: (.*)$', said, re.M)
        if trouble:
            die(f'the system image\'s file on the tablet is not as it was ({trouble.group(1)}): nothing of it was touched -- '
                '`put` places the image again')
        how = re.search(r'^STATE (kept|replaced|made)$', said, re.M)
        if not well or not how or not re.search(rf'^V extents \d+ blocks {var_bytes // BLOCK} file-bytes {var_bytes} '
                                                r'device-bytes \d+ pinned$', said, re.M):
            die(f'the data volume\'s file could not be made and mapped: {one_line(" ".join(said.splitlines()[-2:]))}')
        if not re.search(rf'^S extents \d+ blocks \d+ file-bytes {system_bytes} device-bytes \d+ pinned$', said, re.M):
            die(f'the system image\'s file could not be mapped: {one_line(" ".join(said.splitlines()[-2:]))}')
        for line in said.splitlines():
            if not line.startswith(('S ', 'V ', 'F ', 'FIRST ', 'STATE ', 'FWSTATE ', '== ')):
                say(f'   {line[:240]}')        # what hakios-pin said: pinned, blocks moved, blocks reserved
        system_map, var_map = map_lines(said, 'S '), map_lines(said, 'V ')
        (work / 'system.map').write_text(system_map)
        (work / 'var.map').write_text(var_map)
        extents, _, file_bytes = read_map(work / 'var.map', 'data volume')
        say(f'   /data/hakios/var: {how.group(1)}, {file_bytes // BLOCK} blocks ({file_bytes} bytes) in {len(extents)} extents, '
            'pinned')

        # --- the tablet's own files for /fw: the file's map; at `put', the archive written into the file -- onto its blocks of
        # the raw device through the map (hakios-pin putraw: every piece read back and compared), as the marker's block is
        fw_how = re.search(r'^FWSTATE (made|kept|none)$', said, re.M)
        fw_how or die(f'the tablet\'s own files for /fw: the script said no state of their file: '
                      f'{one_line(" ".join(said.splitlines()[-2:]))}')
        fw_map, fw_bytes = [], 0
        fw_new = map_lines(said, 'F ')         # the map as the file the state keeps (as the other two: from what hakios-pin said)
        if fw_how.group(1) != 'none':
            (work / 'fw.map').write_text(fw_new)
            fw_map, _, fw_bytes = read_map(work / 'fw.map', 'the tablet\'s own files for /fw')
            fw_map or die('the file of the tablet\'s own files for /fw could not be mapped: '
                          + one_line(" ".join(said.splitlines()[-2:])))
        if always:
            if not fw_files:
                keep('fw.none', 'the tablet keeps no files in /mnt/vendor/persist/sensors, and no network is given')   # (said)
            elif not fw_map:
                die('the file of the tablet\'s own files for /fw was not made: ' + one_line(" ".join(said.splitlines()[-2:])))
            else:
                unkeep('fw.none')         # (the tablet's own: there, and written)
                fw_bytes == len(fw_files[0]) or die(f'/data/hakios/fw is of {fw_bytes} bytes, the archive of {len(fw_files[0])}')
                (work / 'fw.tar').write_bytes(fw_files[0])
                push(work / 'fw.tar', 'fw.tar')
                said, well = as_root(f'cat {REMOTE}/fw.tar | {REMOTE}/hakios-pin putraw /data/hakios/fw /dev/block/by-name/userdata '
                                     f'{len(fw_files[0])}', timeout=300)
                well or die(f'the tablet\'s own files for /fw were not written into /data/hakios/fw: {one_line(said)}')
                say(f'   /data/hakios/fw: {fw_how.group(1)}, {fw_bytes} bytes in {len(fw_map)} extents of userdata, pinned: the '
                    f'tablet\'s own files for /fw ({fw_files[1]} of it, its sensors\' registry'
                    f'{"; and the network to join" if network is not None else ""}{of_yours}), written and read back')
        elif fw_map:
            say(f'   /data/hakios/fw: kept, {fw_bytes} bytes in {len(fw_map)} extents, pinned: the tablet\'s own files for /fw{of_yours}')

        # --- the marker in the data volume's file's last block (the kernel looks for it before it writes: HAKIVAR1): onto that
        # block of the raw device through the file's map, and read back
        marker = MARKER + (f'Made by hackios.py at {tag}. This is the last block of the file: the kernel looks for HAKIVAR1 here '
                           'before it writes.\n').encode()
        assert len(marker) <= BLOCK
        marker += bytes(BLOCK - len(marker))
        (work / 'var-marker.bin').write_bytes(marker)
        push(work / 'var-marker.bin', 'var-marker.bin')
        last = var_bytes // BLOCK - 1
        as_root(f'cat {REMOTE}/var-marker.bin | {REMOTE}/hakios-pin putblocks /data/hakios/var '
                f'/dev/block/by-name/userdata {last} 1', timeout=120)
        as_root(f'{REMOTE}/hakios-pin getblocks /data/hakios/var /dev/block/by-name/userdata {last} 1 > '
                f'{REMOTE}/var-marker.readback; chmod 644 {REMOTE}/var-marker.readback')
        pull('var-marker.readback', work / 'var-marker.readback')
        (work / 'var-marker.readback').read_bytes() == marker or die('the marker was not written as it is')
        say(f'   the marker is in the file\'s last block (block {last} of the file), as it was written')

        # --- the liblp metadata of the two files, into /metadata/hakios: again when a map is not what it was (a pin is not a
        # guarantee: a foreground garbage collection may move a file), or always, for `put`
        same = all((STATE / name).is_file() and (STATE / name).read_text() == new
                   for name, new in (('system.map', system_map), ('var.map', var_map)))
        fw_same = (((STATE / 'fw.map').is_file() and (STATE / 'fw.map').read_text() == fw_new) if fw_map
                   else not (STATE / 'fw.map').is_file())
        if always or not same or not fw_same or not (STATE / 'lp_metadata.generation').is_file():
            say(f'   the metadata: {write_metadata(work, tag)}')
        else:
            say('   both files are where they were: the metadata on the tablet says so already')
        for name in ('system.map', 'var.map'):
            shutil.copyfile(work / name, STATE / f'{name}.new')
            os.replace(STATE / f'{name}.new', STATE / name)
        if fw_map:
            (STATE / 'fw.map.new').write_text(fw_new)
            os.replace(STATE / 'fw.map.new', STATE / 'fw.map')
        else:
            (STATE / 'fw.map').unlink(missing_ok=True)
    finally:
        as_root('rm -f ' + ' '.join(f'{REMOTE}/{name}' for name in LEFT_ON_TABLET), timeout=60)


# ---- a session in the loader ------------------------------------------------------------------------------------------------

def fetch_log(path, timeout=120):
    """the loader's log as it stands ("oem log", then "get_staged") into PATH without its NUL bytes; None when nothing came"""
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(path.name + '.new')
    temporary.unlink(missing_ok=True)
    if not oem('log'):
        return None
    _, well = fb('get_staged', str(temporary), timeout=timeout)
    if not well or not temporary.is_file() or temporary.stat().st_size == 0:
        temporary.unlink(missing_ok=True)
        return None
    data = temporary.read_bytes().replace(b'\0', b'')
    temporary.unlink()
    path.write_bytes(data)
    return data


def max_download_size():
    """what the loader takes in one download over USB ("getvar max-download-size"): its download area, the firmware's
    reservation less a megabyte; 0 when it did not say"""
    said, _ = fb('getvar', 'max-download-size', timeout=30)
    found = re.search(r'^(?:fastboot: )?max-download-size: *(0x[0-9a-fA-F]+|\d+)', said, re.M)
    return int(found.group(1), 0) if found else 0


SEEN = re.compile(r'^dsu: lp_metadata at ([0-9a-f]+) of metadata: system_gsi (\d+) bytes in (\d+) extents, the first at '
                  r'sector ([0-9a-f]+)$', re.M)
KEPT = re.compile(r'^dsu: the copy kept: system_gsi (\d+) bytes in (\d+) extents, the first at sector ([0-9a-f]+) '
                  r'\(generation \d+, at ([0-9a-f]+) of metadata; \d+ copies seen, the others passed over\)$', re.M)
CONTESTED = re.compile(r'^dsu: two different copies of the metadata of one generation', re.M)


def dsu_found(said):
    """what the loader goes by, from its log: (the image's bytes, its extents, the sector of its first, where the metadata lies),
    or None.  What is compared is the copy the loader KEEPS -- its own word, "dsu: the copy kept: ...", of the highest
    generation --, not the last one it saw: the partition holds copies of older writings wherever f2fs left them, and the
    last one seen may be one of those.  A loader that says not which it keeps is gone by the last copy it saw; one that chose
    none ("two different copies of the metadata of one generation"), by nothing."""
    seen = [found[1:] + found[:1] for found in SEEN.findall(said)]       # (as "the copy kept" says it: the place last)
    kept_lines = KEPT.findall(said)
    if CONTESTED.search(said) or not (kept_lines or seen):
        return None
    found = (kept_lines or seen)[-1]
    return int(found[0]), int(found[1]), int(found[2], 16), int(found[3], 16)


def last_dsu(said):
    """the loader's last two words of the image ("dsu:" lines) on one line"""
    lines = [line for line in said.splitlines() if line.startswith('dsu:')]
    return one_line(' | '.join(line[:200] for line in lines[-2:]), 420)


def give_up(text, dsu_log=None):
    """a session that cannot go on: the loader's last words of the image (the "dsu:" lines of its log) where there are any,
    `fastboot reboot` -- the tablet back in Android --, and the end"""
    if dsu_log is not None and Path(dsu_log).is_file():
        for line in [line for line in Path(dsu_log).read_bytes().decode('utf-8', 'replace').splitlines()
                     if line.startswith('dsu:')][-3:]:
            say(f'   the loader: {line[:240]}')
    say('fastboot reboot')
    fb('reboot', timeout=30)
    die(text)


def crc_check(path, said, word='dsu'):
    """The loader's CRC-32 of each 256 MB of the image ("oem dsu crc": where it lies on the storage; "ramdisk": read into
    memory, in its log) against the image's: 0 the same, 3 they differ (what the tablet holds is not the image), anything
    else the check itself failed -- a fault of the host's, which says nothing of the tablet's copy.  The last piece is
    shorter and is not padded."""
    try:
        got = {int(m.group(1)): int(m.group(2), 16) for m in re.finditer(r'^%s crc (\d+): ([0-9a-f]+)$' % word, said, re.M)}
        want = {}
        with open(path, 'rb') as source:
            piece = 0
            while True:
                data = source.read(CRC_PIECE)
                if not data:
                    break
                want[piece] = zlib.crc32(data)
                piece += 1
    except OSError as error:
        say(f'   the check could not be made: {error}')
        return 2
    if not got:
        say('   the loader said no CRC: its log did not come')
        return 2
    if got != want:
        say('   the CRCs differ: the tablet %s, the image %s' % ([hex(got.get(i, 0)) for i in sorted(want)],
                                                                [hex(want[k]) for k in sorted(want)]))
        return 3
    say(f'   what was read back is the image, every 256 MB of it ({len(want)} pieces)')
    return 0


def png(path, width, height, stride, raw):
    """the loader's framebuffer -- 32 bits a pixel, B, G, R, X, as the firmware's GOP reports it -- as a PNG, with the zlib
    of Python: logs get a picture with nothing else installed"""
    rows = bytearray()
    for y in range(height):
        line = raw[y * stride:y * stride + width * 4]
        rgb = bytearray(width * 3)
        rgb[0::3], rgb[1::3], rgb[2::3] = line[2::4], line[1::4], line[0::4]
        rows += b'\0' + rgb                                   # the PNG's filter "none", a row at a time

    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body) & 0xffffffff)

    Path(path).write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)) +
                           chunk(b'IDAT', zlib.compress(bytes(rows), 6)) + chunk(b'IEND', b''))


def grab_screen(work):
    """the screen as the tablet shows it, while the loader is there ("getvar screen", "oem screenshot", "get_staged"):
    (width, height, bytes a row, the bytes), or None"""
    said, _ = fb('getvar', 'screen', timeout=10)
    found = re.search(r'^(?:fastboot: )?screen: *(\d+) (\d+) (\d+)$', said, re.M)
    if not found or not oem('screenshot', timeout=60):
        return None
    width, height, stride = map(int, found.groups())
    raw = work / 'screen.raw'
    _, well = fb('get_staged', str(raw), timeout=300)
    if not well or not raw.is_file() or raw.stat().st_size < stride * height:
        raw.unlink(missing_ok=True)
        return None
    return width, height, stride, raw.read_bytes()


def session(work, tag, t0, system, size, sha, secs, verify, resident, second):
    """One session of the loader, from its being on USB to the tablet's being back in Android: what the port's dsu-run.sh
    does, command for command.  A session that wrote or checksummed the image and could not have the kernel back 170 s in
    ends in a reboot, and the run is made in a new one (SECOND: not a third)."""
    dsu_log = LOGS / f'{tag}-dsu.log'
    # what the loader said as it started (its image's place, the payload's first page kept, the stage's watchdog told): before any
    # command of the launcher resets its log
    for line in (fetch_log(LOGS / f'{tag}-start.log') or b'').decode('utf-8', 'replace').splitlines():
        if re.search(r'image:|first page|alive|no payload', line):
            say(f'start: {line[:240]}')

    # --- what the loader found, against the map
    oem('dsu') or say('oem dsu did not answer OKAY (the loader\'s words follow)')
    said = (fetch_log(dsu_log) or b'').decode('utf-8', 'replace')
    found = dsu_found(said)
    want = map_triplet(STATE / 'system.map')
    if found is None:
        give_up(f'the loader found no DSU image ({last_dsu(said)})', dsu_log)
    if found[:3] != want:
        give_up(f'what the loader found is not the map\'s: found {found[0]} bytes in {found[1]} extents, the first at sector '
                f'{found[2]}, the metadata at {found[3]:#x}; the map says {want[0]} bytes in {want[1]} extents, the first at '
                f'sector {want[2]}: nothing written', dsu_log)
    say(f'the loader found the image\'s place as put mapped it: {found[0]} bytes in {found[1]} extents, the first at sector '
        f'{found[2]} of userdata, the metadata at {found[3]:#x} of the metadata partition')

    # --- the image into those blocks, when the tablet was not proved to hold it: the first time, or another image.
    # (state/system.written is an image a session wrote whole, every piece acknowledged, and did not get to checksum -- the
    # payload was too big for the loader's download area afterwards (below) --: the next session writes nothing, loads it
    # and checksums it, which proves what is on the tablet before anything runs)
    wrote, payload_again, check = False, True, False
    if kept('system.sha256') != sha and kept('system.written') != sha:
        wrote = True
        say(f'writing the image into its blocks, {CHUNK >> 20} MB at a time ({size} bytes) ...')
        began, at, pieces = time.time(), 0, 0
        while at < size:
            take = min(CHUNK, size - at)
            with open(system, 'rb') as source:
                source.seek(at)
                piece = source.read(take)
            len(piece) == take or give_up(f'{system.name} could not be read at {at} bytes', dsu_log)
            (work / 'piece.bin').write_bytes(piece)
            said, _ = fb('oem', 'dsu', 'patch', hex(at), timeout=30)
            'OKAY' in said or give_up(f'oem dsu patch at {at} refused: {one_line(said, 160)}', dsu_log)
            said, well = fb('stage', str(work / 'piece.bin'), timeout=600)
            well or give_up(f'the piece at {at} did not go in: {one_line(said, 200)}', dsu_log)
            at, pieces = at + take, pieces + 1
            if pieces % 16 == 0:
                say(f'   {at >> 20} MB, {since(began)} s')
        keep('system.written', sha)
        say(f'written in {since(began)} s')
        # The pieces were received in the payload's area, and the loader says there is no payload there any more: the payload --
        # the kernel, the small image, the arguments -- goes in again, if the loader's download area takes it.
        room = max_download_size()
        if room and (work / 'u880.payload').stat().st_size <= room:
            said, well = fb('stage', str(work / 'u880.payload'), timeout=300)
            well or give_up(f'the payload did not go in again: {one_line(said, 300)}', dsu_log)
        else:
            # The checksums need no payload: they are made, and the tablet is rebooted for a session whose boot image brings it
            payload_again = False
            say(f'the payload ({(work / "u880.payload").stat().st_size} bytes) is more than the loader takes into the payload\'s '
                f'area again ({room} bytes): not sent')

    # --- the image: proved where it lies on the storage, or (--resident) read into memory and proved there; or left alone
    # By default a proved image is not read into memory: the kernel reads it from the tablet's storage as a page of it is
    # wanted (the board's boot arguments ufs=2 ufs_native=1), and its 11.5 GB are not in the tablet's memory.  An image the
    # tablet was not proved to hold is proved before anything runs: the loader reads its blocks where they lie on the storage
    # and gives a CRC-32 of every 256 MB ("oem dsu crc") -- whatever the image's size.  Read into memory first, as --resident
    # has it ("oem dsu load"), and checksummed there ("oem ramdisk crc"), an image must fit the loader's window, about 7 GB
    # at the most.
    check = wrote or verify or kept('system.sha256') != sha
    if resident or check:
        if resident:
            said, well = fb('oem', 'dsu', 'load', hex(size), timeout=900)
        else:
            said, well = fb('oem', 'dsu', 'crc', hex(size), timeout=900)
        if not well or 'OKAY' not in said:
            # (the loader's log as it stands, and what it answered: a failure here is the loader's or the tablet's, and both
            # say so)
            fetch_log(dsu_log)
            give_up(f'the loader did not {"load" if resident else "checksum"} the image: {one_line(said, 300)}', dsu_log)
    if resident:
        read = re.search(r'^dsu: (\d+) bytes read into the resident area in (\d+) ms$',
                         (fetch_log(dsu_log) or b'').decode('utf-8', 'replace'), re.M)
        say(f'+{since(t0)} s: read from the tablet\'s storage: {read.group(1)} bytes in {read.group(2)} ms' if read
            else f'+{since(t0)} s: read from the tablet\'s storage')
    if check:
        # The checksums prove what the storage holds after the image was written into it, and again while the last proving did
        # not end well: state/system.sha256 is written after the check, and the image is trusted until it changes.
        if resident:
            fb('oem', 'ramdisk', 'crc', timeout=900)
            word = 'ramdisk'
        else:
            word = 'dsu'
        verdict = crc_check(system, (fetch_log(dsu_log) or b'').decode('utf-8', 'replace'), word)
        if verdict == 3:
            unkeep('system.sha256')
            give_up('what was read back from the tablet is not the image: nothing is run (run again to write it anew)',
                    dsu_log)
        verdict == 0 or give_up('the read-back could not be judged (a fault on this host\'s side, not a difference in the '
                                'tablet\'s copy): nothing is run, and the image\'s sha256 is kept', dsu_log)
        if kept('system.sha256') != sha:
            keep('system.sha256', sha)
    elif resident:
        say(f'+{since(t0)} s: the image on the tablet is the one proved when it was written: not checksummed again this time '
            '(--verify asks for it)')
    else:
        say(f'+{since(t0)} s: the image is not read into memory: the kernel reads it from the tablet\'s storage as it is needed '
            f'(the image proved when it was written; --verify asks for it again, --resident has it read in and mounted from '
            f'memory)')

    # --- a session that wrote or checksummed the image does not also run a kernel it could not see home
    # The stage's watchdog (240 s from the firmware's start) is off since the loader says it is alive, and a session is as
    # long as its seconds say; the rule is kept for the case it was made for: the tablet is rebooted, and the run is made in
    # a new session (the kernel starts some 40 s into one).
    late = (not second) and (check or not payload_again) and since(t0) + secs > 170
    if late or not payload_again:
        say((f'the image is in its place, {since(t0)} s into this session: too late to run the kernel under the stage\'s '
             'watchdog '
             f'(240 s from the firmware\'s start)' if late else
             'no payload in the loader (too big for its download area, after a write)') + ': the tablet is rebooted, and the run '
            'is made in a new session')
        say('fastboot reboot')
        fb('reboot', timeout=30)
        until(android_up_unstuck, 300)
        return boot(secs, verify, resident, second=True)

    # --- the payload over USB: the kernel and the small image
    room = max_download_size()
    size_of_payload = (work / 'u880.payload').stat().st_size
    if not room or size_of_payload > room:
        give_up(f'the payload ({size_of_payload} bytes) is more than the loader takes into the payload\'s place ({room} bytes)',
                dsu_log)
    said, well = fb('stage', str(work / 'u880.payload'), timeout=300)
    well or give_up(f'the payload did not go in: {one_line(said, 300)}', dsu_log)
    say(f'+{since(t0)} s: the payload sent over USB ({size_of_payload} bytes): the kernel and the small image')

    # --- the run
    oem('run') or give_up('oem run refused', dsu_log)
    time.sleep(5)
    if product() == LOADER:
        # the loader's log says which: a kernel that came back at once (its panic, if that is why) is not one that never left
        run_log = fetch_log(LOGS / f'{tag}-run.log')
        said = (run_log or b'').decode('utf-8', 'replace')
        early = next((line for line in said.splitlines() if 'kernel returned' in line), '')
        panicked = next((line for line in said.splitlines() if line.startswith('panic(')), '')
        if early:
            say(f'the kernel came back within 5 s of its start ({one_line(early)})' +
                (f' -- {one_line(panicked, 200)}' if panicked else ''))
            say(f'its log: {LOGS / f"{tag}-run.log"} ({said.count(chr(10))} lines)')
        else:
            said_now = ' | '.join(line for line in said.splitlines() if not line.startswith('== '))[:240]
            say(f'the kernel did not start: the loader is still there ({said_now})')
        give_up('nothing is run', run_log)
    began = time.time()
    say(f'+{since(t0)} s: the kernel is started ({secs} s): it comes back when its time is up; a hang is the watchdog\'s')

    def back():
        return product() == LOADER or any(one == 'device' for _, one in devices('adb'))

    until(back, secs + 150, step=2)
    home = product() == LOADER
    shot = None
    if home:
        say(f'+{since(began)} s after the start: back in the loader')
        run_log = LOGS / f'{tag}.log'
        data = fetch_log(run_log)
        if data is not None:
            shutil.copyfile(run_log, LOGS / 'last-run.log')
            say(f'its log: {run_log} ({data.count(bytes([10]))} lines); logs/last-run.log')
        shot = grab_screen(work)             # the screen as the tablet shows it at the end (the panel's framebuffer)
        say('fastboot reboot')
        fb('reboot', timeout=30)
    else:
        say(f'not back in the loader within {secs + 150} s (the kernel hangs: the watchdog\'s, or Android is back)')
    if shot:
        out = LOGS / f'screen-{tag}.png'
        png(out, *shot)
        say(f'the picture at the end of the run: {out}')
    up = until(android_up_unstuck, 240)
    say(f'Android up at +{since(t0)} s' if up else
        'Android is not up as a whole four minutes after: it is still starting, or the power key is wanted (held about ten '
        'seconds)')
    return 0 if home else 1


def boot(secs=None, verify=False, resident=False, second=False):
    """One run that ends in Android by itself: the tablet in Android (brought back there from the loader or the fastboot),
    the place looked after, the image's sum, the payload as this run needs it, then the loader's session"""
    for name in ('boot.img', 'u880.payload', 'system.apfs'):
        beside(name)
    system = HERE / 'system.apfs'
    system.stat().st_size % BLOCK == 0 or die(f'{system.name} is {system.stat().st_size} bytes: not a whole number of '
                                              f'{BLOCK}-byte blocks, and the loader writes whole blocks')
    if secs is not None and secs < 1:
        die('SECS: a number of seconds, at least 1')
    with tempfile.TemporaryDirectory() as scratch:
        work = Path(scratch)
        # the files judged and the sums made before the tablet is touched
        secs, payload, arguments = payload_for(secs)
        (work / 'u880.payload').write_bytes(payload)
        sha = sha256_of(system)
        left = gate('run')
        tag = stamp()
        LOGS.mkdir(exist_ok=True)
        STATE.mkdir(exist_ok=True)
        say(f'{clock()} Android up as a whole, battery {left}%; the place on the tablet\'s storage, looked after')
        place(work, tag, system.stat().st_size, None, False)
        with open(LOGS / 'runs.log', 'a') as runs:
            runs.write(f'{time.strftime("%Y-%m-%d %H:%M:%S")} boot.img and {system.name} from the tablet\'s storage ({secs} s): '
                       'the kernel returns when its time is up, a hang is the watchdog\'s, the loader resets by itself 180 s '
                       'after the host\'s last word; fastboot reboot at the end\n')
        say(f'{clock()} battery {left}%; to the bootloader')
        adb('reboot', 'bootloader', timeout=30)[2] or die('adb reboot bootloader failed')
        # the boot loader is looked for a long time: Android that has just started takes a minute and more to shut down
        # sometimes (seen on 2026-12-21), and one given up on is left in its boot loader
        gone = []                                  # the tablet seen gone from Android since the command

        def in_its_bootloader():
            """the tablet in its own boot loader, answering; one seen gone from Android and back in it went the other way"""
            where = state()
            if where == 'android':
                gone and die('the tablet left Android and came back to it, not to its boot loader: the command can be run again')
                return False
            gone.append(where)
            return where == 'fastboot' and product() == BOOTLOADER

        if not until(in_its_bootloader, 180):
            where = state()
            die('the tablet\'s own boot loader is on USB and answers nothing (seen once, 2026-12-21): hold its power key for '
                'about ten seconds -- it comes back in Android --, then run the command again' if where == 'fastboot' else
                f'the tablet\'s fastboot did not answer (the tablet is {where})')
        t0 = time.time()
        said, well = fb('boot', str(HERE / 'boot.img'), timeout=120)
        well or die(f'fastboot boot failed: {one_line(said, 200)}')
        until(lambda: product() == LOADER, 60) or die(f'the loader did not come up on USB ({product() or "nothing answers"})')
        say(f'+{since(t0)} s: the loader is on USB')
        try:
            return session(work, tag, t0, system, system.stat().st_size, sha, secs, verify, resident, second)
        finally:
            # nothing may be left in the loader: a session that was cut short -- an error, Ctrl-C -- ends as a whole one does
            if state() == 'loader':
                fb('reboot', timeout=30)


# ---- the commands ----------------------------------------------------------------------------------------------------------

def put(system=None, var_bytes=None, if_needed=False):
    """the system image's place on the tablet's storage, once an image"""
    system = Path(system) if system else HERE / 'system.apfs'
    if not system.is_file() and not system.is_absolute() and (HERE / system).is_file():
        system = HERE / system
    system.is_file() or die(f'no such system image: {system}')
    size = system.stat().st_size
    size % BLOCK == 0 or die(f'{system.name} is {size} bytes: not a whole number of {BLOCK}-byte blocks, and the loader writes '
                             'whole blocks')
    if var_bytes is not None and not var_size_valid(var_bytes):
        die(f'--var-bytes {var_bytes}: a multiple of {BLOCK}, at least {VAR_MIN} (two slots of 2 GiB and the marker\'s block), '
            'and an odd number of blocks')
    network = network_file()                     # (refused here, before anything is touched, when wifi.txt is not a network)
    digest = network_digest(network)
    bundles = apps_bundles()
    digest_apps = apps_digest(bundles)
    # (the tablet's own files for /fw are put too, or were not there to put: a place made by a launcher before them is made anew;
    # and a network given, changed or taken away since the last put is put -- the applications beside this script (apps/) too)
    if (if_needed and (STATE / 'system.map').is_file() and (STATE / 'var.map').is_file()
            and ((STATE / 'fw.map').is_file() or kept('fw.none'))):
        if kept('wifi.sha256') != digest:
            say(f'the network to join is not what was put last ({WIFI_FILE} beside this script): put again')
        elif kept('apps.sha256') != digest_apps:
            say(f'the applications beside this script ({APPS_DIR}/) are not what was put last: put again')
        elif bundles and kept('fw.none'):
            say('the tablet kept no files of its own for /fw, and applications are to be put: put again')
        else:
            try:
                if lpmeta.read_map(str(STATE / 'system.map'), 'image')[2] == size:
                    say(f'the place on the tablet is made for an image of {size} bytes already (state/): nothing to put')
                    return 0
            except SystemExit:
                pass
            say('the place on the tablet was made for another image: put again')
    left = gate('done')
    tag = stamp()
    STATE.mkdir(exist_ok=True)
    LOGS.mkdir(exist_ok=True)
    say(f'== the system image\'s place on the tablet\'s storage: {system.name} ({size} bytes) as /data/hakios/system, the data '
        f'volume as /data/hakios/var, both pinned, and the tablet\'s own files for /fw as /data/hakios/fw; battery {left}%')
    with tempfile.TemporaryDirectory() as scratch:
        place(Path(scratch), tag, size, var_bytes, True, network)
    if digest:
        keep('wifi.sha256', digest)
    else:
        unkeep('wifi.sha256')
    if digest_apps:
        keep('apps.sha256', digest_apps)
    else:
        unkeep('apps.sha256')
    say('== done: the loader writes the image into those blocks the first time a run is made, and the kernel reads it from '
        'them after')
    return 0


def install(file):
    """An application of the user's, into apps/ beside this script from an .ipa (its Payload/*.app) or from a bundle, and put on
    the tablet: with the tablet's own files for /fw, to be taken into the system at every boot (the small image's `apps`:
    darwin/userland/root26-darwin.sh).  A bundle that is there under the same name is replaced."""
    import zipfile
    path = Path(file)
    path.is_file() or path.is_dir() or die(f'no such application: {path}')
    kind = path.suffix.lower()
    kind in ('.ipa', '.app') or die(f'{path}: an .ipa (as a distributor\'s applications come) or a bundle ended in .app')
    (HERE / APPS_DIR).mkdir(exist_ok=True)
    if kind == '.app':
        name = path.name
        shutil.rmtree(HERE / APPS_DIR / name, ignore_errors=True)
        shutil.copytree(path, HERE / APPS_DIR / name, symlinks=True)
        count = sum(1 for one in (HERE / APPS_DIR / name).rglob('*') if one.is_file())
    else:
        try:
            archive = zipfile.ZipFile(path)
        except zipfile.BadZipFile:
            die(f'{path}: not a zip (an .ipa is one)')
        with archive:
            names = [n for n in archive.namelist() if n.startswith('Payload/') and n.count('/') >= 2 and '..' not in n.split('/')]
            bundles = sorted({n.split('/')[1] for n in names if n.split('/')[1].endswith('.app')})
            bundles or die(f'{path}: no Payload/*.app in it')
            for bundle in bundles:
                shutil.rmtree(HERE / APPS_DIR / bundle, ignore_errors=True)
                count = 0
                for n in names:
                    if not n.startswith(f'Payload/{bundle}/') or n.endswith('/'):
                        continue
                    target = HERE / APPS_DIR / n[len('Payload/'):]
                    target.parent.mkdir(parents=True, exist_ok=True)
                    mode = archive.getinfo(n).external_attr >> 16      # (as a zip of Unix keeps it: the file type with the mode)
                    if target.is_symlink():
                        target.unlink()
                    if stat.S_ISLNK(mode):           # (a framework's Versions: a link here too, to what it names there)
                        os.symlink(archive.read(n).decode(), target)
                    else:
                        with archive.open(n) as source:
                            head = source.read(4)
                            with target.open('wb') as out:
                                out.write(head)
                                shutil.copyfileobj(source, out)
                        target.chmod(0o755 if head in MACHO_MAGICS or mode & 0o111 else 0o644)   # (a Mach-O runs, whatever the zip says)
                    count += 1
    said = ' and '.join(one.name for one in apps_bundles())
    say(f'== {said}: {count} files in {APPS_DIR}/ beside this script; put on the tablet with the tablet\'s own files for /fw '
        '(the system takes them in at every boot)')
    return put()


def log():
    """the loader's log, fetched over USB"""
    where = state()
    last = LOGS / 'last-run.log'
    if where != 'loader':
        die('the loader is not on USB (the tablet is ' + where + '): its log is had while the loader is there, before a run '
            'and after it' + (f'; the last run\'s is {last}' if last.is_file() else ''))
    data = fetch_log(last)
    if data is None:
        die('the loader did not stage its log')
    say(f'log: {last} ({len(data)} bytes)')
    return 0


def screenshot(file=None):
    """what the tablet shows, as a PNG, while the loader is there"""
    state() == 'loader' or die('the loader is not on USB: a picture is had while the loader is there')
    out = Path(file) if file else HERE / 'screen.png'
    with tempfile.TemporaryDirectory() as scratch:
        shot = grab_screen(Path(scratch))
    if shot is None:
        die('the loader has no display, or its picture did not come')
    png(out, *shot)
    say(f'{out} ({shot[0]}x{shot[1]})')
    return 0


def reboot():
    """back to Android from wherever the tablet is"""
    where = state()
    if where == 'absent':
        die('the tablet is not on USB')
    if where == 'android':
        adb('reboot', timeout=30)[2] or die('adb reboot failed')
        say('rebooting Android')
    elif to_android(where):
        say('back to Android (half a minute or so)')
    if until(android_up_unstuck, 240):
        say('Android up')
    else:
        say('Android is not up as a whole four minutes later: it is still starting, or the power key is wanted (held about ten '
            'seconds)')
    return 0


def check():
    """what is needed is there, said one line each; the status says whether all of it is"""
    good = []

    def line(ok, what):
        good.append(ok)
        say(('ok    ' if ok else 'NO    ') + what)

    missing = 'not found: a platform-tools/ folder beside this script, or PATH'
    line(FASTBOOT is not None, f'fastboot: {FASTBOOT or missing}')
    line(ADB is not None, f'adb: {ADB or missing}')
    if FASTBOOT is None or ADB is None:
        return 0 if all(good) else 1
    seen, where = devices('adb'), state()
    if where == 'absent' and seen:
        line(False, f'the tablet: adb sees it as "{seen[0][1]}" -- "unauthorized" asks for USB debugging to be allowed on the '
             'tablet\'s screen')
    else:
        line(where == 'android', f'the tablet: {where}' +
             ('' if where == 'android' else ' -- boot brings it back to Android first'))
    if where == 'android':
        line(android_up(), 'Android up as a whole (sys.boot_completed)')
        line(root(), 'root (adb shell su: the place on the tablet\'s storage needs it)')
        left = charge()
        if left is None:
            line(False, 'the battery: its charge could not be read (adb, root)')
        else:
            line(left >= BATTERY_MIN, f'the battery: {left}%' +
                 ('' if left >= BATTERY_MIN else f' -- under {BATTERY_MIN}%: nothing is run'))
    for name in ('boot.img', 'u880.payload', 'system.apfs'):
        path = HERE / name
        line(path.is_file(), f'{name}: {path.stat().st_size if path.is_file() else "not beside this script"}'
             + (' bytes' if path.is_file() else ''))
    if (HERE / 'u880.payload').is_file():
        try:
            secs, _, arguments = payload_for(None)
            line(True, f'u880.payload: the kernel runs {secs} s (boot SECS says otherwise), {len(arguments.split())} arguments, '
                 'the loader kept on USB')
        except SystemExit as refused:
            line(False, str(refused).removeprefix('hackios: '))
    for name, under in (('hakios-pin', 'hakios-pin/hakios-pin'), ('lpmeta.py', 'lpmeta.py')):
        path = found(name, under)
        line(path is not None, f'{name}: {path or f"neither beside this script nor at tools/{under} above"}')
    image = HERE / 'system.apfs'
    if image.is_file():
        size = image.stat().st_size
        if size % BLOCK:
            line(False, f'system.apfs: {size} bytes, not a whole number of {BLOCK}-byte blocks')
        elif not (STATE / 'system.map').is_file() or not (STATE / 'var.map').is_file():
            line(True, f'the place on the tablet: not made yet -- put {image.name} makes it, once an image (run.sh does)')
        else:
            there = read_map_quietly(STATE / 'system.map')
            line(True, f'the place on the tablet: made for an image of {there} bytes' +
                 ('' if there == size else f', and this one is {size} bytes: put places it again (run.sh does)') +
                 '; the boot says whether the tablet holds this image already or writes it (about three minutes, once)')
            fw = STATE / 'fw.map'
            line(True, 'the tablet\'s own files for /fw (its sensors\' registry): '
                 + (f'{read_map_quietly(fw)} bytes on the tablet' if fw.is_file()
                    else 'none put yet -- put reads them off the tablet, with the image\'s place'))
            try:
                network = network_file()
                line(True, 'the network to join: ' + (f'{WIFI_FILE} beside this script (put writes it into /data/hakios/fw)'
                                                      if network else f'none given -- {WIFI_FILE} beside this script, the name on '
                                                      f'its first line and the passphrase on its second, and put'))
            except SystemExit:
                line(False, f'the network to join: {WIFI_FILE} beside this script is not a name and a passphrase (said above)')
    return 0 if all(good) else 1


def read_map_quietly(path):
    """the file's bytes as a map of the state says (0 when it cannot be read)"""
    if lpmeta is None:
        return 0
    try:
        return lpmeta.read_map(str(path), 'image')[2]
    except (SystemExit, OSError, ValueError):
        return 0


def main():
    global FASTBOOT, ADB, lpmeta
    if sys.version_info < (3, 10):
        die(f'python 3.10 or newer is needed (this is {sys.version.split()[0]})')
    FASTBOOT, ADB = find_tool('fastboot'), find_tool('adb')
    parser = argparse.ArgumentParser(prog='hackios.py', description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command')
    commands.add_parser('check', help='what is needed is there')
    given = commands.add_parser('put', help='the system image\'s place on the tablet, once an image, the tablet\'s own files for '
                                                '/fw read off it, and wifi.txt and apps/ beside this script')
    given.add_argument('system', nargs='?', help='the system image (system.apfs beside this script)')
    given.add_argument('--var-bytes', type=int, help=f'the size of the data volume\'s file ({VAR_BYTES} unless given)')
    given.add_argument('--if-needed', action='store_true', help='only when the place is not made for this image')
    given = commands.add_parser('boot', help='one run, ending in Android by itself')
    given.add_argument('secs', nargs='?', type=int, help='how long the kernel runs (the image\'s own length)')
    given.add_argument('--verify', action='store_true',
                       help='the image on the tablet read back and proved first, as after a writing')
    given.add_argument('--resident', action='store_true', help='the image read into memory and mounted from there')
    given = commands.add_parser('install', help='an application of your own into apps/ beside this script, and put on the tablet')
    given.add_argument('file', help='the application: an .ipa or a bundle ended in .app')
    commands.add_parser('reboot', help='back to Android from wherever the tablet is')
    commands.add_parser('log', help='the loader\'s log over USB')
    given = commands.add_parser('screenshot', help='what the tablet shows, as a PNG')
    given.add_argument('file', nargs='?', help='where to write it (screen.png beside this script)')
    commands.add_parser('state', help='where the tablet is')
    options = parser.parse_args()
    if not options.command:
        parser.print_help()
        return 2
    if options.command in ('put', 'boot', 'install') or (options.command == 'check' and found('lpmeta.py', 'lpmeta.py')):
        lpmeta = load_lpmeta()
    if options.command == 'check':
        return check()
    if options.command == 'put':
        return put(options.system, options.var_bytes, options.if_needed)
    if options.command == 'boot':
        return boot(options.secs, options.verify, options.resident)
    if options.command == 'install':
        return install(options.file)
    if options.command == 'log':
        return log()
    if options.command == 'screenshot':
        return screenshot(options.file)
    if options.command == 'reboot':
        return reboot()
    say(state())
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        say('\nhackios: interrupted')
        sys.exit(130)
