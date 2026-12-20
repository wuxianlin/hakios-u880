/*
 * What a Novatek controller of the NT36xxx family says on its I2C bus, apart from the bus itself: where its event
 * buffer is read, and a report made into fingers. For board/nvt.c and the host's tests.
 *
 * Taken from Novatek's own Linux driver for the family (nt36xxx.c, nt36xxx.h, nt36xxx_mem_map.h: one source that
 * the vendor drivers of many phones carry with their changes, the Alldocube U880's nvt_ts_u880 among them,
 * whose NT36523N this driver was written for). How sure each line is, is said with it:
 *
 *   the chip answers at two 7-bit addresses: the firmware's, 0x01, for everything read or written while it works,
 *     and the hardware's, 0x62, for the one command that resets it                                          (sure: the driver's two names)
 *   a read is: the index byte written, then the bytes read from it on: the index counts up across the read       (sure)
 *   a page is chosen with a write of three bytes to the firmware address: 0xFF, then the address's bits 23:16
 *     and 15:8; what follows is at that page and the index as the low byte                                 (sure)
 *   index 0x00   the event buffer: records of six bytes, ten at most, read from 0x00 on as the mainline port's driver
 *                reads them (novatek-nvt-ts.c: NVT_TS_TOUCH_START, NVT_TS_TOUCH_SIZE) -- the first record the chip's own,
 *                its number 0, no finger ("NT365xx sends them at the scan rate; the vendor driver skips them"; at rest the
 *                Alldocube U880's chip gives 00 03 65 23 17 20 there, the middle three its id) --, the fingers' after:
 *                (until 2026-12-05 a byte of handshake was taken to stand at 0x00 and the fingers to begin at 0x01, from
 *                Novatek's generic driver: run 59 of that day, the first with a finger on the glass, read nothing but 0xff's)
 *                [0]  bits 7:3 the finger's number, 1 to 10; bits 2:0 what happened: 1 it landed, 2 it moves, 3 it lifted;
 *                     0xFF: no record here
 *                [1]  x, bits 11:4               [2]  y, bits 11:4
 *                [3]  x, bits 3:0 in 7:4; y, bits 3:0 in 3:0
 *                [4]  its width                  [5]  its pressure, the low byte
 *   index 0x3e   the pressure's high byte of the first and the second finger (62 and 63)                     (the driver's)
 *   index 0x40   the checksum: the negated sum of the 64 bytes before it, as eight bits, so that the 65 bytes read
 *                together sum to nothing; a frame beginning with six 0x77 is the chip's ESD check's. The mainline port's
 *                driver reads the 65 at every interrupt and drops what does not sum to nothing. On the Alldocube U880 every
 *                frame with a finger in it carried it (run 60 of 2026-12-05: 360 of 360); what is read with nothing pending
 *                does not: all ones after the first touch, and before it the frame the chip's start left               (sure)
 *   a report tells of changes only: the fingers whose records are in it, each landed, moving or lifted; a finger the
 *     report does not have is as it was -- it stays down until a record of its own says it lifted                     (sure: the
 *                mainline port's driver reports the slots a frame tells of and no other, input_mt_report_slot_state())
 *   index 0x3d   0xF8 says the next byte is the buttons' (a tablet has none)                               (sure)
 *   index 0x60   after a reset, the reset state: 0xA0 the IC reset, 0xA1 ReK baseline, 0xA2 baseline ready,
 *                0xA3 normal run; the chip's page after its reset is its event buffer's                     (sure)
 *   index 0x78   on the event buffer's page: the firmware's information: 0x78 its version, 0x79 the complement
 *                of that, 0x7a x_num, 0x7b y_num, 0x7c:0x7d the width, 0x7e:0x7f the height, 0x81 how many touch
 *                points, 0x82 how many buttons (Novatek's driver reads it with the index kept in its buffer's
 *                first byte, and so numbers its bytes one higher; the mainline port's driver reads the same bytes
 *                from the index on, and its offsets are these) -- the Alldocube U880's chip gives f8 07 20 32 06
 *                40 0a 00 0e 0a 00 01 there: version 248, 32 by 50, 1600 by 2560, 10 points, no buttons
 *                                                                                                          (sure: read on the chip,
 *                2026-12-05; the width and the height are the panel's, the largest coordinate one less)
 *   index 0x9a   the project id, two bytes                                                                   (sure)
 *   the event buffer's page is the chip's own: 0x11A00 for an NT36525, 0x22D00 for an NT36526, 0x21C00 for an
 *     NT36672A, 0x11E00 for an NT36772, 0x2FD00 for an NT36523N and 0x2FE00 for an NT36523 -- its driver's memory
 *     maps (nvt_ts_u880.ko, read 2026-12-03 and on 2026-12-05: the table its probe picks by the chip's id), the same
 *     page holding its reset state 0x60, its firmware's information 0x78 and its project id 0x9a; the candidates
 *     are tried until the firmware's information reads whole            (sure for the NT36523N: read on the chip; until
 *     2026-12-05 the NT36523's page was taken for the N's, and the information was looked for on the wrong one)
 *   the reset command, 0x00 0x69 written to the hardware address, restarts the chip's firmware as a reset of
 *     its pin does; some parts ("NT36772") come up from the pin alone only to their boot loader, and need it      (fairly sure)
 *   which slot a new finger lands in: the lowest free one, as the driver's MT-B reports read (a slot's finger
 *     number is its own: the firmware's to give)                                                            (NOT SURE; every record of
 *     a report is read at every look, so it does not matter which)
 *
 * The boot loader, and the firmware (what the NT36523N's own driver does to write one: Boot_Update_Firmware,
 * Update_Firmware_ISP, Erase_Flash, Write_Flash, Verify_Flash, Check_CheckSum_ISP, nvt_stop_crc_reboot and
 * nvt_check_flash_end_flag_isp of nvt_ts_u880.ko, instruction by instruction, 2026-12-03). Every command is a write
 * to the hardware address that begins with 0x00 and goes on with what a serial flash takes: its opcode and operands;
 * the chip answers each by what a read of one byte at index 0x00 of that address then gives:
 *   0x00 0xA5          the chip idle, out of its firmware (its nvt_sw_reset_idle); 15 ms                                  (sure)
 *   0x00 0x00 0x01     the boot loader started: 0xAA, asked every millisecond up to 21 times; then 20 ms                 (sure)
 *   0x00 0xAB          out of power down (Resume_PD): 0xAA within the same asking; then 10 ms                            (sure)
 *   0x00 0x06          write enable: 0xAA after a millisecond                                                          (sure)
 *   0x00 0x01 0x00     the status register cleared, its block protection with it: 0xAA after a millisecond               (sure)
 *   0x00 0x20 A2 A1 A0 a 4 KB sector erased at the address: 0xAA after a millisecond, then busy until 0x05 says not   (sure)
 *   0x00 0x05          the status: 0xAA, then 0x00 idle or 0x01 busy -- asked every 5 ms, up to 101 times               (sure)
 *   0x00 0x02 A2 A1 A0 S1 S0 CK   a page programmed from the window: 0xAA after a millisecond, or 0xEA when its checksum
 *                     is wrong; S1 S0 the count less one, big-endian; CK the negated sum of the address's three bytes,
 *                     S1, S0 and the page's bytes, as eight bits; then busy as above                                 (sure)
 *   0x00 0x03 A2 A1 A0 S1 S0      `S1 S0 + 1' bytes of the flash read into the window, the bytes from 2, and in its
 *                     bytes 0 and 1 (little-endian) the negated sum of the command's five operands and those bytes,
 *                     as sixteen bits -- a page's checksum byte's rule, in sixteen; 0xAA within 50 ms                (sure)
 * The window is the chip's page 0x24000 (the NT36523N's): a page's bytes are written to its indices from 0x02 on,
 * 32 at a time with the index before them (33 bytes to the firmware address, the page set once before the first). The
 * boot loader's CRC auto reboot (it restarts the chip now and then until its firmware's checksum is right) is off when
 * 0xFC reads at 0x30F004, and 0xA5 written to 0x30F135 stops it (the second of three tries its driver makes, the one
 * that worked on the Alldocube U880: Android's log has the first complain five times). Its id, as its driver's probe
 * reads it once the chip is idle: 0x35 to the boot loader, 10 ms, then on that same page six zeros written behind the
 * index 0x04 to the firmware address, twice, and six bytes read back from the index; 0xFC or all ones as the first
 * three: not readable, asked again. The fourth, fifth and sixth 0x23 0x65 0x03 say NT36523.
 *
 * A firmware file is blocks of 4 KB; the last block of the firmware ends in "NVT" (the three bytes at the end of
 * the size to write: nvt_get_fw_need_write_size), and its last block begins as the firmware's information does on the
 * chip (the version, its complement, x_num, y_num, the largest x and y). What the chip says of a stretch of its flash
 * is taken here to be summed the same way of the file's bytes, and the two tell whether the chip has the file
 * (Check_CheckSum_ISP). One reading agrees: Android's log on the Alldocube U880 has the chip say 0x9EA5 of the first
 * 64 KB, which this rule gives of the tablet's own file's (whose version, 248, is the chip's). The same log has the
 * driver's own expectation differ (0xA71B: its file, or its sum, is not this one's), which is why the first run asks
 * with nvt_fw=4 and writes nothing (NOT SURE of the rule until that run).
 *
 * Coordinates are twelve bits, in the panel's own points: a board says the largest (touch-i2c { } coordinates).
 */
#ifndef HAKIOS_NVT_REPORT_H
#define HAKIOS_NVT_REPORT_H

#include <stdbool.h>
#include <stdint.h>

#define NVT_CONTACTS            10      /* the most a chip of the family reports (TOUCH_MAX_FINGER_NUM); a board says its chip's */
#define NVT_SLOT_BYTES          6       /* a record's, from index 0x00 on: the chip's own first, the fingers' after */
#define NVT_PROBE_BYTES         (NVT_SLOT_BYTES * 2 + 1)       /* what the bring-up reads of the event buffer to see that the chip is there */
#define NVT_FRAME_BYTES         65      /* a report, whole: the ten records (60), four behind them, the pressure's high byte of the
                                         * first two fingers (62, 63), and the checksum at 64: the mainline port's
                                         * NVT_TS_NT365XX_BUF_SIZE, read at every interrupt there */
#define NVT_FRAME_CHECKSUM      64      /* where the checksum is: the negated sum of the bytes before it */
#define NVT_TOUCH_INVALID       0xff    /* a record's first byte when there is none there (NVT_TS_TOUCH_INVALID) */
#define NVT_ESD_MARKER          0x77    /* six of these begin the chip's ESD check's frame (NVT_TS_ESD_MARKER) */
#define NVT_COORDINATE_MAX      0xfff   /* a report's coordinates are 12 bits */

#define NVT_FIRMWARE_ADDRESS    0x01    /* the chip's 7-bit address while it works */
#define NVT_HARDWARE_ADDRESS    0x62    /* ... for its reset command (a board gives the one its device tree has) */

#define NVT_REG_EVENT           0x00    /* on the event buffer's page, which is the chip's after its reset */
#define NVT_REG_RESET_STATE     0x60
#define NVT_REG_FW_INFO         0x78
#define NVT_REG_PROJECT_ID      0x9a
#define NVT_FW_INFO_BYTES       11      /* 0x78 to 0x82: the version, its complement, x_num, y_num, the width and the height
                                         * in two bytes each (the high one first), a byte neither driver names, the touch
                                         * points, the button number */

#define NVT_RESET_INIT          0xa0    /* the IC reset */
#define NVT_RESET_REK           0xa1    /* ReK baseline */
#define NVT_RESET_REK_FINISH    0xa2    /* the baseline is ready */
#define NVT_RESET_NORMAL_RUN    0xa3    /* normal run */
#define NVT_RESET_MAX            0xaf

#define NVT_EVENT_DOWN          1
#define NVT_EVENT_MOVE          2
#define NVT_EVENT_UP            3

/* the event buffer's page, as the chips whose memory map Novatek's driver has it: tried in this order (the NT36523N's
 * first: the Alldocube U880's chip, its id 23 65 03) */
#define NVT_EVENT_PAGES         { 0x2fd00, 0x2fe00, 0x11a00, 0x22d00, 0x21c00, 0x11e00 }
#define NVT_EVENT_PAGE_COUNT    6

/*
 * The NT36523N's own memory map (its driver's table in the tablet's nvt_ts_u880.ko, NT36523N_memory_map, read 2026-12-05):
 * the event buffer's page is 0x2fd00 -- the reset state at +0x60, the firmware's information at +0x78, the project id at
 * +0x9a --; 0x2fe00 is the NT36523's, without the N, whose map is the same otherwise. (Until 2026-12-05 the NT36523's was
 * taken for the N's here: the firmware's information was looked for on the wrong page, and the mainline port's 0x2fd00,
 * read off a chip, was right.)
 */
#define NVT_NT36523N_PAGE       0x2fd00     /* its event buffer's: the reset state, the firmware's information, the project id */
#define NVT_NT36523_PAGE        0x2fe00
#define NVT_NT36523_WINDOW      0x24000     /* its boot loader's window on the flash: bytes 0 and 1 a checksum, the data from 2 */
#define NVT_NT36523_CRC_PAGE    0x30f004    /* ... where 0xFC says its CRC auto reboot is off */
#define NVT_NT36523_CRC_STOP    0x30f135    /* ... 0xA5 written here stops it */
#define NVT_NT36523_CRC_INDEX    (NVT_NT36523_CRC_PAGE & 0xff)        /* their indexes: the pages' low bytes */
#define NVT_NT36523_STOP_INDEX   (NVT_NT36523_CRC_STOP & 0xff)
#define NVT_NT36523_WINDOW_INDEX (NVT_NT36523_WINDOW & 0xff)

/* the boot loader's commands (this file's head) */
#define NVT_BOOT_IDLE           0xa5       /* with 0x00 before it to the hardware address: out of its firmware */
#define NVT_BOOT_START          0x00       /* ... with 0x01: the boot loader started */
#define NVT_BOOT_RESUME         0xab       /* ...: out of power down */
#define NVT_BOOT_READY          0xaa       /* the status byte once a command is taken */
#define NVT_BOOT_REFUSED        0xea       /* ... when a page's checksum was wrong */
#define NVT_FLASH_WRITE_ENABLE  0x06
#define NVT_FLASH_WRITE_STATUS  0x01
#define NVT_FLASH_PROGRAM       0x02
#define NVT_FLASH_READ          0x03
#define NVT_FLASH_STATUS        0x05
#define NVT_FLASH_ERASE_SECTOR  0x20
#define NVT_SECTOR_BYTES        4096
#define NVT_PAGE_BYTES          256
#define NVT_CHUNK_BYTES         0x10000
#define NVT_CHUNKS_MAX          4          /* the chip's checksums are asked of four chunks of 64 KB at most */
#define NVT_WINDOW_CHUNK        32         /* the bytes written to the window at a time, the index before them */

struct nvt_frame {
	uint8_t event[NVT_CONTACTS];           /* NVT_EVENT_* for a finger this report tells of; 0: it is not in the report */
	uint16_t x[NVT_CONTACTS], y[NVT_CONTACTS];
};

struct nvt_fw_info {
	uint8_t version, x_num, y_num, buttons, points;
	uint16_t width, height;               /* the panel's size, as its firmware's information has it: the largest coordinate a
	                                        * report holds is one less (the mainline port's driver: width - 1; the stock module's
	                                        * input device: 1599 and 2559, for this chip's 1600 and 2560) */
};

/* A frame's checksum: its NVT_FRAME_BYTES bytes sum to nothing, as eight bits. */
static inline bool
nvt_frame_whole(const uint8_t *data)
{
	uint8_t sum = 0;

	for (unsigned i = 0; i < NVT_FRAME_BYTES; i++) {
		sum = (uint8_t)(sum + data[i]);
	}
	return sum == 0;
}

/* The chip's ESD check's frame: the marker in the first record's every byte. */
static inline bool
nvt_frame_esd(const uint8_t *data)
{
	for (unsigned i = 0; i < NVT_SLOT_BYTES; i++) {
		if (data[i] != NVT_ESD_MARKER) {
			return false;
		}
	}
	return true;
}

static inline bool
nvt_reset_state_said(uint8_t state)
{
	return state >= NVT_RESET_INIT && state <= NVT_RESET_MAX;
}

/* the chip is up from its reset: its baseline made and running (0xA2, 0xA3); the firmware's information is whole */
static inline bool
nvt_reset_state_ready(uint8_t state)
{
	return state >= NVT_RESET_REK_FINISH && state <= NVT_RESET_MAX;
}

/*
 * The firmware's information as the chip gives it over its firmware address: the bytes from 0x78 on, with no index
 * before them (a read by hand has written the index already). So the version is the first byte and its complement the
 * second. (Novatek's own driver reads into a buffer whose first byte is that index, and the decode here was once written
 * as if the index came back too: off by one, on every page -- the Alldocube U880's NT36523N read, on 2026-12-05, f8 07
 * 20 32 06 40 0a 00 0e 0a 00 01: version 248, 32 by 50, 1600 by 2560, 10 points, no buttons -- the tablet's own firmware
 * file's last block holding the same with the two sizes the other way round.) The offsets are the mainline port's driver's,
 * which reads the same bytes: its width at +4, the height at +6, the touch points at +9, the buttons at +10. The two sizes
 * are the panel's, not the largest coordinates: that is one less, as that driver and the stock module's input device have it.
 */
static inline bool
nvt_fw_info_whole(const uint8_t *info)
{
	return (uint8_t)(info[0] + info[1]) == 0xff;      /* the version and its complement */
}

static inline struct nvt_fw_info
nvt_fw_info_decode(const uint8_t *info)
{
	struct nvt_fw_info out;

	out.version = info[0];
	out.x_num = info[2];
	out.y_num = info[3];
	out.width = (uint16_t)(info[4] << 8 | info[5]);
	out.height = (uint16_t)(info[6] << 8 | info[7]);
	out.points = info[9];
	out.buttons = info[10];
	return out;
}

/*
 * The size of a firmware file that is to be written (Novatek's nvt_get_fw_need_write_size): its blocks are 4 KB, and
 * the firmware's last one ends in "NVT" -- the last such block from the file's end is the firmware's end, and what
 * lies after it is padding. 0 when no block from the third on ends so.
 */
static inline uint32_t
nvt_fw_write_size(const uint8_t *fw, uint32_t size)
{
	uint32_t at = size / NVT_SECTOR_BYTES;

	while (at >= 3) {
		if (fw[at * NVT_SECTOR_BYTES - 3] == 'N' && fw[at * NVT_SECTOR_BYTES - 2] == 'V' && fw[at * NVT_SECTOR_BYTES - 1] == 'T') {
			return at * NVT_SECTOR_BYTES;
		}
		at--;
	}
	return 0;
}

/* what the chip says of a stretch of its flash -- `n' bytes of the chunk number `chunk' from its start -- when it holds
 * `data': the negated sum of the read command's operands (the address's three bytes: the chunk's number; the count less
 * one in its two bytes) and the bytes, as sixteen bits */
static inline uint16_t
nvt_chunk_checksum(uint32_t chunk, uint32_t n, const uint8_t *data)
{
	uint32_t count = n - 1, sum = chunk + (count >> 8) + (count & 0xff);

	for (uint32_t i = 0; i < n; i++) {
		sum += data[i];
	}
	return (uint16_t)(-(int32_t)sum);
}

/* a page's checksum byte (NVT_FLASH_PROGRAM's CK): the negated sum of its address's three bytes, the count less one in
 * its two bytes, and its `n' bytes, as eight bits */
static inline uint8_t
nvt_page_checksum(uint32_t address, uint32_t n, const uint8_t *data)
{
	uint32_t count = n - 1, sum = (address >> 16) + (address >> 8) + address + (count >> 8) + count;

	for (uint32_t i = 0; i < n; i++) {
		sum += data[i];
	}
	return (uint8_t)-sum;
}

/*
 * A report -- NVT_FRAME_BYTES bytes read from the event buffer's start -- into the fingers it tells of, decoded whole before
 * anything is taken from it: as the mainline port's driver reads a frame (nvt_ts_irq()). False, and `frame' as it was, for
 * what is not a report: a frame whose checksum does not hold (the chip's ESD check's among them, and a bus that reads all ones
 * through, checksum included: nobody pulling the data line) -- what is read with nothing pending, on the Alldocube U880. A
 * record that is not there, the chip's own record, a finger the chip does not have, an event it does not give or a place off the
 * panel: nobody's, passed over, as the driver passes over it. `whole' says whether the checksum held.
 *
 * A frame whose checksum holds is a report though no record in it is: that is how this chip says that no finger is down -- all
 * sixty of its record bytes 0xff, and the checksum of them, 0x40 --, read after every gesture on the Alldocube U880 (run 99 of
 * 2026-12-06). The mainline port's driver takes it as one: every record INVALID and passed over, and the frame's sync lifts every
 * slot the frame did not report (INPUT_MT_DROP_UNUSED). (Until 2026-12-06 such a frame was taken for a bus nobody pulls, and a
 * finger stayed down until a record of its own said it lifted: none ever did.)
 */
static inline bool
nvt_decode(const uint8_t *data, unsigned bytes, unsigned contacts, uint32_t max_x, uint32_t max_y, struct nvt_frame *frame,
    bool *whole)
{
	struct nvt_frame result = { 0 };

	if (contacts > NVT_CONTACTS || bytes < NVT_FRAME_BYTES) {
		return false;
	}
	*whole = nvt_frame_whole(data);
	if (!*whole || nvt_frame_esd(data)) {
		return false;
	}
	for (unsigned i = 0; i < contacts; i++) {
		const uint8_t *slot = data + NVT_SLOT_BYTES * i;
		unsigned id = slot[0] >> 3, event = slot[0] & 7;
		uint16_t x, y;

		if (slot[0] == NVT_TOUCH_INVALID || id == 0 || id > contacts || event < NVT_EVENT_DOWN || event > NVT_EVENT_UP) {
			continue;
		}
		x = (uint16_t)(slot[1] << 4 | slot[3] >> 4);
		y = (uint16_t)(slot[2] << 4 | (slot[3] & 0x0f));
		if (x > max_x || y > max_y) {
			continue;
		}
		id--;
		result.event[id] = (uint8_t)event;
		result.x[id] = x;
		result.y[id] = y;
	}
	*frame = result;
	return true;
}

#endif /* HAKIOS_NVT_REPORT_H */
