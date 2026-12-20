#!/usr/bin/env python3
"""The tablet's Qualcomm DXE drivers with the port's byte patches, made from the tablet's own firmware.

    patch-drivers.py EXTRACT-DIR [--write]

EXTRACT-DIR holds what uefi/binaries/fvls.py took out of the tablet's UEFI image (its `uefi_a` partition: every PE32 under its
own name).  patches.json says, for each driver the package links, which file it is in that extract, the sum of the file the
patches were made on, and the patches: an offset, the bytes that were there and the bytes now.  Each patch is written where its
bytes are: at the offset written, or -- in a firmware of another build, where the bytes are found in the file -- once and once
only; a patch whose bytes are nowhere, or in two places, is refused and the driver is left as it is.

Without --write the drivers of QcomPkg/Drivers are only compared with what would be made; with it they are written.
"""
import hashlib
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    write = '--write' in sys.argv
    if len(args) != 1 or not os.path.isdir(args[0]):
        raise SystemExit(__doc__)
    extract = args[0]
    patches = json.load(open(os.path.join(HERE, 'patches.json')))
    bad = 0
    for entry in patches:
        src = os.path.join(extract, entry['stock'])
        if not os.path.isfile(src):
            src = os.path.join(HERE, 'stock', entry['stock'])
        data = bytearray(open(src, 'rb').read())
        digest = hashlib.sha256(data).hexdigest()
        note = 'the firmware the patches were made on' if digest == entry['stock_sha256'] else 'ANOTHER BUILD (sum %s)' % digest[:12]
        lines, ok = [], True
        for p in entry['patches']:
            was, is_ = bytes.fromhex(p['was']), bytes.fromhex(p['is'])
            at = p['offset']
            if data[at:at + len(was)] == was:
                lines.append('0x%x' % at)
            else:
                found, i = [], data.find(was)
                while i >= 0:
                    found.append(i)
                    i = data.find(was, i + 1)
                if len(found) != 1:
                    lines.append('0x%x REFUSED (its bytes neither there nor once in the file: %d places)' % (at, len(found)))
                    ok = False
                    break
                lines.append('0x%x -> 0x%x' % (at, found[0]))
                at = found[0]
            data[at:at + len(was)] = is_
        name = entry['driver']
        dst = os.path.join(HERE, 'QcomPkg', 'Drivers', entry['dir'], name + '.patched.efi')
        have = open(dst, 'rb').read() if os.path.isfile(dst) else None
        if not ok:
            bad += 1
            verdict = 'left as it is'
        elif have == bytes(data):
            verdict = 'as it is'
        else:
            verdict = 'DIFFERENT from what is here'
            if write and ok:
                with open(dst, 'wb') as h:
                    h.write(data)
                verdict = 'written'
        print('%-13s %-12s %s; %s: %s' % (name, entry['stock'], note, ', '.join(lines), verdict))
    if bad:
        print('patch-drivers.py: %d drivers refused: their patches did not fit the firmware' % bad)
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
