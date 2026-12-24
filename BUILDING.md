# Building

On Linux, macOS or WSL, with Docker; about 60 GB of disk for a release with the IPSW unpacked.  Nothing here writes to the
tablet -- that is the launcher's alone ([launcher/README.md](launcher/README.md)).

## 1. The build environment

```sh
docker/run.sh          # builds the image hakios-build:hakios-u880 once (docker/Dockerfile), starts the container hakios-u880-build
```

The image is self-contained; beside it the build needs **theos** -- cctools' `ld64`, `ldid` and the iPhoneOS 16.5 SDK -- on
the host, where `docker/run.sh` mounts it (`~/theos`, or `THEOS_DIR=`):

```sh
git clone -q https://github.com/theos/theos.git ~/theos
mkdir -p ~/theos/toolchain/linux/iphone
curl -fsSL https://github.com/L1ghtmann/llvm-project/releases/latest/download/iOSToolchain-x86_64.tar.xz \
  | tar -xJ -C ~/theos/toolchain/linux/iphone --strip-components=2
git clone -q --depth 1 --filter=blob:none --sparse https://github.com/theos/sdks.git /tmp/sdks
git -C /tmp/sdks sparse-checkout set iPhoneOS16.5.sdk
mkdir -p ~/theos/sdks && mv /tmp/sdks/iPhoneOS16.5.sdk ~/theos/sdks/
```

`HAKIOS_REBUILD=1 docker/run.sh` makes the image again from the Dockerfile as it is now and the container anew, after the
Dockerfile changed.  `docker/run.sh shell` is a shell in the container, at `/repo`, with the environment of `docker/env.sh`.

## 2. Everything, in one go

```sh
./build.sh iPad16,1,iPad16,2_27.2_24B119_Restore.ipsw      # the IPSW is kept under build/ipsw/ after this
./build.sh                                                 # the IPSW there already
```

The steps below in their order, then the package: `dist/hakios-u880-<version>/` and its zip.  The CI
([.github/workflows/build.yml](.github/workflows/build.yml)) runs the same steps on a bare runner, with the IPSW fetched from
Apple's CDN by its hash.  Every push is checked and builds the kernel; the image is built by a dispatch on `main` and by
a `v*` tag's run, and the run's output is its artifacts (no GitHub Release is made): the zip in parts of 1900 MB, an
artifact a part (`hakios-u880-image.00`, `.01`, ...), and `hakios-u880-image.text` with HOW-TO-JOIN.txt and SHA256SUMS;
`cat hakios-u880-parts.* > hakios-u880.zip && unzip hakios-u880.zip` joins them.

What is slow the CI keeps in `actions/cache`, each by what it is made of: the kernel's tree and build, the UEFI's tree, the
GPU's user space.  The system image, 11.5 GB, is more than a repository's 10 GB there and is built by every image run
(21 minutes on the runner); its manifest (every file's digest) is an artifact of a run that builds it, that two builds of
one tree be compared file by file.  What needs nothing of each other goes on at once (`.github/background.sh`): the IPSW is
fetched and unpacked while the kernel is built.  Theos, its toolchain and the SDK's repository are pinned in the workflow (a
commit, a release and its hash), as the IPSW is.  A dispatch takes about 45 minutes where the caches answer; where the GPU's
user space is built from nothing too it takes longer (the whole image's step was 20.9 minutes on 2026-12-24; 42 to 56
minutes were the whole job with the pruned image, 5 GB, on 2026-12-23 and 24: 69 before the caches); the kernel built from
nothing too changes
little, as it is built under the unpack.  Most of a run is the IPSW itself, fetched, unpacked and its dyld cache taken
through pacstrip: 12 minutes on the quicker runners, 22 on the slowest met (whose whole run was 47).  The caches are a
branch's own, and a cache is looked up by its key and by the list of the step's paths: the first run after a merge to
`main`, and the first after a change of either, builds from nothing.  `docs/CHANGELOG.md` has the rest (the memory, the
disk, the runs).

## 3. The kernel

```sh
kernel/apply.sh                 # upstream hakios-xnu-kernel at kernel/BASE into build/hakios-xnu-kernel: the six patches, the overlay, the board
docker/build.sh kernel          # XNU assembled and patched, its dependencies, the Wi-Fi driver's object, the kernel
```

The kernel comes out at `build/xnu-12377-hakios/BUILD/obj/mach.development.bcm2837`.  `kernel/BASE` is the upstream commit
the patches were made on; when the patches are made anew on a newer one, it is changed with them.

## 4. The UEFI

```sh
uefi/apply.sh                   # Mu-Silicium at uefi/BASE into build/Mu-Silicium, its submodules at their commits: the overlay, the three patches, the drivers, the DSDT
uefi/build.sh                   # the firmware in the container: build/uefi/{SILICIUM_UEFI.fd, BootShim.bin, device-tree.dtb}
```

`HAKIOS_MU=DIR` names a checkout of Mu-Silicium to clone from instead of GitHub; `HAKIOS_MU_NOSUBMODULES=1` (the CI's check)
makes the tree without them, the patches alone.

The firmware is built by the clang-20 the kernel is built by, the container's one toolchain.  It is not the firmware the tablet
ran before this repository (2026-12-04, built by LLVM 18: another compiler makes every module another).  This one ran on the
tablet on 2026-12-21 -- the loader on USB six seconds after `fastboot boot`, the kernel's run, Android back -- and the CI's
release carries it.  (Built by LLVM 18 instead, the same sources give the older firmware module for module, all 45: that is how
the sources kept here were told to be its.)

## 5. The images

```sh
docker/build.sh image           # every step below, in this order
docker/build.sh image small boot   # or the steps named
docker/build.sh gpu native      # NativeMetal, the other Metal driver, by name (tools/gpu/native-metal/build.sh): before `image system', which puts its bundle on the system volume
docker/build.sh run 'tools/gpu/native-metal/build.sh nmtest'   # nmtest, the test tool of its first pixels, by name
```

| Step | What comes out |
| --- | --- |
| `unpack` | `build/ios27/` (named by the IPSW's major version: `tools/ios-build.sh --dir` says it): the IPSW (`IPSW=FILE`, or the one under `build/ipsw/`) unpacked by the tree's `darwin/tools/unpack.sh` -- 28 GB; the dyld shared cache through pacstrip |
| `loader` | The loader with the identity of the IPSW's device tree (`arch/arm64/boot/loader.efi` of the tree) |
| `libraries` | `build/ios27/obj/`: the libraries the kernel inserts into processes (`darwin/userland/inj26.sh`, at the addresses of the IPSW's own dyld cache), and the VideoToolbox plug-in of the Iris decoder, AV1 by dav1d (`vt26.sh`) |
| `gpu` | `build/ios27/obj/`: the user space of the GPU (`tools/gpu/build.sh`) -- Mesa's Turnip (`libvulkan_freedreno.dylib`) and the Metal plug-in over Metal on Vulkan (`HakiosMetal`: the tree's `components/metal/plugin` with AdrenoMetal and metal2vulkan linked in); its work under `build/gpu/` |
| `trollstore` | `build/ios27/obj/`: TrollStore, the application installer (`TrollStore.app`, which the system image puts in `/Applications`), and its root helper (`trollstorehelper`, which the small image puts in `/hakios/bin`) -- built of this repository (`tools/trollstore/build.sh`); its work under `build/trollstore/` |
| `gpu native` | `build/ios27/obj/NativeAdrenoMetal.bundle` (`tools/gpu/native-metal/build.sh`, asked for by name: not among the image's steps, and not in an image unless it was asked for before `system`): UniXNU's native Metal for the Adreno, over the port's transport to the kernel's GPU service -- which the system image, made again, puts on the system volume itself (`/System/Library/Extensions/NativeAdrenoMetal.bundle`: the small image has no room for both plug-ins); its work under `build/gpu/native-metal/` |
| `nmtest` | `build/ios27/obj/nmtest`, and a copy in `build/ios27/extra/bin/` (`tools/gpu/native-metal/build.sh nmtest`, by name): the first pixels through NativeMetal in one process, each step said on stderr; run in a process started after `metal_props on NativeAdrenoMetal NativeAdrenoMetalDevice` |
| `small` | `build/ios27/root26-darwin.apfs`: the small image (`/hakios`) -- our programs, the libraries, the tablet's firmware as `/fw` (`firmware/`; a tablet's sensors' registry is not put in: the launcher reads it off the tablet itself at `put`, `docs/DESIGN.md`), the jobs (`tools/rc.jobs`); the kernel's first root on this tablet, its `/sbin/launchd` stage0dsu |
| `system` | `build/ios27/system.apfs`: the system volume of the IPSW as it is (`mkimage26.py --whole --flash`: every language, font, sound, application and framework's resources, the two cryptexes; 11.5 GB), with our launchd jobs -- kept on the tablet's storage and read by the kernel from there; the loader proves it where it lies (`oem dsu crc`) |
| `camera`, `small` | The identity's camera resources off the system volume (`tools/camera-resources.py`), into the small image |
| `boot` | `build/image/`: `boot.img` and `u880.payload` (`tools/boot-image.py`): `SECS=`, `BOOT_ARGS="--boot-arg NAME=VALUE ..."` |

[tools/README.md](tools/README.md) says each in detail.

## 6. The package, and the tablet

```sh
tools/hakios-pin/build.sh       # the launcher's program for the tablet, in the container
./package.sh                    # dist/hakios-u880-<version>/ and its zip: what a boot is made of, the launcher, a README
```

Then the launcher, from the release directory: `python3 hackios.py check`, `put system.apfs` (once an image), `boot`.
