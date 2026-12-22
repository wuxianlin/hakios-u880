#!/usr/bin/env python3
"""The liblp metadata that tells the HakiOS loader -- and the kernel -- where the Darwin system image lies in userdata, where
the data volume's own file lies and where the tablet's own files for /fw lie, from the maps of pinned files hakios-pin made
(tools/hakios-pin).

    python3 lpmeta.py MAP OUTPUT [VAR-MAP [FW-MAP]]

MAP is what "hakios-pin map FILE /dev/block/by-name/userdata FIRST" said of the system image's file: a line an extent
("extent LBLOCK PBLOCK N", in 4096-byte blocks of userdata) and the summary line. OUTPUT is the file to copy
into Android's /metadata partition (not encrypted): Android's own layout as liblp writes it -- a geometry block,
its backup, then the metadata in its first slot and the backup slot -- with one partition, "system_gsi", whose
extents are the file's, in 512-byte sectors. That is what the loader's "oem dsu" looks for in the raw partition
(arch/arm64/boot/src/dsu_extents.c of the kernel's repository): the partition's blocks, and nothing else is read
of the file. Android itself never reads it: a DSU is not installed by this, only described.

VAR-MAP is the same said of the data volume's file: the metadata has a second partition then,
"hakios_var", whose extents are that file's, after the image's. The loader passes it by (it reads system_gsi
alone); the kernel reads it (board/ufs.c, boot-arg ufs_var=1) and keeps the data volume in that file.

FW-MAP is the same said of the tablet's own files for /fw (/data/hakios/fw: what is each tablet's own of /fw -- its
sensors' registry --, as one tar archive, which the launcher reads off the tablet): the metadata has a third partition
then, "hakios_fw", after the data volume's.  The kernel reads it as it reads the data volume's file (board/ufs.c,
board/tablet_fw.c), and without it serves the image's files alone.

In the padding of each geometry block, at byte 64: "HAKILP01" and a 64-bit number, the generation of this writing of
the metadata -- the clock's seconds when this ran, or GENERATION from the environment (the launcher passes one that is
more than the last one's). An image replaced leaves the copy that described the one before on the partition (f2fs keeps
the blocks of a file written over until it uses them again), and the loader keeps, of copies of different content, the
one of the highest generation (the kernel repository's arch/arm64/boot/src/dsu_extents.c, dsu_place.c; the kernel
reads it by the same rule); a copy with no number there is of no generation, the oldest there is.

The launcher (launcher/hackios.py, its `put`) writes the same file on the tablet by build() and read_map() here: the
byte format is this file's alone.
"""
import hashlib
import os
import re
import struct
import sys
import time

GEOMETRY_MAGIC = 0x616c4467
HEADER_MAGIC = 0x414c5030
GENERATION_MAGIC = b'HAKILP01'
GENERATION_AT = 64
METADATA_MAX_SIZE = 65536
SLOT_COUNT = 2
BLOCK_SIZE = 4096
HEADER_SIZE = 128
IMAGE_PARTITION = b'system_gsi'
VOLUME_PARTITION = b'hakios_var'
FW_PARTITION = b'hakios_fw'


def sha256(data):
    return hashlib.sha256(data).digest()


def geometry(generation):
    body = struct.pack('<I32sIII', GEOMETRY_MAGIC, bytes(32), METADATA_MAX_SIZE, SLOT_COUNT, BLOCK_SIZE)
    checksum = sha256(body)
    block = struct.pack('<I32sIII', GEOMETRY_MAGIC, checksum, METADATA_MAX_SIZE, SLOT_COUNT, BLOCK_SIZE)
    block += bytes(GENERATION_AT - len(block)) + GENERATION_MAGIC + struct.pack('<Q', generation)
    return block + bytes(BLOCK_SIZE - len(block))


def metadata(extents_of, userdata_bytes):
    """extents_of: [(partition's name, [(start sector, count)] in order)], in the order of the partitions"""
    partitions_table = b''
    extent_table = b''
    first = 0
    for name, extents in extents_of:
        partitions_table += struct.pack('<36sIIII', name, 0, first, len(extents), 0)
        extent_table += b''.join(struct.pack('<QIQI', count, 0, start, 0) for start, count in extents)
        first += len(extents)
    groups = struct.pack('<36sIQ', b'hakios', 0, 0)
    block_devices = struct.pack('<QIIQ36sI', 0, 1, 0, userdata_bytes, b'userdata', 0)
    tables = partitions_table + extent_table + groups + block_devices
    count = len(extents_of)
    extents = sum(len(e) for _, e in extents_of)
    descriptors = struct.pack('<12I', 0, count, 52,                            # partitions
                              len(partitions_table), extents, 24,             # extents
                              len(partitions_table) + len(extent_table), 1, len(groups),
                              len(partitions_table) + len(extent_table) + len(groups), 1, len(block_devices))
    header = struct.pack('<IHHI32sI32s', HEADER_MAGIC, 10, 2, HEADER_SIZE, bytes(32), len(tables), sha256(tables)) + descriptors
    assert len(header) == HEADER_SIZE
    header_checksum = sha256(header + tables)
    header = struct.pack('<IHHI32sI32s', HEADER_MAGIC, 10, 2, HEADER_SIZE, header_checksum, len(tables), sha256(tables)) + descriptors
    slot = header + tables
    if len(slot) > METADATA_MAX_SIZE:
        raise SystemExit(f'lpmeta.py: the metadata is {len(slot)} bytes, more than a slot holds ({METADATA_MAX_SIZE}): fewer or larger extents')
    return slot + bytes(METADATA_MAX_SIZE - len(slot))


def read_map(path, what):
    """[(start sector, count)] of one pinned file, in the order of its blocks, from what hakios-pin map said"""
    said = open(path).read()
    extents = []
    for m in re.finditer(r'^extent (\d+) (\d+) (\d+)$', said, re.M):
        lblk, pblk, count = (int(g) for g in m.groups())
        extents.append((lblk, pblk * 8, count * 8))
    summary = re.search(r'^extents (\d+) blocks (\d+) file-bytes (\d+) device-bytes (\d+) (pinned|not pinned)$', said, re.M)
    if not extents or not summary or int(summary.group(1)) != len(extents) or summary.group(5) != 'pinned':
        raise SystemExit(f'lpmeta.py: {path}: not the map of a pinned file (hakios-pin map FILE RAW FIRST says "extent ..." lines '
                         'and "extents N blocks B file-bytes F device-bytes D pinned")')
    at = 0
    for lblk, start, count in extents:
        if lblk * 8 != at:
            raise SystemExit(f'lpmeta.py: {path}: the extents of the {what} are not one file in order (extent at block {lblk}, '
                             f'expected {at // 8})')
        at += count
    return [(start, count) for _, start, count in extents], int(summary.group(4)), int(summary.group(3))


def build(image, volume, userdata_bytes, generation, fw=None):
    """The file to copy into /metadata: the geometry block and its backup, the metadata in its first slot and the backup slot --
    with the image's extents as "system_gsi", the data volume's, if there are any (VOLUME is [] when there are none), as
    "hakios_var" after them, and the tablet's own files for /fw, if there are any (FW is [] or None), as "hakios_fw" after
    them.  IMAGE, VOLUME and FW are what read_map gave (their first element); USERDATA_BYTES the partition's size."""
    extents_of = ([(IMAGE_PARTITION, image)] + ([(VOLUME_PARTITION, volume)] if volume else [])
                  + ([(FW_PARTITION, fw)] if fw else []))
    return (geometry(generation) + geometry(generation) + metadata(extents_of, userdata_bytes) +
            metadata(extents_of, userdata_bytes))


def describe(image, image_bytes, volume, volume_bytes, blob, generation, fw=None, fw_bytes=0):
    """One line of what a metadata file holds, as lpmeta.py and the launcher say it"""
    return (f'system_gsi of {image_bytes} bytes in {len(image)} extents, the first at sector {image[0][0]}'
            + (f'; hakios_var of {volume_bytes} bytes in {len(volume)} extents, the first at sector {volume[0][0]}' if volume_bytes else '')
            + (f'; hakios_fw of {fw_bytes} bytes in {len(fw)} extents, the first at sector {fw[0][0]}' if fw_bytes else '')
            + f' ({len(blob)} bytes), generation {generation}')


def main():
    if len(sys.argv) not in (3, 4, 5):
        sys.exit(__doc__)
    image, userdata_bytes, image_bytes = read_map(sys.argv[1], 'image')
    volume, volume_bytes, fw, fw_bytes = [], 0, [], 0
    for n, what in ((3, 'data volume'), (4, 'the tablet\'s own files')):
        if len(sys.argv) > n:
            extents, userdata_bytes_2, extents_bytes = read_map(sys.argv[n], what)
            if userdata_bytes_2 != userdata_bytes:
                raise SystemExit('lpmeta.py: the maps are of two devices')
            if n == 3:
                volume, volume_bytes = extents, extents_bytes
            else:
                fw, fw_bytes = extents, extents_bytes
    generation = int(os.environ.get('GENERATION', '0')) or int(time.time())
    blob = build(image, volume, userdata_bytes, generation, fw)
    with open(sys.argv[2], 'wb') as out:
        out.write(blob)
    print(f'lpmeta.py: {sys.argv[2]}: ' + describe(image, image_bytes, volume, volume_bytes, blob, generation, fw, fw_bytes))


if __name__ == '__main__':
    main()
