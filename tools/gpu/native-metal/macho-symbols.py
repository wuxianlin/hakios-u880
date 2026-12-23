#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""macho-symbols.py: the symbols of a Mach-O file or of an `ar` archive of them (a Rust staticlib), without LLVM.

Why not llvm-nm: the container's LLVM 20 tools cannot read what rustc 1.100.1 makes (LLVM 23: "Unknown attribute
kind (103)" from the bitcode sections), and the toolchain ships no llvm-nm of its own. The symbol table of a Mach-O
is plain enough to read (LC_SYMTAB: nlist_64), so this reads it: defined globals, undefined symbols, and --check
answers which of the undefined ones the SDK's .tbd files export (what a link would have to find).

  macho-symbols.py FILE                     counts and the nm_v2_* entry points defined
  macho-symbols.py FILE --undef             the undefined symbols, one a line
  macho-symbols.py FILE --check SDKROOT     the undefined symbols no re-exported library of the SDK has
  macho-symbols.py FILE --arm64             that every object (of the file, or of the archive) is a Mach-O 64 for arm64:
                                            a Mesa or a Rust built for the build machine by mistake is not (exit 1)
"""
import glob
import os
import struct
import sys

MH_MAGIC_64 = 0xFEEDFACF
FAT_MAGIC = 0xCAFEBABE
LC_SYMTAB = 0x2
N_EXT = 0x01
N_UNDF = 0x00
CPU_TYPE_ARM64 = 0x0100000C


def is_arm64(data):
    """A Mach-O 64 whose CPU type is arm64 (the header's first two words)."""
    return len(data) >= 8 and struct.unpack_from('<Ii', data) == (MH_MAGIC_64, CPU_TYPE_ARM64)


def parse_symbols(data, base=0):
    """(defined, undefined): sets of symbol names of the Mach-O 64 at data[base:]."""
    if len(data) < base + 32:
        return None
    magic, _cpu, _subtype, _filetype, ncmds, _sizeofcmds, _flags, _reserved = struct.unpack_from('<IiiIIIII', data, base)
    if magic != MH_MAGIC_64:
        return None
    at = base + 32
    symtab = None
    for _ in range(ncmds):
        cmd, size = struct.unpack_from('<II', data, at)
        if cmd == LC_SYMTAB:
            symtab = struct.unpack_from('<IIII', data, at + 8)  # symoff, nsyms, stroff, strsize
        at += size
    if symtab is None:
        return set(), set()
    symoff, nsyms, stroff, _strsize = symtab
    defined, undefined = set(), set()
    for i in range(nsyms):
        strx, n_type, _n_sect, _n_desc, _value = struct.unpack_from('<IBBHQ', data, base + symoff + 16 * i)
        if not (n_type & N_EXT):
            continue
        end = data.index(b'\0', base + stroff + strx)
        name = data[base + stroff + strx:end].decode('utf-8', 'replace')
        (undefined if (n_type & N_TYPE_MASK) == N_UNDF and _value == 0 else defined).add(name)
    return defined, undefined


N_TYPE_MASK = 0x0E


def members(data, name):
    """Every Mach-O 64 object in `data`: the file itself (by `name`), a fat file's slices, or an ar archive's members."""
    if data[:8] == b'!<arch>\n':
        at = 8
        while at + 60 <= len(data):
            name = data[at:at + 16].decode('ascii', 'replace').rstrip()
            size = int(data[at + 48:at + 58].split()[0])
            start = at + 60
            if name.startswith('#1/'):  # BSD ar: the long name is the first bytes of the member's data
                long = int(name[3:])
                name = data[start:start + long].rstrip(b'\0').decode('utf-8', 'replace')
                start += long
            body = data[start:at + 60 + size]
            if not name.startswith('__.SYMDEF'):
                yield name, body
            at += 60 + size + (size & 1)
        return
    if data[:4] == struct.pack('>I', FAT_MAGIC):
        nfat = struct.unpack_from('>I', data, 4)[0]
        for i in range(nfat):
            _cpu, _sub, offset, size, _align = struct.unpack_from('>IIIII', data, 8 + 20 * i)
            yield f'slice{i}', data[offset:offset + size]
        return
    yield name, data


def tbd_symbols(sdkroot):
    """Every symbol the SDK's .tbd files say is exported. The theos SDK's are tbd version 4 (--- !tapi-tbd): the C
    symbols one a line in `symbols: [ ... ]` (a few as $ld$ directives: $ld$add$os9.0$_sym, $ld$hide$os9.0$_sym,
    $ld$previous$<install name>$<versions>$<platform>$<sym>), and the Objective-C classes as their bare names in
    `objc-classes: [ ... ]`, which are the symbols _OBJC_CLASS_$_<name> and _OBJC_METACLASS_$_<name>. The older
    versions (--- symbols for architecture) list `- _symbol` a line."""
    import re
    out = set()

    def add_list(block):
        for tok in block.replace(',', ' ').split():
            tok = tok.strip("'\"")
            if tok.startswith('$ld$'):  # what the symbol of a $ld$ directive is (it may hold $ itself)
                parts = tok.split('$')
                if parts[1] == 'previous':
                    tok = '$'.join(parts[6:])
                else:
                    tok = '$'.join(parts[3:])
            if tok.startswith('_'):
                out.add(tok)

    lists = re.compile(r'\b(symbols|objc-classes|objc-eh-types):\s*\[(.*?)\]', re.S)
    line = re.compile(r'^\s*-\s+(_[^\s,]+)\s*,?\s*$')
    for path in glob.glob(os.path.join(sdkroot, '**', '*.tbd'), recursive=True):
        try:
            text = open(path, encoding='utf-8', errors='replace').read()
        except OSError:
            continue
        for key, block in lists.findall(text):
            if key == 'symbols':
                add_list(block)
            else:
                for name in block.replace(',', ' ').split():
                    name = name.strip("'\"")
                    if name and not name.startswith('$'):
                        out.add('_OBJC_CLASS_$_' + name)
                        out.add('_OBJC_METACLASS_$_' + name)
        for raw in text.splitlines():
            m = line.match(raw)
            if m:
                out.add(m.group(1))
    return out


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    argv = sys.argv[1:]
    path = next(a for a in argv if not a.startswith('--'))   # the file may come before or after the options
    data = open(path, 'rb').read()
    name = os.path.basename(path)
    if '--arm64' in argv:
        ok, bad = 0, []
        for member, body in members(data, name):
            if is_arm64(body):
                ok += 1
            else:
                bad.append(member)
        if bad or not ok:
            print(f'{name}: {ok} objects are Mach-O arm64; NOT: ' + ' '.join(bad[:8]) + ('' if ok else ' (no object at all)'))
            sys.exit(1)
        print(f'{name}: {ok} objects, all Mach-O arm64')
        return
    defined, undefined, count = {}, set(), 0
    for _name, body in members(data, name):
        parsed = parse_symbols(body)
        if parsed is None:
            continue
        count += 1
        for sym in parsed[0]:
            defined[sym] = defined.get(sym, 0) + 1
        undefined.update(parsed[1])
    undefined -= set(defined)
    if '--undef' in argv:
        for sym in sorted(undefined):
            print(sym)
        return
    if '--check' in argv:
        have = tbd_symbols(argv[argv.index('--check') + 1])
        for sym in sorted(s for s in undefined if s not in have):
            print(sym)
        return
    print(f'objects: {count}; defined globals: {len(defined)}; undefined: {len(undefined)}')
    entries = sorted(s for s in defined if s.startswith('_nm_v2_'))
    print(f'nm_v2_* entry points defined: {len(entries)}')
    for want in ('_nm_v2_device_create', '_nm_v2_device_destroy', '_nm_v2_hakios_note_iosurface',
                 '_nm_v2_hakios_forget_iosurface', '_nm_v2_hakios_stats_line', '_nm_v2_wait_fence', '_nm_v2_batch_commit'):
        print(f'  {want}: {"yes" if want in defined else "NO"}')
    iokit = sorted(s for s in undefined if s.startswith(('_IOConnect', '_IOService', '_IOObject', '_mach_task_self', '_clock_gettime')))
    print('IOKit/Mach it asks of the system: ' + ' '.join(iokit))


if __name__ == '__main__':
    main()
