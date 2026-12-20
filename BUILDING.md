# Building

On Linux, macOS or WSL, with Docker.  Nothing here writes to the tablet; running is [tools/launcher/README.md](tools/launcher/README.md).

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

## 2. The kernel

```sh
kernel/apply.sh                 # upstream hakios-xnu-kernel at kernel/BASE into build/hakios-xnu-kernel: the six patches, the overlay, the board
docker/build.sh kernel          # XNU assembled and patched, its dependencies, the Wi-Fi driver's object, the kernel
```

The kernel comes out at `build/xnu-12377-hakios/BUILD/obj/mach.development.bcm2837` (one kernel serves every board: it
learns the tablet's from the loader at boot).  `kernel/BASE` is the upstream commit the patches were made on; when the
patches are made anew on a newer one, it is changed with them.

`docker/run.sh shell` is a shell in the container, at `/repo`, with the environment of `docker/env.sh`.

## 3. The loader, the UEFI, the user space, the images

Made as the next commits of this repository land: `docker/build.sh loader`; `uefi/` (Mu-Silicium on its pinned revision,
patched, built); `darwin/` (the libraries and the tools of ours); `tools/` (the small root image and the system image of an
IPSW of yours; the place on the tablet; the package).  The CI ([.github/workflows/build.yml](.github/workflows/build.yml))
does all of it from a bare runner once it is complete.

## 3. The UEFI

```sh
uefi/apply.sh                   # Mu-Silicium at uefi/BASE into build/Mu-Silicium: the overlay, the three patches, the drivers, the DSDT
uefi/build.sh                   # the firmware in the container: build/uefi/{SILICIUM_UEFI.fd, BootShim.bin, device-tree.dtb}
```

Not yet run from this repository (2026-12-21): the scripts carry the steps the port's workspace built it by; the first run is the
next commit's.
