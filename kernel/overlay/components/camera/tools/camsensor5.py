#!/usr/bin/env python3
"""Make the register tables of a camera sensor, as the kernel's camera driver reads them
(bsd/dev/board/camera.c, boot-arg cam=2 and up), out of the sensor's module file of Android's camera stack of the newer
kind (/vendor/lib64/camera/com.qti.sensormodule.<name>.bin of the tablet: the vendor's, kept out of the repository; so is what
this makes of it) -- camsensor.py's for those of the older kind ("Parameter Parser V3.0.1").

usage: camsensor5.py MODULE.bin OUT.tab --lane-assign 0x3210 [--pixels-a-clock 4] [--power linux] [--mclk 19200]
       camsensor5.py MODULE.bin - --lane-assign 0x3210          (lists the tables only)

The module file is a "QTI Chromatix Header" of "Parameter Parser V5.0.2" (the Alldocube U880's stock, 2026-12-12). At 0xa4 is a
count and at 0xa8 that many sections {kind, offset, size}, of four kinds:

  kind 0  the named symbols, 60 bytes each {id, name[32], parent, kind, ?, offset, size, id}: sensorDriverData,
          cameraModuleData, and where the module has them actuatorDriver, flashDriverData -- each at (offset, size) in the data
  kind 1  the data: the structures at those offsets, then all that they point into
  kind 2  the module's name ("Default") and a few words
  kind 3  the symbols without names, 16 bytes each {id, offset, size, alias}: (offset, size) in the data; a symbol whose data is
          an earlier one's has that one's id for alias

A structure is a run of 32-bit words: a scalar is a word, a string or an array is two (its count, the symbol's id). What is where
in the sensor driver's structure (162 words) and in a resolution's (75 words; the sensor driver's words 68 and 69 name a
16-byte one whose second pair is the array of the resolutions) was read off the two sensors' files of that tablet:

  sensor driver   13 to 18   the slave address, the address and data bytes of the id read, the id's address, the id, its mask
                  24 to 27   the power-up and the power-down sequences: steps of (kind, value, delay in ms)
                 106 to 113  stream on, stream off, group hold on, group hold off
                 122 to 123  the initialisation: {which slave, count, the settings' symbol}
                 124 to 127  the test pattern's off and on, as the initialisation's
  resolution        7, 8      the stream: its words 2 the data type, 5 and 6 the width and the height
                   11, 12    the line's and the frame's length as the sensor's registers have them
                   15        the output pixel clock in Hz; 23 the lanes
                  30, 31      the mode's register settings

A register setting is an array of 56-byte elements {three (count, symbol) pairs left empty, the address, (count, symbol) of the
data, the address bytes, the data bytes, the operation (0 write), (count, symbol) of the delay}.

OUT.tab is what camsensor.py describes ("RWCTAB02"). The line's length is the register's times --pixels-a-clock (4 for the
OV13B10: its line of 0x498 is 4704 pixels, as Linux's driver has it) -- unless with the file's pixel clock that would not make
the frames a second the file states (the GC05A2's does not: 3664 a line at 179.2 MHz make 24.02, the file says 30, and the
front camera of the Alldocube U880 gave 33.5 ms a frame, 2026-12-12): then the line is what makes the file's rate, and it is said.
With --power linux the sequences are Linux's for the
sensor (as cammainline.py writes them), not the module file's: the rear OV13B10's file has the regulators off in its power-up
(the stock's kernel brings them up itself). The colour filter order is not in the file in a form read here (the resolutions' first
word is 0 for both sensors): the driver's chips[] carries it.
"""
import struct
import sys

TYPES = {0: (0, 'MCLK'), 1: (1, 'VANA'), 2: (2, 'VDIG'), 3: (3, 'VIO'), 4: (None, 'VAF'), 5: (None, 'VAF_PWDM'),
         6: (None, 'CUSTOM_REG1'), 7: (None, 'CUSTOM_REG2'), 8: (8, 'RESET'), 9: (9, 'STANDBY')}
CFA = {0: 'BGGR', 1: 'GBRG', 2: 'GRBG', 3: 'RGGB', 4: 'mono'}
LINUX_POWER = {
    'ov13b10': ([(9, 0, 0), (8, 0, 0), (0, 'mclk', 0), (3, 1, 0), (1, 1, 0), (2, 1, 0), (9, 1, 0), (8, 1, 5)],
                [(8, 0, 0), (9, 0, 0), (2, 0, 0), (1, 0, 0), (3, 0, 0), (0, 0, 0)]),
    'gc05a2': ([(9, 0, 0), (8, 0, 0), (1, 1, 0), (3, 1, 0), (2, 1, 0), (0, 'mclk', 2), (9, 1, 0), (8, 1, 2)],
               [(0, 0, 0), (8, 0, 0), (9, 0, 0), (2, 0, 0), (3, 0, 0), (1, 0, 0)]),
}


class Module:
    def __init__(self, path):
        data = open(path, 'rb').read()
        if not data.startswith(b'QTI Chromatix Header') or b'Parameter Parser V5.' not in data[:0x60]:
            raise SystemExit('camsensor5.py: not a module file of the kind known here')
        self.data = data
        count = struct.unpack_from('<I', data, 0xa4)[0]
        sections = [struct.unpack_from('<3I', data, 0xa8 + 12 * i) for i in range(count)]
        kinds = dict((kind, (off, size)) for kind, off, size in sections)
        if set(kinds) != {0, 1, 2, 3}:
            raise SystemExit('camsensor5.py: sections of kinds %s, not the four known' % sorted(kinds))
        self.base = kinds[1][0]
        (self.size,) = struct.unpack_from('<I', data, 0x1c)
        if self.size != len(data) - 4 and self.size != len(data):
            raise SystemExit('camsensor5.py: the header says %d bytes of %d: not what is read here' % (self.size, len(data)))
        self.top = {}
        for i in range(kinds[0][1] // 60):
            at = kinds[0][0] + 60 * i
            sid = struct.unpack_from('<I', data, at)[0]
            name = data[at + 4:at + 36].split(b'\0')[0].decode('latin1')
            _, _, _, off, size, again = struct.unpack_from('<6i', data, at + 36)
            if again != sid:
                raise SystemExit('camsensor5.py: symbol %d says %d at its end' % (sid, again))
            self.top[name] = (off, size)
        if 'sensorDriverData' not in self.top:
            raise SystemExit('camsensor5.py: no sensorDriverData among %s' % sorted(self.top))
        self.syms = {}
        for i in range(kinds[3][1] // 16):
            n, off, size, alias = struct.unpack_from('<4I', data, kinds[3][0] + 16 * i)
            self.syms[n] = (off, size)

    def words(self, at, n):
        """`n' words of the data from its offset `at'."""
        return struct.unpack_from('<%dI' % n, self.data, self.base + at)

    def symbol_words(self, sid):
        """A symbol's data as words."""
        off, size = self.syms[sid]
        return self.words(off, size // 4)

    def value(self, sid):
        if sid not in self.syms:
            raise SystemExit('camsensor5.py: symbol %d is not in the table' % sid)
        off, size = self.syms[sid]
        return self.data[self.base + off:self.base + off + size]

    def regsetting(self, sid):
        """An array of register settings: (address, data, address bytes, data bytes, operation, delay in us) each."""
        off, size = self.syms[sid]
        rows = []
        for k in range(size // 56):
            w = self.words(off + 56 * k, 14)
            count, dsid = w[7], w[8]
            data = self.value(dsid)[:max(count, 1) * 4]
            delay = struct.unpack('<I', self.value(w[13])[:4])[0] if w[12] else 0
            rows.append((w[6], data[:w[10]] if count else b'', w[9], w[10], w[11], delay * 1000))
        return rows


def pair(w, at):
    return w[at], w[at + 1]


def main():
    args = [a for a in sys.argv[1:]]
    if len(args) < 2:
        sys.exit(__doc__)
    m = Module(args[0])
    lane_assign, pixels, power, mclk_khz, lane_assign_was_none = None, None, 'file', None, '--lane-assign' not in args
    i = 2
    while i < len(args):
        if args[i] == '--lane-assign' and i + 1 < len(args):
            lane_assign = int(args[i + 1], 0)
        elif args[i] == '--pixels-a-clock' and i + 1 < len(args):
            pixels = int(args[i + 1], 0)
        elif args[i] == '--power' and i + 1 < len(args):
            power = args[i + 1]
        elif args[i] == '--mclk' and i + 1 < len(args):
            mclk_khz = int(args[i + 1], 0)      # the MCLK step's rate in kHz (a system whose crystal is not the stock's 24 MHz)
        else:
            sys.exit(__doc__)
        i += 2
    driver = m.words(m.top['sensorDriverData'][0], m.top['sensorDriverData'][1] // 4)
    name = m.value(driver[4]).split(b'\0')[0].decode('latin1')
    slave, ab, db, ida, cid, mask = driver[13:19]
    if lane_assign is None:
        lane_assign = 0x3210
    if pixels is None:
        pixels = 4 if 'ov13b10' in name.lower() else 1

    def power_sequence(sid):
        w = m.symbol_words(sid)
        return [(w[i], w[i + 1], w[i + 2]) for i in range(0, len(w), 3)]

    power_up, power_down = power_sequence(driver[25]), power_sequence(driver[27])
    mclk = next(v for t, v, d in power_up if t == 0)
    if power == 'linux':
        key = 'gc05a2' if 'gc05a2' in name.lower() else 'ov13b10' if 'ov13b10' in name.lower() else None
        if key is None:
            raise SystemExit('camsensor5.py: no Linux sequence known for %s' % name)
        power_up = [(t, mclk // 1000 if v == 'mclk' else v, d) for t, v, d in LINUX_POWER[key][0]]
        power_down = LINUX_POWER[key][1]
    # (the stock's first and last steps, CUSTOM_REG1, are its cam_v_custom1 -- the same regulator as cam_vio on this tablet)
    power_up = [step for step in power_up if step[0] != 6]
    power_down = [step for step in power_down if step[0] != 6]
    if mclk_khz is not None:
        power_up = [(t, mclk_khz * 1000 if t == 0 else v, d) for t, v, d in power_up]
        power_down = [(t, 0 if t == 0 else v, d) for t, v, d in power_down]
        mclk = mclk_khz * 1000
    # the resolutions: the pair among the driver's words naming a 16-byte symbol whose second pair is an array of theirs
    found = []
    for at in range(0, len(driver) - 1):
        if driver[at] == 1 and driver[at + 1] in m.syms and m.syms[driver[at + 1]][1] == 16:
            c = m.symbol_words(driver[at + 1])
            if c[2] >= 1 and c[3] in m.syms and m.syms[c[3]][1] == c[2] * 300:
                found.append((at, c))
    if len(found) != 1:
        raise SystemExit('camsensor5.py: %d places in the sensor driver look like its resolutions' % len(found))
    (at, c) = found[0]
    if lane_assign_was_none:
        lane_assign = 0x10 if all(w[22] == 2 for w in (struct.unpack_from('<75I', m.value(c[3]), 300 * k) for k in range(c[2]))) else 0x3210
    lanes_in_file = struct.unpack('<H', m.value(c[1])[:2])[0] if c[0] == 1 and m.syms[c[1]][1] >= 2 else 0
    raw = m.value(c[3])
    modes, mode_tables, details = [], [], []
    for k in range(c[2]):
        w = struct.unpack_from('<75I', raw, 300 * k)
        if w[7] != 1 or w[8] not in m.syms or w[29] < 1 or w[30] not in m.syms:
            raise SystemExit('camsensor5.py: resolution %d is not shaped as the others' % k)
        stream = m.symbol_words(w[8])
        if stream[7] != 10:
            raise SystemExit('camsensor5.py: resolution %d: %d bits a pixel' % (k, stream[7]))
        data_type, width, height = stream[2], stream[5], stream[6]
        line, frame = w[11] * pixels, w[12]
        fps = struct.unpack('<d', struct.pack('<II', w[18], w[19]))[0]
        # (2026-12-12) The register's line with the file's pixel clock does not always make the frames a second the file
        # states: the GC05A2's 3664 and 179.2 MHz make 24.02 where the file says 30, and the front camera of the Alldocube
        # U880 gave 33.5 ms a frame, 30 (run 500).  Then the line is what makes the file's own rate at that clock.
        by_fps = w[15] / (fps * frame) if fps > 0 and frame > 0 and w[15] > 0 else None
        if by_fps is not None and abs(line / by_fps - 1) > 0.05:
            print(f'camsensor5.py: resolution {k}: its {line} a line with a pixel clock of {w[15]} make {w[15] / (line * frame):.2f} frames a second,'
                  f' where the file says {fps:g}: the line taken as {round(by_fps)}')
            line = int(round(by_fps))
        modes.append((width, height, stream[3], stream[4], w[22], 0, w[25], w[15], line, frame, int(w[15] * 1000 / (line * frame)),
                      data_type))
        mode_tables.append(('res%d' % k, m.regsetting(w[30])))
        details.append((k, CFA.get(w[6], str(w[6])), fps, w[25], w[16], w[17], w[27], w[28]))
    roles = [('on', pair(driver, 106)), ('off', pair(driver, 108)), ('holdon', pair(driver, 110)), ('holdoff', pair(driver, 112)),
             ('init', pair(driver, 122)), ('tpgoff', pair(driver, 124)), ('tpgon', pair(driver, 126))]

    def setting(p):
        """A (count, symbol) pair: the settings it names (one named by {which slave, count, the settings}, or count of them
        in an array), or none."""
        if p[0] == 0:
            return []
        off, size = m.syms[p[1]]
        if p[0] == 1 and size == 12:
            return m.regsetting(m.symbol_words(p[1])[2])
        if size == p[0] * 56:
            return m.regsetting(p[1])
        raise SystemExit('camsensor5.py: a setting of %d, %d bytes: not shaped as the others' % (p[0], size))

    tables = mode_tables + [(role, setting(p)) for role, p in roles if setting(p)]

    def show_power(seq):
        return ' '.join('%s=%s+%dms' % (TYPES.get(t, (None, str(t)))[1], v, d) for t, v, d in seq)

    print(f'camsensor5.py: {name}: slave {slave:#x}, id {cid:#x} at {ida:#x} ({ab}/{db} bytes, mask {mask:#x})')
    print(f'  the lanes\' assignment in the file {lanes_in_file:#x}; the table\'s {lane_assign:#x}; {pixels} pixel(s) a clock')
    for label, seq in (('power-up', power_up), ('power-down', power_down)):
        print(f'  {label} ({power}): ' + show_power(seq))
    for k, cfa, fps, settle, a, b, flip, extra in details:
        print(f'  resolution {k}: colour filter {cfa} (CamX\'s order, before any flip); {fps:g} frames a second by the file; settle count '
              f'{settle}; words 16, 17, 27, 28: {a}, {b}, {flip}, {extra}')
    for k, md in enumerate(modes):
        print(f'  mode {k}: {md[0]}x{md[1]} at {md[2]},{md[3]}, dt {md[11]:#x}, {md[4]} lane(s), pixel clock {md[7]}, line {md[8]}, '
              f'frame {md[9]}, {md[10] / 1000:.2f} fps')
    for role, rows in tables:
        print(f'  {role}: {len(rows)} writes: ' + ' '.join(f'{a:x}={v.hex()}' + (f'+{d}us' if d else '') for a, v, _, _, _, d in rows[:10]) +
              (' ...' if len(rows) > 10 else ''))
    if args[1] == '-':
        return
    out = bytearray(b'RWCTAB02')
    out += struct.pack('<8I', slave, ab, db, ida, cid, mask, lane_assign, len(modes))
    for md in modes:
        out += struct.pack('<12I', *md)
    for label, seq in (('pwrup', power_up), ('pwrdn', power_down)):
        out += label.encode().ljust(8, b'\0') + struct.pack('<I', len(seq))
        for t, v, d in seq:
            if t not in TYPES or TYPES[t][0] is None:
                raise SystemExit('camsensor5.py: a step of kind %d: not one of these tables' % t)
            kind, value = TYPES[t][0], v // 1000 if t == 0 else v
            if value > 0xffff:
                raise SystemExit('camsensor5.py: a step of %u: too much for the table' % value)
            out += struct.pack('<HHBBBBI', kind, value, 0, 0, 0, 0, d * 1000)
    out += struct.pack('<I', len(tables))
    for role, rows in tables:
        out += role.encode()[:8].ljust(8, b'\0') + struct.pack('<I', len(rows))
        for a, v, ab_, db_, op, d in rows:
            if len(v) > 2 or op != 0:
                raise SystemExit('camsensor5.py: a setting of %d byte(s), operation %d: not a write of these tables' % (len(v), op))
            out += struct.pack('<HHBBBBI', a, int.from_bytes(v, 'big'), ab_, db_, op, 0, d)
    open(args[1], 'wb').write(out)
    print(f'camsensor5.py: {args[1]}: {len(out)} bytes')


main()
