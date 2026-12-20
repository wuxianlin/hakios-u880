# The tablet's DXE drivers, and the patches in them

Every Qualcomm driver in `QcomPkg/Drivers/` is the tablet's own, taken out of its firmware (BOOT.MXF.2.1, the build of
2026-12): 68 modules, with the `.inf` and the `.depex` the package links them by (`Platforms/Alldocube/u880Pkg/Include/DXE.inc`).
`RawFiles/` are the firmware's own raw files (the panel descriptions, `uefiplat.cfg`, `uefipil.cfg`, the boot menu's, the
partition table's, the charger's, the logo).  `stock/` is the extract they were taken from, as it was (so that `patch-drivers.py`
can make the patched ones anew and be checked against what is here).

A `*.patched.efi` is one of those with Mu-Silicium's byte patches for this generation of QcomPkg (peridot's), each found in
this build by its code: `PATCHES.md` says where each is, why, and what was compared.  `patches.json` says the same as data --
the driver, the file of the extract it is, the sum of the file, and each patch's offset, the bytes that were there and the
bytes now -- and `patch-drivers.py EXTRACT-DIR` writes the patches where their bytes are (at the offset written, or wherever
they are found once and once only in a build that moved them; refused where they are not), and compares what it makes with what
is here.

## A newer firmware of the tablet

`pull.sh` is the one command: it reads the `uefi_a` partition of the rooted tablet (nothing is written to it), takes the
drivers out of it and patches them.  **Not finished (2026-12-21): the partition is read whole and right, but the volume the DXE
drivers are in is not followed out of it yet** -- `fvls.py` takes the SEC core and stops at the second file of the top volume;
the extract of 2026-12 (`stock/`, 218 files) was made another way that is to be written down here.  Until then, a newer
firmware's drivers are taken out by hand into `stock/`, and `python3 patch-drivers.py stock --write` makes the seven.
