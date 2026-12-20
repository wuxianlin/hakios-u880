# UEFI for the Alldocube U880: Mu-Silicium, as patches

The tablet's firmware is [Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) at `BASE` ("Version 4.2"), made as this
repository says and nothing more of it kept here:

| What | Where | What it is |
| --- | --- | --- |
| The tablet on stock Mu-Silicium | `overlay/` (the platform package `Platforms/Alldocube/u880Pkg`, `u880.toml`, `u880.dtb`), `patches/0001-u880.patch` | Its own files as files; 34 lines of Mu-Silicium's own (the boot manager's stage for a payload, a PCD so that a firmware with no boot option resets instead of shutting down, the status table).  Seen 2026-12-03: the firmware comes up, shows "No OS", and is back in Android by itself |
| The tablet's DXE drivers | `binaries/` (`QcomPkg/`, `RawFiles/`) | Taken out of the tablet's own firmware (BOOT.MXF.2.1), seven of them with the port's byte patches (`binaries/PATCHES.md`, `binaries/patches.json`); `binaries/pull.sh` reads the firmware again for a newer one |
| The tablet's DSDT | `acpi/` | `Silicium-ACPI/Platforms/Alldocube/u880/` |
| What HakiOS needs | `overlay/` (`XnuLoader.c/h`, `XnuWatchdogDxe/`), `patches/0002-hakios.patch`, `patches/0003-mu-basecore.patch` | The shim copies the payload to 0xBFA00000 (64 MB the memory map keeps), the boot manager starts the loader instead of a menu, a watchdog and a log for the stage, and four changes in Mu_Basecore |

`apply.sh` makes the tree (`build/Mu-Silicium`), `build.sh` the firmware; the three files a boot image is made of go to
`build/uefi/` (`SILICIUM_UEFI.fd`, `BootShim.bin`, `device-tree.dtb`).  Nothing is flashed: the firmware goes over
`fastboot boot` each time.  A boot menu is not made (it would need hands at the tablet).

The whole account of the port: `docs/uefi.md` (the port's notes of the UEFI).
