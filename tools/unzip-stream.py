#!/usr/bin/env python3
"""unzip-stream.py DIR NAME...: entries of a zip read from the standard input as a byte stream that cannot be sought in -- a
zip in parts, as an artifact or a release keeps one (2 GB a file): `cat hakios-u880-parts.* | unzip-stream.py . system.apfs`,
or a part fetched at a time and piped through, never kept.  Each NAME (an entry's own name, after its last slash) is written
under DIR as it comes, whole and checked against its header (its CRC-32 and its length), and nothing else is: the central
directory at the end is not read.  With DIR "-", the entries are written to the standard output one after another, in the
order of the stream, as they are unwrapped -- which is how the parts of a zip that is itself inside a zip (a run's artifact
holds the parts) are handed on to a second unzip-stream without a file for them:
  curl -L "$ARTIFACT_ZIP" | unzip-stream.py - hakios-u880-parts.00 hakios-u880-parts.01 ... | unzip-stream.py out system.apfs
The entries are found by their local file headers on the way, as package.sh's zipfile writes them: with their sizes in them,
ZIP64 where an entry is 4 GiB or more.  A zip whose entries carry a data descriptor instead (written where the output could
not seek) is refused: its sizes are known only once read.  Stored and deflated entries are both taken.  Exit 0 when every
NAME was written whole, 1 otherwise (what is wanted and did not come is said).
"""
import os
import struct
import sys
import zlib


def fail(text):
    sys.stderr.write('unzip-stream: ' + text + '\n')
    sys.exit(1)


def main():
    if len(sys.argv) < 3:
        fail('usage: unzip-stream.py DIR NAME...')
    out, wanted = sys.argv[1], set(sys.argv[2:])
    through = out == '-'                  # the entries to the standard output, one after another
    if not through:
        os.makedirs(out, exist_ok=True)
    source = sys.stdin.buffer
    done = set()
    while True:
        head = source.read(4)
        if len(head) < 4:
            break                                   # the end of the stream: the entries wanted are either done or never came
        if head != b'PK\x03\x04':
            if head[:2] == b'PK':
                break                               # the central directory: the entries are over
            fail('not at a local file header')
        h = source.read(26)
        if len(h) < 26:
            fail('the stream ends in a local file header')
        version, flags, method, mtime, mdate, crc, csize, usize, nlen, elen = struct.unpack('<HHHHHIIIHH', h)
        name = source.read(nlen).decode('utf-8', 'surrogateescape')
        extra = source.read(elen)
        if flags & 0x08:
            fail('an entry with a data descriptor: its sizes are not in its header')
        at = 0
        while at + 4 <= len(extra):                 # the ZIP64 extended information: sizes of 8 bytes where the header's say so
            kind, size = struct.unpack_from('<HH', extra, at)
            body = extra[at + 4:at + 4 + size]
            at += 4 + size
            if kind == 0x0001:
                used = 0
                if usize == 0xffffffff:
                    usize = struct.unpack_from('<Q', body, used)[0]
                    used += 8
                if csize == 0xffffffff:
                    csize = struct.unpack_from('<Q', body, used)[0]
        short = name.rsplit('/', 1)[-1]
        taking = short in wanted and short not in done
        if taking:
            temporary = None if through else os.path.join(out, '.' + short + '.part')
            target = sys.stdout.buffer if through else open(temporary, 'wb')
            inflater = zlib.decompressobj(-15) if method == 8 else None
            check = 0
            length = 0
        elif method not in (0, 8):
            fail('%s: a compression method the stream does not know (%d)' % (name, method))
        left = csize
        while left > 0:
            chunk = source.read(min(1 << 20, left))
            if not chunk:
                fail('the stream ends inside ' + name)
            left -= len(chunk)
            if taking:
                data = inflater.decompress(chunk) if inflater is not None else chunk
                check = zlib.crc32(data, check)
                length += len(data)
                target.write(data)
        if taking:
            if inflater is not None:
                data = inflater.flush()
                check = zlib.crc32(data, check)
                length += len(data)
                target.write(data)
            if not through:
                target.close()
            if length != usize or check != crc:
                if not through:
                    os.unlink(temporary)
                fail('%s: %d bytes of %d, the checksum %08x not %08x' % (short, length, usize, check, crc))
            if not through:
                os.replace(temporary, os.path.join(out, short))
            done.add(short)
    missing = wanted - done
    if missing:
        fail('not in the stream: ' + ', '.join(sorted(missing)))
    if through:
        sys.stdout.buffer.flush()
    # (the rest of the stream is drained: who writes it is not to be told the pipe is gone)
    while source.read(1 << 20):
        pass


if __name__ == '__main__':
    main()
