# Alldocube U880: the binaries, and what was patched in them

Every Qualcomm driver here is the tablet's own, taken out of its XBL (`uefi.elf`, BOOT.MXF.2.1). A `*.patched.efi`
is one of those builds with the byte patches Mu-Silicium carries for peridot (the same QcomPkg generation), each
found again in this build by its code, not taken over by its offset. The file without the suffix is the tablet's
original, kept beside it for the comparison. The "why" of each patch is Mu-Silicium's (its notes on the binaries
of the devices that share this QcomPkg), the "checked" lines are what was compared between the two builds.

| Driver | This build | Was | Is | Peridot |
|---|---|---|---|---|
| UFSDxe | 0xa340 | `bl 0xb854; cbnz w0` | `mov w0, #1; bl 0xb980` | 0xa360 |
| ButtonsDxe | 0x3b18 | `mov w8, #2` | `mov w8, #0xd` (the branch after it moved) | 0x3b18 |
| ClockDxe | 0xa5a0 | the function's first two instructions | `mov x0, #0; ret` | 0xa5a0 |
| SPMI (SPMIDxe in peridot) | 0x154c, 0x2d68 | two entry points | `mov w0, #0; ret` | 0x154c, 0x2d68 |
| UsbConfigDxe | 0x18ac | the function's first instruction | `ret` | 0x18ac |
| UsbConfigDxe | 0x565c | `cbz w8` | `b` | 0x565c |
| UsbMsdDxe | 0x3ff0 | `mov w8, #0x80` | `mov w8, #0` | 0x3ff0 |
| PmicDxe (PmicDxeLa) | 0x3914, 0x391c | two calls in the function at 0x3900 | `nop` | 0x39b8, 0x39c0 |
| PmicDxe (PmicDxeLa) | 0x1132c | the function's first two instructions | `mov w0, #2; ret` | 0x1304c |
| PmicDxe (PmicDxeLa) | 0x1216c | the function's first two instructions | `mov w0, #0; ret` | 0x13e40 |

### UFSDxe

- **Why:** the UFS sleep call is replaced with the UFS wake-up call, so that UEFI can keep using the storage.
- **Checked:** the site is 0x20 lower in this build. The two instructions replaced, and what replaces them, are
  the same bytes as peridot's. The callee that was there (0xb854; peridot 0xb874) and the callee put in its place
  (0xb980; peridot 0xb9a0): 36 instructions and 4 calls each, all alike.
- **Apart from the patch:** the function called right after this point is not the same in the two builds (0xcb24
  here, 0xcb44 in peridot, neither found in the other): the two makers' builds differ there. Not touched.

### ButtonsDxe

- **Why:** the special key code becomes Enter, so that the power key can be used in UEFI.
- **Checked:** same offset. 19 instructions around the site alike, the callee alike.

### ClockDxe

- **Checked:** same offset. 19 instructions around the site alike, both callees in the window alike.

### SPMI (SPMIDxe in peridot)

- **Why:** the SPMI handle function removed; paired with the PmicDxe patches, so that UEFI does not crash at boot.
- **Checked:** same offsets. 19 instructions around each site alike, the callee in the window alike.

### UsbConfigDxe

- **Why:** the USB deinit is taken out of the Exit Boot Services event, so that the OS can go on using the port.
- **Checked:** same offsets. The handler at 0x18ac: 38 instructions alike, 4 differ in data or stack offsets only,
  2 calls with their callees alike. Around 0x565c: 18 alike, 6 differ in data offsets only.

### UsbMsdDxe

- **Why:** the removable-medium bit of the INQUIRY reply (the byte at +1) cleared: the storage is a fixed disk.
- **Checked:** same offset. 13 instructions around alike, 3 differ in data offsets only.

### PmicDxe (PmicDxeLa)

- **Why:** so that UEFI does not crash at boot. Paired with the SPMI patches.
- **0x3914, 0x391c (peridot 0x39b8, 0x39c0):** the second and the third of the four calls in the function at 0x3900
  (peridot 0x39a4) become `nop`. The function's six other instructions alike, all four callees alike.
- **0x1132c (peridot 0x1304c):** the function returns 2 ("not supported") at once. Its first 96 instructions: 52
  alike, 37 alike but for stack or data offsets (this build's frame is 0x10 larger), 7 calls with their callees alike.
- **0x1216c (peridot 0x13e40):** the function returns 0 at once. It is called from the entry point at 0x1694 in both
  builds and its result is OR-ed into the entry's status, where anything but 0 ends in `EFI_DEVICE_ERROR`.
  Peridot's build has this function with PMIC block reads and one write at its start (0x871, 0x5056, 0x5444,
  0x544d, and 0x3049 on slave 7) and a register read at its end; this build has neither, and the rest is the same
  logic: the platform check that logs "Pre-SIL. No CHG Support", a PMIC revision check that yields 4, a device
  lookup, a protocol query, and the dead-battery step that logs "Loader dbc skipped. VBAT: %dmV". It is the charger
  init step, and the same patch applies.

### TzDxeLA, ScmDxeCompat

The tablet's own, not patched: peridot's "patched" TzDxeLA is its original, byte for byte.
