#!/usr/bin/env python3
"""Make the register tables of a camera sensor, as the kernel's camera driver reads them ("RWCTAB02": camsensor.py's file),
out of Linux's driver for the sensor -- for a tablet whose stock module files cannot be read (the Alldocube U880's: a production
build, 2026-12-12), where camsensor.py has nothing to take.

usage: cammainline.py ov13b10.c OUT.tab [--mclk 19200]
       cammainline.py gc05a2.c   OUT.tab [--mclk 19200]      (its own table is for 24 MHz; the chip ID is read at 19.2 too)

What is taken from the driver, and what is made of it:
  the chip ID   where it is read and what it must be (OV13B10: 0x300a, 24 bits, 0x560d42; GC05A2: 0x03f0, 16 bits, 0x05a2)
  the modes     each of the driver's for the sensor's lane count: its size, its line length (ppl, hts), its frame length (vts_def),
                its register table (res0, res1, ...), the link frequency's table as "init" (the OV13B10's); the OV13B10's two
                binned modes whose 0x3813 has not its bit 7 take twice the line (2026-12-12, the Alldocube U880: measured)
  streaming     "on" and "off": the driver's one register (0x0100)
  its bars      "tpgon" and "tpgoff": the sensor's own test pattern, as the driver's test pattern control writes it (the OV13B10:
                0x5080; the GC05A2: 0x008d and 0x008c) -- for a first frame with no light needed
  the hold     "holdon" and "holdoff": the sensor's group hold, as the stock's module files of the Alldocube U880 have it for both of
                its sensors (their files are of the newer "Parameter Parser V5.0.2", 2026-12-12: the OV13B10's 0x3208 = 0x00, then
                0x10 and 0xa0; the GC05A2's 0x0104 = 0x01, then 0x00). Linux's drivers have none: they write the exposure and the
                gain without one
  power         the driver's own sequence, in Android's kinds as camsensor.py writes them: 0 MCLK (kHz), 1 VANA, 2 VDIG, 3 VIO,
                8 RESET, and -- a kind of these tables' own -- 9 the power-down pin: physical pin levels (both pins are active-low
                in the U880's tree, flags = 1, so Linux's gpiod_set_value(0) drives physical high for on and low for off)
  the rest      as any sensor's: D-PHY, RAW10 (0x2b), the lanes' assignment (0x3210 for four, 0x10 for two), the pixel clock
                the link frequency gives (link x 2 x lanes / 10), the frames a second from the line and the frame length, the
                settle count a CSIPHY is started with (0x14: the stock's module files had it; to be read from the first frames)

The file is what camsensor.py describes: "RWCTAB02"; { slave (8-bit), address bytes, data bytes of the id read, id address, id, id
mask, lane assignment, number of modes } as 32-bit words; per mode { width, height, x, y, lanes, C-PHY, settle, output pixel clock,
line length, frame length, frames a second x 1000, data type }; the power sequences "pwrup" and "pwrdn" as name[8], count and
count x { kind u16, value u16, 0 u32, delay in us u32 }; the number of tables, and each table: name[8], count, then count x
{ address u16, data u16, address bytes u8, data bytes u8, operation u8, 0 u8, delay in us u32 }.
"""
import re
import struct
import sys

E = chr(10)


def defines(text):
    return {m.group(1): int(m.group(2), 0) for m in re.finditer(r'#define\s+(\w+)\s+\(?(0x[0-9a-f]+|\d+)U?(?:LL)?\)?', text)}


def value_of(token, d):
    """A number as the file spells it (0x..., decimal), or one of the file's defines by its name."""
    return int(token, 0) if re.fullmatch(r'0x[0-9a-f]+|\d+', token) else d[token]


def arrays(text, row):
    """The register arrays of the file: {name: [(address, data, data bytes)]}, each row of the form `row` (a regex with
    "address" and "value" groups, and maybe "width")."""
    found = {}
    for m in re.finditer(r'static const struct [a-z_0-9]+ (\w+)\[\] = \{(.*?)\n\};', text, re.S):
        rows = []
        for r in re.finditer(row, m.group(2)):
            address = int(r.group('address'), 0)
            value = int(r.group('value'), 0)
            width = int(r.group('width')) // 8 if 'width' in r.groupdict() and r.group('width') else 1
            rows.append((address, value, width))
        if rows:
            found[m.group(1)] = rows
    return found


def table(name, rows):
    out = name.encode()[:8].ljust(8, b'\0') + struct.pack('<I', len(rows))
    for address, value, width, delay in rows:
        out += struct.pack('<HHBBBBI', address, value, 2, width, 0, 0, delay)
    return out


def power(kind_value_delay):
    out = struct.pack('<I', len(kind_value_delay))
    for kind, value, delay in kind_value_delay:
        out += struct.pack('<HHBBBBI', kind, value, 0, 0, 0, 0, delay)
    return out


def header(**kw):
    return b'RWCTAB02' + struct.pack('<8I', *[
        kw['slave'], kw['address_bytes'], kw['data_bytes'], kw['id_address'], kw['id'], kw['id_mask'], kw['lane_assign'], kw['modes']])


def mode(width, height, lanes, pixel_clock, line_length, frame_length, settle=0x14):
    fps_milli = round(pixel_clock * 1000 / (line_length * frame_length))
    return struct.pack('<12I', width, height, 0, 0, lanes, 0, settle, pixel_clock, line_length, frame_length, fps_milli, 0x2b)


# ---- OmniVision OV13B10 -----------------------------------------------------------------------------------------------------
def ov13b10(text, mclk_khz):
    d = defines(text)
    regs = arrays(text, r'\{\s*(?P<address>0x[0-9a-f]+),\s*(?P<value>0x[0-9a-f]+)\s*\}')
    lanes, link_hz = 4, d['OV13B10_LINK_FREQ_560MHZ']
    pixel_clock = link_hz * 2 * lanes // 10
    out_modes, tables = [], []
    block = re.search(r'static const struct ov13b10_mode supported_4_lanes_modes\[\] = \{(.*?)\n\};', text, re.S).group(1)
    n = 0
    # (the driver's order in a mode: width, height, vts_def, vts_min, ppl, the register list)
    for m in re.finditer(r'\.width = (\w+),\s*\.height = (\w+),\s*\.vts_def = (\w+),.*?\.ppl = (\w+),\s*\.reg_list = \{.*?\.regs = (\w+)',
                        block, re.S):
        width, height, vts, ppl = (value_of(m.group(k), d) for k in (1, 2, 3, 4))
        reg_name = m.group(5)
        rows = [(a, v, w, 0) for a, v, w in regs[reg_name]]
        # (2026-12-12, the Alldocube U880, runs 505 to 508) The binned modes whose 0x3813 has not its bit 7 -- 2104x1560 and
        # 1364x768 -- take twice the line that Linux's numbers give them on this sensor: 33.4 ms for 1598 lines and 16.6 for
        # 800, where 16.8 and 8.3 were looked for. With that bit a binned mode takes it: 2080x1170, 16.8 ms.
        holds = {a: v for a, v, w, _ in rows}
        if holds.get(0x3820, 0) & 0x0b == 0x0b and holds.get(0x3813, 0) & 0x80 == 0:
            ppl *= 2
        tables.append(table('res%d' % n, rows))
        out_modes.append(mode(width, height, lanes, pixel_clock, ppl, vts))
        print('mode %d: %ux%u, %u pixels a line, %u lines a frame, %u registers' % (n, width, height, ppl, vts, len(rows)))
        n += 1
    tables.insert(0, table('init', [(0x0103, d['OV13B10_SOFTWARE_RST'], 1, 0)] + [(a, v, w, 0) for a, v, w in regs['mipi_data_rate_1120mbps']]))
    tables.append(table('on', [(d['OV13B10_REG_MODE_SELECT'], d['OV13B10_MODE_STREAMING'], 1, 0)]))
    tables.append(table('off', [(d['OV13B10_REG_MODE_SELECT'], 0, 1, 0)]))
    # its own colour bars (Linux's test pattern control: 0x5080's bit 7 on, bits 3:2 the pattern less one -- the first is
    # "Vertical Color Bar Type 1") and off
    tables.append(table('tpgon', [(d['OV13B10_REG_TEST_PATTERN'], 0x80, 1, 0)]))
    tables.append(table('tpgoff', [(d['OV13B10_REG_TEST_PATTERN'], 0, 1, 0)]))
    # the group hold, as the stock's module files of the Alldocube U880 have it (c1_ov13b102a and xcg_ov13b10 alike)
    tables.append(table('holdon', [(0x3208, 0x00, 1, 0)]))
    tables.append(table('holdoff', [(0x3208, 0x10, 1, 0), (0x3208, 0xa0, 1, 0)]))
    # probe holds active-low reset/pwdn asserted (physical 0); power_on() starts clock + regulators, then releases both (physical 1) + 5 ms
    pwrup = [(9, 0, 0), (8, 0, 0), (0, mclk_khz, 0), (3, 1, 0), (1, 1, 0), (2, 1, 0), (9, 1, 0), (8, 1, 5000)]
    # power_off(): assert active-low reset and power-down (physical 0), regulators off (in reverse), clock off
    pwrdn = [(8, 0, 0), (9, 0, 0), (2, 0, 0), (1, 0, 0), (3, 0, 0), (0, 0, 0)]
    return (header(slave=0x36 << 1, address_bytes=2, data_bytes=3, id_address=d['OV13B10_REG_CHIP_ID'], id=d['OV13B10_CHIP_ID'], id_mask=0xffffff,
                   lane_assign=0x3210, modes=n) + b''.join(out_modes) + b'pwrup' + b'\0\0\0' + power(pwrup) + b'pwrdn' + b'\0\0\0' + power(pwrdn)
            + struct.pack('<I', len(tables)) + b''.join(tables))


# ---- GalaxyCore GC05A2 ------------------------------------------------------------------------------------------------------
def gc05a2(text, mclk_khz):
    d = defines(text)
    regs = arrays(text, r'\{\s*CCI_REG(?P<width>8|16)\((?P<address>0x[0-9a-f]+)\),\s*(?P<value>0x[0-9a-f]+|\d+)\s*\}')
    lanes, link_hz = 2, 448 * 1000000
    pixel_clock = link_hz * 2 * lanes // 10
    out_modes, tables = [], []
    block = re.search(r'static const struct gc05a2_mode gc05a2_modes\[\] = \{(.*?)\n\};', text, re.S).group(1)
    n = 0
    for m in re.finditer(r'\.width = (\w+),.*?\.height = (\w+),.*?\.regs = (\w+),.*?\.hts = (\w+),.*?\.vts_def = (\w+)', block, re.S):
        width, height, hts, vts = (value_of(m.group(k), d) for k in (1, 2, 4, 5))
        reg_name = m.group(3)
        rows = [(a, v, w, 0) for a, v, w in regs[reg_name]]
        tables.append(table('res%d' % n, rows))
        out_modes.append(mode(width, height, lanes, pixel_clock, hts, vts))
        print('mode %d: %ux%u, %u pixels a line, %u lines a frame, %u registers' % (n, width, height, hts, vts, len(rows)))
        n += 1
    tables.insert(0, table('init', [(a, v, w, 0) for a, v, w in regs['mode_table_common']]))    # gc05a2_start_streaming()'s first
    tables.append(table('on', [(0x0100, 0x01, 1, 0)]))
    tables.append(table('off', [(0x0100, 0x00, 1, 0)]))
    # its own colour bars (0x008d: the pattern, 2 "Color Bar"; 0x008c: on) and off, as gc05a2_set_ctrl() writes them
    tables.append(table('tpgon', [(0x008d, 0x02, 1, 0), (0x008c, 0x01, 1, 0)]))
    tables.append(table('tpgoff', [(0x008c, 0x00, 1, 0)]))
    # the group hold, as the stock's module files of the Alldocube U880 have it (c2_gc05a2 and xcg_gc05a2 alike)
    tables.append(table('holdon', [(0x0104, 0x01, 1, 0)]))
    tables.append(table('holdoff', [(0x0104, 0x00, 1, 0)]))
    # probe holds active-low reset/pwdn asserted (physical 0); power_on(): regulators, clock, 2 ms, release pwdn/reset (physical 1), 2 ms
    pwrup = [(9, 0, 0), (8, 0, 0), (1, 1, 0), (3, 1, 0), (2, 1, 0), (0, mclk_khz, 2000), (9, 1, 0), (8, 1, 2000)]
    # power_off(): clock off, assert active-low reset and power-down (physical 0), regulators off
    pwrdn = [(0, 0, 0), (8, 0, 0), (9, 0, 0), (2, 0, 0), (3, 0, 0), (1, 0, 0)]
    return (header(slave=0x3f << 1, address_bytes=2, data_bytes=2, id_address=0x03f0, id=d['GC05A2_CHIP_ID'], id_mask=0xffff, lane_assign=0x10,
                   modes=n) + b''.join(out_modes) + b'pwrup' + b'\0\0\0' + power(pwrup) + b'pwrdn' + b'\0\0\0' + power(pwrdn)
            + struct.pack('<I', len(tables)) + b''.join(tables))


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    mclk = 19200
    for a in sys.argv[1:]:
        if a.startswith('--mclk='):
            mclk = int(a[7:])
    if mclk not in (19200, 24000):
        raise SystemExit('cammainline.py: --mclk is 19200 or 24000')
    source, out = args[0], args[1]
    text = open(source).read()
    data = ov13b10(text, mclk) if 'ov13b10' in source.lower() else gc05a2(text, mclk)
    open(out, 'wb').write(data)
    print('%s: %d bytes (the clock at %u kHz)' % (out, len(data), mclk))


if __name__ == '__main__':
    main()
