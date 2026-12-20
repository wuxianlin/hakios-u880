#!/usr/bin/env python3
"""An EFI firmware volume listed and its files taken out: FVs inside FVs, LZMA-compressed sections (the GUIDED
one, EE4E5898…, and the standard one) followed, every PE32 written out under its name.
   fvls.py IMAGE.fv|abl.elf|uefi.elf OUT-DIR      (an ELF: its loadable part is the volume)"""
import struct, uuid, lzma, os, sys, zlib

LZMA_GUID = 'EE4E5898-3914-4259-9D6E-DC7BD79403CF'
LZMAF86_GUID = 'D42AE6BD-1352-4BFB-909A-CA72A6EAE889'
CRC32_GUID = 'FC1BCDB0-7D31-49AA-936A-A4600D9DD083'
GZIP_GUID = '1D301FE9-BE79-4353-91C2-D23BC959AE0C'   # the XBL's DXE volumes: six bytes, then a raw deflate stream

def guid(s): return str(uuid.UUID(bytes_le=s)).upper()
FTYPES = {0x01: 'RAW', 0x02: 'FREEFORM', 0x03: 'SEC_CORE', 0x04: 'PEI_CORE', 0x05: 'DXE_CORE', 0x06: 'PEIM', 0x07: 'DRIVER',
          0x08: 'COMBO', 0x09: 'APPLICATION', 0x0A: 'SMM', 0x0B: 'FV_IMAGE', 0x0D: 'SMM_CORE', 0x0E: 'MM_STANDALONE',
          0x0F: 'MM_CORE_STANDALONE', 0xF0: 'PAD'}
STYPES = {0x01: 'COMPRESSION', 0x02: 'GUID_DEFINED', 0x03: 'DISPOSABLE', 0x10: 'PE32', 0x11: 'PIC', 0x12: 'TE', 0x13: 'DXE_DEPEX',
          0x14: 'VERSION', 0x15: 'UI', 0x16: 'COMPAT16', 0x17: 'FV_IMAGE', 0x18: 'FREEFORM_SUBTYPE', 0x19: 'RAW', 0x1B: 'PEI_DEPEX',
          0x1C: 'SMM_DEPEX'}

def parse_fv(fv):
    """None, or (length, files): files as (offset, guid, type, size, header length)"""
    for skip in (0, 8, 0x18, 0x20):                 # a section header may precede the volume
        if len(fv) > skip + 0x38 and fv[skip + 0x28:skip + 0x2c] == b'_FVH':
            break
    else:
        return None
    fv = fv[skip:]
    fvlen, = struct.unpack_from('<Q', fv, 0x20)
    hdrlen, extoff = struct.unpack_from('<H', fv, 0x30)[0], struct.unpack_from('<H', fv, 0x34)[0]
    off = hdrlen
    if extoff:                                      # the extended header (the volume's name): the files come after it
        off = (extoff + struct.unpack_from('<I', fv, extoff + 16)[0] + 7) & ~7
    files = []
    while off + 24 <= min(fvlen, len(fv)):
        fg = fv[off:off + 16]; ftype = fv[off + 18]; attrs = fv[off + 19]
        size = struct.unpack_from('<I', fv, off + 20)[0] & 0xffffff
        if fg == b'\xff' * 16 and ftype == 0xff:
            break
        hdr = 24
        if (attrs & 0x01) and size == 0xffffff:
            size = struct.unpack_from('<Q', fv, off + 24)[0]; hdr = 32
        if size < hdr or off + size > len(fv):
            break
        files.append((off, fg, ftype, size, hdr))
        off += (size + 7) & ~7
    return fvlen, files, skip

def sections(data):
    out = []; off = 0
    while off + 4 <= len(data):
        size = struct.unpack_from('<I', data, off)[0] & 0xffffff; stype = data[off + 3]; hdr = 4
        if size == 0xffffff:
            size = struct.unpack_from('<I', data, off + 4)[0]; hdr = 8
        if size < hdr or off + size > len(data):
            break
        out.append((stype, off, size, hdr)); off += (size + 3) & ~3
    return out

def lzma_any(d, size_hint=None):
    for skip in (0, 5, 13, 24):                      # the alone header whole, the LZMA data alone, a GUIDed header's rest
        for fmt in (lzma.FORMAT_ALONE, lzma.FORMAT_RAW):
            try:
                if fmt == lzma.FORMAT_ALONE:
                    return lzma.decompress(d[skip:], format=fmt)
                if len(d) > skip + 5:
                    props = d[skip:skip + 5]
                    filt = [{'id': lzma.FILTER_LZMA1, 'dict_size': struct.unpack_from('<I', props, 1)[0],
                             'lc': props[0] % 9, 'lp': (props[0] // 9) % 5, 'pb': props[0] // 45}]
                    return lzma.decompress(d[skip + 5:], format=lzma.FORMAT_RAW, filters=filt)
            except Exception:
                pass
    return None

def main(path, out):
    b = open(path, 'rb').read()
    if b[:4] == b'\x7fELF':
        if b[4] == 1:
            e_phoff, e_phentsize, e_phnum = struct.unpack_from('<I', b, 28)[0], struct.unpack_from('<H', b, 42)[0], struct.unpack_from('<H', b, 44)[0]
            parts = [(lambda ph: (ph[1], ph[4]))(struct.unpack_from('<8I', b, e_phoff + i * e_phentsize)) for i in range(e_phnum) if struct.unpack_from('<I', b, e_phoff + i * e_phentsize)[0] == 1]
        else:
            e_phoff, e_phentsize, e_phnum = struct.unpack_from('<Q', b, 32)[0], struct.unpack_from('<H', b, 54)[0], struct.unpack_from('<H', b, 56)[0]
            parts = [(lambda ph: (ph[2], ph[5]))(struct.unpack_from('<IIQQQQQQ', b, e_phoff + i * e_phentsize)) for i in range(e_phnum) if struct.unpack_from('<I', b, e_phoff + i * e_phentsize)[0] == 1]
        b = max((b[o:o + n] for o, n in parts), key=len)
    os.makedirs(out, exist_ok=True)
    queue = [(b, 'top', 0)]; taken = [0]
    names = {}; meta = {}
    def handle(data, name, ftype, depth):
        secs = sections(data)
        ui = next((data[s + h: s + n].decode('utf-16-le', errors='replace').rstrip('\0') for t, s, n, h in secs if t == 0x15), '')
        if ui and ui != name:
            names[name] = ui
        for stype, s, n, h in secs:
            sd = data[s + h: s + n]
            if stype in (0x10, 0x11, 0x12):
                open(os.path.join(out, '%s%s.efi' % (name, '.te' if stype == 0x12 else '')), 'wb').write(sd); taken[0] += 1
                meta[name] = (guid(fg).upper(), ftype)
            elif stype in (0x13, 0x1B, 0x1C) and len(sd) > 1:   # the dependency expression: a prebuilt module's .depex
                open(os.path.join(out, '%s.depex' % name), 'wb').write(sd)
            elif stype == 0x17:
                queue.append((sd, name, depth + 1))
            elif stype == 0x19 and ftype == 0x02:
                open(os.path.join(out, '%s.raw' % name), 'wb').write(sd)
            elif stype in (0x01, 0x02, 0x18):
                dec = None
                if stype == 0x02:
                    g = guid(sd[:16]); d = sd[struct.unpack_from('<H', sd, 16)[0]:]
                    if g[:8] == GZIP_GUID[:8]:            # six bytes, then a raw deflate stream
                        for skip in range(0, 0x40):
                            try:
                                dec = zlib.decompressobj(-15).decompress(d[skip:])
                                if len(dec) >= 0x1000: break
                                dec = None
                            except Exception:
                                pass
                    if dec is None:
                        dec = lzma_any(d)                  # (LZMA under whatever GUID)
                    if dec is None and g[:8] == CRC32_GUID[:8]:
                        dec = sd[24:]
                else:
                    usize, ctype = struct.unpack_from('<IB', sd, 0)
                    dec = lzma_any(sd[5:], usize) if ctype in (1, 2) else (sd[5:] if ctype == 0 else None)
                if dec is None:
                    continue
                if parse_fv(dec):
                    queue.append((dec, name, depth + 1))
                else:
                    handle(dec, name, ftype, depth)     # the file's own sections, compressed together
    while queue:
        fv, tag, depth = queue.pop(0)
        r = parse_fv(fv)
        if r is None:
            print('%s%s: not a volume' % ('  ' * depth, tag)); continue
        fvlen, files, skip = r
        fv = fv[skip:]
        print('%svolume %s: 0x%x bytes, %d files' % ('  ' * depth, tag, fvlen, len(files)))
        for off, fg, ftype, size, hdr in files:
            if ftype == 0xF0:
                continue
            data = fv[off + hdr: off + size]
            ui = next((data[s + h: s + n].decode('utf-16-le', errors='replace').rstrip('\0') for t, s, n, h in sections(data) if t == 0x15), '')
            name = ui or guid(fg)[:8]
            print('%s  %-10s %s 0x%06x %s' % ('  ' * depth, FTYPES.get(ftype, hex(ftype)), guid(fg), size, ui))
            handle(data, name, ftype, depth)
    for g8, ui in names.items():                       # a name found inside a compressed section: the file named by it
        for suffix in ('.efi', '.te.efi'):
            if os.path.exists(os.path.join(out, g8 + suffix)):
                os.replace(os.path.join(out, g8 + suffix), os.path.join(out, ui + suffix))
    import json
    json.dump(meta, open(os.path.join(out, 'images.json'), 'w'), indent=1)
    print('%d images taken out to %s' % (taken[0], out))

    # ---- below, inside main: a file's sections, containers followed -------------------------------

if __name__ == '__main__':
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
