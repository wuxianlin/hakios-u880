# The design: the ways taken, and why

What this repository does and how, decided on 2026-12-21 from the port's own experience (eight hundred runs on the
tablet) and from six projects that solved the same problems elsewhere.  The end: an image the CI builds, booted on a user's tablet with one command.  Each section says what was taken from
where, so that a later reader can find the source.

## Principles

- **Elegant, general, small against upstream.**  A change of the upstream repository is a last resort: what can be an
  addition (a file of the port's own, a driver, a plug-in) is one; what must change an upstream file is kept to the least
  lines and written so that it is true of any board, not only of this one.  Upstream has no device-level drivers (a driver
  goes to its main branch, the board's data to the package), so the kernel's delta is two things: `kernel/overlay/`, the
  port's own files laid over the tree as they are -- the tablet's drivers, the plug-ins, the tools, the tests --, and six
  patches (`kernel/patches/`), each one a feature and only what had to change in the repository's own files; a patch that
  could be upstreamed should be written to be.
- **A hook into a binary is general or it is not made.**  A hook finds what it hooks by a name -- a class, a selector,
  a symbol, a format string it can read -- and checks what it found before using it; never an address that is true of one
  build only.  A binary that need not be changed is not changed: what the kernel can do, what a plug-in can do by the
  runtime's own ways, is done there first.
- **Nothing is flashed.**  The tablet boots over `fastboot boot`; its partitions are Android's; a reboot is Android's.
- **Nothing needs hands at the tablet.**  Every step -- making the place on the storage, booting, a run's whole length,
  coming back to Android, reading the log -- is done from the host (Linux or Windows) and is tried that way; what would
  need somebody at the tablet (a key pressed in a menu, a tap on the glass) is not made until it can be.
- **Patches, never sources.**  Upstream's code and Mu-Silicium's are not kept here; what is kept makes them anew on a
  pinned revision, so that a newer one can be taken.
- **Driver code is downloaded, the tablet's firmware is kept.**  Code of others -- the Wi-Fi driver's (Linux's ath11k on
  FreeBSD's LinuxKPI), the GPU's (Mesa, Turnip, the Metal road's), dav1d, the maker's own image, an IPSW, the toolchains -- is
  not in this repository: it is fetched where the build is (the CI and a local build alike) from its origin, at a version and
  a sum written here, and what the port changes of it is a patch on it.  The **firmware pulled off the U880 itself** (with root:
  the Wi-Fi's, the GPU's, the audio DSP's, the sensors', the video decoder's) is kept in `firmware/`, so that a build works
  out of the box, with the script that pulls it and refreshes it (`firmware/pull.sh`), as the dodge repository keeps its
  phone's.  Apple's files are never published from here, and neither is anything of a tablet that is its user's own (the
  network it joins, its calibration).  The tablet's DXE drivers of its UEFI firmware are kept the same way (`uefi/binaries/`),
  with the script that reads them again.

## The place of the system image: blocks reserved in `/data`, written in plaintext

Three ways were looked at.

| The way | On this tablet | Why |
| --- | --- | --- |
| Android's own DSU (`gsi_tool install`), as ios-hyper does on the Xiaomi 17 Pro Max | not usable | The tablet's `/data` is encrypted below its file system (`ro.crypto.metadata.enabled=true`: f2fs on a device-mapper device), so the image Android would write is ciphertext on the flash, and the loader -- in UEFI, without the key -- cannot read it |
| A partition of the port's own carved out of `/data` (a new GPT), as hackios-redmi-k90-annibale does | not taken | It writes the partition table: one wrong number and the tablet is Android's no more; against the rule above |
| **Blocks reserved by a pinned file, the image written by the loader** | **the way** | Below: the port's own, run eight hundred times |

How it works (`launcher/hackios.py put`, `tools/hakios-pin/`, `tools/lpmeta.py`): an empty file in `/data/hakios` is pinned
(f2fs never moves a pinned file's blocks) and allocated; the loader writes the system image onto those blocks of the raw
partition **in plaintext** (`oem dsu patch`), where Android never reads; liblp metadata in the `/metadata` partition
(which is not encrypted) names the blocks as a partition `system_gsi`, the way Android's Dynamic System Updates are
named -- the loader and the kernel find the image by reading that metadata, as Linux's and Android's own tools do.  The
data volume is a second pinned file, named `hakios_var` in the same metadata, kept by the kernel (`var_store`: two slots,
a generation, a canary); the launcher makes it empty, zeros on its blocks, since f2fs gives a new file the blocks of what
was deleted before it, and a slot found whole in them would be taken for the volume's own.  It needs root on the tablet for
the pinning and the metadata (the tablet's is APatch); a tablet
without root boots from memory only.

Taken from ios-hyper: the image can be replaced while the data stays (only the system's blocks are rewritten); a CRC of
every 256 MB is compared before the first boot of an image, then the image is trusted until it changes -- the loader makes
it where the image lies (`oem dsu crc`: whole blocks read into a buffer of its own, whatever the image's size; before, the
image was read whole into the kernel's window first, about 7 GB, and `oem ramdisk crc` made it there); the same image can
be read into memory (`oem dsu load`, the "memory boot") when the place on the storage is not to be depended on.

## Mu-Silicium: patches on a pinned revision

As ios-hyper keeps it: the upstream commit in `uefi/BASE`; no source of Mu-Silicium here.  The patches, one per feature so that
each is useful on its own:

1. `0001-u880.patch` -- the tablet on stock Mu-Silicium: the platform package (the memory map, the configuration, the drivers it
   links) and the little it needs of Mu-Silicium's own files;
2. `0002-hakios.patch` -- what HakiOS needs of it: the boot shim hands the payload that follows the firmware to the loader's
   reserved address (64 MB the memory map keeps), the boot manager starts the loader instead of a menu, and a watchdog and a log
   for the stage;
3. `0003-mu-basecore.patch` -- four changes in Mu_Basecore (the timer's counter where CNTFRQ is zero, the USB bus's priority, no
   writes to the variable store at runtime, the menu's entries).

The tablet's DXE drivers are kept (`uefi/binaries/`): Qualcomm's and Alldocube's, as the dodge repository keeps its phone's,
read off the tablet by `uefi/binaries/pull.sh` -- with the seven byte patches the port makes to them as *data* (`patches.json`:
the offset, the bytes that were there, the bytes now, and why), applied by `patch-drivers.py` to whatever `pull.sh` reads off a
tablet, so that a new firmware of the tablet is one command, each patch refused where its bytes are not found.  A boot menu is
not made (it would be answered by hands at the tablet): the firmware starts HakiOS by itself.

The build is Mu-Silicium's own (`uefi/build.sh`, in the container): its submodules at the commits of `uefi/SUBMODULES` -- taken
one by one, not recursively (the recursive way is a gigabyte of openssl for libraries the tablet never links) --, its tools
fetched by stuart, nasm the container's where stuart would fetch it as a NuGet package (which wants Mono).  It is built by
the clang-20 the kernel is built by, the container's one toolchain.  It is not the firmware the tablet ran before this
repository (built by LLVM 18: another compiler makes every module another); built by LLVM 18, the sources kept here give that
one in every one of its 45 modules (compared with the stamps of the build left out), and the one made here ran on the tablet on
2026-12-21.

## The images, made in the CI

The system volume is Apple's: it is never here.  A release is made -- by the CI on a tag, or by `build.sh` -- from an IPSW
downloaded from Apple's own CDN by its hash (the address and the SHA-256 in the workflow), unpacked by the common repository's
`darwin/tools/unpack.sh`; the dyld shared cache is made runnable on cores without pointer authentication by pacstrip; the
libraries the kernel inserts into processes are built of the tree's sources (`darwin/userland/inj26.sh`), at the addresses of
the IPSW's own cache (SpringBoard's methods: the tree takes them by the iOS build, and for the iPad's by the IPSW's device
class, since an iPad's cache of the same build is another binary); the system volume is the IPSW's as it is (`mkimage26.py
--whole`: every language, font, sound, application and framework's resources, 11.5 GB of iPadOS 27.2 -- a volume pruned by
rules had lost the Chinese keyboard its lexicon, and the keyboard crashed on it; the rules of the smaller images stay in the
tree for a phone that loads the image into memory) with our launchd jobs on it, and the small image (`/hakios`: our programs, the
libraries, the tablet's firmware, the jobs) is made
by the tree's `root26-darwin.sh`.  Nothing of another port's build is in an image: what the port had been taking from the
reference port's images (its libraries, its jobs) is made here of sources, and what the from-source way found missing in the
tree's scripts was mended in the tree's scripts (three libraries of the port's patches had link needs the build lines did not
carry; the small image, a first root on this tablet, needed the two directories a root has).

What is slow in the making the CI keeps in caches (`actions/cache`), each keyed by what its thing is made of: the kernel's
tree and build, the UEFI's tree, the GPU's user space, and the system image itself.  The keys are the principle above read
the other way round: everything here is reproducible from what is kept, so the same inputs give the same bytes (a system
image built on a workstation and one built by the CI: one sha256), a cache keyed by all the inputs gives what the build
would, and a run prints the sha256 of its images that one be known against another; and a key is to name every input of its
thing -- the system image's names what `mkimage26.py` reads, TrollStore's application with the rest --, which is why the
keys are written where they are, in the workflow, in plain lists.  A tree put back is verified and not rebuilt: make, ninja
and cargo are left to say so themselves, on the files' times the build left (`.github/epoch.sh` dates what a run fetches
at its start, that nothing of the toolchain be newer than what a cache gave back).

On this tablet the small image is the kernel's *first* root (`rd=md0`), since the system volume is not in memory but on the
tablet's storage, read by the kernel's own UFS driver as a page is wanted: its `/sbin/launchd` is the tree's stage0dsu, which
mounts `/dev/ufs_dsu` as the root and the small image on `/hakios` -- the tree's `STAGE0DSU=1` of `root26-darwin.sh`.

The tablet's boot arguments are a preset of the tree (`arch/arm64/configs/phone_u880_defconfig`, the kernel commit's overlay):
what the port had been passing run by run, made the device's own.

**The sensors' registry** is the one thing a release cannot carry: it is the calibration of the tablet it runs on (Android's
sensors hub wrote it), and without it the hub does not know its sensors.  So it travels in no image: the launcher reads it off
the user's own tablet with the root it needs anyway, at `put` (`launcher/hackios.py`: `/mnt/vendor/persist/sensors/`, made one
tar archive on the host), into a third pinned file, `/data/hakios/fw`, named `hakios_fw` in the liblp metadata beside the system
image and the data volume.  The kernel reads that file where it reads the data volume's (`board/ufs.c`, boot-arg `ufs_var=1`)
and keeps its files for the run (`board/tablet_fw.c`): asked for a file of `/fw`, `hakios_adsp_fw_file()` answers the tablet's
own first, then the small image's, then the root's, and the hub's file service (`board/fastrpc.c`) joins their names to its
manifest.  A tablet with no file there is served the image's files alone, as every release was before.

**The network to join** is its owner's, and travels the same way: the kernel's Wi-Fi driver (`board/wifi.c`) joins the network of
the file `network` -- its name, its passphrase --, and asks the tablet's own files first; the launcher puts the user's there at
`put`, from `wifi.txt` beside it (`launcher/README.md`, The network to join).  The system's own Wi-Fi settings do not join a
network on this kernel yet: that is the way still to make, and it does not need a file.

**The user's applications** are the user's too, and travel the same way: `hackios.py install` puts a bundle under `apps/` beside
the launcher, and `put` writes it into the same archive, under `apps/` -- no image carries one, and the system volume is read
only.  At every boot the small image's `apps` (userland/userland/src/apps.m, the first job of the list) gives each a container of
its own, where iPadOS keeps an application of the user's, and has LaunchServices look at it: it is on the home screen with the
system's, and the kernel's `kern.exec_inject` takes `@apps` for every program started from an application's bundle, so our
libraries go into it as into the system's.  Nothing is signed here: the bundle is taken as it is, and an application as the App
Store delivers it is encrypted for FairPlay, which runs only where Apple's FairPlay kexts are.

**Applications installed on the tablet itself** are TrollStore's ([opa334/TrollStore](https://github.com/opa334/TrollStore), MIT;
iola1999's branch of it, which follows iPadOS 26 and keeps the first generation's interface, at the commit `tools/trollstore/build.sh`
names, with the port's two patches beside it: one makes it compile with the container's clang (20: "initializer element is not a
compile-time constant", a dictionary literal), the other has an installed application
registered with 27.2's LaunchServices, whose `registerApplicationDictionary:` answers NO -- the databases are built anew instead,
as `/hakios/bin/apps` has it).  It is built of this repository, as the port's own programs are, and is part of the image:
`TrollStore.app` in the system volume's `/Applications`, where LaunchServices finds the system's applications when it builds its
databases; its root helper in the small image's `/hakios/bin`, for jobs and shells, and in its own bundle, where the application
starts it from as root when it has work for it -- a persona spawn, which the kernel's patch asks no persona of and allows to a task
whose signature says `com.apple.private.persona-mgmt`.  It has no launchd job of its own; the reference port's exists for a bundle in
a directory LaunchServices does not scan, and reads two paths of that port's.  What it installs is a decrypted bundle: an `.ipa`
opened in Files, shared to it, or given as `apple-magnifier://install?url=...`.  An application as the App Store delivers it is
encrypted for FairPlay, and the reference project's analysis stands, that neither Apple's FairPlay nor the App Store's own login is
to be reproduced: the way is a decrypted `.ipa` and TrollStore.  What TrollStore installs lives where the launcher's applications do,
in `/private/var/containers/Bundle/Application` on the kept volume, and `/hakios/bin/apps` leaves it alone: it takes out only what it
took in itself.

**The GPU's user space** is built of this repository (`tools/gpu/build.sh`): Mesa's Turnip at 26.3.2 with the port's six
Darwin patches and hakios-drm (the stand-in for libdrm over the kernel's GPU service); AdrenoMetal's frontend and
steelbrain's metal2vulkan runtime, each at a commit with the port's patches (the crates as the lockfile names them); and the
tree's Metal plug-in with those linked in, in arm64.  What is taken from elsewhere is at a version the script names and, where
its publisher signs one, by its hash; what is the port's own in it is a patch beside the script.  The kernel driver is the
port's own (`drivers/board/adreno7.c`).  iconservicesagent has the device too (`metal_hide=NAME` hides a process again): hidden, as the port's
first week had it because with it the home screen's icons were placeholders, it composed half of Settings' icons on the
processor as tiles with no glyph; with it they are whole, four excepted.

**NativeMetal, the other Metal driver**, is in the repository and asked for by name
(`tools/gpu/native-metal/build.sh`; [tools/README.md](../tools/README.md), "NativeMetal, the other Metal driver"):
UniXNU's native Metal for the Adreno ([UniXNU/NativeMetal](https://github.com/UniXNU/NativeMetal),
BSD-2-Clause-Patent, at the commit the script names, with four patches of the port's beside it), where Apple's AIR
goes to the Adreno's shaders by Mesa's compiler and the commands are its own -- no Vulkan, no Turnip, no metal2vulkan.
It is here because the road the GPU's user space takes today costs three translations, and because it can be tried
beside the system's own renderer without changing it: HakiosMetal stays what a boot draws with unless the boot-arg
`metal_plugin=NativeAdrenoMetal` names the other, or a running system is switched (`metal_props`).  The boot-arg is given
where the boot image is made, `BOOT_ARGS="--boot-arg metal_plugin=NativeAdrenoMetal" docker/build.sh image ... boot`
(`tools/boot-image.py`), beside the board's own `metal=1`; `metal_m2v=1` and `metal_procs=` of the board's
arguments, and `metal_hide=` where it is given, are read by HakiosMetal's plug-in alone, and may stay.  What is the port's own in it is the transport -- a
crate between NativeMetal's 21 kernel calls and the kernel's GPU service, whose protocol is not changed, tested against a
model of the kernel and of IOKit's calls --, the Adreno 732's numbers, the compat header for what the 16.5 SDK has not of
Metal's newer declarations, and the kernel's naming of either plug-in; what is taken from elsewhere is at a pin and proven
as it is taken (NativeMetal's tree at the pin; Mesa's archive by git's tree of the commit it is of, since its mirror writes
it anew each time).  Its bundle lives on the system volume itself, `/System/Library/Extensions/NativeAdrenoMetal.bundle`
(the tree's `darwin/tools/mkimage26.py`), not in the small image with HakiosMetal's: the payload over USB has no room for
both.  It is in an image, and in a release, only where `gpu native` was asked for before the system image was made.  Seen
on the tablet, 2026-12-23 and 24: a device through Metal's own discovery, the GPU's copy of a buffer as the first
submission, a render pass's clear read back right, a compute library compiled from source at run time and run, a triangle
drawn from source where the geometry puts it, a frame at the panel's size cleared and put on the panel; and on 2026-12-24
the system booted on it (runs 947 and 949): the home screen with every icon, its widgets and the dock, an application of
the repository's own in front, drawn -- the window server, SpringBoard, iconservicesagent and cameracaptured submitting
through it, no submission refused while the GPU was the system's.  With the widgets animating the window server took about
1.6 s of the processor in 10 s on it against 2.5 s on the road of metal2vulkan (one run against one run); with a still picture no
difference to see.  Not exercised: scrolling, the lock screen, the cameras and films, many applications at once, a long
run's memory.

**The home screen's icons**: with 26.6.2's system volume SpringBoard begun by the boot asked for them while the system was
still at its start's work and kept a placeholder for every one it was not given in time -- all of them on a first boot, nine
of eighteen on the boots after it --, though the icons were there (iconservicesagent composes them in two seconds; a
SpringBoard begun again on a system at rest was given every one); so the small image's job list began SpringBoard again once,
150 s in.  With 27.2's volume it is given every one at the boot, on a first boot as on the one after it (runs 855 and 856), and
that job is gone.  Why 26.6.2's SpringBoard at the boot was not given them is not known -- LaunchServices' database made
again, the icon service cold, or the system's Metal libraries, which 26.6.2's volume has not (27.2's has them:
`mkimage26.py --shaders`) --: 26.6.2 with them in its volume is not tried.

**iPadOS 27.2** is what the repository builds (its IPSW pinned in the workflow), and 26.6.2 is built the same way from its
own (`IPSW=FILE`): the tree's tools are named for 26 and take 27 as they take it, and the directory of the unpacked IPSW
carries the version (`build/ios27`: the tree's `mkjobs.py` reads it from the name).  The base is the common repository's
branch common of 2026-12-06 with its own Darwin 27 support (`build.config.darwin27`, `Documentation/darwin26-boot.md`);
moving to the newest is the next kernel commit.  What 27 needed, the port found on the tablet, and it is in the tree:
SpringBoard's hooks at the addresses of its build and its device class (`darwin/userland/inj26.sh`: 24B119.j410ap, read
where the tablet's SpringBoard named them), the lock screen unlocked without a hand the way 27.2's own lock screen asks it
(`inject_sb.c`: an `SBLockScreenUnlockRequest` to `unlockWithRequest:completion:`, each by its name -- the old
`unlockUIFromSource:withOptions:` answers no there), corecrypto's self-test value for its dyld cache (`fips26.py`), and the
system's Metal libraries in the volume (`mkimage26.py --shaders`, given where the small image carries the Metal plug-in: the
port's 27.2 image with them showed every icon of the home screen; `--metal`, with the frameworks' resources whole as well, was
too large for the loader to prove by reading it whole, about 7 GB being its window -- since `oem dsu crc` an image is proved
where it lies, whatever its size).
A hook into SpringBoard or another binary follows the principle above: by names, checked, or not at all.  The Files app's is
of that kind now (`components/documentmanager/inject_files.mm`: the ObjC method taken by its name, the private function
found by its instructions in the process's own DesktopServicesPriv, the hook left off where they are not found) -- in place
of one word of that binary's text changed at an address that was true of one build;

The App Store: the common repository's `components/apple-id` (the storefront hooks, the Mescal signer's stand-in, the
activation), and ios-hyper's pipeline after it (the download with ipatool, the decryption, the installing daemon): the
identity of the device is not changed for it.

## Linux and Windows

The launcher is dodge's (`launcher/hackios.py`; only Android's `platform-tools` beside it -- `run.sh` on Linux and macOS,
`run.bat` on Windows; no WSL to run), with this tablet's way of booting: the system volume's place on the tablet's storage
made once with root, a run from Android back to Android.  The rules of the port are kept in it as commands rather than as
habits -- nothing flashed (an allow-list of fastboot commands), nothing needs hands at the tablet (a payload without the
loader kept on USB or without a length of run is refused), nothing under 25 % of battery, the last word always `fastboot
reboot`.  Building is in the container (`docker/`) on Linux, macOS or WSL.

## The projects this was learned from

| Project | What was taken |
| --- | --- |
| [hakios-xnu-kernel](https://github.com/oosexgang/hakios-xnu-kernel) (branch common) | The base of it all: the kernel, the loader, the device package, the user space and the images of Darwin 26/27; this repository is its patches and nothing more of it |
| [Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) | The UEFI the tablet boots (`uefi/`: its revision pinned, three patches on it) |
| [hakios_devices_dodge](https://github.com/wuxianlin/hakios_devices_dodge) | The form of a device repository, the CI from a bare runner to one zip, the launcher of Linux and Windows |
| [ios-hyper](https://github.com/melvincarroz/ios-hyper) | How Mu-Silicium is kept as patches and the stock firmware unpacked; the App Store pipeline; the iPadOS 27 notes; that Android's own DSU cannot serve on a tablet whose `/data` is encrypted below its file system |
| [hackios-redmi-k90-annibale](https://github.com/iola1999/hackios-redmi-k90-annibale) | The patch-and-overlay round trip; the loader's boot menu |
| [UniXNU-uke](https://github.com/Allenwdk/UniXNU-uke) | The same SoC on iPadOS 27: its baseline notes and its device tree, to compare with |
