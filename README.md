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
| `.github/workflows/` | The CI: what is kept here makes what it says, and the kernel, on every push; the release (with the system volume made of the IPSW) on a tag or by hand, with what is slow cached by what it is made of (`background.sh`, beside the workflow: the work it leaves to go on apart from its steps) |

## Building, running

See [BUILDING.md](BUILDING.md).  In short: `docker/run.sh` makes the build container once; `./build.sh IPSW` builds
the kernel, the UEFI, the images and the package; a release is `run.sh` (Linux, macOS) or `run.bat` (Windows) with
Android's `platform-tools` beside it.  The tablet needs an unlocked bootloader (one that takes `fastboot boot`), USB
debugging, root for `adb shell su` (the system volume's place is made with it), and 25 % of battery or more.

## Status

What a release of this repository does on the tablet, as seen on 2026-12-23 (the whole account, run by run, is
`docs/CHANGELOG.md`):

| Area | State |
| --- | --- |
| Boot | `fastboot boot boot.img`: the firmware, the loader on USB, the kernel and the small image over USB, the system volume read from the tablet's storage by the kernel's own UFS driver; back in Android by itself when the run's time is up |
| Display, touch, buttons | Work: the panel at its own 1488 x 2266, the light by the slider, the Novatek touch screen, the power and volume keys |
| Sound, Wi-Fi, Bluetooth, video | The speakers and the microphones; Wi-Fi: the SoC's own Wi-Fi DSP, and the network joined -- the one of `wifi.txt` beside the launcher, at every boot (seen on 2026-12-22, runs 867 and 868: joined 29 s after the kernel began on the radio, an address 8 s later, Apple's test page fetched); a join asked for from Settings joins too (seen on 2026-12-22, run 872: the station joined in 0.4 s, and the page was fetched); Bluetooth's controller taken with its firmware; H.264 and HEVC by the tablet's decoder -- seen decoding on 2026-12-23 (run 878: of a film of 1280 x 720, 12 pictures of 12 each as ffmpeg decodes them, H.264 and HEVC alike) -- and AV1 in software; the first picture of every film is its own since 2026-12-23 (a live send right counts as a use of its surface, as Apple's IOSurface counts it: until 875 it was the second's, by the software decoder too) |
| Camera, sensors | The cameras and the flashlight by the kernel's drivers (the system's own camera service is being brought up); Camera opens on 27.2 (it ended on each launch until 2026-12-22, run 866); the sensors: the hub knows them only with the registry of the tablet it runs on, and `put` reads it off the tablet itself (`/data/hakios/fw`: a release needs nothing of yours beside the tablet) -- seen on 2026-12-22 (run 863): the accelerometer, the gyroscope, the magnetometer and the light sensor found, and streaming |
| Haptics | UIKit's feedback on the kernel's motor: no iPad has a motor, so iPadOS plays none of its own here; `libhakios-haptics.dylib`, in SpringBoard and every application, plays what was asked -- an impact by its style, a notification by its type, a key's and a selection's tick -- on `/dev/hakios-haptic` (boot-arg `haptic=3`); seen on 2026-12-23 (runs 874, 881 and 883: the motor answers the system's own feedback in SpringBoard, and every ask of the public API) |
| Your applications | `python3 hackios.py install IT.ipa` (or a bundle of yours): it travels with the tablet's own files, into no image, and is taken into the system at every boot -- a container of its own, LaunchServices' databases built anew -- with the libraries of ours the system's applications have, on the home screen with theirs; seen on 2026-12-23 (run 912: an application of the repository's own, opened by FrontBoard, its buttons tapped by a job, each feedback on the motor; run 913: MAME4iOS, an application as a distributor's .ipa brings it -- arm64, a 44 MB executable, bundles in directories of its own --, on the home screen with its icon and opened by FrontBoard).  As the App Store delivers them they are encrypted for FairPlay, which is not here |
| Installing on the tablet itself | TrollStore is in the image -- `TrollStore.app` in the system volume's `/Applications`, its root helper in `/hakios/bin` -- built of this repository (`tools/trollstore/build.sh`): a decrypted `.ipa`, opened in Files and shared to it or given as `apple-magnifier://install?url=...`, is installed on the tablet by TrollStore, as root through the helper in its own bundle; seen on 2026-12-23 (run 939: the system's own copy listed by LaunchServices and opened from `/Applications`; run 940: a URL, and 45 s later the application in `/private/var/containers/Bundle/Application`, known to LaunchServices, opened by FrontBoard).  It asks first, and a job's touch did not answer its alert in runs 938 to 940 (a finger's was not tried); its setting "Show Install Confirmation Alert" has it not ask.  As the App Store delivers them they are encrypted for FairPlay, which is not here |
| GPU | The Adreno 732 behind its GMU, with Metal over Vulkan for the system's drawing: Mesa's Turnip, AdrenoMetal's frontend and metal2vulkan's runtime, the tree's Metal plug-in over them -- built of this repository (`tools/gpu/build.sh`).  iconservicesagent composes the home screen's icons on the processor, the device hidden from it (with the device it left every icon a placeholder, in the port's runs) |
| NativeMetal | The other Metal driver -- UniXNU's native Metal for the Adreno (AIR to ir3 by Mesa, PM4 of its own, no Vulkan), with the port's transport to the kernel's GPU service -- asked for by name (`tools/gpu/native-metal/build.sh`; `docker/build.sh gpu native`), not in an image by default; seen on 2026-12-23 and 24: a device through Metal's own discovery (run 934), the GPU's copy of a buffer as the first submission and a render pass's clear read back right (runs 941, 942), a compute library compiled from source at run time and its 4096 values right, a frame at the panel's size cleared through an IOSurface and put on the panel (run 944), a triangle drawn from source -- its 768 pixels where the geometry puts them and the right way up (runs 945, 946: every step of the test passes); the system booted on it: the home screen with every icon and its widgets, and an application of the repository's own in front, drawn (runs 947, 949) -- with the widgets animating the window server took about 1.6 s of the processor in 10 s on it against 2.5 s on metal2vulkan (one run against one run), and with a still picture no difference to see; not yet: scrolling, the lock screen, the cameras and films, many applications at once, a long run's memory.  It stays asked for by name: a boot on it has `metal_plugin=NativeAdrenoMetal` beside the board's `metal=1`, given where the boot image is made (`BOOT_ARGS="--boot-arg metal_plugin=NativeAdrenoMetal" docker/build.sh image ... boot`; the board's `metal_m2v=1` is HakiosMetal's plug-in's to read, and may stay) |
| The firmware from this repository | Built here (`uefi/build.sh`), run on the tablet since 2026-12-21; before that the tablet ran a build of the same sources by another compiler (2026-12-04) |
| iPadOS 27.2 | What the repository builds, seen on the tablet on 2026-12-22, of this repository's own images: a new user's first boot on an empty data volume reaches the home screen by itself -- the dock's and the grid's icons, the widgets -- with the GPU at work (runs 852, 855); the boots after it keep the volume and the icons' database and unlock at once (runs 853, 854, 856); SpringBoard is given its icons at the boot, with no job to begin it again; the CI's own release artifact ran the same (runs 861 and 862: its boot.img and system.apfs are the local build's byte for byte).  26.6.2 is built the same way from its own IPSW ([docs/DESIGN.md](docs/DESIGN.md)) |
