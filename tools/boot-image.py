#!/usr/bin/env python3
"""The boot image and the payload the Alldocube U880 is started with, for `fastboot boot` and nothing flashed: what the
launcher (launcher/hackios.py) needs beside the system image.

    python3 tools/boot-image.py [--root SMALL.APFS] [--kernel MACH.DEVELOPMENT.BCM2837] [--loader LOADER.EFI] [--uefi DIR]
                                [--tree DIR] [--board-dts FILE] [--soc-dtsi FILE] [--defconfig phone_first] [--secs 150]
                                [--boot-arg NAME[=VALUE] ...] [--identity FILE] [--kernel-raw] [--out DIR]

Writes into DIR (build/image):

  boot.img      the firmware with a payload that carries the loader alone, kept on USB by its "usb" entry: `fastboot boot
                boot.img` starts the firmware and the loader, and nothing else
  u880.payload  the kernel, the small image (/hakios: /dev/md1), the loader and the arguments, as tools/image.py build of the
                kernel's repository packs them: what the launcher sends over USB into the payload's place before
                `fastboot oem run`
  cmdline       the boot arguments, for the record
  small-usb     the mark that the kernel and the small image go over USB, not in the boot image: u880.payload is sent
                before `fastboot oem run` (launcher/hackios.py; a run that finds no mark boots the boot image's payload alone)

The system image is in neither. It is on the tablet's own storage -- a pinned file in userdata, named by liblp metadata
(launcher/hackios.py put; docs/DESIGN.md) --, and the kernel reads it from there as a page of it is wanted (the board's
ufs=2 ufs_native=1): it is the root, /dev/md0, as the loader says.

Where everything comes from by default -- this repository's root, from this file's place; each is an option above:

  --tree       build/hakios-xnu-kernel   the kernel's repository as kernel/apply.sh makes it: its tools/image.py and
                                         arch/arm64/boot/mkboot.py do the packing here, as its own `image.py build` does
  --kernel     build/xnu-12377-hakios/BUILD/obj/mach.development.bcm2837
  --loader     build/hakios-xnu-kernel/arch/arm64/boot/loader.efi
  --uefi       build/uefi                SILICIUM_UEFI.fd, BootShim.bin, device-tree.dtb (uefi/build.sh)
  --board-dts  board.dts                 the device package: its uefi { } says how the boot image is packed, its boot { } the
  --soc-dtsi   soc.dtsi                  board's own arguments
  --root       root26-darwin.apfs        the small image (darwin/userland/root26-darwin.sh of the kernel's tree)

--secs is how long the kernel runs before it hands control back to the loader (boot-arg loader_return_after; the launcher
sets it anew for each run); --boot-arg adds or replaces one argument of the board's and the defconfig's. --identity puts in
the payload the iPhone Darwin is told it is, made from an IPSW of yours: Apple's data, for your own tablet, never for a
release. The kernel goes into the payload packed with LZ4 (kernel_pack(): 20.5 MB become 10.7; the loader unpacks it at
"oem run" -- arch/arm64/boot/src/payload.c, run.c) unless --kernel-raw: the payload's reservation in the firmware's memory
map is 64 MB, and with the kernel as it is the small image has not the room for what the tablet's hardware needs in it
(the Wi-Fi DSP's image, the sensors' files) beside its own. The kernel is packed through liblz4, by ctypes: the library is
on the host as in the build container, or there is --kernel-raw.
"""
import argparse
import ctypes
import importlib.util
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]      # this repository
PAYLOAD_BASE = 0xBFA00000                       # where the tablet's firmware puts the payload, and where its loader looks for it


def kernel_pack(macho):
    """The Mach-O as the loader's packed form (arch/arm64/boot/src/payload.c: KERNEL_PACKED_MAGIC): a header of 40 bytes -- the
    magic, the Mach-O's size, the blocks' size, their count, and the Mach-O's extent and entry as its load commands say them
    (kernel_extent()) --, then LZ4 blocks of 8 MB of the Mach-O each, each with its size (4 bytes) before it. The block
    compressor is liblz4's own (LZ4_compress_default), by ctypes: the library is on the host as in the build container.
    (The form, and what the loader does with it: payload.c.)"""
    block = 8 << 20
    lz4 = None
    for name in ('liblz4.so.1', 'liblz4.so', 'liblz4.dylib'):
        try:
            lz4 = ctypes.CDLL(name)
            break
        except OSError:
            continue
    if lz4 is None:
        sys.exit('boot-image.py: no liblz4 to pack the kernel with (--kernel-raw: not packed)')
    compress = lz4.LZ4_compress_default
    compress.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_int, ctypes.c_int]
    compress.restype = ctypes.c_int
    bound = lz4.LZ4_compressBound
    bound.argtypes = [ctypes.c_int]
    bound.restype = ctypes.c_int
    blocks = b''
    for at in range(0, len(macho), block):
        chunk = macho[at:at + block]
        room = bound(len(chunk))
        out = ctypes.create_string_buffer(room)
        size = compress(chunk, out, len(chunk), room)
        if size <= 0:
            sys.exit('boot-image.py: LZ4 would not compress the kernel')
        blocks += struct.pack('<I', size) + out.raw[:size]
    vm_lo, vm_hi, entry = kernel_extent(macho)
    header = struct.pack('<IIIIQQQ', 0x344c4b58, len(macho), len(blocks), len(range(0, len(macho), block)), vm_lo, vm_hi, entry)
    return header + blocks, len(header + blocks)


def kernel_extent(macho):
    """(the lowest address of the Mach-O's segments, the end of the highest, the thread's entry): what the loader's kernel_layout()
    works out of the same load commands, and holds the unpacked Mach-O to."""
    magic, _, _, _, ncmds, sizeofcmds, _, _ = struct.unpack_from('<IiIIIIII', macho, 0)
    assert magic == 0xfeedfacf, 'not a 64-bit Mach-O'
    vm_lo, vm_hi, entry, at = 1 << 64, 0, 0, 32
    for _ in range(ncmds):
        cmd, size = struct.unpack_from('<II', macho, at)
        assert size >= 8 and at + size <= 32 + sizeofcmds
        if cmd == 0x19:      # LC_SEGMENT_64
            _, _, name, vmaddr, vmsize, fileoff, filesize, maxprot, initprot, nsects, flags = struct.unpack_from('<II16sQQQQiiII', macho, at)
            if vmsize:
                vm_lo, vm_hi = min(vm_lo, vmaddr), max(vm_hi, vmaddr + vmsize)
        elif cmd == 0x5:     # LC_UNIXTHREAD: the pc is the 33rd word of 8 bytes
            entry = struct.unpack_from('<Q', macho, at + 16 + 32 * 8)[0]
        at += size
    assert vm_hi and vm_lo <= entry < vm_hi, (hex(vm_lo), hex(vm_hi), hex(entry))
    return vm_lo, vm_hi, entry


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--root', default=str(ROOT / 'root26-darwin.apfs'), help='the small image: /hakios, md1')
    ap.add_argument('--tree', default=str(ROOT / 'build/hakios-xnu-kernel'), help='the kernel\'s repository, as kernel/apply.sh makes it')
    ap.add_argument('--kernel', default=str(ROOT / 'build/xnu-12377-hakios/BUILD/obj/mach.development.bcm2837'))
    ap.add_argument('--loader', default=str(ROOT / 'build/hakios-xnu-kernel/arch/arm64/boot/loader.efi'))
    ap.add_argument('--uefi', default=str(ROOT / 'build/uefi'), help='the firmware\'s three files: SILICIUM_UEFI.fd, BootShim.bin, device-tree.dtb')
    ap.add_argument('--board-dts', default=str(ROOT / 'board.dts'), help='the device package\'s board file')
    ap.add_argument('--soc-dtsi', default=str(ROOT / 'soc.dtsi'), help='the device package\'s SoC file')
    ap.add_argument('--defconfig', default='phone_first')
    ap.add_argument('--secs', type=int, default=150)
    ap.add_argument('--boot-arg', action='append', default=[], metavar='NAME[=VALUE]')
    ap.add_argument('--identity', help='which iPhone Darwin is told it is, for this image: a device tree (DeviceTree.bin), an\nidentity blob, or an IPSW; the loader\'s own identity otherwise (built in). Apple\'s data: for your own tablet')
    ap.add_argument('--kernel-raw', action='store_true', help='the kernel\'s Mach-O as it is in the payload, not packed with LZ4')
    ap.add_argument('--out', default=str(ROOT / 'build/image'))
    options = ap.parse_args()

    # the kernel repository's own packers (its tools/image.py as upstream has it, and mkboot.py beside the loader)
    tree = Path(options.tree)
    for needed in (tree / 'tools/image.py', tree / 'arch/arm64/boot/mkboot.py'):
        if not needed.is_file():
            sys.exit(f'boot-image.py: no {needed}: kernel/apply.sh makes the tree (BUILDING.md)')
    sys.path[:0] = [str(tree / 'tools'), str(tree / 'arch/arm64/boot')]
    spec = importlib.util.spec_from_file_location('image', tree / 'tools/image.py')
    image = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(image)
    import mkboot
    import boards

    # The device package as the tree's tools read one: a directory named for the board with board.dts and soc.dtsi in it -- here
    # the repository's two files, laid into a directory of their own for this run (kernel/apply.sh lays them into the tree's
    # arch/arm64/boot/dts/u880/ the same way).
    for given in (options.board_dts, options.soc_dtsi):
        if not Path(given).is_file():
            sys.exit(f'boot-image.py: no {given}')
    work = tempfile.TemporaryDirectory()
    package = Path(work.name) / 'u880'
    package.mkdir()
    shutil.copy(options.board_dts, package / 'board.dts')
    shutil.copy(options.soc_dtsi, package / 'soc.dtsi')
    boards.DEVICES = package.parent
    name, board = image.board_of('u880')

    for what, given in (('kernel', options.kernel), ('loader', options.loader), ('small image', options.root)):
        if not Path(given).is_file():
            sys.exit(f'boot-image.py: no {what} {given}')
    kernel, loader = Path(options.kernel).read_bytes(), Path(options.loader).read_bytes()
    root = Path(options.root).read_bytes()
    if kernel[:4] != b'\xcf\xfa\xed\xfe':
        sys.exit(f'{options.kernel} is not a 64-bit Mach-O kernel')
    if loader[:2] != b'MZ':
        sys.exit(f'{options.loader} is not a UEFI application')
    for what, data in (('kernel', kernel), ('loader', loader)):
        if b'\0' + name.encode() + b'\0' not in data:
            sys.exit(f'the {what} does not know {name}: it was built before the package was here')
    # the loader built for this tablet looks for its payload at 0xBFA00000, where the firmware's boot shim puts it (the XNU_Payload
    # reservation of its memory map): the address is in its code as movz/movk of 0xbfa0 at 16 bits, a dozen of them in every build
    # looked at; built with the tree's default, it looks at 0xEE000000, finds no payload and starts nothing. The reservation's size
    # (PAYLOAD_MAX_SIZE, 64 MB there) is not told from its bytes: the board's uefi { payload-max } says it.
    half = PAYLOAD_BASE >> 16
    if sum(loader.count(struct.pack('<I', 0x52a00000 | (half << 5) | r)) + loader.count(struct.pack('<I', 0x72a00000 | (half << 5) | r))
           for r in range(32)) < 8:
        sys.exit(f'the loader was not built for this tablet: {PAYLOAD_BASE:#010x}, where the payload is put, is hardly in it '
                 '(the loader is built with PAYLOAD_BASE=0xBFA00000: docker/build.sh loader, docker/env.sh)')
    arguments = image.boot_arguments(board, options.defconfig).split()
    # (the board asks for the port's other Metal plug-in since 2026-12-27: it is on the system volume of an image made with the
    # bundle built -- docker/build.sh gpu native, then the system image --; where the bundle was not built, the argument is left
    # out here and the tree's own plug-in is the road, as before.  --boot-arg metal_plugin=NAME below names either, built or not)
    ios = Path(subprocess.check_output([str(ROOT / 'tools/ios-build.sh'), '--dir'], text=True).strip())   # where $OBJ is
    if 'metal_plugin=NativeAdrenoMetal' in arguments and \
            not (ios / 'obj/NativeAdrenoMetal.bundle').is_dir():
        arguments.remove('metal_plugin=NativeAdrenoMetal')
        print('   metal_plugin=NativeAdrenoMetal left out: its bundle was not built (docker/build.sh gpu native): the tree\'s own plug-in')
    for given in options.boot_arg:
        key = given.split('=')[0]
        arguments = [a for a in arguments if (a.split('=')[0] != key if '=' in given else a != given)] + [given]
    cmdline = ' '.join(dict.fromkeys(arguments + [f'loader_return_after={options.secs}']))
    packed = 0
    if not options.kernel_raw:
        kernel, packed = kernel_pack(kernel)
    entries = [('loader.efi', loader), ('kernel', kernel), ('cmdline', cmdline.encode() + b'\0'), ('ramdisk', root), ('usb', b'1\0')]
    if options.identity:
        entries.append(('identity', image.identity_blob(options.identity)))
    payload = image.payload_pack(entries)
    # The payload of the boot image carries the loader and its "usb" entry alone: the rest goes over USB into the payload's place
    # before the run (launcher/hackios.py), and what the small image weighs is the loader's business, not the firmware's: its
    # download area is the firmware's reservation less a megabyte (arch/arm64/boot/src/download.c), what "max-download-size" says.
    download = int(board['uefi'].get('payload_max', mkboot.PAYLOAD_MAX)) - 0x100000
    if len(payload) > download:
        sys.exit(f'boot-image.py: the payload is {len(payload)} bytes, more than the loader takes over USB ({download}: the firmware\'s '
                 'reservation less a megabyte; --kernel-raw is not for the small image with the Wi-Fi DSP\'s image in it)')
    boot_payload = image.payload_pack([('loader.efi', loader), ('usb', b'1\0')])
    uefi = Path(options.uefi)
    files = []
    for f in image.UEFI_FILES:
        path = uefi / f
        if not path.is_file():
            sys.exit(f'boot-image.py: no {path} (uefi/build.sh makes the firmware\'s three files)')
        files.append(path.read_bytes())
    fd, shim, dtb = files
    out = Path(options.out)
    out.mkdir(parents=True, exist_ok=True)
    (out / 'boot.img').write_bytes(mkboot.pack(shim, fd, dtb, boot_payload, board['uefi']))
    (out / 'u880.payload').write_bytes(payload)
    (out / 'cmdline').write_text(cmdline + '\n')
    # the mark the tools of a run know: the kernel and the small image are not in the boot image but go over USB (u880.payload,
    # before `fastboot oem run`); a run that finds no mark takes the boot image's payload for the whole of it
    (out / 'small-usb').write_text('the kernel and the small image go over USB: u880.payload is sent before "oem run"\n')
    print(f'boot-image.py: {out}: boot.img (payload {len(boot_payload)} bytes: the loader alone, USB kept); '
          f'u880.payload {len(payload)} bytes: the kernel{f", packed with LZ4 ({packed} bytes)" if packed else ""}, the small image '
          f'({Path(options.root).name}), the loader, the arguments -- over USB before the run (launcher/hackios.py)')
    print(f'   boot arguments: {cmdline}')


if __name__ == '__main__':
    main()
