# hakios-u880 -- HakiOS for the Alldocube U880

A [HakiOS](https://github.com/oosexgang/hakios-xnu-kernel) device repository: everything the Alldocube U880
tablet (Qualcomm SM7675 "cliffs", Snapdragon 7+ Gen 3; Adreno 732) needs to run Darwin -- iPadOS 26.6.2 today,
iPadOS 27 as the next step -- beside Android, with nothing flashed: the system boots over `fastboot boot`, its
images live in a place Android does not read, and a reboot brings Android back.

Nothing of the upstream repository and nothing of [Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium)
is kept here: the port is **patches and an overlay** against pinned revisions of both (`kernel/BASE`, `uefi/BASE`) --
what had to change in theirs is a patch, what is the port's own is a file --, split by what a change is, so that a newer
upstream can be taken by making the patches anew.

## What is here

| Where | What |
| --- | --- |
| `kernel/` | HakiOS's kernel repository as the tablet needs it: `BASE` (its branch `common`, pinned); `series` and `patches/` -- six patches, each one a feature and only what had to change in the repository's own files; `overlay/` -- the port's own files laid over the tree (the tablet's drivers among them: upstream has no device-level drivers); and `apply.sh` |
| `uefi/` | [Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) for the tablet: the revision it is made on (`BASE`), its patches by feature (the tablet, HakiOS, the boot menu), the platform package, and how the stock firmware is unpacked for its drivers |
| `board.dts`, `soc.dtsi` | The device package: what the tablet has and where (the form HakiOS's `tools/device.py` reads) |
| `darwin/` | The user space of ours: the tools, the injected libraries and their build scripts |
| `tools/` | The images (the small root, the system image of an IPSW), the place on the tablet's storage, the chain of a run, the live log, the launcher (Linux and Windows) |
| `firmware/` | How the tablet's firmware is taken off its own system (nothing of Qualcomm's or Alldocube's is published here) |
| `.github/workflows/` | The CI: from a bare runner to one package |

## Building, running

See [BUILDING.md](BUILDING.md).  In short: `kernel/apply.sh` makes the tree; the kernel is built inside the
container of `docker/`; the images are made from an IPSW of yours (Apple's licence); the tablet is booted by
`tools/launcher/run.sh` (Linux, macOS) or `run.bat` (Windows) with only `platform-tools` beside them.

## Status

One line per area, as verified on the tablet (the whole account: `docs/drivers.md`):

| Area | State |
| --- | --- |
| Boot | `fastboot boot` of an image made here: Mu-Silicium's UEFI, the loader, the kernel over USB, the system image from the tablet's storage; back in Android by itself (7.5 minutes at the worst) |
| Display, touch, buttons | Work |
| Storage | The kernel's own UFS driver: the system image and the data volume in reserved blocks of `/data`, written in plaintext by the loader (Android's `/data` is encrypted below its file system) |
| Wi-Fi, Bluetooth | Wi-Fi works; Bluetooth scans, pairing is being brought up |
| Sound, GPU | The speakers work; the Adreno 732 draws the system through Mesa (the "m2v" Metal road) |
| Video | H.264, HEVC and VP9 by the tablet's decoder; AV1 in software (dav1d in the VideoToolbox plug-in) -- a film with sound plays in Safari |
| Camera, sensors, haptics | Partly: the cameras through the ISP driver are being brought up; the sensors' and the haptics' ways are written down |
| iPadOS 27 | Not yet on the tablet: the next step (docs/DECISIONS.md) |
