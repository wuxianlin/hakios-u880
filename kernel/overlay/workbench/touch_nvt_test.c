/*
 * The driver of a Novatek NT36xxx-family touch controller on I2C (drivers/board/nvt.c), run as it is against a model
 * of the SoC's pins with the chip on two of them: an I2C device (i2c_device_model.h) that answers at the family's
 * firmware address with its event buffer, its reset state and -- on its event buffer's page, and on no other -- its
 * firmware's information, and at the hardware address with its reset command. It answers only once its reset is let
 * go, comes up through its reset states in a few milliseconds, and, where a scenario says so, only up to its IC reset
 * until the reset command comes. The model is the family's protocol as nvt_report.h has it: it holds the driver to
 * what the driver was written for, not to a chip.
 *
 * What is tested: nothing without the boot argument; a look (touchscreen=-1) reads the event buffer and the reset
 * state, and writes nothing; the bring-up in its order: the reset pin, the reset state waited for, the page written,
 * the firmware's information found on the event buffer's page among the candidates, the project id; a chip that needs
 * the reset command; one finger and two with their exact positions and the events down, move and up; a finger the
 * report drops lifted, the other kept; the touches mirrored where touch_flip says; a report of all ones not
 * believed; a finger lifted by its record and by a report without it (INPUT_MT_DROP_UNUSED); with a finger down the chip read
 * at the rise of its line, all the same when its line never rises, and at an edge only the pin's detector saw (nvt_latch, with
 * the line waited for spinning: nvt_wait=0); nvt_lift_ms; the looks around a gesture's end said (the trace) three times a run
 * at most; the run's end (hakios_nvt_quiesce()): no more reads, nothing posted, the pins as found.
 *
 * And since 2026-12-17 the line as the pin controller's interrupt, taken as board/bt_wcn6750.c takes its own (the GIC's four
 * calls modelled here against the pins: an enabled detector with its status set raises the line, let in only while the driver
 * unmasks it): with nvt_wait=2, the default, the chip read at every edge, a pulse's as well as a rise held, nothing read while
 * the line is low for the safety's 8 ms, the interrupt masked between the waits and let go of at the run's end; nvt_wait=1,
 * asleep in steps with none taken; another pin's line asserting the interrupt before this pin's: found so in four and not slept
 * on any more, the chip read all the same; and nvt_irq_test=1, the window in which the thread waits as with a finger down and
 * none is, its looks, reads and waits said.
 *
 * And the chip's boot loader with a flash of its own (nvt_report.h): the model answers the idle command, the start, the
 * resumption, the flash's commands over the hardware address with their status bytes, keeps a window on its page 0x24000,
 * erases and programs its flash, and computes the checksums the family's rule gives; it boots whatever its flash holds
 * (the firmware's information from the file's last block). The firmware file is a small one of the family's making (three
 * blocks of 4 KB, the last ending in NVT, its checksum as the rule wants). What is tested: the file's rules; a chip whose
 * flash holds the file's firmware (asked, nothing written); one that holds another (erased, written, verified, reset,
 * ready, and the model's flash the file's byte for byte); a blank one; nvt_fw=2 (written whatever it holds); no file in
 * the image; nvt_fw=3 (the id alone, as its driver's probe asks it); a boot loader that refuses every page (the chip
 * reset out of its boot loader all the same); the status asked until the flash is idle; the CRC auto reboot's stopping.
 *
 *   touch_nvt_test SCENARIO      one scenario a process: the driver keeps its state in statics
 */
#include <unistd.h>

#include "fakekernel.h"

#include "board/nvt_report.h"                 /* (the chip's protocol, its boot loader's: the model is held to it too) */

/* which pins the chip is on is the board's: the model is put where the board the driver reads says */
static unsigned sda_pin = 16, scl_pin = 17, int_pin = 129, reset_pin = 128;
#define I2C_DEVICE_SDA          sda_pin
#define I2C_DEVICE_SCL          scl_pin
#define I2C_DEVICE_ADDRESS      0x01            /* the firmware's address: everything is read here */
#include "i2c_device_model.h"                   /* (the hardware's, 0x62, is device.address_b: the reset command's) */

extern char log_text[];

static uint64_t real_ns(void) { return mach_absolute_time(); }

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
	fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)
#define WAIT_FOR(cond, ms) do { for (int waited_ = 0; !(cond) && waited_ < (ms); waited_ += 2) usleep(2000); } while (0)

/* ---- what the driver posts ----------------------------------------------------------------------------------------- */

static struct post { uint32_t type, finger, x, y; uint64_t t; } posted[512];
static volatile unsigned posts;
static pthread_mutex_t post_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile bool in_quiesce;
static volatile unsigned posts_in_quiesce;

void
hakios_touch_post(uint32_t type, uint32_t finger, uint32_t x, uint32_t y)
{
	pthread_mutex_lock(&post_lock);
	if (posts < 512) {
		posted[posts] = (struct post){ type, finger, x, y, real_ns() };
	}
	posts++;
	posts_in_quiesce += in_quiesce;
	pthread_mutex_unlock(&post_lock);
}

/* ---- the chip -------------------------------------------------------------------------------------------------------- */

#define REG_EVENT       0x00
#define REG_RESET_STATE 0x60
#define REG_FW_INFO     0x78
#define REG_PROJECT_ID  0x9a
#define EVENT_PAGE      0x11a00          /* the event buffer's page, as an NT36525's */

static uint8_t event[NVT_FRAME_BYTES];      /* index 0x00 to 0x40: the chip's own record, nine fingers', the bytes behind them, the checksum */
static uint32_t page = EVENT_PAGE;          /* the chip's page: the event buffer's after a reset */
static uint8_t page_hi;
static bool page_hi_set;
static unsigned pages_set;                  /* the page selects written to it */
static bool needs_command;                  /* from its pin it comes only to its IC reset: the reset command finishes it */
static bool command_seen;
static unsigned commands, boots;            /* the reset commands written, the times it started */
static uint64_t released_at;                /* when its reset was let go, or the command came: its states count from then */
static bool was_released, running;
static volatile bool silent;                /* it does not acknowledge its address */
static unsigned boot_ms;                    /* it acknowledges nothing for so long after its reset is let go: it boots its firmware */
static void absent_now(void);               /* below: the chip is absent while it boots, looked at before every access */
static unsigned reports_read;               /* reads of its event buffer */
static uint8_t fw_version = 248, fw_x_num = 32, fw_y_num = 50;
static uint16_t fw_width = 1600, fw_height = 2560;     /* the panel's size, as its firmware's information says it (the Alldocube U880's) */

/* ---- its boot loader and its flash (nvt_report.h): its state, before the chip's reads and writes use it --------------------- */
static uint8_t boot_status[2];               /* what a read of the hardware address's index 0 and 1 gives */
static uint8_t flash[0x30000];               /* its flash: what it boots, and what its boot loader reads and writes */
static bool has_flash;                       /* the model's flash says what it boots (firmware_version()) */
static uint8_t window[NVT_PAGE_BYTES];       /* the boot loader's window, its data from index 2 */
static uint8_t window_checksum[2];           /* ... its index 0 and 1 */
static uint8_t command[8];                   /* the command as written to the hardware address: its bytes after the 0x00 */
static unsigned command_len;                 /* ... and how many of it have come */
static bool in_boot_loader;                  /* the idle command has come: it answers the boot loader's commands */
static bool crc_stopped;                     /* its CRC auto reboot off */
static bool crc_needs_stopping;              /* ... 0xFC only once 0xA5 was written to its register */
static bool crc_unstoppable;                /* ... never: the driver is to say so and go on */
static unsigned crc_stops;                  /* the times 0xA5 was written to its register */
static bool id_asked;                       /* the id command has come, in its boot loader: its id reads on the flag's page */
static bool flag_written;                   /* ... once the flag's place was written over, as the id read does */
static uint8_t last_reg;                    /* the register the last byte of the firmware address went to */
static bool wrapped;                        /* ... and whether the index has counted past 0xff since */
static uint64_t busy_until;                  /* the flash is busy until then (a sector's erasure, a page's programming) */
static bool refuse_pages;                    /* its boot loader refuses every page's programming (0xEA) */
static unsigned erases, programs, refusals, reads_of_flash;    /* the sectors erased, the pages programmed and refused, the reads */
static const uint8_t *file;                  /* the firmware file as the image has it */
static uint32_t file_size;

static void boot_command(void);
static unsigned boot_command_bytes(uint8_t op);

static uint8_t
state_at(uint64_t since)
{
	uint64_t ms = (real_ns() - since) / 1000000;

	return ms < 10 ? 0xa0 : ms < 20 ? 0xa1 : ms < 30 ? 0xa2 : 0xa3;
}

static void
boot(void)
{
	boots++;
	command_seen = true;
	released_at = real_ns();
	page = EVENT_PAGE;
	id_asked = flag_written = false;         /* a firmware running again: the id does not read until asked in its boot loader */
}

static uint8_t
chip_read(uint8_t reg)
{
	if (page == EVENT_PAGE) {
		/* (the event buffer, the reset state and the id are on their page, and on no other) */
		if (reg < sizeof(event)) {
			if (reg == REG_EVENT) {
				reports_read++;
			}
			return event[reg];
		}
		if (reg == REG_RESET_STATE) {
			return needs_command && !command_seen ? 0xa0 : state_at(released_at);
		}
	}
	if (reg >= REG_FW_INFO && reg < REG_FW_INFO + 11) {
		/* (whole on the event buffer's page only: the driver is to find that page among its candidates; from its flash's last
		 * block once the model has a flash: what it boots is what that holds) */
		/* the bytes from 0x78 on, as the chip gives them (the Alldocube U880's NT36523N, 2026-12-05): the version, its
		 * complement, x_num, y_num, the width and the height in two bytes each, the high one first, a byte neither
		 * driver names (0x0e on the tablet's), the touch points, the button number (0: a tablet has none) */
		uint8_t info[11] = { fw_version, (uint8_t)~fw_version, fw_x_num, fw_y_num, (uint8_t)(fw_width >> 8),
			(uint8_t)fw_width, (uint8_t)(fw_height >> 8), (uint8_t)fw_height, 14, 10, 0 };
		const uint8_t *block = flash + file_size - NVT_SECTOR_BYTES;

		if (has_flash) {
			/* what its flash's last block holds, as the tablet's file's does: the version, its complement, x_num, y_num, the
			 * largest x and y in two bytes each the other way round, the low one first (blank: all ones, and not whole) */
			memcpy(info, block, 4);
			info[4] = block[5];
			info[5] = block[4];
			info[6] = block[7];
			info[7] = block[6];
			memcpy(info + 8, block + 8, 3);
		}
		return page == EVENT_PAGE ? info[reg - REG_FW_INFO] : 0x00;
	}
	if (page == EVENT_PAGE && reg == REG_PROJECT_ID) {
		return 0x36;
	}
	if (page == EVENT_PAGE && reg == REG_PROJECT_ID + 1) {
		return 0x52;
	}
	if (page == (NVT_NT36523_CRC_PAGE & ~0xffu)) {
		/* its flag at index 4, and -- once the id command came and the flag's place with the five after it were written over --
		 * its id from that index on: 0x14, 0xff, 0x00, then 0x23 0x65 0x03 for an NT36523 */
		if (id_asked && flag_written && reg >= NVT_NT36523_CRC_INDEX && reg <= NVT_NT36523_CRC_INDEX + 5) {
			static const uint8_t id[6] = { 0x14, 0xff, 0x00, 0x23, 0x65, 0x03 };
			return id[reg - NVT_NT36523_CRC_INDEX];
		}
		return crc_stopped || !crc_needs_stopping ? (reg == NVT_NT36523_CRC_INDEX ? 0xfc : 0x00) : 0xff;
	}
	if (page == (NVT_NT36523_CRC_STOP & ~0xffu)) {
		return reg == NVT_NT36523_STOP_INDEX && crc_stopped && !crc_unstoppable ? NVT_BOOT_IDLE : 0x00;
	}
	if (page == NVT_NT36523_WINDOW) {
		return reg == 0 ? window_checksum[0] : reg == 1 ? window_checksum[1] : reg - 2 < NVT_PAGE_BYTES ? window[reg - 2] : 0x00;
	}
	return 0x00;
}

/* what is written to it: the page (three bytes to the firmware address) or the reset command (two to the hardware's) */
static void
chip_written(uint8_t reg, uint8_t value)
{
	if (device.bank == device.reg_b) {
		if (reg == 0x00) {
			command_len = 0;                /* the command's first byte after its 0x00 */
			if (value == 0x69) {
				commands++;
				boot();                     /* out of its boot loader: it boots what its flash holds */
				in_boot_loader = crc_stopped = id_asked = flag_written = false;
				return;
			}
			if (value == NVT_BOOT_IDLE) {
				in_boot_loader = true;
			}
			if (value == 0x35 && in_boot_loader) {
				id_asked = true;            /* the id command: the id reads on the flag's page from then, in its boot loader */
			}
		}
		if (command_len < sizeof(command)) {
			command[command_len++] = value;
			if (command_len >= boot_command_bytes(command[0])) {
				boot_command();
				command_len = 0;
			}
		}
		return;
	}
	if (reg == 0 && last_reg == 0xff) {
		wrapped = true;                    /* the index has counted past 0xff, into the next page's 0 and 1 */
	} else if (reg >= 2) {
		wrapped = false;                   /* (a chunk's first byte: its index) */
	}
	if (page == NVT_NT36523_WINDOW && reg >= (wrapped ? 0 : 2)) {
		window[reg + (wrapped ? 0x100 : 0) - 2] = value;       /* the window's last two bytes are the next page's 0 and 1 */
	} else if (page == (NVT_NT36523_CRC_STOP & ~0xffu) && reg == NVT_NT36523_STOP_INDEX && value == NVT_BOOT_IDLE) {
		crc_stopped = true;
		crc_stops++;
	} else if (page == (NVT_NT36523_CRC_PAGE & ~0xffu) && reg >= NVT_NT36523_CRC_INDEX && reg <= NVT_NT36523_CRC_INDEX + 6) {
		flag_written = true;               /* the id read's zeros behind the flag's index (the flag's own place too) */
	} else if (reg == 0xff && last_reg != 0xfe) {
		/* a page set (three bytes to the firmware address: 0xff, the address's bits 23:16 and 15:8): 0xff is its register,
		 * and this is its first byte -- where a window chunk's last bytes reach 0xff, the byte before came to 0xfe */
		page_hi = value;
		page_hi_set = true;
	} else if (reg == 0x00 && page_hi_set) {
		page = (uint32_t)page_hi << 16 | (uint32_t)value << 8;
		page_hi_set = false;
		pages_set++;
	}
	last_reg = reg;
}

static bool
pin_high(unsigned pin)
{
	if (model.cfg[pin] & 1u << 9) {
		return (model.io[pin] & 2) != 0;
	}
	return (model.cfg[pin] & 3) == 3;       /* (let go: where its pull takes it) */
}

static void
chip_state(void)
{
	bool released = pin_high(reset_pin);

	if (released && !was_released) {
		boots++;
		command_seen = false;                /* (a chip that needs the command has not had it) */
		released_at = real_ns();
		page = EVENT_PAGE;
	}
	was_released = released;
	running = released;
}

static void
wires_changed(void)
{
	chip_state();
	absent_now();
	changed();
}

/* the pins' registers written: the model's, and the pin controller's interrupt looked at (a status cleared, a detector enabled) */
static void gic_model_line(void);

static void
pins_written(void)
{
	wires_changed();
	gic_model_line();
}

struct slot { unsigned id, event, x, y; };
#define DOWN    1
#define MOVE    2
#define UP      3

/* what the chip says from its next report on, as the Alldocube U880's does (the mainline port's driver's reading of it): its own
 * record, its number 0, first -- at rest 00 03 65 23 17 20, the middle three its id --, then `n' fingers' records, the others
 * not there (zeros), and at 64 the negated sum of the bytes before it */
static const uint8_t chip_record[6] = { 0x00, 0x03, 0x65, 0x23, 0x17, 0x20 };

static void
chip_checksum(void)
{
	uint8_t sum = 0;

	for (unsigned i = 0; i < NVT_FRAME_CHECKSUM; i++) {
		sum = (uint8_t)(sum + event[i]);
	}
	event[NVT_FRAME_CHECKSUM] = (uint8_t)-sum;
}

static void
chip_says(const struct slot *slots, unsigned n)
{
	pthread_mutex_t *lock = &post_lock;

	pthread_mutex_lock(lock);
	memcpy(event, chip_record, sizeof(chip_record));
	memset(event + sizeof(chip_record), 0, NVT_FRAME_BYTES - sizeof(chip_record));   /* no record: all zeros, as the tablet's chip gives them at rest */
	for (unsigned i = 0; i < n && i < NVT_CONTACTS - 1; i++) {
		uint8_t *s = &event[NVT_SLOT_BYTES * (i + 1)];

		s[0] = (uint8_t)(slots[i].id << 3 | slots[i].event);
		s[1] = (uint8_t)(slots[i].x >> 4);
		s[2] = (uint8_t)(slots[i].y >> 4);
		s[3] = (uint8_t)((slots[i].x & 0xf) << 4 | (slots[i].y & 0xf));
		s[4] = 0x20;
		s[5] = 0x10;
	}
	chip_checksum();
	pthread_mutex_unlock(lock);
}

static void
no_finger(void)
{
	chip_says(NULL, 0);
}

/* nothing pending: the chip's buffer reads all ones, as the Alldocube U880's does after the first touch whenever it has nothing to say */
static void
nothing_pending(void)
{
	pthread_mutex_lock(&post_lock);
	memset(event, 0xff, sizeof(event));
	pthread_mutex_unlock(&post_lock);
}

/* the frame the chip's start left: its own record and no finger's, and no checksum behind it */
static void
frame_of_start(void)
{
	pthread_mutex_lock(&post_lock);
	memcpy(event, chip_record, sizeof(chip_record));
	memset(event + sizeof(chip_record), 0, NVT_FRAME_BYTES - sizeof(chip_record));
	pthread_mutex_unlock(&post_lock);
}

/* ---- its boot loader and its flash (nvt_report.h) ------------------------------------------------------------------- */


/* a command's bytes, after its 0x00, all come: what the boot loader does with it */
static void
boot_command(void)
{
	uint32_t address, n;

	boot_status[1] = 0;
	if (!in_boot_loader) {
		return;                             /* its firmware does not answer the boot loader's commands */
	}
	switch (command[0]) {
	case NVT_BOOT_IDLE:
	case 0x35:                              /* the id: read from its page when asked */
	case NVT_BOOT_RESUME:
	case NVT_FLASH_WRITE_ENABLE:
	case 0x01:                              /* the status register */
		break;
	case NVT_BOOT_START:                   /* 0x00 0x01 */
		if (command[1] != 0x01) {
			return;
		}
		break;
	case NVT_FLASH_STATUS:
		boot_status[1] = real_ns() < busy_until;
		break;
	case NVT_FLASH_ERASE_SECTOR:
		address = (uint32_t)command[1] << 16 | command[2] << 8 | command[3];
		if (address % NVT_SECTOR_BYTES != 0 || address >= sizeof(flash)) {
			boot_status[0] = NVT_BOOT_REFUSED;
			return;
		}
		memset(flash + address, 0xff, NVT_SECTOR_BYTES);
		erases++;
		busy_until = real_ns() + 300000;    /* (a third of a millisecond: the driver is to ask until idle) */
		break;
	case NVT_FLASH_PROGRAM:
		address = (uint32_t)command[1] << 16 | command[2] << 8 | command[3];
		n = ((uint32_t)command[4] << 8 | command[5]) + 1;
		if (getenv("NVT_TEST_DEBUG") != NULL) {
			fprintf(stderr, "model: program address %#x n %u ck %02x (mine %02x) window:", address, n, command[6], nvt_page_checksum(address, n, window));
			for (unsigned i = 0; i < 8; i++) {
				fprintf(stderr, " %02x", window[i]);
			}
			fprintf(stderr, " file:");
			for (unsigned i = 0; i < 8; i++) {
				fprintf(stderr, " %02x", file[address + i]);
			}
			fprintf(stderr, "\n");
		}
		if (refuse_pages || n > NVT_PAGE_BYTES || address % NVT_PAGE_BYTES != 0 || address + n > sizeof(flash) ||
		    command[6] != nvt_page_checksum(address, n, window)) {
			refusals++;
			boot_status[0] = NVT_BOOT_REFUSED;
			return;
		}
		for (uint32_t i = 0; i < n; i++) {
			flash[address + i] &= window[i];       /* (a flash's bits only go from 1 to 0) */
		}
		programs++;
		busy_until = real_ns() + 100000;
		break;
	case NVT_FLASH_READ:
		address = (uint32_t)command[1] << 16 | command[2] << 8 | command[3];
		n = ((uint32_t)command[4] << 8 | command[5]) + 1;
		if (address + n > sizeof(flash)) {
			boot_status[0] = NVT_BOOT_REFUSED;
			return;
		}
		memcpy(window, flash + address, n < sizeof(window) ? n : sizeof(window));      /* (the bytes it has room for) */
		{
			uint32_t sum = command[1] + command[2] + command[3] + command[4] + command[5];

			for (uint32_t i = 0; i < n; i++) {
				sum += flash[address + i];
			}
			sum = (uint16_t)-sum;           /* the chip's rule (nvt_report.h): the operands' and the bytes' negated sum */
			window_checksum[0] = (uint8_t)sum;
			window_checksum[1] = (uint8_t)(sum >> 8);
		}
		reads_of_flash++;
		break;
	default:
		return;                             /* not one it knows: nothing is said */
	}
	boot_status[0] = NVT_BOOT_READY;
}

/* how many bytes a command has after its 0x00 */
static unsigned
boot_command_bytes(uint8_t op)
{
	switch (op) {
	case NVT_FLASH_ERASE_SECTOR:
		return 4;
	case NVT_FLASH_READ:
		return 6;
	case NVT_FLASH_PROGRAM:
		return 7;
	case NVT_BOOT_START:
	case 0x01:
		return 2;
	default:
		return 1;
	}
}

/* the file as the image has it: three blocks of 4 KB (the smallest a firmware of the family's is), its last beginning
 * as the tablet's own file's does (a version and its complement) and ending in NVT */
static void
file_made(void)
{
	static uint8_t made[3 * NVT_SECTOR_BYTES];

	file = made;
	file_size = sizeof(made);
	for (uint32_t i = 0; i < file_size; i++) {
		made[i] = (uint8_t)(i * 7 + 3);
	}
	/* as the tablet's own file's last block (novatek_ts_fw_u880.bin, 2026-12-05): the version, its complement, x_num, y_num,
	 * the largest x and y the low byte first, the button number, the touch points */
	memcpy(made + file_size - NVT_SECTOR_BYTES, "\xf8\x07\x20\x32\x40\x06\x00\x0a\x0e\x0a\x00\x01", 12);
	memcpy(made + file_size - 3, "NVT", 3);
}

/* the model's flash set to a state: the file's, another firmware's (whole, but not the file's), or blank */
static void
flash_set(const char *how)
{
	memset(flash, 0xff, sizeof(flash));
	has_flash = true;
	if (strcmp(how, "file") == 0) {
		memcpy(flash, file, file_size);
	} else if (strcmp(how, "other") == 0) {
		memcpy(flash, file, file_size);
		flash[0x40] ^= 0x5a;                 /* whole, and not the file's */
	} else {
		CHECK(strcmp(how, "blank") == 0, "no such flash: %s", how);
	}
	erases = programs = refusals = reads_of_flash = 0;
	refuse_pages = crc_needs_stopping = crc_unstoppable = false;
	crc_stops = 0;
	in_boot_loader = crc_stopped = id_asked = flag_written = false;
	busy_until = 0;
	command_len = 0;
	memset(boot_status, 0, sizeof(boot_status));
	memset(window, 0, sizeof(window));
	memset(window_checksum, 0, sizeof(window_checksum));
}

/* ---- the registers: the pins' model, with the chip on them ----------------------------------------------------------- */

static unsigned pin_writes[PINS];

/* (a chip that boots from its flash is absent until it has: looked at before every access, not only when the pins change) */
static bool
booting(void)
{
	return boot_ms != 0 && real_ns() - released_at < (uint64_t)boot_ms * 1000000ull;
}

static void
absent_now(void)
{
	device.absent = !running || silent || booting();
	if (boot_status[0] == NVT_BOOT_READY && in_boot_loader && command_len == 0) {
		boot_status[1] = real_ns() < busy_until;        /* the flash's busy bit, as the status command's second byte */
	}
	device.reg_b[0] = boot_status[0];
	device.reg_b[1] = boot_status[1];
}

static pthread_mutex_t pulse_lock = PTHREAD_MUTEX_INITIALIZER;    /* held across a pulse of the chip's line: no look at the pin lands in it */

uint32_t
hakios_test_rd(vm_offset_t address)
{
	uint32_t value;

	absent_now();
	i2c_device_looked_at(address);
	if (address == model.base + 0x1000UL * int_pin + 4 || address == model.base + 0x1000UL * int_pin + 0xc) {
		pthread_mutex_lock(&pulse_lock);
		value = tlmm_model_rd(address);
		pthread_mutex_unlock(&pulse_lock);
		return value;
	}
	return tlmm_model_rd(address);
}

void
hakios_test_wr(vm_offset_t address, uint32_t value)
{
	uint32_t pin = (uint32_t)(address - model.base) / 0x1000;

	absent_now();

	if (address >= model.base && pin < PINS) {
		pin_writes[pin]++;
	}
	tlmm_model_wr(address, value);
}

static unsigned mappings;
vm_offset_t ml_io_map(vm_offset_t phys, vm_size_t size __unused) { mappings++; return phys; }

void hakios_nvt_init(void);
void hakios_nvt_quiesce(void) __attribute__((weak));      /* (a driver without one is shown, not a build that fails) */

/* the small image's fw/: the firmware file when the scenario has put it there (file_shown) */
static bool file_shown;
static unsigned file_looks;

const uint8_t *
hakios_image_file(const char *dir, const char *name, uint64_t *size, int *disk_out)
{
	if (disk_out != NULL) {
		*disk_out = 1;
	}
	file_looks++;
	if (!file_shown || strcmp(dir, "fw") != 0 || strcmp(name, "novatek_ts_fw_u880.bin") != 0) {
		return NULL;
	}
	*size = file_size;
	return file;
}

#pragma GCC diagnostic ignored "-Wformat"
#define KERNEL 1
/* (the supplies: this test board names none, so nothing is asked of RPMh; what nvt.c refers to for them is here for the link) */
void hakios_rpmh_lock(void) {}
void hakios_rpmh_unlock(void) {}
vm_offset_t ml_io_map_wcomb(vm_offset_t phys, vm_size_t size __unused) { return phys; }

/* ---- the GIC's interrupt the pin controller raises: as gic_v3_irq.c gives a driver one, against the model of the pins -------------------- */
/* what the driver took: its handler, whether the interrupt is let in (unmasked), and how many came (gic_v3_spi_count()'s) */
static struct {
	void (*handler)(void *context, uint32_t intid);
	void *context;
	bool attached, masked;
	uint32_t count, calls;
} gic;

/* the pin controller's interrupt line: high while a pin's detector is enabled with its status set (Linux's msm_gpio_irq_handler() looks at each) */
static bool
summary_line(void)
{
	for (unsigned pin = 0; pin < PINS; pin++) {
		if ((model.intr_status[pin] & 1) != 0 && (model.intr_cfg[pin] & 1u) != 0) {
			return true;
		}
	}
	return false;
}

/* the line, let in while high: the interrupt taken -- its handler called, as on the processor it is routed to */
static void
gic_model_line(void)
{
	if (gic.attached && !gic.masked && summary_line()) {
		gic.masked = true;
		gic.count++;
		gic.handler(gic.context, 208);
	}
}

kern_return_t
gic_v3_spi_attach(uint32_t intid __unused, bool edge __unused, void (*handler)(void *context, uint32_t intid), void *context)
{
	if (gic.attached) {
		return KERN_FAILURE;
	}
	gic.handler = handler;
	gic.context = context;
	gic.attached = true;
	gic.masked = false;
	gic.count = 0;
	gic.calls++;
	gic_model_line();                /* (the taking lets it in) */
	return KERN_SUCCESS;
}

void gic_v3_spi_mask(uint32_t intid __unused) { gic.masked = true; }
void gic_v3_spi_unmask(uint32_t intid __unused) { gic.masked = false; gic_model_line(); }
void gic_v3_spi_detach(uint32_t intid __unused) { gic.attached = false; gic.masked = true; }
uint64_t gic_v3_spi_count(uint32_t intid __unused) { return gic.count; }

#define HAKIOS_MMIO_TEST 1
#include "board/board.c"
#include "board/nvt.c"

/* ---- a phone, its pins as the firmware left them ------------------------------------------------------------------ */

/* the chip's line to that level, as on a pin: through the detector (the edge latched where it is set to latch), the pin
 * controller's interrupt taken where its line is let in */
static void
line_to(bool level)
{
	tlmm_model_input(int_pin, level);
	gic_model_line();
}

/* the line up and down at once, an edge no look at the pin can see (the model's read of the pin is held off across it): the
 * detector's latch alone has it */
static void
line_pulse(void)
{
	pthread_mutex_lock(&pulse_lock);
	tlmm_model_input(int_pin, true);
	tlmm_model_input(int_pin, false);
	pthread_mutex_unlock(&pulse_lock);
	gic_model_line();
}

#define BUS_AS_FOUND    (1u << 2 | 3u)          /* the bus's pins: the serial engine's function, pulled up */
#define INT_AS_FOUND    (3u)                    /* the interrupt's: an input, pulled up (the tablet's pmx_ts_active) */
#define RESET_AS_FOUND  (1u << 9 | 2u << 6 | 3u)        /* the reset's: an output of 6 mA, pulled up */

static uint32_t cfg_found[PINS], io_found[PINS];

/* the phone as the firmware leaves it: the chip in reset, or (`left_running`) let go long ago */
static void
phone(const char *name, bool left_running)
{
	const struct hakios_board *b;

	board = name;
	fake_delay_divisor = 5;
	b = hakios_board();
	CHECK(b->touch_i2c.address == 0x62 && b->touch_i2c.contacts == 10, "the board's touch-i2c { }: address 0x%02x, %u contacts",
	      b->touch_i2c.address, b->touch_i2c.contacts);
	tlmm_model_at(b->pins.tlmm);
	if (b->touch_i2c.sda != b->touch_i2c.scl) {
		sda_pin = b->touch_i2c.sda;
		scl_pin = b->touch_i2c.scl;
		int_pin = b->touch_i2c.interrupt;
		reset_pin = b->touch_i2c.reset;
	}
	model.cfg[sda_pin] = model.cfg[scl_pin] = BUS_AS_FOUND;
	model.cfg[int_pin] = INT_AS_FOUND;
	model.cfg[reset_pin] = RESET_AS_FOUND;
	model.io[reset_pin] = left_running ? 2 : 0;
	model.wanted[reset_pin] = left_running;
	model.input[int_pin] = true;                /* its line pulses for a report: high as seen */
	memcpy(cfg_found, model.cfg, sizeof(cfg_found));
	memcpy(io_found, model.io, sizeof(io_found));
	memset(device.reg, 0, sizeof(device.reg));
	memset(device.reg_b, 0, sizeof(device.reg_b));
	device.address_b = 0x62;
	device.read = chip_read;
	device.written = chip_written;
	page = EVENT_PAGE;
	page_hi_set = false;
	pages_set = commands = boots = reports_read = 0;
	needs_command = command_seen = false;
	silent = false;
	boot_ms = 0;
	has_flash = in_boot_loader = crc_stopped = crc_needs_stopping = crc_unstoppable = refuse_pages = false;
	id_asked = flag_written = false;
	busy_until = 0;
	command_len = 0;
	last_reg = 0;
	wrapped = false;
	memset(boot_status, 0, sizeof(boot_status));
	memset(window, 0, sizeof(window));
	memset(window_checksum, 0, sizeof(window_checksum));
	erases = programs = refusals = reads_of_flash = 0;
	file_shown = false;
	no_finger();
	chip_state();
	was_released = running;
	memset(&gic, 0, sizeof(gic));
	model.after_write = pins_written;
	device.absent = !running;
	lines();
	device.was_sda = device.was_scl = true;
}

/* every pin as the firmware left it (the reset's level too: nothing is held in reset by this driver) */
static void
pins_as_found(const char *when)
{
	CHECK(device.driven_high == 0, "%s: a line of the bus was driven high %u times", when, device.driven_high);
	CHECK(model.elsewhere == 0, "%s: %u accesses outside the pins' registers", when, model.elsewhere);
	CHECK(model.drove_wrong == 0, "%s: a pin was made an output before its level was said, %u times", when, model.drove_wrong);
	for (unsigned i = 0; i < PINS; i++) {
		if (model.cfg[i] != cfg_found[i] || (model.io[i] & 2) != (io_found[i] & 2)) {
			CHECK(false, "%s: gpio%u is %#x/%#x, was found %#x/%#x", when, i, model.cfg[i], model.io[i], cfg_found[i], io_found[i]);
		}
	}
}

/* nothing but the bus's two pins was written to */
static void
only_the_bus_touched(const char *when)
{
	for (unsigned i = 0; i < PINS; i++) {
		CHECK(pin_writes[i] == 0 || i == sda_pin || i == scl_pin, "%s: gpio%u was written %u times", when, i, pin_writes[i]);
	}
}

int nvt_test_debug_begin(void);
int nvt_test_debug_begin(void)
{
	if (getenv("NVT_TEST_DEBUG") != NULL) {
		fprintf(stderr, "nvt: begin called: leaving %d\n", (int)leaving);
	}
	return 0;
}

static void
start(const char *arguments)
{
	boot_args = arguments;
	hakios_nvt_init();
}

/* touchscreen=1 on the phone, until its reports are read */
static void
ready_on(const char *name, const char *arguments)
{
	phone(name, false);
	start(arguments);
	WAIT_FOR(logged("touch screen ready") || logged("touch screen unavailable"), 10000);
	CHECK(logged("touch screen ready"), "the chip brought up: %s", log_text);
}

static void
ready(void)
{
	ready_on("phone-nvt", "touchscreen=1");
}

/* until the driver has read the chip's report as it is now, twice */
static void
taken(void)
{
	unsigned before = reports_read;

	WAIT_FOR(reports_read >= before + 2, 3000);
	CHECK(reports_read >= before + 2, "the driver goes on reading reports: %u since: %s", reports_read - before, log_text);
	usleep(2000);                           /* (and has made of the last what it makes of it) */
}

static unsigned
scaled(unsigned raw, unsigned most)
{
	return raw * 65535 / most;
}

/* the post numbered n (from 0) is that one */
static void
post_is(unsigned n, uint32_t type, uint32_t finger, uint32_t x, uint32_t y)
{
	struct post p = { 0 };
	unsigned count;

	pthread_mutex_lock(&post_lock);
	count = posts;
	if (n < count && n < 512) {
		p = posted[n];
	}
	pthread_mutex_unlock(&post_lock);
	CHECK(n < count, "post %u (type %u finger %u at %u, %u) was not made: %u posts", n, type, finger, x, y, count);
	if (n < count) {
		CHECK(p.type == type && p.finger == finger && p.x == x && p.y == y, "post %u is type %u finger %u at %u, %u, not type %u "
		    "finger %u at %u, %u", n, p.type, p.finger, p.x, p.y, type, finger, x, y);
	}
}

/* the first post of that type and finger at or after `from'; -1: none */
static int
post_of_type(uint32_t type, uint32_t finger, unsigned from)
{
	int found = -1;

	pthread_mutex_lock(&post_lock);
	for (unsigned i = from; i < posts && i < 512 && found < 0; i++) {
		if (posted[i].type == type && posted[i].finger == finger) {
			found = (int)i;
		}
	}
	pthread_mutex_unlock(&post_lock);
	return found;
}

static void
quiesce(void)
{
	void (*volatile put_away)(void) = hakios_nvt_quiesce;

	CHECK(put_away != NULL, "the driver has nothing for the run's end (no hakios_nvt_quiesce())");
	if (put_away != NULL) {
		in_quiesce = true;
		put_away();
		in_quiesce = false;
	}
}

/* ---- scenarios: a report into fingers (nvt_report.h) ------------------------------------------------------------------ */

static void
report_frame(void)
{
	uint8_t data[NVT_FRAME_BYTES];

	CHECK(NVT_FRAME_BYTES == 65 && NVT_FRAME_CHECKSUM == 64 && NVT_SLOT_BYTES == 6, "a frame as the mainline port's driver reads it: %u bytes, the checksum at %u, records of %u",
	    NVT_FRAME_BYTES, NVT_FRAME_CHECKSUM, NVT_SLOT_BYTES);
	memset(data, 0, sizeof(data));
	CHECK(nvt_frame_whole(data), "all zeros sum to nothing: whole");
	memset(data, 0xff, sizeof(data));
	CHECK(!nvt_frame_whole(data) && !nvt_frame_esd(data), "all ones: not whole, and not the ESD check's frame");
	memcpy(data, chip_record, sizeof(chip_record));
	data[6] = 0x09; data[7] = 0x12; data[8] = 0x45; data[9] = 0x36; data[10] = 0x20; data[11] = 0x10;
	{
		uint8_t sum = 0;

		for (unsigned i = 0; i < NVT_FRAME_CHECKSUM; i++) {
			sum = (uint8_t)(sum + data[i]);
		}
		data[NVT_FRAME_CHECKSUM] = (uint8_t)-sum;
	}
	CHECK(nvt_frame_whole(data), "the tablet's chip's own record and one finger's, with the negated sum: whole");
	data[NVT_FRAME_CHECKSUM] ^= 1;
	CHECK(!nvt_frame_whole(data), "a byte of the checksum turned: not whole");
	memset(data, NVT_ESD_MARKER, NVT_SLOT_BYTES);
	CHECK(nvt_frame_esd(data), "six markers begin the ESD check's frame");
}

/* the frame's checksum written behind its 64 bytes */
static void
checksum_behind(uint8_t *data)
{
	uint8_t sum = 0;

	for (unsigned i = 0; i < NVT_FRAME_CHECKSUM; i++) {
		sum = (uint8_t)(sum + data[i]);
	}
	data[NVT_FRAME_CHECKSUM] = (uint8_t)-sum;
}

static void
report_decode(void)
{
	struct nvt_frame f = { 0 };
	uint8_t data[NVT_FRAME_BYTES];
	/* the tablet's chip's own record, then finger 1 landed at 0x123, 0x456; finger 2 moves at 1599, 2559; finger 3 lifted at 0, 0;
	 * no record in the places after; the checksum at 64, written by checksum_behind() */
	const uint8_t report[NVT_FRAME_BYTES - 1] = {
		0x00, 0x03, 0x65, 0x23, 0x17, 0x20,
		0x09, 0x12, 0x45, 0x36, 0x20, 0x10,
		0x12, 0x63, 0x9f, 0xff, 0x20, 0x10,
		0x1b, 0x00, 0x00, 0x00, 0x00, 0x00,
		[24 ... 63] = 0xff,
	};
	struct nvt_fw_info fw;
	const uint8_t info[11] = { 248, (uint8_t)~248, 32, 50, 0x06, 0x40, 0x0a, 0x00, 14, 10, 0 };     /* as the tablet's chip gave them */
	bool whole;

	memset(data, 0, sizeof(data));
	memcpy(data, report, sizeof(report));
	CHECK(!nvt_decode(data, sizeof(data), 10, 1599, 2559, &f, &whole) && !whole, "with its checksum left at zero: not a report, as the mainline port's driver drops it");
	checksum_behind(data);
	CHECK(nvt_decode(data, sizeof(data), 10, 1599, 2559, &f, &whole) && whole, "a report of three fingers, its checksum whole");
	CHECK(f.event[0] == NVT_EVENT_DOWN && f.x[0] == 0x123 && f.y[0] == 0x456, "finger 1: event %u at %u, %u", f.event[0], f.x[0], f.y[0]);
	CHECK(f.event[1] == NVT_EVENT_MOVE && f.x[1] == 1599 && f.y[1] == 2559, "finger 2: event %u at %u, %u", f.event[1], f.x[1], f.y[1]);
	CHECK(f.event[2] == NVT_EVENT_UP && f.event[3] == 0, "finger 3 lifted, finger 4 not in the report");
	data[NVT_FRAME_CHECKSUM] ^= 1;
	CHECK(!nvt_decode(data, sizeof(data), 10, 1599, 2559, &f, &whole) && f.event[0] == NVT_EVENT_DOWN, "a byte of the checksum turned: not a report, the frame as it was");
	memset(data, 0, sizeof(data));
	CHECK(nvt_decode(data, sizeof(data), 10, 1599, 2559, &f, &whole) && whole && f.event[0] == 0, "all zeros: a report of nobody, taken as one");
	memcpy(data, chip_record, sizeof(chip_record));
	memset(data + 6, 0xff, 58);
	CHECK(!nvt_decode(data, sizeof(data), 10, 1599, 2559, &f, &whole), "the chip's own record and no finger's, without its checksum: not a report (the frame the chip's start left)");
	checksum_behind(data);
	CHECK(nvt_decode(data, sizeof(data), 10, 1599, 2559, &f, &whole) && f.event[0] == 0, "... and with it: a report of nobody");
	memset(data, 0xff, sizeof(data));
	f.event[0] = NVT_EVENT_DOWN;
	CHECK(!nvt_decode(data, sizeof(data), 10, 1599, 2559, &f, &whole) && f.event[0] == NVT_EVENT_DOWN, "all ones: not a report, the frame as it was");
	/* the Alldocube U880's own frame of no finger (run 99 of 2026-12-06): every record 0xff and the checksum of them: a report of
	 * nobody, as the mainline port's driver takes it */
	memset(data, 0xff, NVT_FRAME_BYTES);
	data[NVT_FRAME_CHECKSUM] = 0x40;
	CHECK(nvt_frame_whole(data) && nvt_decode(data, sizeof(data), 10, 1599, 2559, &f, &whole) && whole && f.event[0] == 0,
	    "all records 0xff with their checksum: a report of nobody");
	memset(data, NVT_ESD_MARKER, sizeof(data));
	CHECK(!nvt_decode(data, sizeof(data), 10, 1599, 2559, &f, &whole) && !nvt_frame_whole(data), "the ESD check's frame: not a report");
	memset(data, 0xff, sizeof(data));
	memcpy(data, chip_record, sizeof(chip_record));
	data[6] = 0x09; data[7] = 0x12; data[8] = 0x45; data[9] = 0x37; data[10] = data[11] = 0;   /* x 0x123, y 0x457: past the panel's 0x456 */
	checksum_behind(data);
	CHECK(nvt_decode(data, sizeof(data), 10, 0x123, 0x456, &f, &whole) && f.event[0] == 0, "a finger off the panel is nobody's: a report of nobody");
	CHECK(!nvt_decode(data, sizeof(data), 11, 1599, 2559, &f, &whole), "a chip of eleven fingers: not of the family");
	CHECK(!nvt_decode(data, 60, 10, 1599, 2559, &f, &whole), "sixty bytes: not a frame");
	data[6] = 0x0d;                                                        /* number 1, event 5: one the chip does not give */
	checksum_behind(data);
	CHECK(nvt_decode(data, sizeof(data), 10, 1599, 2559, &f, &whole) && f.event[0] == 0, "an event the chip does not give: nobody's");
	data[6] = 0x11;                                                        /* number 2, landed, in the first finger's place */
	checksum_behind(data);
	CHECK(nvt_decode(data, sizeof(data), 10, 1599, 2559, &f, &whole) && f.event[0] == 0 && f.event[1] == NVT_EVENT_DOWN, "a finger is known by its number, not its place");
	data[6] = 0x11; data[12] = 0x09; data[13] = 0x63; data[14] = 0x9f; data[15] = 0xff;
	checksum_behind(data);
	CHECK(nvt_decode(data, sizeof(data), 10, 1599, 2559, &f, &whole) && f.event[0] == NVT_EVENT_DOWN && f.x[0] == 1599 && f.event[1] == NVT_EVENT_DOWN,
	    "the records come in any order: finger 1 in the second place, finger 2 in the first");
	data[12] = 0x29;                                                       /* number 5 of a chip that has four */
	checksum_behind(data);
	CHECK(nvt_decode(data, sizeof(data), 4, 1599, 2559, &f, &whole) && f.event[4] == 0, "a finger the chip does not have: nobody's");
	CHECK(nvt_fw_info_whole(info), "the firmware's information whole");
	fw = nvt_fw_info_decode(info);
	CHECK(fw.version == 248 && fw.x_num == 32 && fw.y_num == 50 && fw.width == 1600 && fw.height == 2560 && fw.buttons == 0 &&
	    fw.points == 10, "the firmware's information: version %u, %u x %u, %u buttons, %u points", fw.version, fw.width, fw.height,
	    fw.buttons, fw.points);
	{
		uint8_t broken[11];

		memcpy(broken, info, sizeof(broken));
		broken[1] = 0x00;
		CHECK(!nvt_fw_info_whole(broken), "the information with its complement lost: not whole");
	}
	CHECK(nvt_reset_state_said(0xa0) && nvt_reset_state_said(0xaf) && !nvt_reset_state_said(0x55) && !nvt_reset_state_said(0x00), "a reset state is 0xA0 to 0xAF");
	CHECK(!nvt_reset_state_ready(0xa1) && nvt_reset_state_ready(0xa2) && nvt_reset_state_ready(0xa3), "ready from the baseline made");
}

/* ---- scenarios: the driver -------------------------------------------------------------------------------------------- */

/* without its boot argument, or with touchscreen=0: nothing */
static void
off_by_default(void)
{
	phone("phone-nvt", false);
	start("");
	start("touchscreen=0");
	usleep(50000);
	CHECK(model.writes == 0 && model.reads == 0 && mappings == 0 && !logged("nvt:"), "nothing touched, nothing said: %s", log_text);
	quiesce();
	CHECK(logged("nvt:") == false, "and nothing said at the run's end: %s", log_text);
}

/* touchscreen=-1: the event buffer and the reset state read as the chip was left, nothing written, the pins as found */
static void
look_only(void)
{
	phone("phone-nvt", true);
	start("touchscreen=-1");
	WAIT_FOR(logged("nothing powered, configured or written"), 5000);
	CHECK(logged("nvt: touchscreen=-1: looking only"), "said: %s", log_text);
	CHECK(logged("the chip answers at 0x01: the event buffer's first bytes 00 03 65 23 17 20 00"), "the event buffer read: the chip's own record, as the tablet's gives it: %s",
	    log_text);
	CHECK(logged("the reset state 0x"), "the reset state read: %s", log_text);
	CHECK(pages_set == 0 && commands == 0, "nothing written: %u pages, %u commands", pages_set, commands);
	only_the_bus_touched("a look");
	pins_as_found("a look");
	quiesce();
	CHECK(logged("at the run's end") == false, "nothing to put away at the run's end: %s", log_text);
}

/* a chip held in reset as found does not answer, and that is said */
static void
look_at_a_chip_in_reset(void)
{
	phone("phone-nvt", false);
	start("touchscreen=-1");
	WAIT_FOR(logged("nothing powered, configured or written"), 5000);
	CHECK(logged("the chip is held in reset as found (gpio128 drives low)"), "said: %s", log_text);
	CHECK(logged("nobody answers at 0x01:"), "and that nobody answers: %s", log_text);
	CHECK(logged("0x62") == false, "and the board's address, the reset command's, is not asked for a register: %s", log_text);
	pins_as_found("a look at a chip in reset");
}

/* touchscreen=1: the reset pin, the reset state, the page, the firmware's information, the project id, then the reports */
static void
brought_up(void)
{
	ready();
	CHECK(logged("nvt: step 2: the interrupt's pin an input, the chip held in reset"), "in order: %s", log_text);
	CHECK(logged("reset state 0xa") && logged("after the pin's reset"), "the reset state waited for: %s", log_text);
	CHECK(commands == 0, "no reset command on a chip that comes up from its pin: %u", commands);
	CHECK(pages_set >= 1, "the page written: %u times", pages_set);
	CHECK(logged("on the event buffer's page 0x11a00: version 248, x_num 32, y_num 50, 1600 x 2560, 0 buttons, 10 touch points"),
	    "the firmware's information: %s", log_text);
	CHECK(logged("the chip's 1600 x 2560: the largest coordinates 1599 x 2559, as the board says"), "the chip's size and the board's: %s",
	    log_text);
	CHECK(logged("the project id 0x5236"), "the project id: %s", log_text);
	CHECK(logged("read at 0x01"), "read at the firmware's address: %s", log_text);
	CHECK((model.cfg[int_pin] & (1u << 9)) == 0 && (model.cfg[int_pin] & 3) == 3, "the interrupt's pin an input pulled up: %#x", model.cfg[int_pin]);
	CHECK(pin_high(reset_pin), "the reset let go");
	CHECK(posts == 0, "nothing posted with no finger: %u posts", posts);
	taken();
	quiesce();
	pins_as_found("the run's end");
}

/* a chip that comes up from its pin only to its IC reset: the reset command, written to the hardware address, finishes it */
static void
comes_up_with_the_command(void)
{
	phone("phone-nvt", false);
	needs_command = true;                   /* (after phone(), which sets the chip as it is) */
	start("touchscreen=1");
	WAIT_FOR(logged("touch screen ready") || logged("touch screen unavailable"), 10000);
	CHECK(logged("touch screen ready"), "brought up with the command: %s", log_text);
	CHECK(commands == 1 && logged("after the reset command"), "one reset command: %u, %s", commands, log_text);
	quiesce();
}

/* a chip that boots its firmware from its flash for 150 ms after its reset: asked until it answers (the U880's), then brought up */
static void
boots_late(void)
{
	phone("phone-nvt", false);
	boot_ms = 150;
	start("touchscreen=1");
	WAIT_FOR(logged("touch screen ready") || logged("touch screen unavailable"), 10000);
	CHECK(logged("touch screen ready"), "brought up: %s", log_text);
	CHECK(logged("the pin's reset: the chip answers at 0x01 after 1"), "asked until it answered, and said after how long: %s", log_text);
	CHECK(commands == 0, "no reset command on a chip that comes up from its pin: %u", commands);
	quiesce();
	pins_as_found("boots late");
}

/* a chip that answers nothing after its reset: said, and the pins as found */
static void
nobody_answers(void)
{
	phone("phone-nvt", false);
	silent = true;
	start("touchscreen=1 nvt_wait_ms=1000");     /* (the first wait is 20 s by default: the chip's boot; shorter here) */
	WAIT_FOR(logged("touch screen unavailable"), 20000);     /* (asked for after its reset, and after the two resets into its boot loader: seconds) */
	CHECK(logged("nvt: touch screen unavailable"), "said: %s", log_text);
	CHECK(logged("a reset with its interrupt's line driven low: nobody answers") && logged("a reset with its interrupt's line driven high: nobody answers"),
	    "asked after both ways into its boot loader: %s", log_text);
	pins_as_found("nobody answers");
	CHECK(posts == 0, "nothing posted: %u posts", posts);
}

/* nvt_steps=N: the bring-up stops after step N, the pins as found */
static void
stops_after_step_2(void)
{
	phone("phone-nvt", false);
	start("touchscreen=1 nvt_steps=2");
	WAIT_FOR(logged("stopping here"), 5000);
	CHECK(logged("nvt: stopping here (nvt_steps=2)") && !logged("step 3"), "stopped after step 2: %s", log_text);
	CHECK(reports_read == 0, "no report read");
	pins_as_found("stopped after step 2");
}

/* one finger: down, move and up, where the panel's points put them */
static void
one_finger_down_moves_up(void)
{
	const struct slot s1 = { 1, DOWN, 800, 1200 }, s2 = { 1, MOVE, 810, 1210 };

	ready();
	no_finger();
	taken();
	CHECK(posts == 0, "nothing posted with no finger down");
	chip_says(&s1, 1);
	WAIT_FOR(posts == 1, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(800, 1599), scaled(1200, 2559));
	chip_says(&s2, 1);
	WAIT_FOR(posts == 2, 3000);
	post_is(1, HAKIOS_TOUCH_MOVE, 0, scaled(810, 1599), scaled(1210, 2559));
	{
		const struct slot up = { 1, UP, 810, 1210 };

		chip_says(&up, 1);                   /* its own record lifts it, where it was last */
	}
	WAIT_FOR(posts == 3, 3000);
	post_is(2, HAKIOS_TOUCH_UP, 0, scaled(810, 1599), scaled(1210, 2559));
	usleep(20000);
	CHECK(posts == 3, "nothing more posted: %u posts", posts);
	/* and the mainline port's driver's other way: a report without the finger lifts it (INPUT_MT_DROP_UNUSED) */
	chip_says(&s1, 1);
	WAIT_FOR(posts == 4, 3000);
	post_is(3, HAKIOS_TOUCH_DOWN, 0, scaled(800, 1599), scaled(1200, 2559));
	no_finger();
	WAIT_FOR(posts == 5, 3000);
	post_is(4, HAKIOS_TOUCH_UP, 0, scaled(800, 1599), scaled(1200, 2559));
	usleep(20000);
	CHECK(posts == 5, "nothing more posted: %u posts", posts);
	quiesce();
	CHECK(posts_in_quiesce == 0, "nothing posted at the run's end");
	CHECK(logged("2 fingers lifted (1 by their records, 1 by reports without them), nvt_lift_ms 0; "), "counted: %s", log_text);
}

/* two fingers, the first lifted by its own record while the second moves: the one lifted, the other kept */
static void
two_fingers_one_dropped(void)
{
	const struct slot both[2] = { { 1, DOWN, 100, 200 }, { 2, DOWN, 1500, 2400 } };
	const struct slot one[2] = { { 1, UP, 100, 200 }, { 2, MOVE, 1490, 2390 } };
	const struct slot last[1] = { { 2, UP, 1490, 2390 } };

	ready();
	chip_says(both, 2);
	WAIT_FOR(posts == 2, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(100, 1599), scaled(200, 2559));
	post_is(1, HAKIOS_TOUCH_DOWN, 1, scaled(1500, 1599), scaled(2400, 2559));
	chip_says(one, 2);
	WAIT_FOR(posts == 4, 3000);
	CHECK(post_of_type(HAKIOS_TOUCH_UP, 0, 2) == 2 || post_of_type(HAKIOS_TOUCH_UP, 0, 2) == 3, "finger 0 lifted by its record: %s", log_text);
	CHECK(post_of_type(HAKIOS_TOUCH_MOVE, 1, 2) == 2 || post_of_type(HAKIOS_TOUCH_MOVE, 1, 2) == 3, "finger 1 moved: %s", log_text);
	usleep(30000);
	CHECK(posts == 4, "nothing more while the chip goes on telling of finger 1: %u posts", posts);
	no_finger();                             /* a report without finger 1: it is lifted (the mainline port's driver's INPUT_MT_DROP_UNUSED) */
	WAIT_FOR(posts == 5, 3000);
	post_is(4, HAKIOS_TOUCH_UP, 1, scaled(1490, 1599), scaled(2390, 2559));
	usleep(20000);
	CHECK(posts == 5, "nothing more posted: %u posts", posts);
	(void)last;
	quiesce();
	CHECK(logged("2 fingers lifted (1 by their records, 1 by reports without them), nvt_lift_ms 0; "), "counted: %s", log_text);
}

/* nothing pending for a while with a finger down: the buffer all ones (as the tablet's chip reads it), and the frame the chip's
 * start left without its checksum: nothing posted, the finger not lifted, the chip not reset -- then its record lifts it */
static void
nothing_is_due(void)
{
	const struct slot s = { 1, DOWN, 700, 1300 }, up = { 1, UP, 700, 1300 };

	unsigned pages;

	ready();
	pages = pages_set;
	frame_of_start();
	taken();
	usleep(30000);
	CHECK(posts == 0 && pages_set == pages, "the frame of the chip's start without its checksum: not a report, nothing posted, nothing written (%u posts)", posts);
	chip_says(&s, 1);
	WAIT_FOR(posts == 1, 3000);
	nothing_pending();
	usleep(400000);                          /* longer than the quarter second that lifted a finger, and than nothing else */
	CHECK(posts == 1 && !logged("lifted") && !logged("resets made for that before") && !logged("does not answer"),
	    "nothing pending for 400 ms with the finger down: it is down still, and nothing was said of trouble: %u posts, %s", posts, log_text);
	chip_says(&up, 1);
	WAIT_FOR(posts == 2, 3000);
	post_is(1, HAKIOS_TOUCH_UP, 0, scaled(700, 1599), scaled(1300, 2559));
	CHECK(pages_set == pages, "no page chosen again for it: %u pages set since the bring-up", pages_set - pages);
	quiesce();
}

/* the last place `text' was said in the log (strstr()'s last), or NULL */
static const char *
last_said(const char *text)
{
	const char *found = NULL, *at = log_text;

	while ((at = strstr(at, text)) != NULL) {
		found = at;
		at++;
	}
	return found;
}

/*
 * With a finger down the chip is read at the rise of its line, as the mainline port's driver reads it at its interrupt (runs 95
 * and 96 of 2026-12-06: a look every 14 ms read every move of a swipe on the Alldocube U880 and not one of its last records, the
 * ones saying the finger up): while the line is low and the safety's LINE_WAIT_US not gone by, nothing is read; when it rises,
 * at once -- the default's way, nvt_wait=2: its edge the pin controller's interrupt, waking the thread (line_interrupt()); with
 * nvt_wait=0 the same by spinning (the line_never_rises' and the trace's: as before). The looks around the last finger's up are
 * said (the trace), and the run's end counts them.
 */
static void
waits_for_the_rise(void)
{
	const struct slot s1 = { 1, DOWN, 800, 1200 }, s2 = { 1, MOVE, 810, 1210 }, up = { 1, UP, 810, 1210 };
	unsigned before;
	uint64_t t0;

	ready();
	i2c_gpio_half_us = 1;                   /* (the bus of the model's is quicker: a read is 1.2 ms, not 6) */
	chip_says(&s1, 1);
	WAIT_FOR(posts == 1, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(800, 1599), scaled(1200, 2559));
	line_to(false);                        /* the chip's line low: nothing pending */
	usleep(2000);                           /* (the read in progress is over by now, and the line is waited for) */
	before = reports_read;
	usleep(3000);
	CHECK(reports_read == before, "with the line low and a finger down nothing is read: %u reads in 3 ms", reports_read - before);
	chip_says(&s2, 1);
	line_to(true);                         /* the chip's line rises: a report is pending, read now */
	t0 = real_ns();
	for (int i = 0; posts < 2 && i < 600; i++) {
		usleep(100);
	}
	CHECK(posts == 2 && real_ns() - t0 < 6000000ull, "read at the rise: the move posted %llu us after it (%u posts)", (real_ns() - t0) / 1000, posts);
	post_is(1, HAKIOS_TOUCH_MOVE, 0, scaled(810, 1599), scaled(1210, 2559));
	line_to(false);
	usleep(2000);
	before = reports_read;
	usleep(3000);
	CHECK(reports_read == before, "the line low again: nothing read: %u reads in 3 ms", reports_read - before);
	chip_says(&up, 1);
	line_to(true);
	t0 = real_ns();
	for (int i = 0; posts < 3 && i < 600; i++) {
		usleep(100);
	}
	CHECK(posts == 3 && real_ns() - t0 < 6000000ull, "the finger's up record read at its rise: posted %llu us after it (%u posts)", (real_ns() - t0) / 1000,
	    posts);
	post_is(2, HAKIOS_TOUCH_UP, 0, scaled(810, 1599), scaled(1210, 2559));
	WAIT_FOR(logged("nvt:   --"), 2000);   /* (the looks are said after the look that posted it) */
	CHECK(logged("nvt: trace 1 of 3 (a record said the last finger up): the last ") && logged(" looks with a finger in them, the oldest first, then the last ") &&
	      logged(" looks of any kind, the newest last") && logged("its rise waited for") &&
	      logged("finger 0 moves at 810, 1210; the line high after it") && logged("finger 0 up at 810, 1210; the line high after it"),
	    "the looks around it said: %s", log_text);
	{
		/* the last line said is the up record's look, read at the rise: nothing came after it that is kept. (The trace is said line by
		 * line, the second group after "--": its last line is waited for, not the first to be read) */
		const char *last = NULL;

		for (int i = 0; i < 2000; i++) {
			last = last_said("nvt:   look ");
			if (last != NULL && strstr(last, "finger 0 up at 810, 1210") != NULL && strstr(last, "the line high, its rise waited for") != NULL) {
				break;
			}
			usleep(1000);
		}
		CHECK(last != NULL && strstr(last, "the line high, its rise waited for") != NULL && strstr(last, "finger 0 up at 810, 1210") != NULL,
		    "the newest look kept is the up record's, begun at the rise: %s", last != NULL ? last : "(none)");
	}
	quiesce();
	CHECK(logged("1 fingers lifted (1 by their records, 0 by reports without them), nvt_lift_ms 0; ") &&
	      logged(" after a wait in vain; the trace said 1 times"), "the run's end counts them: %s", log_text);
	CHECK(!logged("waited in vain"), "the line rose within the wait every time: %s", log_text);
}

/*
 * A chip whose line is never seen high (a look every LINE_WAIT_US and a read's time then, as slow as the sleep was): its records
 * are read all the same, the one saying the finger up too, and the trace says that the rise was waited for in vain.
 */
static void
line_never_rises(void)
{
	const struct slot s = { 1, DOWN, 700, 1300 }, up = { 1, UP, 700, 1300 };

	ready();
	i2c_gpio_half_us = 1;
	model.input[int_pin] = false;           /* its line is low for the run */
	chip_says(&s, 1);
	WAIT_FOR(posts == 1, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(700, 1599), scaled(1300, 2559));
	chip_says(&up, 1);
	WAIT_FOR(posts == 2, 200);
	post_is(1, HAKIOS_TOUCH_UP, 0, scaled(700, 1599), scaled(1300, 2559));
	WAIT_FOR(logged("nvt:   --"), 2000);
	CHECK(logged("nvt: trace 1 of 3 (a record said the last finger up)") && logged("waited in vain for its rise") &&
	      logged("finger 0 up at 700, 1300; the line low after it"), "said: %s", log_text);
	quiesce();
}

/*
 * A finger down and the chip saying nothing -- its buffer all ones, as the Alldocube U880's reads when nothing is pending -- for
 * TRACE_SILENT_US: the finger stays down (nvt_lift_ms=0), and what the chip gave before is said once (the trace); its record
 * up, when it comes, lifts it without a second trace.
 */
static void
quiet_once_said(void)
{
	const struct slot s = { 1, DOWN, 700, 1300 }, up = { 1, UP, 700, 1300 };

	ready();
	chip_says(&s, 1);
	WAIT_FOR(posts == 1, 3000);
	nothing_pending();
	WAIT_FOR(logged("nvt:   --"), 3000);
	CHECK(logged("nvt: trace 1 of 3 (nothing with a finger in it came while a finger was down)") && logged("finger 0 down at 700, 1300") &&
	      logged("nothing pending (all ones)"), "said once: %s", log_text);
	usleep(50000);
	CHECK(posts == 1 && !logged("nvt: trace 2 of 3"), "the finger is down still, and nothing said twice: %u posts", posts);
	chip_says(&up, 1);
	WAIT_FOR(posts == 2, 3000);
	post_is(1, HAKIOS_TOUCH_UP, 0, scaled(700, 1599), scaled(1300, 2559));
	usleep(20000);
	CHECK(!logged("nvt: trace 2 of 3"), "its record up lifts it without a second trace: %s", log_text);
	quiesce();
	CHECK(logged("1 fingers lifted (1 by their records, 0 by reports without them), nvt_lift_ms 0;") && logged(" the trace said 1 times"),
	    "counted: %s", log_text);
}

/*
 * nvt_latch=1: the pin's interrupt detector latches the rising edges of the chip's line, as mainline's card takes them (routed
 * nowhere: the enable is cleared), so that an edge the looks at the line never see -- one narrower than a look, or one that comes
 * while a report is read -- is not missed: the report is read at once. The line is low except for those pulses (line_pulse(): the
 * model's read of the pin held off across one). (Until 2026-12-17 the line stood high through this scenario, and what was read
 * "by the latch alone" was the edge of that rise left latched by the read at it -- the driver's own doing, not the chip's: the
 * status is cleared before a read at the line high since.) The detector is as it was found at the run's end. (With
 * nvt_wait=0, the line waited for spinning as before 2026-12-17; with 1 and 2 the latch is on whatever is given, and with 2 it is
 * routed: line_interrupt().)
 */
static void
edge_latched(void)
{
	const struct slot s = { 1, DOWN, 800, 1200 }, up = { 1, UP, 800, 1200 };

	phone("phone-nvt", false);
	model.input[int_pin] = false;           /* its line low: the chip pulses it for a report, and no look at the line sees one */
	model.intr_cfg[int_pin] = 0x1620;       /* as a chain before might leave it: enabled, level, its target */
	start("touchscreen=1 nvt_latch=1 nvt_wait=0");
	WAIT_FOR(logged("touch screen ready") || logged("touch screen unavailable"), 10000);
	CHECK(logged("touch screen ready"), "the chip brought up: %s", log_text);
	CHECK(logged("nvt: the interrupt's detector was 0x1620, is 0x1636: the rising edges of the chip's line are latched from here on, "
		     "routed nowhere"), "said: %s", log_text);
	CHECK(model.intr_cfg[int_pin] == 0x1636 && model.intr_status[int_pin] == 0, "the detector: 0x%x, its status %u (the rising edge, the "
	    "raw status, the enable cleared, the rest kept)", model.intr_cfg[int_pin], model.intr_status[int_pin]);
	/* the line's edge, never high at a look: up and down between two of the driver's looks at it; one a report, latched until the
	 * look that reads it (a periodic read before the first pulse finds the frame of the chip's start, not a report) */
	chip_says(&s, 1);
	line_pulse();
	WAIT_FOR(posts == 1, 3000);
	CHECK(posts == 1, "the first report read at its latched edge, with nobody down: %u posts", posts);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(800, 1599), scaled(1200, 2559));
	chip_says(&up, 1);
	line_pulse();
	WAIT_FOR(posts == 2, 3000);
	CHECK(posts == 2, "the up record read at its latched edge: %u posts", posts);
	post_is(1, HAKIOS_TOUCH_UP, 0, scaled(800, 1599), scaled(1200, 2559));
	WAIT_FOR(logged("its edge latched"), 2000);     /* (the looks are said after the look that posted it) */
	CHECK(logged("its edge latched") && logged("finger 0 up at 800, 1200; the line low after it"), "said: %s", log_text);
	quiesce();
	CHECK(logged("1 fingers lifted (1 by their records, 0 by reports without them), nvt_lift_ms 0; ") && logged("1 reads begun at the line's rise (2 seen by the latch alone)"),
	    "both reads at latched edges -- the first with nobody down, the second at the rise waited for --, counted: %s", log_text);
	CHECK(model.intr_cfg[int_pin] == 0x1620 && model.intr_status[int_pin] == 0, "the detector as found at the run's end: 0x%x, %u",
	    model.intr_cfg[int_pin], model.intr_status[int_pin]);
	pins_as_found("the latch");
}

/*
 * nvt_wait=2 (the default since 2026-12-17): the pin's detector latches the edges and routes them -- the pin controller's one
 * interrupt, taken as board/bt_wcn6750.c takes its own: level, masked in the handler, let in only while the thread waits --, and
 * the thread sleeps until one comes: a report is read at its edge, a pulse's as well as a rise held; nothing is read while the
 * line is low and no edge came, for the safety's 8 ms; the interrupt masked between the waits, and let go of at the run's end
 * with the detector as it was found.
 */
static void
line_as_interrupt(void)
{
	const struct slot s = { 1, DOWN, 800, 1200 }, move = { 1, MOVE, 810, 1210 }, up = { 1, UP, 810, 1210 };
	unsigned before;

	phone("phone-nvt", false);
	model.input[int_pin] = false;           /* the chip's line low: nothing to say */
	model.intr_cfg[int_pin] = 0x1620;       /* as a chain before might leave it: enabled, level, its target */
	start("touchscreen=1");
	WAIT_FOR(logged("touch screen ready") || logged("touch screen unavailable"), 10000);
	CHECK(logged("touch screen ready") && logged("the line an interrupt: the thread asleep until it rises (nvt_wait=2)"), "brought up: %s", log_text);
	CHECK(logged("nvt: the line's rising edges raise the pin controller's interrupt from here (the detector 0x1337, SPI 208, level): the thread "
		     "sleeps until one comes"), "said: %s", log_text);
	CHECK(gic.calls == 1 && gic.attached && model.intr_cfg[int_pin] == 0x1337 && model.intr_status[int_pin] == 0,
	    "the interrupt taken once, the detector routed to the processor: 0x%x", model.intr_cfg[int_pin]);
	i2c_gpio_half_us = 1;
	chip_says(&s, 1);
	line_to(true);                         /* the chip's line rises: an edge */
	WAIT_FOR(posts == 1, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(800, 1599), scaled(1200, 2559));
	line_to(false);                        /* the line low: nothing pending */
	usleep(2000);
	before = reports_read;
	usleep(3000);
	CHECK(reports_read == before, "with the line low and a finger down nothing is read: %u reads in 3 ms", reports_read - before);
	chip_says(&move, 1);
	line_to(true);
	WAIT_FOR(posts == 2, 300);
	CHECK(posts == 2, "the move read at its edge: %u posts", posts);
	post_is(1, HAKIOS_TOUCH_MOVE, 0, scaled(810, 1599), scaled(1210, 2559));
	line_to(false);
	usleep(2000);
	chip_says(&up, 1);
	line_pulse();                          /* a pulse: an edge no look at the line sees */
	WAIT_FOR(posts == 3, 300);
	CHECK(posts == 3, "the up record read at its edge, the line low again by then: %u posts", posts);
	post_is(2, HAKIOS_TOUCH_UP, 0, scaled(810, 1599), scaled(1210, 2559));
	CHECK(gic.count >= 1, "the interrupt taken at an edge made while the thread waited: %u times (an edge coming while it is masked, between two of its steps or in a read, is had by the step's look alone)", gic.count);
	WAIT_FOR(logged("nvt:   --"), 2000);
	CHECK(logged("its edge latched") && logged("finger 0 up at 810, 1210"), "the last look said: latched, the up record: %s", log_text);
	quiesce();
	CHECK(logged("1 fingers lifted (1 by their records, 0 by reports without them), nvt_lift_ms 0; ") && logged("the line's interrupt came ") &&
	      logged("times (0 of another pin's), ") && logged(" waits ended at an edge"), "the run's end counts them: %s", log_text);
	CHECK(!logged("waited in vain"), "every read at an edge: %s", log_text);
	CHECK(model.intr_cfg[int_pin] == 0x1620 && model.intr_status[int_pin] == 0 && !gic.attached, "the detector as found at the run's end, the "
	    "interrupt let go of: 0x%x", model.intr_cfg[int_pin]);
	pins_as_found("the interrupt");
}

/*
 * nvt_wait=1: asleep in steps of half a millisecond, the line and its latch looked at between, and no interrupt taken (a board
 * whose pin controller's cannot be had): a rise is read within a step, a pulse's edge too, the safety read after 8 ms.
 */
static void
steps_without_interrupt(void)
{
	const struct slot s = { 1, DOWN, 800, 1200 }, move = { 1, MOVE, 810, 1210 }, up = { 1, UP, 810, 1210 };

	phone("phone-nvt", false);
	model.input[int_pin] = false;
	model.intr_cfg[int_pin] = 0x1620;
	start("touchscreen=1 nvt_wait=1");
	WAIT_FOR(logged("touch screen ready") || logged("touch screen unavailable"), 10000);
	CHECK(logged("touch screen ready") && logged("the line looked at between sleeps of half a millisecond (nvt_wait=1)") && gic.calls == 0,
	    "brought up with no interrupt taken (%u takings): %s", gic.calls, log_text);
	CHECK(model.intr_cfg[int_pin] == 0x1636 && model.intr_status[int_pin] == 0, "the detector latches, routed nowhere: 0x%x", model.intr_cfg[int_pin]);
	i2c_gpio_half_us = 1;
	chip_says(&s, 1);
	line_to(true);
	WAIT_FOR(posts == 1, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(800, 1599), scaled(1200, 2559));
	line_to(false);
	usleep(2000);
	chip_says(&move, 1);
	line_to(true);
	WAIT_FOR(posts == 2, 300);
	CHECK(posts == 2, "the move read within a step of its edge: %u posts", posts);
	post_is(1, HAKIOS_TOUCH_MOVE, 0, scaled(810, 1599), scaled(1210, 2559));
	line_to(false);
	usleep(2000);
	chip_says(&up, 1);
	line_pulse();
	WAIT_FOR(posts == 3, 300);
	CHECK(posts == 3, "the up record read at its pulse: %u posts", posts);
	post_is(2, HAKIOS_TOUCH_UP, 0, scaled(810, 1599), scaled(1210, 2559));
	quiesce();
	CHECK(logged("the line's interrupt came 0 times (0 of another pin's)"), "counted: %s", log_text);
	CHECK(!gic.attached, "nothing let go of: the interrupt was never taken");
	pins_as_found("the steps");
}

/*
 * Another pin's detector left enabled with its status set, as a boot chain might: the pin controller's interrupt is asserted before
 * this pin's ever raises it. Taken all the same, it is found with nothing of this pin's four times in a row, and not slept on any
 * more: the thread sleeps in steps from there, and the chip is read as with nvt_wait=1.
 */
static void
another_pins_line(void)
{
	const struct slot s = { 1, DOWN, 800, 1200 }, up = { 1, UP, 800, 1200 };

	phone("phone-nvt", false);
	model.input[int_pin] = false;
	model.intr_cfg[int_pin] = 0x1620;
	model.intr_cfg[5] = 1;                  /* (some other pin's: enabled, its status set) */
	model.intr_status[5] = 1;
	start("touchscreen=1");
	WAIT_FOR(logged("touch screen ready") || logged("touch screen unavailable"), 10000);
	CHECK(logged("touch screen ready"), "brought up: %s", log_text);
	WAIT_FOR(logged("not slept on any more (another pin raised the pin controller's interrupt four times in a row)"), 3000);
	CHECK(logged("not slept on any more (another pin raised the pin controller's interrupt four times in a row): the thread sleeps in steps of 500 us instead") &&
	      gic.count >= 4, "said after four: %u came", gic.count);
	i2c_gpio_half_us = 1;
	chip_says(&s, 1);
	line_to(true);
	WAIT_FOR(posts == 1, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(800, 1599), scaled(1200, 2559));
	line_to(false);
	usleep(2000);
	chip_says(&up, 1);
	line_to(true);
	WAIT_FOR(posts == 2, 300);
	CHECK(posts == 2, "read in steps all the same: %u posts", posts);
	post_is(1, HAKIOS_TOUCH_UP, 0, scaled(800, 1599), scaled(1200, 2559));
	quiesce();
	CHECK(logged("the line's interrupt came ") && logged("times (") && !logged("times (0 of another pin's)"), "counted: %s", log_text);
	CHECK(!gic.attached && model.intr_cfg[int_pin] == 0x1620 && model.intr_status[int_pin] == 0, "let go of, the detector as found: 0x%x",
	    model.intr_cfg[int_pin]);
}

/*
 * nvt_irq_test=1: without a finger -- only the glass has one --, a window of looks in which the thread waits as with a finger down
 * and none is: every wait runs its 8 ms out (the driver's own clock), every look reads, and the window says how many looks, how much
 * reading and how much waiting, and that the line's interrupt never came (no edge was made).
 */
static void
irq_test_window(void)
{
	phone("phone-nvt", false);
	model.input[int_pin] = false;
	start("touchscreen=1 nvt_irq_test=1");
	WAIT_FOR(logged("nvt: nvt_irq_test=1: "), 15000);
	CHECK(logged("nvt: nvt_irq_test=1: 200 looks in ") && logged(" ms with the thread waiting as with a finger down and none down: the chip read for ") &&
	      logged(" ms (200 reads after a wait in vain), ") && logged(" ms waiting, 0 of the waits ended at an edge; the line's interrupt came 0 times in all, 0 of another pin's"),
	    "the window said: %s", log_text);
	quiesce();
	CHECK(logged("at the run's end: the line's interrupt came 0 times (0 of another pin's), 0 waits ended at an edge"), "counted: %s", log_text);
	CHECK(!gic.attached, "the interrupt let go of");
}

/*
 * How the Alldocube U880 says that no finger is down (run 99 of 2026-12-06): after a gesture's last record nothing more comes
 * for some looks -- the buffer all ones --, then a frame whose every record is 0xff with the checksum of them: a report of nobody,
 * which lifts the finger (the mainline port's driver's INPUT_MT_DROP_UNUSED). Not a record that says so: none ever came, in 400
 * and more reports of runs 95 to 98, which is why a finger stayed down then.
 */
static void
no_finger_frame_lifts(void)
{
	const struct slot s = { 1, DOWN, 800, 1200 };

	ready();
	chip_says(&s, 1);
	WAIT_FOR(posts == 1, 3000);
	nothing_pending();
	usleep(30000);                         /* what is read with nothing pending for a while: the finger stays */
	CHECK(posts == 1, "nothing pending: the finger is down still: %u posts", posts);
	pthread_mutex_lock(&post_lock);
	memset(event, 0xff, NVT_FRAME_BYTES);
	event[NVT_FRAME_CHECKSUM] = 0x40;
	pthread_mutex_unlock(&post_lock);
	WAIT_FOR(posts == 2, 3000);
	post_is(1, HAKIOS_TOUCH_UP, 0, scaled(800, 1599), scaled(1200, 2559));
	quiesce();
	CHECK(logged("1 fingers lifted (0 by their records, 1 by reports without them), nvt_lift_ms 0; "), "counted: %s", log_text);
}

/*
 * nvt_i2c_khz=400: the reports by the hand's fast way, as mainline's card for the Alldocube U880 runs this bus (400 kHz: at 100 kHz
 * it "could not keep up with ~350 IRQs/s x 60 bytes (clumped drags, lost taps)", and a report read in 7 ms was one the chip no longer
 * held): taken when the data line rises fast enough and the chip's information reads the same at it; a report then read in a
 * third of the slow way's time, its protocol whole (the model holds the hand to it).
 */
static void
fast_bus(void)
{
	const struct slot s = { 1, DOWN, 800, 1200 }, up = { 1, UP, 800, 1200 };

	ready_on("phone-nvt", "touchscreen=1 nvt_i2c_khz=400");
	CHECK(logged("nvt: the data line, let go, reads high at its first read (a read of the pin takes") &&
	      logged("nvt: THE BUS RUNS AT 400 kHz FROM HERE ON (nvt_i2c_khz=400; mainline's card for this tablet runs it at 400): the "
		 "chip's information read the same, 12 bytes in "), "said: %s", log_text);
	chip_says(&s, 1);
	WAIT_FOR(posts == 1, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(800, 1599), scaled(1200, 2559));
	chip_says(&up, 1);
	WAIT_FOR(posts == 2, 3000);
	post_is(1, HAKIOS_TOUCH_UP, 0, scaled(800, 1599), scaled(1200, 2559));
	WAIT_FOR(logged("nvt:   --"), 2000);
	{
		const char *look = last_said("nvt:   look ");
		unsigned read_us = 0;

		CHECK(look != NULL && sscanf(look, "nvt:   look %*llu us after the one before it, the line %*[^,],%*[^,], read in %u us", &read_us) == 1 &&
		      look != NULL && strstr(look, "finger 0 up at 800, 1200") != NULL,
		    "the last look kept is the up record's, with its read's time: %s", look != NULL ? look : "(none)");
		CHECK(read_us < 4500, "a report read by the fast way in %u us (the slow way's is 7000 on the tablet)", read_us);
	}
	quiesce();
	CHECK(logged(" of the reports with their checksum whole"), "counted: %s", log_text);
}

/*
 * nvt_lift_ms=N: with a finger down and no report with a finger in it for N ms, every finger is said up where it was -- not the
 * mainline port's driver's way, a way to the home screen while the records saying a finger up are not read. A finger the chip
 * keeps telling of stays down.
 */
static void
lift_ms_says_up(void)
{
	const struct slot s = { 1, DOWN, 700, 1300 }, moved = { 1, MOVE, 710, 1310 };

	ready_on("phone-nvt", "touchscreen=1 nvt_lift_ms=100");
	chip_says(&s, 1);
	WAIT_FOR(posts == 1, 3000);
	chip_says(&moved, 1);
	WAIT_FOR(posts == 2, 3000);
	usleep(150000);                         /* longer than nvt_lift_ms: the chip keeps telling of the finger (the same record, read at every look) */
	CHECK(posts == 2, "a finger the chip keeps telling of is not said up: %u posts", posts);
	nothing_pending();                      /* the chip says nothing more of it */
	WAIT_FOR(posts == 3, 2000);
	post_is(2, HAKIOS_TOUCH_UP, 0, scaled(710, 1599), scaled(1310, 2559));
	WAIT_FOR(logged("nvt:   --"), 2000);
	CHECK(logged("nvt: no report with a finger in it for 1") && logged(" ms with a finger down (nvt_lift_ms=100): every finger up, where it was"),
	    "said: %s", log_text);
	CHECK(logged("nvt: trace 1 of 3 (nvt_lift_ms said the fingers up)") && logged("finger 0 moves at 710, 1310"), "the looks said: %s", log_text);
	quiesce();
	CHECK(logged("0 fingers lifted (0 by their records, 0 by reports without them), nvt_lift_ms 1;"), "counted: %s", log_text);
}

/* the trace is said three times a run at most: the fourth gesture's end is not said, and that is said */
static void
trace_thrice(void)
{
	const struct slot s = { 1, DOWN, 700, 1300 }, up = { 1, UP, 700, 1300 };

	ready();
	for (unsigned g = 0; g < 4; g++) {
		chip_says(&s, 1);
		WAIT_FOR(posts == 2 * g + 1, 3000);
		chip_says(&up, 1);
		WAIT_FOR(posts == 2 * g + 2, 3000);
	}
	CHECK(posts == 8, "four gestures: %u posts", posts);
	WAIT_FOR(logged("nvt: the trace: no more of it said in this run"), 2000);
	CHECK(logged("nvt: trace 1 of 3 (a record said the last finger up)") && logged("nvt: trace 2 of 3 (a record said the last finger up)") &&
	      logged("nvt: trace 3 of 3 (a record said the last finger up)") && logged("nvt: the trace: no more of it said in this run"), "said: %s", log_text);
	quiesce();
	CHECK(logged("the trace said 4 times"), "counted: %s", log_text);
}

/* the touches mirrored both ways: touch_flip=3 */
static void
mirrored(void)
{
	const struct slot s = { 1, DOWN, 800, 1200 };

	ready_on("phone-nvt", "touchscreen=1 touch_flip=3");
	chip_says(&s, 1);
	WAIT_FOR(posts == 1, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, 65535 - scaled(800, 1599), 65535 - scaled(1200, 2559));
	quiesce();
}

/* the chip's firmware says a size other than the board's: the chip's largest coordinates are what its reports are scaled by */
static void
chip_says_another_size(void)
{
	const struct slot s = { 1, DOWN, 500, 1000 };

	fw_width = 1000;
	fw_height = 2000;
	ready();
	CHECK(logged("the board says 1599 x 2559: the chip's own, 999 x 1999 of 1000 x 2000, are what its reports are scaled by"), "said: %s",
	    log_text);
	chip_says(&s, 1);
	WAIT_FOR(posts == 1, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(500, 999), scaled(1000, 1999));
	quiesce();
}

/* a size no report could hold (4096: its coordinates are 12 bits): not taken; the board's stand */
static void
chip_says_no_size(void)
{
	const struct slot s = { 1, DOWN, 500, 1000 };

	fw_width = 0x1000;                      /* 4096: the largest coordinate would be 4095 + 1 */
	fw_height = 2560;
	ready();
	CHECK(logged("the chip's 4096 x 2560 is no size a report can hold (its coordinates are 12 bits): the board's 1599 x 2559 stand"),
	    "said: %s", log_text);
	chip_says(&s, 1);
	WAIT_FOR(posts == 1, 3000);
	post_is(0, HAKIOS_TOUCH_DOWN, 0, scaled(500, 1599), scaled(1000, 2559));
	quiesce();
}

/* a report of all ones (a bus nobody pulls) is not believed: nothing posted, and the fingers are lifted by the silence */
static void
reports_not_believed(void)
{
	const struct slot s = { 1, DOWN, 10, 20 };

	ready();
	fake_delay_divisor = 1;                 /* (real time from here: the lift at 250 ms is to come before the 125 looks) */
	chip_says(&s, 1);
	WAIT_FOR(posts == 1, 3000);
	silent = true;                          /* it does not acknowledge: the reads fail */
	WAIT_FOR(logged("nothing believable for") || logged("looks in a row without a report"), 30000);
	CHECK(logged("nothing believable for") && posts == 2, "the finger lifted after the silence, and nothing else posted: %u posts, %s", posts, log_text);
	usleep(2000);
	silent = false;
	quiesce();
}

/* the run's end while a finger is down: no more reads, nothing posted, the pins as found */
static void
run_ends_while_polling(void)
{
	const struct slot s = { 1, DOWN, 10, 20 };
	unsigned starts;

	ready();
	chip_says(&s, 1);
	WAIT_FOR(posts == 1, 3000);
	quiesce();
	starts = device.starts;
	CHECK(logged("nvt: at the run's end:") && logged("nvt: the pins as found"), "said: %s", log_text);
	CHECK(posts_in_quiesce == 0 && posts == 1, "nothing posted from the run's end: %u posts", posts);
	pins_as_found("the run's end");
	usleep(60000);
	CHECK(device.starts == starts && posts == 1, "and no transfer after it: %u more", device.starts - starts);
}

/* ---- scenarios: the firmware and its boot loader ------------------------------------------------------------------------ */

/* the file's rules (nvt_report.h): the size to write, the checksums */
static void
firmware_file_rules(void)
{
	uint8_t bytes[6 * NVT_SECTOR_BYTES];
	const uint8_t ten[4] = { 1, 2, 3, 4 };

	file_made();
	CHECK(file_size == 3 * NVT_SECTOR_BYTES && nvt_fw_write_size(file, file_size) == file_size, "three blocks, all of it to write: %u",
	      nvt_fw_write_size(file, file_size));
	CHECK(file[file_size - NVT_SECTOR_BYTES] == 0xf8 && file[file_size - NVT_SECTOR_BYTES + 1] == 0x07, "its last block begins with a version and its complement");
	memset(bytes, 0, sizeof(bytes));
	CHECK(nvt_fw_write_size(bytes, 2 * NVT_SECTOR_BYTES) == 0 && nvt_fw_write_size(bytes, sizeof(bytes)) == 0,
	    "no block ending in NVT: nothing to write; nor one before the third");
	memcpy(bytes + 5 * NVT_SECTOR_BYTES - 3, "NVT", 3);
	CHECK(nvt_fw_write_size(bytes, sizeof(bytes)) == 5 * NVT_SECTOR_BYTES, "padding after the firmware's end is not written");
	CHECK(nvt_chunk_checksum(0, 4, ten) == (uint16_t)-(0 + 0 + 3 + 10), "a chunk's checksum, the operands' and the bytes' negated sum: 0x%04x",
	      nvt_chunk_checksum(0, 4, ten));
	{
		/* a whole chunk of zeros: its sum is nought, so the checksum is the negated operands alone */
		static const uint8_t zeros[NVT_CHUNK_BYTES];

		CHECK(nvt_chunk_checksum(2, NVT_CHUNK_BYTES, zeros) == (uint16_t)-(2 + 0xff + 0xff), "a whole chunk's: 0x%04x",
		      nvt_chunk_checksum(2, NVT_CHUNK_BYTES, zeros));
	}
	{
		/* a page of 256 bytes whose first four are 1, 2, 3, 4: the address's three bytes, the count less one, and the bytes */
		static uint8_t page[NVT_PAGE_BYTES] = { 1, 2, 3, 4 };

		CHECK(nvt_page_checksum(0x123456, NVT_PAGE_BYTES, page) == (uint8_t)-(0x12 + 0x34 + 0x56 + 0xff + 10), "a page's checksum byte: 0x%02x",
		      nvt_page_checksum(0x123456, NVT_PAGE_BYTES, page));
	}
	/* the Alldocube U880's own file, as Android's log has the chip say of its first 64 KB (RD_Filechksum[0], 2026-12-03): the rule
	 * gives it of that chunk's bytes (their sum 0x5F5D) with their number and their count */
	CHECK((uint16_t)-(0 + 0xff + 0xff + 0x5f5d) == 0x9ea5, "the rule gives the chip's 0x9EA5 for the tablet's file's first chunk");
}

/* a chip that boots, its flash as `how' says and the file in the image (unless `no_file'): brought up, or said why not */
static void
firmware_phone(const char *arguments, const char *how, bool no_file)
{
	phone("phone-nvt", false);
	file_shown = !no_file;
	flash_set(how);
	i2c_gpio_half_us = 1;                   /* (the bus of the model's is quicker: the download is a thousand transfers) */
	start(arguments);
	WAIT_FOR(logged("touch screen ready") || logged("touch screen unavailable"), 60000);
}

/* nvt_fw=1, its flash holding the file's firmware: asked in its boot loader (the id, the checksum), nothing written, reset back */
static void
firmware_kept(void)
{
	firmware_phone("touchscreen=1 nvt_fw=1", "file", false);
	CHECK(logged("touch screen ready"), "brought up: %s", log_text);
	CHECK(logged("the firmware fw/novatek_ts_fw_u880.bin: 12288 bytes, 12288 to write; its last block begins f8 07"), "the file: %s", log_text);
	CHECK(!logged("the chip's id"), "the id not asked on the way to the checksums (its driver's probe asks it, its checksum check does not): %s", log_text);
	CHECK(logged("the chip's checksum of its firmware's chunk 0 (12288 bytes): 0x") && !logged("not the file's"), "the checksum asked, and the file's: %s", log_text);
	CHECK(logged("the chip's flash holds the file's firmware (12288 bytes): nothing written"), "nothing written: %s", log_text);
	CHECK(erases == 0 && programs == 0 && refusals == 0 && reads_of_flash == 1, "nothing erased or written: %u sectors, %u pages, %u refused, %u reads",
	      erases, programs, refusals, reads_of_flash);
	CHECK(!logged("step 4 again"), "the information not read again: %s", log_text);
	CHECK(commands == 1 && boots == 2 && logged("reset state 0x") && logged("after the reset command"), "reset out of its boot loader by the command, and its state waited for: %u commands, %u boots, %s",
	      commands, boots, log_text);
	taken();
	CHECK(posts == 0, "nothing posted with no finger: %u posts", posts);
	quiesce();
	pins_as_found("the run's end");
}

/* nvt_fw=3: the chip's id asked as its driver's probe asks it -- the idle, the CRC flag, 0x35, the zeros, the id -- and
 * nothing of its flash, the chip reset out of its boot loader, ready as it boots */
static void
firmware_id_only(void)
{
	firmware_phone("touchscreen=1 nvt_fw=3", "other", false);
	CHECK(logged("touch screen ready"), "brought up: %s", log_text);
	CHECK(logged("the chip's id: 14 ff 00 23 65 03 (NT36523)"), "the chip's id, read in its boot loader: %s", log_text);
	CHECK(reads_of_flash == 0 && erases == 0 && programs == 0 && !logged("checksum"), "nothing of its flash asked or written: %u reads, %u sectors, %u pages, %s",
	      reads_of_flash, erases, programs, log_text);
	CHECK(commands == 1 && boots == 2 && logged("reset state 0x") && logged("after the reset command"), "one reset command out of its boot loader, the state waited for: %u, %u, %s",
	      commands, boots, log_text);
	CHECK(!logged("step 4 again"), "the information not read again: %s", log_text);
	taken();
	quiesce();
	pins_as_found("the run's end");
}

/* nvt_fw=4: its checksums asked (the chip holding another firmware), then, reset, its id asked: nothing written, whatever
 * the checksums said, and the chip ready as it boots */
static void
firmware_asked_only(void)
{
	firmware_phone("touchscreen=1 nvt_fw=4", "other", false);
	CHECK(logged("touch screen ready"), "brought up: %s", log_text);
	CHECK(logged("nvt_fw=4: nothing written") && logged("holds another firmware") == false, "said, and not taken for a write: %s", log_text);
	CHECK(logged("the chip's checksum of its firmware's chunk 0 (12288 bytes): 0x") && logged("not the file's"), "the checksum asked, and found other: %s", log_text);
	CHECK(logged("the chip's id: 14 ff 00 23 65 03 (NT36523)"), "then the id, read in its boot loader: %s", log_text);
	CHECK(erases == 0 && programs == 0 && reads_of_flash == 1, "nothing erased or written: %u sectors, %u pages, %u reads", erases, programs, reads_of_flash);
	CHECK(commands == 2 && boots == 3 && logged("after the id"), "reset out of its boot loader twice: %u commands, %u boots, %s", commands, boots, log_text);
	CHECK(!logged("step 4 again"), "the information not read again: %s", log_text);
	taken();
	CHECK(posts == 0, "nothing posted with no finger: %u posts", posts);
	quiesce();
	pins_as_found("the run's end");
}

/* nvt_fw=1, its flash holding another firmware: erased, written, verified, reset, ready; the model's flash the file's */
static void
firmware_written(void)
{
	firmware_phone("touchscreen=1 nvt_fw=1", "other", false);
	CHECK(logged("touch screen ready"), "brought up: %s", log_text);
	CHECK(logged("the chip's flash holds another firmware than the file's: the file's is written"), "said: %s", log_text);
	CHECK(logged("3 sectors erased in") && logged("48 pages written in") && logged("the file's 12288 bytes written in"), "the erasure and the writing said: %s", log_text);
	CHECK(erases == 3 && programs == 48 && refusals == 0 && reads_of_flash == 2, "three sectors, 48 pages, nothing refused, two reads (the check's, the verification's): %u, %u, %u, %u",
	      erases, programs, refusals, reads_of_flash);
	CHECK(memcmp(flash, file, file_size) == 0, "the model's flash is the file's, byte for byte");
	CHECK(logged("step 4 again, after the firmware") && logged("on the event buffer's page 0x11a00: version 248"), "the information read again after it: %s", log_text);
	CHECK(commands == 1 && boots == 2, "one reset command, two boots: %u, %u", commands, boots);
	taken();
	quiesce();
	pins_as_found("the run's end");
}

/* its flash blank: what it boots says no whole firmware; the file's written, and the information reads whole after */
static void
firmware_blank(void)
{
	firmware_phone("touchscreen=1 nvt_fw=1", "blank", false);
	CHECK(logged("the firmware's information reads whole on none of the pages"), "before: %s", log_text);
	CHECK(logged("touch screen ready") && logged("48 pages written in") && logged("version 248"), "brought up with the file's firmware: %s", log_text);
	CHECK(erases == 3 && programs == 48 && memcmp(flash, file, file_size) == 0, "written: %u sectors, %u pages", erases, programs);
	quiesce();
}

/* nvt_fw=2: written whatever the chip holds */
static void
firmware_forced(void)
{
	firmware_phone("touchscreen=1 nvt_fw=2", "file", false);
	CHECK(logged("touch screen ready") && logged("48 pages written in") && erases == 3 && programs == 48, "written although it held the file's: %s", log_text);
	CHECK(!logged("nothing written"), "and not said to be kept: %s", log_text);
	quiesce();
}

/* nvt_fw=1 with no file in the image: said, the chip taken as it boots, nothing of its flash touched */
static void
firmware_no_file(void)
{
	firmware_phone("touchscreen=1 nvt_fw=1", "other", true);
	CHECK(logged("touch screen ready") && logged("no fw/novatek_ts_fw_u880.bin in the small image: the chip is taken as it boots"), "brought up as it boots: %s", log_text);
	CHECK(file_looks == 1 && erases == 0 && programs == 0 && reads_of_flash == 0 && commands == 0, "the image looked at once, the flash not: %u, %u, %u, %u, %u",
	      file_looks, erases, programs, reads_of_flash, commands);
	quiesce();
}

/* a boot loader that refuses every page: said at the first, the chip reset out of its boot loader all the same, unavailable */
static void
firmware_refused(void)
{
	phone("phone-nvt", false);
	file_shown = true;
	flash_set("other");
	refuse_pages = true;
	i2c_gpio_half_us = 1;
	start("touchscreen=1 nvt_fw=1");
	WAIT_FOR(logged("touch screen unavailable"), 60000);
	CHECK(logged("nvt: touch screen unavailable") && logged("the boot loader refuses after a page's programming (0xea)"), "said: %s", log_text);
	CHECK(logged("the page at 0x000000 (1 of 48) not programmed: checksum"), "the page named, with its checksum: %s", log_text);
	CHECK(refusals == 1 && programs == 0 && erases == 3, "the first page refused, after the erasure: %u refused, %u pages, %u sectors", refusals, programs, erases);
	CHECK(commands == 1 && logged("the chip reset out of its boot loader with what its flash holds"), "reset out of its boot loader: %s", log_text);
	CHECK(posts == 0, "nothing posted: %u posts", posts);
	pins_as_found("refused");
}

/* its CRC auto reboot off by itself: 0xFC at its page, nothing written to its register */
static void
firmware_crc_flag(void)
{
	firmware_phone("touchscreen=1 nvt_fw=1", "file", false);
	CHECK(logged("touch screen ready") && !logged("CRC auto reboot"), "its flag 0xFC by itself: %s", log_text);
	quiesce();
}

/* its CRC auto reboot wanting its stopping: 0xFF at its page until 0xA5 is at its register */
static void
firmware_crc_stopped(void)
{
	phone("phone-nvt", false);
	file_shown = true;
	flash_set("other");
	crc_needs_stopping = true;
	i2c_gpio_half_us = 1;
	start("touchscreen=1 nvt_fw=1");
	WAIT_FOR(logged("touch screen ready") || logged("touch screen unavailable"), 60000);
	CHECK(logged("touch screen ready") && crc_stops == 1 && !logged("not able to be stopped"), "stopped by the register, once: %u times, %s", crc_stops, log_text);
	CHECK(programs == 48 && memcmp(flash, file, file_size) == 0, "and the file written: %u pages", programs);
	quiesce();
}

/* its CRC auto reboot that cannot be stopped: said, and gone on */
static void
firmware_crc_unstoppable(void)
{
	phone("phone-nvt", false);
	file_shown = true;
	flash_set("other");
	crc_needs_stopping = crc_unstoppable = true;
	i2c_gpio_half_us = 1;
	start("touchscreen=1 nvt_fw=1");
	WAIT_FOR(logged("touch screen ready") || logged("touch screen unavailable"), 60000);
	CHECK(logged("the boot loader's CRC auto reboot is not able to be stopped (its register does not read 0xa5 back): gone on"), "said, and gone on: %s", log_text);
	CHECK(crc_stops == CRC_STOP_TRIES, "asked six times: %u", crc_stops);
	CHECK(logged("touch screen ready") && programs == 48, "written all the same: %s", log_text);
	quiesce();
}

int
main(int argc, char **argv)
{
	static const struct { const char *name; void (*run)(void); } scenarios[] = {
		{ "report_frame", report_frame }, { "report_decode", report_decode },
		{ "firmware_file_rules", firmware_file_rules },
		{ "firmware_kept", firmware_kept }, { "firmware_id_only", firmware_id_only }, { "firmware_asked_only", firmware_asked_only },
		{ "firmware_written", firmware_written },
		{ "firmware_blank", firmware_blank },
		{ "firmware_forced", firmware_forced }, { "firmware_no_file", firmware_no_file }, { "firmware_refused", firmware_refused },
		{ "firmware_crc_flag", firmware_crc_flag }, { "firmware_crc_stopped", firmware_crc_stopped },
		{ "firmware_crc_unstoppable", firmware_crc_unstoppable },
		{ "off_by_default", off_by_default },
		{ "look_only", look_only }, { "look_at_a_chip_in_reset", look_at_a_chip_in_reset },
		{ "brought_up", brought_up }, { "comes_up_with_the_command", comes_up_with_the_command }, { "boots_late", boots_late },
		{ "nobody_answers", nobody_answers },
		{ "stops_after_step_2", stops_after_step_2 },
		{ "one_finger_down_moves_up", one_finger_down_moves_up }, { "two_fingers_one_dropped", two_fingers_one_dropped },
		{ "mirrored", mirrored }, { "chip_says_another_size", chip_says_another_size },
		{ "chip_says_no_size", chip_says_no_size }, { "nothing_is_due", nothing_is_due },
		{ "waits_for_the_rise", waits_for_the_rise }, { "line_never_rises", line_never_rises }, { "lift_ms_says_up", lift_ms_says_up },
		{ "trace_thrice", trace_thrice }, { "quiet_once_said", quiet_once_said },
		{ "fast_bus", fast_bus }, { "edge_latched", edge_latched }, { "no_finger_frame_lifts", no_finger_frame_lifts },
		{ "line_interrupt", line_as_interrupt }, { "steps_without_interrupt", steps_without_interrupt }, { "another_pins_line", another_pins_line },
		{ "irq_test_window", irq_test_window },
		{ "reports_not_believed", reports_not_believed },
		{ "run_ends_while_polling", run_ends_while_polling },
	};

	if (argc < 2) {
		for (unsigned i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
			printf("%s\n", scenarios[i].name);
		}
		return 0;
	}
	for (unsigned i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
		if (strcmp(argv[1], scenarios[i].name) == 0) {
			if (freopen("/dev/null", "w", stdout) == NULL) {
				return 2;
			}
			file_made();
			scenarios[i].run();
			if (getenv("NVT_TEST_DUMP") != NULL) {
				fputs(log_text, stderr);   /* (NVT_TEST_DUMP=1: what the driver said, for a look) */
			}
			fprintf(stderr, "%-28s %s\n", argv[1], failures ? "FAILED" : "ok");
			return failures ? 1 : 0;
		}
	}
	fprintf(stderr, "no scenario %s\n", argv[1]);
	return 2;
}
