# tools

The images of a boot, made in the build container from this repository and an IPSW of Apple's (below), and what the
launcher ([launcher/](../launcher)) needs, made from what the CI builds; and the system image's place on the tablet's own
storage ([docs/DESIGN.md](../docs/DESIGN.md), "The place of the system image").

| File | What it is |
| --- | --- |
| `ios-build.sh` | The steps of the images, in the container (`docker/build.sh image [STEP...]`), for 27.2 as for 26.6.2 (`IPSW=FILE`; the unpacked IPSW under `build/ios27`, `build/ios26`: `--dir` says where): the IPSW unpacked, the loader, the libraries, the GPU's user space, TrollStore and its helper, the small image, the system image, the camera resources, the boot image |
| `gpu/build.sh` | The user space of the GPU: Mesa's Turnip for the Adreno 732, and the tree's Metal plug-in over Metal on Vulkan (AdrenoMetal, metal2vulkan), each source at a named version with the port's patches beside it (`docker/build.sh gpu [STEP...]`) |
| `gpu/native-metal/build.sh` | NativeMetal, UniXNU's native Metal for the Adreno (AIR to ir3 by Mesa, PM4 of its own, no Vulkan), at the commit the script names with the port's patches and files beside it, over the port's transport to the kernel's GPU service -- asked for by name (`docker/build.sh gpu native [STEP...]`): `NativeAdrenoMetal.bundle`, which the system image puts on the system volume itself, and `nmtest`, the test tool of the first pixels |
| `trollstore/build.sh` | TrollStore, the application installer, and its root helper: iola1999's branch of TrollStore at the commit the script names, with the port's two patches beside it (`patches/`), built as the port's own programs are -- `TrollStore.app`, which the system image puts in `/Applications`, and `trollstorehelper`, which the small image puts in `/hakios/bin` -- into `build/ios27/obj` (`docker/build.sh image trollstore`, the step of `ios-build.sh`; its work under `build/trollstore/`) |
| `rc.jobs` | What `/hakios/sbin/init` runs on the tablet after the small image's first lines: the lock screen's unlock, the tree's own list, and whether the network joined works end to end (the tree's `net_test fetch` of Apple's test page) |
| `camera-resources.py` | The identity's camera resources off the system image (CMCapture.framework/J410: what needs an iPhone's ISP turned off), staged for the small image's /cmcapture |
| `boot-image.py` | `boot.img` and `u880.payload` from the kernel, the loader, the firmware's three files, the small image and the device package: what `fastboot boot` starts and what the launcher sends before `oem run` |t boot` starts, and what the launcher sends over USB before `oem run` |
| `lpmeta.py` | The liblp metadata that names the system image's and the data volume's pinned files in userdata, from their maps: what the loader's `oem dsu` and the kernel look for in the `/metadata` partition.  The launcher writes the file through this one |
| `hakios-pin/hakios-pin.c` | A static ARM64 program with the kernel's ABI and nothing from libc, run as root on the tablet: it makes, pins, allocates and maps the files, and writes and reads blocks of the raw device through a file's map |
| `hakios-pin/build.sh` | Builds it: in the container of `docker/` when that is running, on the host otherwise with clang and lld |

## ios-build.sh: the images

    IPSW=FILE docker/build.sh image            # every step, in its order: unpack loader libraries gpu small system camera small boot
    docker/build.sh image small boot           # the steps named, as often as wanted
    SECS=900 BOOT_ARGS="--boot-arg gpu=0" docker/build.sh image boot   # the boot image alone, one argument replaced (here: all drawn in software)

Run in the build container (docker/run.sh makes it), the kernel built (`docker/build.sh kernel`) and the firmware's three
files there (`uefi/apply.sh`, `uefi/build.sh`), with the IPSW of iPad16,1 (27.2, 24B119, under `build/ipsw/`; 26.6.2 the same way) or
named by `IPSW=`.  The steps are the common repository's own, in the order of its Documentation/darwin26-boot.md; what is the
tablet's is its device package (the board of the kernel, the loader and the small image), its firmware (`firmware/u880`: the
small image's /fw), its libraries' plug-in (`darwin/userland/vt26.sh` of the tree), its jobs (`tools/rc.jobs`), and the boot
image of its firmware and its loader.  What comes out:

| Under | What |
| --- | --- |
| `build/ios27/` | The IPSW unpacked, in a directory named by its major version (`--dir` prints it; the tree's `mkjobs.py` reads the version from the name) (`rootfs`, `cryptex`, `dyld-strip`: the dyld shared cache through pacstrip, `DeviceTree.bin`, `var.skel`), `obj/`: the libraries, `root26-darwin.apfs`: the small image (/hakios), `jobs26` and `obj/stage0` for the system image, `system.apfs`: the system volume, `extra/`: the camera resources |
| `build/image/` | `boot.img`, `u880.payload`, `cmdline`, and `small-usb`, the mark that the kernel and the small image go over USB |

The small image is the kernel's first root when the system image is on the tablet's storage (the tree's `STAGE0DSU=1` of
`darwin/userland/root26-darwin.sh`): its `/sbin/launchd` is stage0dsu, which mounts `/dev/ufs_dsu` as the root and the small
image on `/hakios`.  The boot arguments are the board's and `phone_u880_defconfig`'s (the tree's `arch/arm64/configs/`), with
`loader_return_after` from `SECS` (the launcher sets it anew for each run).  No sensors' registry of a tablet goes into the
image: it is each tablet's calibration, and the launcher reads it off the tablet at `put` into `/data/hakios/fw`
(`launcher/hackios.py`; `docs/DESIGN.md`, "The sensors' registry").

## gpu/build.sh: the user space of the GPU

    docker/build.sh gpu                         # every step: compiler turnip m2v metal
    docker/build.sh gpu metal                   # the plug-in linked anew (after an edit of components/metal, or of a patch)

What a boot with `gpu=1 metal=1 metal_m2v=1` needs beside the kernel's driver, each source at the version the script names:

| Step | Of what | What comes out |
| --- | --- | --- |
| `compiler` | Mesa 25.0.7, the tree's own `components/metal/plugin/tools/mk-mesa.sh` (its AIR front end and ir3) | the compiler for arm64 under `build/xnu-12377-hakios-deps/build/mesa/`, with the venv and the Vulkan headers the other steps take |
| `turnip` | Mesa 26.3.2 (archive.mesa3d.org, by its hash) with `tools/gpu/mesa/`: six Darwin patches and `hakios-drm/`, libdrm's stand-in over the kernel's GPU service; with Mesa's disk cache of compiled variants built,
which on the Metal-on-Vulkan road the Metal plug-in keeps under `/private/var/db/turnip/UID/` (`HakiosMetalCA.m`; the options kept as one
sum, a tree configured with others made again) | `build/ios27/obj/libvulkan_freedreno.dylib` |
| `m2v` | UniXNU/AdrenoMetal at `243d63c` with eight patches, steelbrain/metal2vulkan at `624bab3` with the bridge's patches and four of the port's (`tools/gpu/m2v/`; `ios16-compat.h`: what the 16.5 SDK lacks of 17's); Rust's stable with the target `aarch64-apple-ios` | `build/gpu/m2v/out/frontend.o` and `libadreno_metal_bridge.a` |
| `metal` | the tree's plug-in, `components/metal/plugin`, in arm64 with those linked in (the five `native_bridge_metal_*` functions it imports weakly) | `build/ios27/obj/HakiosMetal` |

The small image takes both from `build/ios27/obj/` (`root26-darwin.sh`: every library of it into `/hakios/lib`, `HakiosMetal` as
`/hakios/lib/HakiosMetal.bundle`), and the system image links the bundle into `/System/Library/Extensions`, where Metal opens it.

## trollstore/build.sh: TrollStore and its helper

    docker/build.sh image trollstore        # every step: fetch helper app sign (tools/ios-build.sh's step `trollstore')
    docker/build.sh run 'tools/trollstore/build.sh sign'     # one step alone, after a change to a patch or to the script

TrollStore ([opa334/TrollStore](https://github.com/opa334/TrollStore), MIT; here [iola1999's branch](https://github.com/iola1999/TrollStore),
which follows iPadOS 26 and keeps the first generation's interface, at the commit the script names) installs applications on the
tablet itself from `.ipa` files: one opened in Files, shared to it, or given as `apple-magnifier://install?url=...`.  What it installs
is a decrypted bundle -- an application as the App Store delivers it is encrypted for FairPlay, which is not here
([docs/DESIGN.md](../docs/DESIGN.md), "Applications installed on the tablet itself").  Nothing of its source is kept here: the step
`fetch` takes the commit alone from GitHub (`TS_URL=` names another place, a mirror or a checkout on the build machine, for a network
that does not reach GitHub) and lays the port's two patches on it by `git apply` -- one makes it compile with the container's clang,
the other has an installed application registered with 27.2's LaunchServices, whose `registerApplicationDictionary:` answers NO: its
databases are built anew instead.  Each step is made again only when what it is made of changed.

| Step | What comes out |
| --- | --- |
| `fetch` | `build/trollstore/TrollStore`: the source at the commit, with the patches |
| `helper` | `build/trollstore/out/trollstorehelper`: the root helper, as the compiler made it |
| `app` | `build/trollstore/out/TrollStore.app`: the application with its resources, as the compiler made it |
| `sign` | `build/ios27/obj/trollstorehelper` and `build/ios27/obj/TrollStore.app`, a copy of the helper in it: both through `pac_strip`, then `ldid` with TrollStore's own entitlements -- the two binaries the tablet ran on 2026-12-23, byte for byte |

The images take them from there: the system image puts `TrollStore.app` in `/Applications`, a system application (the tree's
`darwin/tools/mkimage26.py`), where LaunchServices finds the system's applications when it builds its databases; the small image puts
the helper in `/hakios/bin`, signed ad hoc as every Mach-O of it (the tree's `darwin/userland/root26-darwin.sh`), for a job list or a
shell as root -- 49152 bytes more in the small image, and so in the payload, which has 1.2 MB to spare.  TrollStore starts the helper itself when it has work
for it: the copy in its own bundle, as root through a persona spawn (`Shared/TSUtil.m`: `spawnRoot`; its entitlement
`com.apple.private.persona-mgmt`, which the kernel reads from the signature).  It has no launchd job of its own, and none is made for
it: the reference port has one for a bundle in a directory LaunchServices does not scan, and its command reads paths of that port's.

## gpu/native-metal/build.sh: NativeMetal, the other Metal driver

    docker/build.sh gpu native                                       # every step: fetch rust mesa cpp bundle (tools/gpu/build.sh's step `native')
    docker/build.sh run 'tools/gpu/native-metal/build.sh test'       # the port's tests, on the build machine (no GPU)
    docker/build.sh run 'NM_V2_HAKIOS_DIAG=1 tools/gpu/native-metal/build.sh bundle'   # the diagnostic frontend
    docker/build.sh run 'tools/gpu/native-metal/build.sh nmtest'     # the test tool of the first pixels
    docker/build.sh image system                                     # the system image made again: the bundle is on the system volume

NativeMetal ([UniXNU/NativeMetal](https://github.com/UniXNU/NativeMetal), BSD-2-Clause-Patent, at the commit the script names, with this
repository's ten patches beside it, `tools/gpu/native-metal/patches/`, and its files over them, `overlay/`) is a Metal driver written for
the Adreno itself: Apple's AIR, made of the shader source by Apple's own compiler service, to the Adreno's shaders by Mesa (AIR to NIR to
ir3: the 14 archives of Mesa's compiler, at the commit NativeMetal pins, with the 39 patches UniXNU records for it), and command streams of
its own (PM4) for the kernel.  No Vulkan, no Turnip, no metal2vulkan: the road the GPU's user space goes through today (`gpu/build.sh`)
translated through all three.  The board's boot arguments ask for it since 2026-12-27 (where its bundle was built: tools/boot-image.py), and a system image carries it only there.

What is the port's own around it: the kernel it was written for is UniXNU's, and this one speaks Linux msm's requests through its GPU
service (the tree's `drivers/iokit/BoardGPU.cpp`), so between the two is a crate of the port's (`overlay/rust/backend-hakios-adreno7`) that
answers NativeMetal's 21 kernel calls on the `HakiosGPU` user client, whose protocol is not changed -- upstream's transport module is made
a re-export of it under a cargo feature (patch 1).  The numbers that are the Adreno 732's and not the 740's (half the GMEM, three CCUs,
five registers) are the port's patch too (2); a weak hook by which the plug-in tells the transport which IOSurface a root is imported from
(3: the kernel is given the surface by its ID, and keeps its "drawn" mark); what is said when no device is made (4); and FastSync,
upstream's way of fewer barriers in a frame and a cheaper end of a submit, off unless `NATIVE_METAL_FAST_SYNC=1` is in the process's
environment (`exec_env=NAME:VAR=VALUE`, a boot-arg): on this kernel's ring it tore the last frame of a burst -- the patch says why, and
mends both points for when it is asked for (5).  And
Mesa's disk cache of compiled variants, one for each of the plug-in's six compilers (no two compile a shader to the same
instructions), in `/private/var/db/native-adreno-metal-cache/<uid>/<compiler>/`: the image's `var.skel` makes the first directory root's
and sticky for every user, each user's own is made inside it, and the data volume's store keeps them from boot to boot -- as it keeps
the other two GPU caches' under `db/` (`darwin/userland/root26-darwin.sh`, the tree's) -- so that a pipeline compiled at a boot is not
compiled again at the next: before, the camera daemon's 324 of them were 22 s of a processor after the first wake, and more in other
boots.  A compiler's cache is made when the compiler first compiles -- the port's patch on Mesa beside it, `patches/mesa/0002`: a
compiler names its cache's place, and makes the cache with its first shader --, so a compiler that compiles nothing leaves nothing.  The
kind is Mesa's database, 64 MiB a compiler; `NATIVE_METAL_IR3_CACHE=0` turns it off, `NATIVE_METAL_IR3_CACHE_DIR=` names the place,
`NATIVE_METAL_IR3_CACHE_LOG=1` says where each went (6).  And
the plug-in's own cache of whole pipelines (its `.nmir3` files: a pipeline's IR3 and its reflection, keyed by the function's AIR and
the compile's options) is kept where these are, `<the same place>/air/`, with the bundle's identity in its key and 64 MiB a user:
upstream's choice of its directory fell to /var/tmp, empty at every boot, so every pipeline was lowered to NIR again by every boot --
the lock screen's backdrop ones at the first wake, a second and more each (7; `NATIVE_METAL_AIR_CACHE_KEPT=0` leaves the choice
upstream's, `NATIVE_METAL_AIR_CACHE_MAX_MB=`, `NATIVE_METAL_AIR_CACHE_LOG=1`).  And a film's or the camera's frames made colour (8): the
Adreno's texture unit gives a two-plane YCbCr format back as (Y, Cb, Cr) and converts nothing, so upstream drew luma as red and
chroma as green and blue; a texture of Apple's private format 500 over a '420v' or '420f' surface is now an RGBA8 copy converted on
the processor when the surface's seed moves -- the range by the FourCC, the matrix by the surface's colour space --, as the other
road's plug-in does (`NATIVE_METAL_YCBCR_CONVERT=0`: the raw planes again; `=always`: converted at every commit).  And the strokes of the glyphs
whole when the interface is turned (9, over a patch on Mesa's compiler, `patches/mesa/0003`): on A7XX before the A750 a
fragment shader's inputs ended with the flag `(ei)`, and on the Adreno 732 the varyings loaded behind it came back with holes
in one screen row of four -- the other half of an erratum Mesa wrote down for a7xx gen1/gen2 after the pin; no fragment shader
of those GPUs gets the flag now (`NM_V2_FS_EI=persp|none|dummy|stock` for an A/B; 9 keeps that choice in the key of the
pipelines the disk cache keeps).  The frontend is
written against the iOS 27 SDK: what the 16.5 SDK has not of it is in `overlay/objc/hakios-metal-sdk-compat.h`, forced into its compile.

| Step | What comes out |
| --- | --- |
| `fetch` | `build/gpu/native-metal/`: UniXNU/NativeMetal at `7b8620cb` (that revision alone; `NM_URL=` names a mirror, and a bare repository at `build/gpu/native-metal/mirrors/NativeMetal.git` is taken before GitHub -- from wherever it comes, a tree not at the pin is refused) with the ten patches by `git apply` and the overlay; UniXNU's list of Mesa patches and the 39 patches (`UNIXNU_RAW=` names their base); Mesa at `85fda3b3` as the one archive of that revision from the pin's own mirror (`MESA_URL=`).  Each is proven as it is taken: the archive by git's tree of the commit (`MESA_TREE`: the mirror writes the archive anew at every request, so its hash is worth nothing), and a tree already there by its HEAD's tree.  What is there already is not asked for again; no network is needed when all three are seeded under `build/gpu/native-metal/`.  A step that needs the tree makes it again first when the patches or the overlay changed |
| `rust` | the Rust side for `aarch64-apple-ios` with the port's transport (cargo feature `hakios-adreno7`): `build/gpu/native-metal/out/libnative_metal_v2_ffi.a` -- no network: the workspace has no crate outside it |
| `mesa` | Mesa's compiler for iOS arm64: the 14 archives NativeMetal links, with the cross file `gpu/build.sh` gives Turnip, each checked object by object to be Mach-O arm64; then the port's own patches on the compiler after UniXNU's, `patches/mesa/` (the tree back to the commit when that set changes); with Mesa's disk cache built (`shader-cache`: zlib is the SDK's own), and the options kept as one sum, a tree configured with others made again |
| `cpp` | `cpp/pm4-a740`, `cpp/compiler-shim` and `cpp/air-to-nir` for iOS arm64 against them |
| `bundle` | `build/ios27/obj/NativeAdrenoMetal.bundle`: the frontend compiled and linked with all the above as the HakiosMetal plug-in is (arm64, ld64, chained fixups, the header named arm64e, `pac_strip`, `ldid`), and what it wants of the system beyond the 16.5 SDK checked to be the one class of Metal's that is iOS 17's, left to dyld.  Plain; or the diagnostic frontend with `NM_V2_HAKIOS_DIAG=1` in the environment (each step of a device's making said on stderr, and the layout of the system's `_MTLDevice`).  Made again only when what it is made of changed -- a library, the patches or the overlay, the switch --, and the kind in the bundle is checked after the link: `build.sh bundle` with nothing in the environment always leaves the plain one there, where a diagnostic one stood or not |
| `test` | (by name) on the build machine: the port's Rust tests (the translation against a model of the kernel; the GPU's being found and opened against a model of IOKit's calls; upstream's own backend over both), upstream's two C++ tests and the Adreno 732's |
| `nmtest` | (by name) `build/ios27/obj/nmtest`, and a copy under `build/ios27/extra/bin/` (`NMTEST_OUT=`): the first pixels in one process, through Metal's public API alone -- a device; a buffer and the GPU's copy of it, the first submission; a clear; a compute kernel and a triangle from source, the compiler at run time; with `--frame`, a frame at the panel's size put on the panel the port's own way -- each step said on stderr, the first failure ending it |

The board's boot arguments name it (`metal_plugin=NativeAdrenoMetal` beside `metal=1`, in the defconfig the repository keeps), and
`tools/boot-image.py` leaves the argument out where the bundle was not built under $OBJ: then the tree's own plug-in is the road, as
before, and `--boot-arg metal_plugin=HakiosMetal` asks for that one by name.  To have the bundle: `docker/build.sh gpu native` builds it, then `docker/build.sh image system` makes the system image again -- the
tree's `darwin/tools/mkimage26.py` copies the bundle, when it was built, onto the system volume itself,
`/System/Library/Extensions/NativeAdrenoMetal.bundle`, where Metal opens it; the small image has no room for both plug-ins (with them its
payload was 68760840 bytes, and the loader takes 66060288 over USB).  The kernel's side is in the tree: with `metal=1` its `IOAcceleratorES`
names a plug-in by the boot-arg `metal_plugin=` (the tree's own, HakiosMetal, without it), and `setProperties` takes either pair --
`metal_props on NativeAdrenoMetal NativeAdrenoMetalDevice` switches a running system, for the processes that ask Metal from then on.  So
`nmtest` is run in a process started after the switch, in a job's list: `nmtest`, or `nmtest --frame`.  A boot from the start on it has
the argument in its boot image, beside the board's own `metal=1`: `BOOT_ARGS="--boot-arg metal_plugin=NativeAdrenoMetal" docker/build.sh
image ... boot` (`tools/boot-image.py` and its `--boot-arg`; `metal_m2v=1` and `metal_procs=` of the board's arguments, and `metal_hide=` where given, are
HakiosMetal's plug-in's to read, and may stay).

Seen on the tablet, 2026-12-23 and 24 (docs/CHANGELOG.md has it run by run): a device through Metal's own discovery (run 934: the processes
of runs 927 to 931 had been answered nil, for the transport looked for the GPU's service through a port of nobody's where IOKit takes its
default); the GPU's copy of a buffer as the first submission, and a render pass's clear read back right (941, 942); a library from source
refused by the compiler for the `-std` that the compat header's guess of a language version made, mended (944: a compute library compiled in
6 s, 4096 threads run, their values right; a frame at the panel's size cleared and put on the panel; 945 and 946: a triangle drawn from
source, its 768 pixels where the geometry puts them and the right way up -- the positions read from a buffer or held by the vertex function,
either texture layout: every step of `nmtest` passes); the system booted on it, on the 24th (run 947: a system volume's first boot, then an
application of the repository's own opened in front and drawn entire; run 949: the home screen with every icon, its widgets and the dock, the
widgets animating; the window server, SpringBoard, iconservicesagent and cameracaptured submitted through it, 1505 submissions in the first
of the two and none refused while the GPU was the system's) -- with the widgets animating the window server took about 1.6 s of the processor
in 10 s on it against 2.5 s on metal2vulkan (one run against one run), and with a still picture no difference to see.  Not yet: scrolling,
the lock screen, the cameras and films (four render pipeline states and three compute ones of the camera daemon's were refused), many
applications at once, a long run's memory.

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
