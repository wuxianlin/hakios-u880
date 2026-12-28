# hakios-u880 -- HakiOS for the Alldocube U880

A [HakiOS](https://github.com/oosexgang/hakios-xnu-kernel) device repository: everything the Alldocube U880
tablet (iPlay 70 mini Ultra: Qualcomm SM7675 "cliffs", Snapdragon 7+ Gen 3; Adreno 732) needs to run iPadOS
27.2 beside Android, with nothing flashed -- `fastboot boot` starts the firmware, the loader and the kernel from RAM,
the system volume lives in a file of its own in `/data`, and a reboot brings Android back.

Nothing of the upstream repository and nothing of [Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium)
is kept here: the port is **patches and an overlay** against pinned revisions of both (`kernel/BASE`, `uefi/BASE`) --
what had to change in theirs is a patch, what is the port's own is a file --, split by what a change is, so that a newer
upstream can be taken by making the patches anew.  Apple's files are never here: the system volume is made of an IPSW,
downloaded by the build from Apple's own CDN by its hash.

## What is here

| Where | What |
| --- | --- |
| `kernel/` | HakiOS's kernel repository as the tablet needs it: `BASE` (its branch `common`, pinned); `series` and `patches/` -- six patches, each one a feature and only what had to change in the repository's own files; `overlay/` -- the port's own files at their paths (the drivers that are this tablet's, the VideoToolbox plug-in that decodes AV1 by dav1d, the run of the tablet); `apply.sh`, which makes the tree anywhere |
| `board.dts`, `soc.dtsi` | The device package: what the tablet has and where (the form HakiOS's tools read) |
| `uefi/` | [Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) for the tablet at its pinned revision: the platform package, the patches by feature, the tablet's DXE drivers with their byte patches as data, the DSDT, and the scripts that make the tree and the firmware |
| `firmware/` | The tablet's own firmware as the small image's `/fw` (182 files, as the dodge repository keeps its phone's), and `pull.sh`, which reads them again off a tablet |
| `tools/` | The images of a boot made in the build container from this repository and an IPSW (`ios-build.sh`), the boot image (`boot-image.py`), and what the launcher needs of the host and of the tablet (`lpmeta.py`, `hakios-pin`) |
| `launcher/` | One command from Android back to Android on Linux, macOS and Windows: `run.sh` or `run.bat` ([launcher/README.md](launcher/README.md)) |
| `docker/` | The build container and `build.sh`, the entry to every build step |
| `build.sh`, `package.sh` | Everything in one go here, as the CI does it; and the release (`dist/hakios-u880-<version>/` and its zip) |
| `docs/` | `DESIGN.md` (the ways taken, and why, with the projects they were learned from), `CHANGELOG.md` (the port's changelog) |
| `.github/workflows/` | The CI: what is kept here makes what it says, and the kernel, on every push; the image (with the system volume made of the IPSW) built by a dispatch or a tag, kept as the run's artifacts, with what is slow cached by what it is made of (`background.sh` and `epoch.sh`, beside the workflow: the work it leaves to go on apart from its steps, and what it dates that a cache's files stay the newer) |

## Building, running

See [BUILDING.md](BUILDING.md).  In short: `docker/run.sh` makes the build container once; `./build.sh IPSW` builds
the kernel, the UEFI, the images and the package; a release is `run.sh` (Linux, macOS) or `run.bat` (Windows) with
Android's `platform-tools` beside it.  The tablet needs an unlocked bootloader (one that takes `fastboot boot`), USB
debugging, root for `adb shell su` (the system volume's place is made with it), and 25 % of battery or more.

## Status

What a build of this repository does on the tablet: ✓ works, ✗ does not, ! partly or not yet verified (the account run by
run is `docs/CHANGELOG.md`):

| Area | | State |
| --- | :-: | --- |
| Boot | ✓ | `fastboot boot boot.img`: the firmware, the loader on USB, the kernel and the small image over USB; the system volume read from the tablet's storage by the kernel's own UFS driver; back in Android by itself when the time is up |
| Display, touch, buttons | ✓ | The panel at 1488 x 2266, the light by the slider, the Novatek touch screen, the power and volume keys |
| Lock, wake | ✓ | The power key locks the screen and wakes it; the first wake of a boot a fraction of a second on either road, since what a boot compiled is kept for the next |
| Speakers, microphones | ✓ | By the kernel's drivers, at the volume Darwin sets |
| Wi-Fi | ✓ | The SoC's own Wi-Fi DSP: the network of `wifi.txt` beside the launcher is joined at every boot, and one joined from Settings too |
| Bluetooth | ✓ | The controller with its firmware: pairing and devices |
| Video | ✓ | H.264 and HEVC by the tablet's decoder, AV1 in software; a film in Safari plays on |
| Camera | ✓ | The cameras and the flashlight by the kernel's drivers: the preview, front and back |
| Sensors | ✓ | The accelerometer, the gyroscope, the magnetometer and the light sensor, with the registry of the tablet itself (`put` reads it off the tablet: a build needs nothing of yours beside it) |
| Haptics | ✓ | UIKit's feedback on the kernel's motor (`libhakios-haptics.dylib`, in SpringBoard and every application; no iPad has a motor, so iPadOS plays none of its own here) |
| The system volume | ✓ | The IPSW's whole: every language, font, sound and application, the Chinese keyboard included |
| Files, "On My iPad" | ✓ | Lists what is there |
| Settings' icons | ✓ | Whole on NativeMetal: the icon service (iconservicesagent) composes them on the GPU.  On Metal over Vulkan, asked for by name, the service has the GPU too since 2026-12-29 (hidden from it, it composed half of them on the processor as blank tiles); four of the 28 are still plain squares there: Wi-Fi, Multitasking & Gestures, Control Center, iPad Storage |
| Your applications | ✓ | `python3 hackios.py install IT.ipa` (or a bundle of yours): with the tablet's own files, into no image, on the home screen with the system's |
| TrollStore | ✓ | In the image (`/Applications/TrollStore.app`, its root helper in `/hakios/bin`): a decrypted `.ipa` installs on the tablet itself |
| The App Store | ✗ | Apps as the App Store delivers them are encrypted for FairPlay, which is not here |
| GPU: Metal over Vulkan | ✓ | The tree's own road, asked for by name since 2026-12-27 (`--boot-arg metal_plugin=HakiosMetal`, and the road of every image made without the other's bundle): the Adreno 732 behind its GMU, Mesa's Turnip, AdrenoMetal's frontend and metal2vulkan's runtime, built of this repository; the device is shown to the window server, SpringBoard and a few more and hidden from the rest (some abort with it) |
| NativeMetal | ! | The default road since 2026-12-27 (the CI's images carry its bundle): UniXNU's native Metal for the Adreno.  Boots to the home screen, without the torn last frames it had (FastSync off unless asked for); what it compiles is kept from boot to boot, so its first wake takes 0.16 s and the camera daemon takes no processor for long, and films and the camera's preview are in colour; the strokes of its glyphs are whole in the turned (landscape) layout too (the fragment shaders' (ei), off on this GPU); the home screen's pages, Settings' list, a film in Safari and the camera were run on it by jobs and pictured, not by eye |
| The firmware (UEFI) | ✓ | Built of this repository (`uefi/build.sh`) |
| iPadOS 27.2 | ✓ | Reaches the home screen by itself on a first boot, and the boots after keep the data volume |
