# tools

The images of a boot, made in the build container from this repository and an IPSW of Apple's (below), and what the
launcher ([launcher/](../launcher)) needs, made from what the CI builds; and the system image's place on the tablet's own
storage ([docs/DESIGN.md](../docs/DESIGN.md), "The place of the system image").

| File | What it is |
| --- | --- |
| `ios26-build.sh` | The steps of the images, in the container (`docker/build.sh image [STEP...]`): the IPSW unpacked, the loader, the libraries, the small image, the system image, the camera resources, the boot image |
| `rc.jobs` | What `/hakios/sbin/init` runs on the tablet after the small image's first lines: the lock screen's unlock, and the tree's own list |
| `camera-resources.py` | The identity's camera resources off the system image (CMCapture.framework/J410: what needs an iPhone's ISP turned off), staged for the small image's /cmcapture |
| `boot-image.py` | `boot.img` and `u880.payload` from the kernel, the loader, the firmware's three files, the small image and the device package: what `fastboot boot` starts and what the launcher sends before `oem run` |t boot` starts, and what the launcher sends over USB before `oem run` |
| `lpmeta.py` | The liblp metadata that names the system image's and the data volume's pinned files in userdata, from their maps: what the loader's `oem dsu` and the kernel look for in the `/metadata` partition.  The launcher writes the file through this one |
| `hakios-pin/hakios-pin.c` | A static ARM64 program with the kernel's ABI and nothing from libc, run as root on the tablet: it makes, pins, allocates and maps the files, and writes and reads blocks of the raw device through a file's map |
| `hakios-pin/build.sh` | Builds it: in the container of `docker/` when that is running, on the host otherwise with clang and lld |

## ios26-build.sh: the images

    IPSW=FILE docker/build.sh image            # every step, in its order: unpack loader libraries small system camera small boot
    docker/build.sh image small boot           # the steps named, as often as wanted
    SECS=900 BOOT_ARGS="--boot-arg metal=0" docker/build.sh image boot

Run in the build container (docker/run.sh makes it), the kernel built (`docker/build.sh kernel`) and the firmware's three
files there (`uefi/apply.sh`, `uefi/build.sh`), with the IPSW of iPad16,1, iPadOS 26.6.2 (23G90) under `build/ipsw/` or
named by `IPSW=`.  The steps are the common repository's own, in the order of its Documentation/darwin26-boot.md; what is the
tablet's is its device package (the board of the kernel, the loader and the small image), its firmware (`firmware/u880`: the
small image's /fw), its libraries' plug-in (`darwin/userland/vt26.sh` of the tree), its jobs (`tools/rc.jobs`), and the boot
image of its firmware and its loader.  What comes out:

| Under | What |
| --- | --- |
| `build/ios26/` | The IPSW unpacked (`rootfs`, `cryptex`, `dyld-strip`: the dyld shared cache through pacstrip, `DeviceTree.bin`, `var.skel`), `obj/`: the libraries, `root26-darwin.apfs`: the small image (/hakios), `jobs26` and `obj/stage0` for the system image, `system.apfs`: the system volume, `extra/`: the camera resources |
| `build/image/` | `boot.img`, `u880.payload`, `cmdline`, and `small-usb`, the mark that the kernel and the small image go over USB |

The small image is the kernel's first root when the system image is on the tablet's storage (the tree's `STAGE0DSU=1` of
`darwin/userland/root26-darwin.sh`): its `/sbin/launchd` is stage0dsu, which mounts `/dev/ufs_dsu` as the root and the small
image on `/hakios`.  The boot arguments are the board's and `phone_u880_defconfig`'s (the tree's `arch/arm64/configs/`), with
`loader_return_after` from `SECS` (the launcher sets it anew for each run).  The sensors' registry of a tablet (its
calibration: `firmware/pull.sh --write` reads it into `build/firmware-tablet/`) goes into the image's /fw/sensors when it is
there; a CI's image has none, and the sensors' hub does not know its sensors without it.

## boot-image.py

    python3 tools/boot-image.py                    # everything from where the build of this repository puts it
    python3 tools/boot-image.py --root SMALL.APFS --kernel MACH.DEVELOPMENT.BCM2837 --loader LOADER.EFI --uefi DIR \
        --boot-arg NAME=VALUE --secs 300 --out DIR  # any of it from elsewhere; its docstring says each

Writes `boot.img` (the firmware with a payload that carries the loader alone, kept on USB by its `usb` entry), `u880.payload`
(the kernel packed with LZ4, the small image, the loader and the arguments) and `cmdline` (the arguments, for the record) into
`--out`, `build/image/` by default.  By default it reads, from the repository's root: the kernel's tree
`build/hakios-xnu-kernel` (made by `kernel/apply.sh`; its own `tools/image.py` and `arch/arm64/boot/mkboot.py` do the packing
here), the kernel `build/xnu-12377-hakios/BUILD/obj/mach.development.bcm2837`, the loader
`build/hakios-xnu-kernel/arch/arm64/boot/loader.efi` (built with `PAYLOAD_BASE=0xBFA00000`, `docker/env.sh`), the firmware's
`SILICIUM_UEFI.fd`, `BootShim.bin` and `device-tree.dtb` in `build/uefi/` (`uefi/build.sh`), the device package `board.dts` and
`soc.dtsi`, and the small image `root26-darwin.apfs`.  The kernel is packed through liblz4 (by ctypes), which the build host has
as the container does; `--kernel-raw` does without it.  The system image is not an input: it is the tablet's storage's
(`launcher/hackios.py put`).

The launcher rewrites two arguments of the payload it sends -- `loader_return_after` (the run's SECS) and, where the image has
one, `epoch` -- so an image serves every length of run.

## lpmeta.py and hakios-pin: where they belong

Both are here, under `tools/`, and the launcher calls them from here in a checkout (or from beside itself in a release
directory, where the packaging puts them):

- `hakios-pin` is built, not written: its source and its build are a build matter, as the loader's is (`docker/build.sh loader`
  builds that one; `tools/hakios-pin/build.sh` builds this one, in the same container).  What the launcher needs is the binary,
  which it pushes to the tablet; nothing else uses it.
- `lpmeta.py` is the byte format of the metadata on the tablet, written once (for the record: `python3 tools/lpmeta.py MAP
  OUTPUT [VAR-MAP]`, from the maps hakios-pin made) and written by the launcher (`put`, and again when a map changed).  The
  launcher imports it rather than carrying a second copy of the format.

On its own:

    python3 lpmeta.py MAP OUTPUT [VAR-MAP]       # the metadata of a system image's file (and of the data volume's)
    tools/hakios-pin/build.sh                    # -> tools/hakios-pin/hakios-pin, the program of 26 KB the launcher pushes

## A release directory

What a user gets, in one directory: `launcher/` as it is here, what `boot-image.py` wrote (`boot.img`, `u880.payload`),
`system.apfs`, and `lpmeta.py` and `hakios-pin` beside `hackios.py`; `platform-tools/` beside them or in PATH.  Then
`./run.sh` (Linux, macOS) or `run.bat` (Windows).  The program `hakios-pin` is a build product (as `boot.img` is): it is made
by its `build.sh` and not kept in the repository.
