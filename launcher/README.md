# The launcher

HakiOS on the Alldocube U880 from Linux or Windows with one command, and nothing flashed: `run.sh` or `run.bat` puts the system
image's place on the tablet's own storage once and boots the system, and the tablet is in Android again by itself when the run is
over.  The tablet in Android, USB debugging on, with root for `adb shell su` (the tablet's is APatch) and at 25 % of battery or
more; on the computer python3 (3.10 or newer, nothing else) and `platform-tools` -- adb and fastboot,
[developer.android.com/studio/releases/platform-tools](https://developer.android.com/studio/releases/platform-tools) -- in PATH
or in a `platform-tools/` folder beside these files.

| File | What it is |
| --- | --- |
| `hackios.py` | The launcher, with the commands below: Python's standard library alone. |
| `run.sh`, `run.bat` | The one command: `check`, then `put --if-needed`, then `boot` -- `run.sh [SECONDS]` |

A release directory is these three files with beside them `boot.img` and `u880.payload` (made by
[tools/boot-image.py](../tools/boot-image.py)), `system.apfs`, `hakios-pin` and `lpmeta.py`
([tools/hakios-pin](../tools/hakios-pin), [tools/lpmeta.py](../tools/lpmeta.py)).  Run from a checkout of the repository, the
launcher finds the last two under `tools/`.

## The commands

    python3 hackios.py check                 what is needed is there: adb and fastboot, the tablet, Android as a whole, root, the
                                             battery, the files, the image's place on the tablet
    python3 hackios.py put [SYSTEM.APFS]     the system image's place on the tablet's storage, once an image, the tablet's own
                                             files for /fw (its sensors' registry) read off it, and wifi.txt beside this
                                             script, when there is one (the network to join: below):
                                             [--var-bytes BYTES] the data volume's file (16 GiB and 4 KiB unless given, or as the
                                             tablet has it); [--if-needed] only when the place is not made for this image, or
                                             the network is not what was put last
    python3 hackios.py boot [SECS]           one run, ending in Android by itself: the kernel runs SECS (the image's own length
                                             when none is given); [--verify] the image on the tablet proved first, where it lies;
                                             [--resident] it read into memory and mounted from there
    python3 hackios.py reboot                back to Android from wherever the tablet is
    python3 hackios.py log                   the loader's log over USB (logs/last-run.log): while the loader is there
    python3 hackios.py screenshot [FILE]     what the tablet shows, as a PNG, while the loader is there
    python3 hackios.py state                 where the tablet is: android, fastboot, loader or absent

The first boot of an image writes it (164 to 172 s over USB in the port's records: 4.4 GB in pieces of 32 MB; 27.2's 5.1 GB:
190 s; its whole system volume, 11.5 GB: 419 s), then proves it where it lies (`oem dsu crc`: the loader reads the blocks of
the tablet's storage, a CRC-32 of every 256 MB: about a minute for 11.5 GB), and as that session has no time left for the kernel, reboots the tablet
and makes the run in a new one: the first `run.sh` is the long one.  An image proved is trusted until it changes -- the kernel reads it from the storage as a page
of it is wanted --, and a boot is some twenty seconds from Android to the kernel's start, SECS of the system, and about a
minute back to Android.

What you see: the lock screen unlocks by itself, and the home screen comes with all its icons -- on a first boot a minute or
so in, while LaunchServices' database is made again, on the boots after it at once.

## What it does on the tablet

Nothing is flashed: `fastboot boot boot.img` starts the firmware and HakiOS's loader from RAM, and the loader stays on USB.
The launcher's fastboot is `boot`, `stage`, `get_staged`, `getvar`, `reboot` and five `oem` commands, and nothing else goes
through it; no partition is written but by the loader, into the image's own blocks (`oem dsu patch`).

With root, and nothing outside these places:

| Where on the tablet | What | When |
| --- | --- | --- |
| `/data/hakios/system` | A pinned file of the image's size: its blocks are the image's, written by the loader in plaintext where Android never reads | `put`, once an image (kept while it is of this size, pinned and whole) |
| `/data/hakios/var` | A pinned file for the data volume: two slots of var_store and a block with the marker `HAKIVAR1` in its last, read and written by the kernel itself; made empty, zeros on its blocks (f2fs would give a new file the blocks of what was deleted before, and var_store would find the data volume that was in them) | `put`; the marker again at each `boot` |
| `/data/hakios/fw` | A pinned file holding the tablet's own files for `/fw` as one tar archive: its sensors' registry (`/mnt/vendor/persist/sensors/`), which no image has -- each tablet's calibration is its own --, and `wifi.txt` beside the launcher as the file `network` when there is one; the kernel serves them before the image's files (`board/tablet_fw.c` of the kernel's repository) | `put` reads them off the tablet and writes the file, each time (a file of another size is replaced) |
| `/metadata/hakios/lp_metadata` | liblp metadata naming the files' extents (`system_gsi`, `hakios_var`, `hakios_fw`), as Android's Dynamic System Updates name theirs -- what the loader's `oem dsu` and the kernel look for | `put`, and at a `boot` when a file's map is not what it was (a pin is not a guarantee) |
| `/data/local/tmp` | hakios-pin and the scripts of a moment; removed as soon as each step is over | every `put` and `boot` |

    python3 hackios.py install APP.IPA      an application of your own: its bundle into apps/ beside this script (from the .ipa's
                                             Payload, or a bundle ended in .app as it is), and `put`

Beside the launcher, `state/` keeps what was made (the two maps, the metadata's generation, the image proved: by its SHA-256)
and `logs/` what came back (the loader's logs, the run's log as `last-run.log`, the picture at the end of the run, a line a run
in `runs.log`).  Neither is any use to another tablet or another computer: both are made again by `put`.

## The network to join

A release carries no network: a network is its owner's.  The kernel's Wi-Fi driver joins one network, named in a file -- its
name on the first line, its passphrase on the second (`board/wifi.c` of the kernel's repository) -- and looks for that file among
the tablet's own files for `/fw` first.  So to have Wi-Fi, put a text file beside this script named `wifi.txt`:

    the network's name
    its passphrase

and run `put` (`run.sh` does, by `put --if-needed`, whenever the file is not what was put last; a blank file is none).  It must be
a WPA2 network, with a passphrase of 8 to 63 bytes.  The file is written into `/data/hakios/fw` on the tablet, beside the image:
into no image, and not under `state/` (a digest only, to know when it changed); nothing of it is said, here or in the run's log
(which says how long the name and the passphrase are).  Without a `wifi.txt` the radio is up and waits to be asked -- the system's
own Wi-Fi settings do not join a network yet -- and the run's log says `wifi: no network to join was given`.

## Your applications

An image carries the system's applications only.  To have one of your own -- an open-source application's build, an `.ipa` you
have the right to -- beside these files:

    python3 hackios.py install PATH/TO/It.ipa          (or a bundle: PATH/TO/It.app)

Its bundle is put into `apps/` beside this script (whatever the `.ipa`'s `Payload/` holds, a Mach-O made executable whatever
the zip says), and with the tablet's own files for `/fw` on the tablet (`/data/hakios/fw`, as `wifi.txt` is): into no image, and
under `state/` a digest only, so that `put --if-needed` puts again when an application is added or changed.  At every boot the
system's small image gives each a container of its own, where the system keeps an application of the user's, and has
LaunchServices look at it (`apps restore`, a job of the image's own list): it is on the home screen with the system's, and has the
libraries of ours the system's applications have (the haptics').  Nothing is signed here: the bundle is taken as it is.

To take one out, take its bundle out of `apps/` and `put`: the boot after finds it among the applications the archive does not
carry, and shows it out of the system with its data.  The tablet's own files and the applications together are at most 1 GB.

An application as the App Store delivers it is encrypted for Apple's FairPlay, and runs on the device Apple encrypted it for:
this takes no such bundle, and nothing here makes one run.

## The rules of a run

As the port's own scripts keep them ([docs/DESIGN.md](../docs/DESIGN.md)):

- **Nothing is flashed.**  The tablet's partitions are Android's; a reboot is Android's.
- **Nothing needs hands at the tablet.**  A run is started from Android, and it ends in Android: the kernel hands control back
  when its time is up (`loader_return_after`, SECS); a hang is the hypervisor watchdog's; a host that goes away leaves a loader
  that resets by itself 180 s after its last word; and the launcher's last command is always `fastboot reboot`.
- **Under 25 % of battery nothing is run, and nothing before Android is up as a whole.**
- **The tablet is left in Android as a whole.**  After a run the launcher waits for Android up as a whole; where the host's
  adb server has held the tablet "offline" for a minute (seen on 2026-12-24: the tablet was up, and `adb devices` said
  offline for minutes after the tablet had been the loader, the firmware's fastboot and Android in one session), the
  server is started again and the waiting goes on.
- **What is run is seen home.**  The payload must keep the loader on USB (its `usb` entry) and must say how long the kernel runs
  (`loader_return_after`); a payload without either is refused.  What the loader found on the storage is compared with the map
  before anything is written or run; an image the tablet was not proved to hold is proved where it lies (the loader's CRC-32
  of every 256 MB of the tablet's blocks, against the image's) before a kernel is started from it; a run that comes back at once is told apart from one that never left, with its
  log's first words.
